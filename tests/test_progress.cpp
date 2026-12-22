// Progression: chapter table, level ends, pickups + save round trip (src/game/Progress), menus (src/ui).
#include "game/Game.hpp"
#include "game/Progress.hpp"
#include "config/Config.hpp"
#include "app/game/Autopilot.hpp"
#include "app/game/Graphics.hpp"
#include "render/Renderer.hpp"
#include "render/Water.hpp"
#include "render/TimeOfDay.hpp"
#include "save/Save.hpp"
#include "audio/Audio.hpp"
#include "audio/SoundPlex.hpp"
#include "locale/Locale.hpp"
#include "ui/Art.hpp"
#include "ui/Pda.hpp"
#include "ui/Ui.hpp"

#include "formats/Formats.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include "cdc/Cdc.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <map>
#include <optional>
#include <set>

#include <zlib.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>

using namespace ou;
using game::vec3;

namespace {

const char* gameDir() { return std::getenv("OU_GAME_DIR"); }

game::AnimLibrary idleAnims() {
    game::AnimLibrary a;
    a.skeleton.bones.resize(1);
    a.clips["ng_idle"].keyCount = 50;
    a.clips["ng_idle"].timePerKey = 100;
    a.clips["ng_idle"].tracks.resize(1);
    return a;
}

// "l3_main_bedroom": flat floor, Lara at the origin, a treasure 100 units ahead and a relic far away; a level-end
// cinematic (intro 900) naming l1_seatop + l3_caverns_start. Every other name: a plain floor.
game::UnitData unit(const std::string& name) {
    game::UnitData u;
    u.name = name;
    u.col.vertices = {{-5000, -5000, 0}, {5000, -5000, 0}, {5000, 5000, 0}, {-5000, 5000, 0}};
    u.col.faces = {{{0, 1, 2}}, {{0, 2, 3}}};
    u.spawn = game::Spawn{{0, 0, 0}, 0, true};
    if (name == "l3_main_bedroom") {
        u.pickups = {{501, game::PickupKind::Treasure, {100, 0, 0}}, {502, game::PickupKind::Relic, {3000, 0, 0}}};
        u.chapterLinks[900] = {"l1_seatop", "l3_caverns_start"};
    }
    return u;
}

game::Actions interact(bool on) {
    game::Actions a;
    a.interact = on;
    return a;
}

vec3 introPos(const game::UnitData& u, int32_t uid) {
    for (const auto& in : formats::parseUnit(*u.drm).intros)
        if (in.uniqueId == uid) return {in.position[0], in.position[1], in.position[2]};
    throw std::runtime_error("intro not found");
}

} // namespace

// ---- chapter sequence ---------------------------------------------------------------------------------

TEST(Chapters, SequenceTable) {
    ASSERT_EQ(game::kChapters.size(), 9u);
    EXPECT_EQ(game::kChapters[0].unit, "l3_main_bedroom"); // New Game (generalbank DTP "chapter0")
    EXPECT_EQ(game::kChapters[1].unit, "l1_seatop");
    EXPECT_EQ(game::kChapters[7].unit, "l7_thin_ice");
    for (int i = 1; i <= 7; ++i) EXPECT_EQ(game::kChapters[size_t(i)].nameId, i == 3 ? 54 : 51 + i); // 52..58
    EXPECT_EQ(game::chapterIndex("l4_trailstart"), 4);
    EXPECT_EQ(game::chapterIndex("l4_pool"), -1);
    EXPECT_EQ(game::chapterOfUnit("l4_pool"), 4);
    EXPECT_EQ(game::chapterOfUnit("l7_himalaya_end"), 8);
    EXPECT_EQ(game::chapterOfUnit("container1"), -1);
    // l3_main_hall's level end names chapter 1 and 3: only the prologue leaves through it.
    const std::vector<std::string> hall = {"l1_seatop", "l3_caverns_start"};
    EXPECT_EQ(game::nextChapter(0, hall), 1);
    EXPECT_EQ(game::nextChapter(3, hall), std::nullopt);
    EXPECT_EQ(game::nextChapter(1, {"l2_cliffclimb"}), 2);
}

TEST(Chapters, LevelEndStartsNextChapter) {
    game::World w(unit, "l3_main_bedroom", idleAnims());
    script::Object v;
    v.uid = 77, v.kind = script::Kind::Volume, v.unit = "l3_main_bedroom";
    v.shape.half = vec3(500);
    v.links[script::kVtOnFirstIn] = {900};
    w.script().addObject(v);
    w.tick({});
    EXPECT_EQ(w.chapter, 1);
    EXPECT_EQ(w.currentUnit().data.name, "l1_seatop");
    EXPECT_TRUE(w.warnings.empty());
}

// ---- pickups ------------------------------------------------------------------------------------------

TEST(Pickups, KindsFromObjectNames) {
    EXPECT_EQ(game::pickupKind("ca_rw_artifact"), game::PickupKind::Treasure);
    EXPECT_EQ(game::pickupKind("med_rw_treasure_a"), game::PickupKind::Relic);
    EXPECT_EQ(game::pickupKind("sa_rw_shard"), game::PickupKind::HealthPack);
    EXPECT_EQ(game::pickupKind("g_healthpack"), std::nullopt);
    EXPECT_EQ(game::pickupStringId(game::PickupKind::Treasure), 1251);
}

TEST(Pickups, InteractCollectsNearestOnceAndSaves) {
    game::World w(unit, "l3_main_bedroom", idleAnims());
    w.tick(interact(true)); // held since the start: no press edge
    EXPECT_TRUE(w.collected.empty());
    w.tick(interact(false));
    w.tick(interact(true));
    ASSERT_EQ(w.pickedUp().size(), 1u);
    EXPECT_EQ(w.pickedUp()[0].id, 501);
    EXPECT_EQ(w.collected, std::set<int32_t>{501}); // the relic is out of reach
    w.tick(interact(false));
    w.tick(interact(true));
    EXPECT_TRUE(w.pickedUp().empty()); // already collected

    w.chapter = 2;
    const auto bytes = save::serialize(save::capture(w));
    game::World w2(unit, "l1_seatop", idleAnims());
    save::apply(save::parse(bytes), w2);
    EXPECT_EQ(w2.collected, std::set<int32_t>{501});
    EXPECT_EQ(w2.chapter, 2);
    EXPECT_EQ(w2.currentUnit().data.name, "l3_main_bedroom");
    EXPECT_EQ(w2.found, (std::array<int, 3>{1, 0, 0}));
}

TEST(Pickups, OldSavesDeriveTheChapter) {
    save::SaveGame s;
    s.unit = "l4_pool";
    auto j = save::serialize(s);
    const auto body = j.substr(j.find('\n') + 1);
    // Strip the "chapter" key as a pre-chapter save would lack it, re-header it.
    auto json = nlohmann::json::parse(body);
    json.erase("chapter");
    const std::string b = json.dump();
    char h[64];
    std::snprintf(h, sizeof h, "OUSAVE 2 %08lx %zu\n", crc32(0, reinterpret_cast<const Bytef*>(b.data()), uInt(b.size())), b.size());
    EXPECT_EQ(save::parse(h + b).chapter, 4);
}

// ---- menus --------------------------------------------------------------------------------------------

TEST(Menus, MainMenuNavigation) {
    ui::Menus m;
    m.open(ui::Screen::Main);
    auto items = m.items();
    ASSERT_EQ(items.size(), 8u);
    EXPECT_EQ(items[0].stringId, 123); // PLAY GAME, the centre
    EXPECT_EQ(items[1].stringId, 124); // START NEW GAME, top of the ring
    EXPECT_EQ(items[7].stringId, 131); // QUIT GAME, bottom
    EXPECT_EQ(m.input(ui::Nav::Up), ui::Action::None);
    EXPECT_EQ(m.cursor(), 0); // Up/Down do nothing in the centre
    m.input(ui::Nav::Left);
    EXPECT_EQ(m.cursor(), 4); // first Left: the ring item level with the centre, SAVE GAME (as tru.exe)
    m.input(ui::Nav::Down), m.input(ui::Nav::Down), m.input(ui::Nav::Down);
    EXPECT_EQ(m.cursor(), 7);
    m.input(ui::Nav::Down);
    EXPECT_EQ(m.cursor(), 0); // off the bottom of the ring: back to the centre
    m.input(ui::Nav::Left);
    EXPECT_EQ(m.cursor(), 7); // Left returns to the last ring item
    m.input(ui::Nav::Right);
    EXPECT_EQ(m.cursor(), 0);
    m.input(ui::Nav::Left), m.input(ui::Nav::Up), m.input(ui::Nav::Up), m.input(ui::Nav::Up), m.input(ui::Nav::Up),
        m.input(ui::Nav::Up), m.input(ui::Nav::Up);
    EXPECT_EQ(m.cursor(), 1); // START NEW GAME
    m.input(ui::Nav::Up);
    EXPECT_EQ(m.cursor(), 0); // off the top: the centre
    m.input(ui::Nav::Left);
    EXPECT_EQ(m.cursor(), 1); // the last ring item
}

TEST(Menus, MainMenuActionsAndScreens) {
    ui::Menus m;
    m.open(ui::Screen::Main);
    m.input(ui::Nav::Left), m.input(ui::Nav::Up), m.input(ui::Nav::Up); // SAVE GAME -> LOAD GAME -> GAME OPTIONS
    EXPECT_EQ(m.items()[size_t(m.cursor())].stringId, 125);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    ASSERT_EQ(m.screen(), ui::Screen::GameOptions);
    m.input(ui::Nav::Right); // COMBAT RETICLES: SHOWN -> HIDDEN
    EXPECT_FALSE(m.reticles);
    m.input(ui::Nav::Up); // wraps to BACK TO PREVIOUS MENU
    EXPECT_EQ(m.items()[size_t(m.cursor())].stringId, 469);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    EXPECT_EQ(m.screen(), ui::Screen::Main);
    EXPECT_EQ(m.cursor(), 2); // back on GAME OPTIONS
    m.input(ui::Nav::Down), m.input(ui::Nav::Down), m.input(ui::Nav::Down); // AUDIO/VISUAL
    m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::AudioVisual);
    m.input(ui::Nav::Down), m.input(ui::Nav::Accept); // SUBTITLES ON -> OFF
    EXPECT_FALSE(m.subtitles);
    m.input(ui::Nav::Down), m.input(ui::Nav::Accept); // VOLUME SETTINGS
    ASSERT_EQ(m.screen(), ui::Screen::Volume);
    m.input(ui::Nav::Down); // music volume
    m.input(ui::Nav::Right), m.input(ui::Nav::Right), m.input(ui::Nav::Right);
    EXPECT_EQ(m.musicVolume, 10); // clamped
    m.input(ui::Nav::Left);
    EXPECT_EQ(m.musicVolume, 9);
    m.input(ui::Nav::Back), m.input(ui::Nav::Back);
    EXPECT_EQ(m.screen(), ui::Screen::Main);
    m.input(ui::Nav::Up); // SAVE GAME: a message in the main menu
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    EXPECT_EQ(m.screen(), ui::Screen::Message);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None); // OK
    EXPECT_EQ(m.screen(), ui::Screen::Main);
    EXPECT_EQ(m.input(ui::Nav::Back), ui::Action::None); // Main stays
    EXPECT_EQ(m.screen(), ui::Screen::Main);
    m.input(ui::Nav::Up), m.input(ui::Nav::Up), m.input(ui::Nav::Up); // START NEW GAME: PLAYER TAILORING first
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    ASSERT_EQ(m.screen(), ui::Screen::Tailoring);
    EXPECT_EQ(m.cursor(), 1); // TOMB RAIDER
    m.input(ui::Nav::Down);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::NewGame);
    EXPECT_EQ(m.tailoring, 2); // MASTER SURVIVALIST
    EXPECT_EQ(m.screen(), ui::Screen::None);
    m.open(ui::Screen::Main);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Continue); // PLAY GAME
    EXPECT_EQ(m.screen(), ui::Screen::None);
}

TEST(Menus, GraphicsOptions) {
    ui::Menus m;
    ui::GraphicsOptions& g = m.graphics;
    g.resolutions = {{1280, 720}, {1920, 1080}};
    g.resolution = 1;
    auto row = [&] { return m.items()[size_t(m.cursor())]; };
    m.open(ui::Screen::Pause);
    m.open(ui::Screen::AudioVisual);
    for (int i = 0; i < 4; ++i) m.input(ui::Nav::Down);
    EXPECT_EQ(row().stringId, 498); // DISPLAY MODE SELECTION
    m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::GfxDisplay);
    EXPECT_EQ(row().label, "RENDERER");
    m.input(ui::Nav::Right), m.input(ui::Nav::Right), m.input(ui::Nav::Right);
    EXPECT_EQ(g.renderer, 2); // OPENGL, clamped
    m.input(ui::Nav::Accept);
    EXPECT_EQ(g.renderer, 0); // Accept wraps to AUTO
    m.input(ui::Nav::Down); // RESOLUTION
    EXPECT_EQ(row().choices, (std::vector<std::string>{"1280 X 720", "1920 X 1080"}));
    m.input(ui::Nav::Right);
    EXPECT_EQ(g.resolution, 1);
    m.input(ui::Nav::Left);
    EXPECT_EQ(g.resolution, 0);
    m.input(ui::Nav::Down), m.input(ui::Nav::Accept); // FULLSCREEN
    EXPECT_TRUE(g.fullscreen);
    m.input(ui::Nav::Down), m.input(ui::Nav::Down); // FIELD OF VIEW
    m.input(ui::Nav::Right);
    EXPECT_EQ(g.fov, 75);
    g.fov = 72, m.input(ui::Nav::Right);
    EXPECT_EQ(g.fov, 75); // snaps onto the 5-degree grid
    g.fov = 120, m.input(ui::Nav::Right);
    EXPECT_EQ(g.fov, 120);
    g.fov = 30, m.input(ui::Nav::Left);
    EXPECT_EQ(g.fov, 30);
    m.input(ui::Nav::Back);
    ASSERT_EQ(m.screen(), ui::Screen::AudioVisual);
    EXPECT_EQ(m.cursor(), 4);
    m.input(ui::Nav::Down), m.input(ui::Nav::Accept); // DISPLAY SETTINGS
    ASSERT_EQ(m.screen(), ui::Screen::GfxSettings);
    m.input(ui::Nav::Accept); // QUALITY
    ASSERT_EQ(m.screen(), ui::Screen::GfxQuality);
    g.rt = 3;
    m.input(ui::Nav::Right); // PRESET ORIGINAL: explicit RT is invalid there
    EXPECT_EQ(g.preset, 1);
    EXPECT_EQ(g.rt, 0);
    m.input(ui::Nav::Back), m.input(ui::Nav::Down), m.input(ui::Nav::Accept); // RAY TRACING
    ASSERT_EQ(m.screen(), ui::Screen::GfxRayTracing);
    EXPECT_EQ(m.cursor(), 6); // every RT row greyed with preset original: BACK
    m.input(ui::Nav::Back);
    EXPECT_EQ(m.cursor(), 1);
    g.preset = 0, g.rt = 1; // OFF: only the mode row stays selectable
    m.input(ui::Nav::Accept);
    EXPECT_EQ(m.cursor(), 0);
    m.input(ui::Nav::Down);
    EXPECT_EQ(m.cursor(), 6); // greyed rows skipped
    m.input(ui::Nav::Down);
    EXPECT_EQ(m.cursor(), 0);
    m.input(ui::Nav::Right), m.input(ui::Nav::Right);
    EXPECT_EQ(g.rt, 3); // FULL
    m.input(ui::Nav::Down);
    EXPECT_EQ(m.cursor(), 1); // RT QUALITY now selectable
    m.input(ui::Nav::Down);
    EXPECT_EQ(m.cursor(), 2); // RT PROFILE too
    m.input(ui::Nav::Right);
    EXPECT_EQ(g.rtProfile, 1); // BALANCED (4K / 120)
    m.input(ui::Nav::Back), m.input(ui::Nav::Down), m.input(ui::Nav::Down), m.input(ui::Nav::Accept); // UPSCALING
    ASSERT_EQ(m.screen(), ui::Screen::GfxUpscaling);
    g.upscaler = 1, g.frameGeneration = true;
    m.input(ui::Nav::Right);
    EXPECT_EQ(g.upscaler, 2); // FSR 4.1 INT8
    EXPECT_TRUE(g.frameGeneration);
    g.fsr4Supported = false; // runs as FSR 3.1: the stored choice stays until the row is used
    m.input(ui::Nav::Down), m.input(ui::Nav::Up);
    EXPECT_EQ(g.upscaler, 2);
    m.input(ui::Nav::Accept); // from FSR 3.1 round to off: frame generation needs an upscaler
    EXPECT_EQ(g.upscaler, 0);
    EXPECT_FALSE(g.frameGeneration);
    m.input(ui::Nav::Down);
    EXPECT_EQ(m.cursor(), 4); // FSR QUALITY / SHARPNESS / FRAME GENERATION greyed: AMD ANTI-LAG
    m.input(ui::Nav::Accept);
    EXPECT_TRUE(g.antiLag);
    m.input(ui::Nav::Back);
    g.fsrSupported = g.antiLagSupported = false;
    m.input(ui::Nav::Accept);
    EXPECT_EQ(m.cursor(), 5); // the upscaler and Anti-Lag rows greyed too
    m.input(ui::Nav::Accept); // BACK
    EXPECT_EQ(m.screen(), ui::Screen::GfxSettings);
    EXPECT_EQ(m.cursor(), 3);
}

// RT PROFILE: config string <-> menu index, and the RT overlay line gains " | profile <name>" at its end only.
// The RT PROFILE choices use characters no other menu row does: the game's font must hold them (a missing code draws
// the placeholder glyph U+18AF).
TEST(MenusReal, RtProfileLabelsHaveGlyphs) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    std::string why;
    const auto art = ui::loadArt(cdc::BigfileSet(gameDir()), &why);
    ASSERT_TRUE(art) << why;
    for (char c : std::string("QUALITY (4K / 60) BALANCED (4K / 120) HIGH REFRESH (4K / 240)"))
        if (c != ' ') EXPECT_TRUE(art->font.glyphs.contains(uint32_t(c))) << "no glyph for '" << c << "'";
}

TEST(Menus, RtProfile) {
    config::GraphicsConfig g;
    EXPECT_EQ(app::graphicsMenu(g, {}, {0, 0}).rtProfile, 0); // default quality
    g.rtProfile = "high_refresh";
    auto m = app::graphicsMenu(g, {}, {0, 0});
    EXPECT_EQ(m.rtProfile, 2);
    m.rtProfile = 1;
    app::Display d;
    app::applyGraphicsMenu(m, g, d);
    EXPECT_EQ(g.rtProfile, "balanced");
    g.rtProfile = "bogus";
    EXPECT_EQ(app::graphicsMenu(g, {}, {0, 0}).rtProfile, 0); // unknown: first row, as every menu string

    render::RtStatus s;
    s.supported = s.active = true;
    const std::string quality = render::rtSummary(s, render::RayTracing::Full, 4);
    s.profile = render::RtProfile::HighRefresh;
    const std::string high = render::rtSummary(s, render::RayTracing::Full, 4);
    const std::string suffix = " | profile high_refresh";
    ASSERT_GT(high.size(), suffix.size());
    EXPECT_EQ(high.substr(high.size() - suffix.size()), suffix);
    const std::string prefix = high.substr(0, high.size() - suffix.size());
    EXPECT_EQ(quality, prefix + " | profile quality");
    s.active = false; // not traced: no profile
    EXPECT_EQ(render::rtSummary(s, render::RayTracing::Full, 4).find("profile"), std::string::npos);
}

TEST(Menus, PauseSlotsAndPda) {
    ui::Menus m;
    m.open(ui::Screen::Pause);
    const auto ring = m.items();
    ASSERT_EQ(ring.size(), 8u); // the main menu's ring (no PDA item: key 1 opens it)
    EXPECT_EQ(ring[0].stringId, 122); // RESUME GAME, the centre
    EXPECT_EQ(ring[7].stringId, 131);
    m.saves = {{.slot = "quick"}, {.slot = "save-1"}};
    m.input(ui::Nav::Left), m.input(ui::Nav::Up); // SAVE GAME -> LOAD GAME
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    ASSERT_EQ(m.screen(), ui::Screen::Load);
    EXPECT_EQ(m.cursor(), -1); // focus on the ring item until Right
    const auto slotRing = m.items();
    ASSERT_EQ(slotRing.size(), 6u); // page up, four slots, page down
    EXPECT_EQ(slotRing[2].label, "save-1");
    EXPECT_TRUE(slotRing[3].label.empty());
    m.input(ui::Nav::Right), m.input(ui::Nav::Down);
    EXPECT_EQ(m.cursor(), 2);
    EXPECT_EQ(m.input(ui::Nav::Delete), ui::Action::None); // asks 10 first
    ASSERT_EQ(m.screen(), ui::Screen::Confirm);
    m.input(ui::Nav::Left);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Delete); // YES
    EXPECT_EQ(m.screen(), ui::Screen::Load);
    EXPECT_EQ(m.selectedSave(), "save-1");
    EXPECT_EQ(m.cursor(), 2);
    m.input(ui::Nav::Down);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None); // empty slot
    m.input(ui::Nav::Up);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None); // asks 12
    ASSERT_EQ(m.screen(), ui::Screen::Confirm);
    m.input(ui::Nav::Left);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Load);
    EXPECT_EQ(m.selectedSave(), "save-1");
    EXPECT_EQ(m.screen(), ui::Screen::None);
    m.open(ui::Screen::Pause);
    m.input(ui::Nav::Left), m.input(ui::Nav::Accept); // SAVE GAME
    ASSERT_EQ(m.screen(), ui::Screen::Save);
    m.input(ui::Nav::Accept), m.input(ui::Nav::Down), m.input(ui::Nav::Down); // first empty slot
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Save);
    EXPECT_EQ(m.selectedSave(), ""); // a new save
    EXPECT_EQ(m.screen(), ui::Screen::Save); // stays for the result
    m.input(ui::Nav::Back);
    EXPECT_EQ(m.screen(), ui::Screen::Pause);
    EXPECT_EQ(m.input(ui::Nav::Back), ui::Action::Resume);
    m.open(ui::Screen::Pda);
    EXPECT_EQ(m.cursor(), 1); // AREA INFO
    m.input(ui::Nav::Down), m.input(ui::Nav::Down), m.input(ui::Nav::Down); // FIELD ASSISTANCE
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Hint);
    EXPECT_EQ(m.input(ui::Nav::Alt), ui::Action::Answer);
    m.input(ui::Nav::Down); // JOURNAL / REVISIT LOCATION are greyed: RESUME GAME
    EXPECT_EQ(m.items()[size_t(m.cursor())].stringId, 122);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Resume);
    EXPECT_EQ(m.screen(), ui::Screen::None);
    m.open(ui::Screen::Pda);
    EXPECT_EQ(m.input(ui::Nav::Back), ui::Action::Resume);
    EXPECT_EQ(m.screen(), ui::Screen::None);
}

// YES / NO questions [O dlg_*]: NO selected, Esc ignored, YES runs the item.
TEST(Menus, ConfirmDialogs) {
    ui::Menus m;
    m.open(ui::Screen::Main);
    m.input(ui::Nav::Left), m.input(ui::Nav::Down), m.input(ui::Nav::Down), m.input(ui::Nav::Down); // QUIT GAME
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    ASSERT_EQ(m.screen(), ui::Screen::Confirm);
    EXPECT_EQ(m.cursor(), 1);
    EXPECT_EQ(m.input(ui::Nav::Back), ui::Action::None);
    EXPECT_EQ(m.screen(), ui::Screen::Confirm);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None); // NO
    EXPECT_EQ(m.screen(), ui::Screen::Main);
    EXPECT_EQ(m.cursor(), 7);
    m.input(ui::Nav::Accept), m.input(ui::Nav::Right);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Quit); // YES
    m.close();
    m.open(ui::Screen::Pause);
    m.input(ui::Nav::Left), m.input(ui::Nav::Up), m.input(ui::Nav::Up), m.input(ui::Nav::Up); // START NEW GAME
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    ASSERT_EQ(m.screen(), ui::Screen::Confirm); // 154
    m.input(ui::Nav::Up), m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::Tailoring);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::NewGame);
    m.open(ui::Screen::Pause);
    m.saves = {{.slot = "quick"}};
    m.input(ui::Nav::Left), m.input(ui::Nav::Accept), m.input(ui::Nav::Accept); // SAVE GAME, the used slot
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None); // overwrite? (16)
    ASSERT_EQ(m.screen(), ui::Screen::Confirm);
    m.input(ui::Nav::Left);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Save);
    EXPECT_EQ(m.selectedSave(), "quick");
    EXPECT_EQ(m.screen(), ui::Screen::Save);
}

// Filled slots [O load_slot_filled]: the autosave cannot be overwritten (17); level titles per unit (386..407).
TEST(Menus, SaveSlotsAndLevelTitles) {
    EXPECT_EQ(ui::levelTitle(2, "l2_cliffclimb"), 393); // [O] chapter starts
    EXPECT_EQ(ui::levelTitle(4, "l4_trailstart"), 398);
    EXPECT_EQ(ui::levelTitle(5, "l5_startsnow"), 402);
    EXPECT_EQ(ui::levelTitle(0, "l3_main_bedroom"), 386); // the prologue, not Croft Manor's 397
    EXPECT_EQ(ui::levelTitle(3, "l3_main_bedroom"), 397);
    EXPECT_EQ(ui::levelTitle(1, "l1_seatop"), 387);
    EXPECT_EQ(ui::levelTitle(7, "l7_yggdrasil_hall01"), 406);
    EXPECT_EQ(ui::levelTitle(8, "l7_himalaya_end"), 407);
    for (int c = 0; c <= 8; ++c) {
        const int t = ui::levelTitle(c, game::kChapters[size_t(c)].unit);
        EXPECT_GE(t, 386);
        EXPECT_LE(t, 407);
    }
    ui::Menus m;
    m.saves = {{.slot = "autosave", .area = 53, .title = 393, .autosave = true}, {.slot = "savegame-1", .name = "Savegame 1"}};
    m.open(ui::Screen::Pause);
    m.input(ui::Nav::Left), m.input(ui::Nav::Accept), m.input(ui::Nav::Accept); // SAVE GAME, the autosave slot
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    EXPECT_EQ(m.screen(), ui::Screen::Message);
    m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::Save);
    m.input(ui::Nav::Down);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    EXPECT_EQ(m.screen(), ui::Screen::Confirm); // overwrite Savegame 1?
}

// PDA pages: SONAR MAP (only with a map; E resets, Escape back), WEAPON SELECTION (the secondaries + BACK, Return EQUIP
// names the row's weapon, its model in the panel), INVENTORY categories and their items.
TEST(Menus, PdaWeaponsInventoryAndSonar) {
    ui::Menus m;
    m.open(ui::Screen::Pda);
    m.input(ui::Nav::Up), m.input(ui::Nav::Accept);
    EXPECT_EQ(m.screen(), ui::Screen::Message); // no map: SONAR MAP IS CURRENTLY UNAVAILABLE
    m.close();
    m.pda.sonar = true;
    for (int w : {1, 2, 5, 6, 3}) m.pda.weapons.push_back({w, int16_t(75 + w), 10 * w, 20 * w, w == 6, "wp_" + std::to_string(w)});
    m.pda.inventory[0] = {{1274, " [2]", 1275, {}, 706, {}}, {1248, " [4]", 1249, {}, 0, "pr_grenade"}};
    m.open(ui::Screen::Pda);
    m.input(ui::Nav::Up), m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::PdaSonar);
    EXPECT_EQ(m.input(ui::Nav::Up), ui::Action::None); // the app flies the camera with held keys
    EXPECT_EQ(m.input(ui::Nav::Alt), ui::Action::SonarReset);
    EXPECT_EQ(m.screen(), ui::Screen::PdaSonar);
    m.input(ui::Nav::Back);
    ASSERT_EQ(m.screen(), ui::Screen::Pda);
    m.input(ui::Nav::Down), m.input(ui::Nav::Down), m.input(ui::Nav::Accept); // WEAPON SELECTION
    ASSERT_EQ(m.screen(), ui::Screen::PdaWeapons);
    ASSERT_EQ(m.items().size(), 6u);
    EXPECT_EQ(m.items().back().stringId, 469); // BACK TO PREVIOUS MENU
    EXPECT_EQ(m.cursor(), 0);
    ASSERT_TRUE(m.pdaModel());
    EXPECT_EQ(m.pdaModel()->object, "wp_1");
    m.input(ui::Nav::Down), m.input(ui::Nav::Down);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Equip);
    EXPECT_EQ(m.equipWeapon(), 5);
    EXPECT_EQ(m.screen(), ui::Screen::PdaWeapons); // stays, the app refreshes the rows
    for (int i = 0; i < 3; ++i) m.input(ui::Nav::Down);
    EXPECT_FALSE(m.pdaModel()); // BACK row
    m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::Pda);
    m.input(ui::Nav::Down), m.input(ui::Nav::Accept); // INVENTORY
    ASSERT_EQ(m.screen(), ui::Screen::PdaInventory);
    EXPECT_EQ(m.items().size(), 5u);
    m.input(ui::Nav::Accept); // BACKPACK
    ASSERT_EQ(m.screen(), ui::Screen::PdaItems);
    ASSERT_EQ(m.items().size(), 3u);
    EXPECT_EQ(m.items()[0].label, " [2]");
    EXPECT_FALSE(m.pdaModel()); // a picture
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    EXPECT_EQ(m.screen(), ui::Screen::PdaItems);
    m.input(ui::Nav::Down);
    ASSERT_TRUE(m.pdaModel());
    EXPECT_EQ(m.pdaModel()->object, "pr_grenade");
    m.input(ui::Nav::Back);
    EXPECT_EQ(m.screen(), ui::Screen::PdaInventory);
}

// The main menu's centre [O mainmenu, e4/e5]: PLAY GAME, RESUME GAME with an autosave, TREASURE HUNT after the ending;
// REVISIT LOCATION only in a Treasure Hunt.
TEST(Menus, MainCentreTreasureHuntAndRevisit) {
    ui::Menus m;
    m.open(ui::Screen::Main);
    EXPECT_EQ(m.items()[0].stringId, 123);
    EXPECT_EQ(m.items()[1].confirm, 0);
    m.saves = {{.slot = "autosave", .autosave = true}};
    EXPECT_EQ(m.items()[0].stringId, 122);
    EXPECT_EQ(m.items()[0].action, ui::Action::Continue);
    EXPECT_EQ(m.items()[1].confirm, 157); // new autosaves overwrite it
    m.finished = true;
    EXPECT_EQ(m.items()[0].stringId, 49);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::TreasureHunt);
    EXPECT_EQ(m.screen(), ui::Screen::None);
    m.open(ui::Screen::Pda);
    EXPECT_TRUE(m.items()[6].greyed);
    m.close();
    m.treasureHunt = true;
    m.open(ui::Screen::Pda);
    EXPECT_FALSE(m.items()[6].greyed);
    for (int i = 0; i < 4; ++i) m.input(ui::Nav::Down); // AREA INFO .. FIELD ASSISTANCE, JOURNAL greyed: REVISIT LOCATION
    EXPECT_EQ(m.cursor(), 6);
    m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::Revisit);
    ASSERT_EQ(m.items().size(), 6u);
    EXPECT_EQ(m.items()[0].stringId, 52);
    EXPECT_EQ(m.items()[4].stringId, 56);
    EXPECT_EQ(m.items()[5].stringId, 58); // g_pda skips Andaman Sea
    for (int i = 0; i < 9; ++i) m.input(ui::Nav::Down);
    EXPECT_EQ(m.cursor(), 5); // stops at the end
    m.input(ui::Nav::Back);
    EXPECT_EQ(m.screen(), ui::Screen::Pda);
    m.input(ui::Nav::Accept), m.input(ui::Nav::Down);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Revisit);
    EXPECT_EQ(m.revisitChapter(), 2);
    EXPECT_EQ(m.screen(), ui::Screen::None);
    EXPECT_EQ(m.revisitWeapon(), -1) << "no secondaries listed: the level's own";
    // With the PDA's secondaries the chapter opens the weapon choice; the weapon picked starts it.
    m.pda.weapons = {{.weapon = 1, .name = 76}, {.weapon = 2, .name = 77}, {.weapon = 4, .name = 78}};
    m.open(ui::Screen::Pda);
    for (int i = 0; i < 4; ++i) m.input(ui::Nav::Down);
    m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::Revisit);
    for (int i = 0; i < 3; ++i) m.input(ui::Nav::Down);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    ASSERT_EQ(m.screen(), ui::Screen::RevisitWeapon);
    EXPECT_EQ(m.revisitChapter(), 4);
    ASSERT_EQ(m.items().size(), 3u);
    EXPECT_EQ(m.items()[2].stringId, 78);
    m.input(ui::Nav::Back);
    EXPECT_EQ(m.screen(), ui::Screen::Revisit) << "back to the chapters";
    m.input(ui::Nav::Accept);
    m.input(ui::Nav::Down), m.input(ui::Nav::Down);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Revisit);
    EXPECT_EQ(m.revisitChapter(), 4);
    EXPECT_EQ(m.revisitWeapon(), 4);
    EXPECT_EQ(m.screen(), ui::Screen::None);
    for (const bool weapon : {true, false}) {
        if (!weapon) m.pda.weapons.clear();
        m.open(ui::Screen::Pda);
        for (int i = 0; i < 4; ++i) m.input(ui::Nav::Down);
        m.input(ui::Nav::Accept);
        ASSERT_EQ(m.screen(), ui::Screen::Revisit);
        for (int i = 0; i < 5; ++i) m.input(ui::Nav::Down);
        if (weapon) ASSERT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
        EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Revisit);
        EXPECT_EQ(m.revisitChapter(), 7);
        EXPECT_EQ(m.revisitWeapon(), weapon ? 1 : -1);
    }
}

// EXTRAS [O extras captures]: the mirrored category ring, a category's rows (LOCKED until unlocked), the preview image,
// the full-screen view and the trailers' movies.
TEST(Menus, ExtrasRingCategoriesAndUnlocks) {
    EXPECT_TRUE(ui::unlocked(-1, {}));
    EXPECT_FALSE(ui::unlocked(3, {}));
    EXPECT_TRUE(ui::unlocked(3, {.chapters = 1u << 1}));  // Mediterranean Sea
    EXPECT_TRUE(ui::unlocked(4, {.chapters = 1u << 0}));  // the prologue
    EXPECT_TRUE(ui::unlocked(10, {.chapters = 1u << 7})); // Arctic Sea
    EXPECT_FALSE(ui::unlocked(5, {.chapters = 1u << 1}));
    EXPECT_TRUE(ui::unlocked(11, {.finished = true}));
    EXPECT_TRUE(ui::unlocked(12, {.treasures = true}));
    EXPECT_FALSE(ui::unlocked(13, {.treasures = true}));
    ui::Rewards r;
    r.environment = {{304, 3, "concept_medsea_ruin"}, {313, 5, "concept_thailand_temple"}};
    for (int16_t i = 0; i < 9; ++i) r.gear.push_back({int16_t(348 + i), 8, "concept_gear_" + std::to_string(i)});
    r.character = r.storyboards = r.environment;
    r.trailers = {{360, -1, "previously", "prevontr"}};
    ui::Menus m;
    m.open(ui::Screen::Main);
    EXPECT_EQ(m.items()[6].opens, ui::Screen::Message); // no rewards: "Unavailable"
    m.rewards = &r;
    m.unlocks.chapters = 1u << 1;
    ASSERT_EQ(m.items()[6].opens, ui::Screen::Extras);
    m.input(ui::Nav::Left);  // SAVE GAME (level with the centre)
    m.input(ui::Nav::Down), m.input(ui::Nav::Down);
    EXPECT_EQ(m.cursor(), 6);
    m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::Extras);
    EXPECT_EQ(m.cursor(), -1); // focus on EXTRAS until Right
    const auto ring = m.items();
    ASSERT_EQ(ring.size(), 6u); // and OUTFITS (ours)
    EXPECT_EQ(ring[0].stringId, 146);
    EXPECT_EQ(ring[0].icon, 43u);
    EXPECT_EQ(ring[4].stringId, 151);
    EXPECT_EQ(ring[4].icon, 48u);
    m.input(ui::Nav::Right);
    EXPECT_EQ(m.cursor(), 0);
    m.input(ui::Nav::Accept); // ENVIRONMENT CONCEPTS
    ASSERT_EQ(m.screen(), ui::Screen::ExtrasCategory);
    EXPECT_EQ(m.items()[0].stringId, 304);
    EXPECT_EQ(m.items()[1].stringId, 470); // LOCKED
    EXPECT_EQ(m.extrasImage(), "concept_medsea_ruin");
    m.input(ui::Nav::Down);
    EXPECT_EQ(m.extrasImage(), "locked_concept");
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None); // locked: nothing
    EXPECT_EQ(m.screen(), ui::Screen::ExtrasCategory);
    m.input(ui::Nav::Up), m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::ExtrasView);
    EXPECT_EQ(m.extrasImage(), "concept_medsea_ruin");
    m.input(ui::Nav::Back), m.input(ui::Nav::Back);
    EXPECT_EQ(m.screen(), ui::Screen::Extras);
    EXPECT_EQ(m.cursor(), 0);
    m.input(ui::Nav::Down), m.input(ui::Nav::Down), m.input(ui::Nav::Accept); // GEAR CONCEPTS: nine rows, five shown
    m.unlocks.chapters = 1u << 5; // Jan Mayen
    EXPECT_EQ(m.items()[0].stringId, 348);
    for (int i = 0; i < 8; ++i) m.input(ui::Nav::Down);
    EXPECT_EQ(m.cursor(), 8);
    m.input(ui::Nav::Back), m.input(ui::Nav::Down), m.input(ui::Nav::Down), m.input(ui::Nav::Accept); // TRAILERS & CREDITS
    EXPECT_EQ(m.extrasImage(), "previously");
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::PlayMovie);
    EXPECT_EQ(m.selectedSave(), "prevontr.bik");
    EXPECT_EQ(m.screen(), ui::Screen::ExtrasCategory); // the menu stays
    m.input(ui::Nav::Back), m.input(ui::Nav::Back);
    EXPECT_EQ(m.screen(), ui::Screen::Main);
    m.close(); // in play the movie first asks to leave the game (471)
    m.open(ui::Screen::Pause);
    m.input(ui::Nav::Left), m.input(ui::Nav::Down), m.input(ui::Nav::Down), m.input(ui::Nav::Accept), m.input(ui::Nav::Accept);
    for (int i = 0; i < 4; ++i) m.input(ui::Nav::Down);
    m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::ExtrasCategory);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    EXPECT_EQ(m.screen(), ui::Screen::Confirm);
    m.input(ui::Nav::Left);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::PlayMovie);
}

// EXTRAS OUTFITS (ui::kCostumes): DEFAULT and the outfits, LOCKED until their chapter ends; Accept wears an unlocked one
// (Action::Outfit, Menus::outfit); save::Profile keeps the choice; World::wear dresses Lara and level loads and saves keep
// it until DEFAULT gives the level's own back.
TEST(Menus, ExtrasOutfits) {
    ui::Rewards r;
    r.environment = r.gear = r.storyboards = r.trailers = {{304, -1, "x"}};
    r.character = {{301, -1, "concept_lara_outfits"}, {303, -1, "concept_lara_wetsuit"}};
    ui::Menus m;
    m.rewards = &r;
    m.unlocks.chapters = 1u << 1; // Mediterranean Sea: the wetsuit
    m.open(ui::Screen::Extras);
    m.input(ui::Nav::Right);
    for (int i = 0; i < 5; ++i) m.input(ui::Nav::Down);
    EXPECT_EQ(m.items()[size_t(m.cursor())].label, "OUTFITS");
    m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::ExtrasCategory);
    const auto rows = m.items();
    ASSERT_EQ(rows.size(), 1 + ui::kCostumes.size());
    EXPECT_EQ(rows[0].label, "DEFAULT");
    EXPECT_EQ(rows[1].stringId, 470); // Casual: the prologue has not ended
    EXPECT_EQ(rows[2].stringId, 70);  // Wetsuit
    EXPECT_EQ(m.extrasImage(), "concept_lara_outfits");
    m.input(ui::Nav::Down);
    EXPECT_EQ(m.extrasImage(), "locked_concept");
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    m.input(ui::Nav::Down);
    EXPECT_EQ(m.extrasImage(), "concept_lara_wetsuit");
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::Outfit);
    EXPECT_EQ(m.outfit, "lara_wetsuit_warm");
    EXPECT_EQ(m.screen(), ui::Screen::ExtrasCategory);

    const auto dir = std::filesystem::temp_directory_path() / ("ou_outfit_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    save::writeProfile({.chapters = 1u << 1, .outfit = m.outfit}, dir);
    const auto p = save::readProfile(dir);
    std::filesystem::remove_all(dir);
    EXPECT_EQ(p.outfit, "lara_wetsuit_warm");
    EXPECT_TRUE(ui::unlocked(ui::kCostumes[1].unlock, {.chapters = p.chapters}));

    const auto dressed = [](const std::string& n) { // "a" in casual, the others in jungle_a
        auto u = unit(n);
        u.playerObject = n == "a" ? "lara_casual" : "lara_jungle_a";
        return u;
    };
    game::World w(dressed, "a", idleAnims());
    EXPECT_EQ(w.outfit, "lara_casual");
    w.wear(p.outfit);
    EXPECT_EQ(w.outfit, "lara_wetsuit_warm");
    const auto saved = save::capture(w);
    EXPECT_EQ(saved.outfit, "lara_casual"); // the save keeps the level's own
    w.enterUnit("b", std::nullopt);
    EXPECT_EQ(w.outfit, "lara_wetsuit_warm");
    save::apply(saved, w);
    EXPECT_EQ(w.outfit, "lara_wetsuit_warm");
    w.wear(""); // DEFAULT
    EXPECT_EQ(w.outfit, "lara_casual");
}

// PDA JOURNAL [O j3..j5]: greyed without entries, a list page of the entries reached with each one's text; Tab opens the PDA.
TEST(Menus, PdaJournal) {
    EXPECT_EQ(config::InputConfig().bindings.at("pda"), (std::vector<std::string>{"Tab", "Pad back"}));
    EXPECT_EQ(ui::journalEntries(0), 0);
    EXPECT_EQ(ui::journalEntries(1), 7);  // MED SEA EXPEDITION .. NATLA
    EXPECT_EQ(ui::journalEntries(2), 14); // .. ODIN'S MAP ROOM
    EXPECT_EQ(ui::journalEntries(8), 45); // .. MOTHER
    ui::Menus m;
    m.open(ui::Screen::Pda);
    EXPECT_TRUE(m.items()[5].greyed);
    m.close();
    m.journal = ui::journalEntries(2);
    m.open(ui::Screen::Pda);
    ASSERT_FALSE(m.items()[5].greyed);
    for (int i = 0; i < 4; ++i) m.input(ui::Nav::Down); // AREA INFO .. FIELD ASSISTANCE, JOURNAL
    EXPECT_EQ(m.cursor(), 5);
    m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::Journal);
    const auto list = m.items();
    ASSERT_EQ(list.size(), 14u);
    EXPECT_EQ(list[0].stringId, 1145);
    EXPECT_EQ(list[0].message, 1190); // its text
    EXPECT_EQ(list[13].stringId, 1158);
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    EXPECT_EQ(m.screen(), ui::Screen::Journal); // Return does nothing
    for (int i = 0; i < 20; ++i) m.input(ui::Nav::Down);
    EXPECT_EQ(m.cursor(), 13);
    m.input(ui::Nav::Back);
    EXPECT_EQ(m.screen(), ui::Screen::Pda);
    EXPECT_EQ(m.cursor(), 5);
}

// GAME OPTIONS > PLAYER TAILORING [O tailor_options / tailor_changed*]: the four levels one by one, Left the lenient end;
// AMMUNITION CAPACITY and TIME FOR SAVING GRABS read EXTRA .. LESS.
TEST(Menus, PlayerTailoringOptions) {
    EXPECT_EQ(ui::tailoringValue(0, false), 376); // LESS ->
    EXPECT_EQ(ui::tailoringValue(1, false), 377); // <- NORMAL ->
    EXPECT_EQ(ui::tailoringValue(2, false), 378); // <- EXTRA
    EXPECT_EQ(ui::tailoringValue(0, true), 379);  // EXTRA ->
    EXPECT_EQ(ui::tailoringValue(1, true), 377);
    EXPECT_EQ(ui::tailoringValue(2, true), 380);  // <- LESS
    ui::Menus m;
    m.open(ui::Screen::GameOptions);
    for (int i = 0; i < 5; ++i) m.input(ui::Nav::Down);
    m.input(ui::Nav::Accept);
    ASSERT_EQ(m.screen(), ui::Screen::TailoringOptions);
    const auto list = m.items();
    ASSERT_EQ(list.size(), 5u);
    EXPECT_EQ(list[0].stringId, 368);
    EXPECT_FALSE(list[0].reversed);
    EXPECT_EQ(list[1].stringId, 370);
    EXPECT_TRUE(list[1].reversed);
    EXPECT_EQ(list[3].stringId, 372);
    EXPECT_TRUE(list[3].reversed);
    m.input(ui::Nav::Right), m.input(ui::Nav::Right); // ENEMY HEALTH: <- EXTRA, clamped
    m.input(ui::Nav::Down), m.input(ui::Nav::Left);   // AMMUNITION CAPACITY: EXTRA ->
    EXPECT_EQ(m.input(ui::Nav::Accept), ui::Action::None);
    EXPECT_EQ(m.screen(), ui::Screen::TailoringOptions); // Return on a level does not leave
    EXPECT_EQ(m.tailor, (std::array<int, 4>{2, 0, 1, 1}));
    EXPECT_EQ(m.tailoring, 1); // the preset is untouched
    m.input(ui::Nav::Down), m.input(ui::Nav::Down), m.input(ui::Nav::Down), m.input(ui::Nav::Accept); // BACK TO PREVIOUS MENU
    EXPECT_EQ(m.screen(), ui::Screen::GameOptions);
}

// save::Profile (chapters ended, the ending, all treasures / relics) and a Treasure Hunt's save flag.
TEST(Progress, ProfileAndTreasureHuntSave) {
    const auto dir = std::filesystem::temp_directory_path() / ("ou_profile_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    EXPECT_EQ(save::readProfile(dir), save::Profile{});
    save::writeProfile({0x7Fu, true, true, false}, dir);
    EXPECT_EQ(save::readProfile(dir), (save::Profile{0x7Fu, true, true, false}));
    std::filesystem::remove_all(dir);
    save::SaveGame g;
    g.unit = "l1_seatop", g.treasureHunt = true;
    EXPECT_TRUE(save::parse(save::serialize(g)).treasureHunt);
    g.treasureHunt = false;
    EXPECT_FALSE(save::parse(save::serialize(g)).treasureHunt);
}

TEST(Menus, WrapText) {
    const auto lines = ui::wrap("aaa bbb ccc\\ndd", 7);
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(lines[0], "aaa bbb");
    EXPECT_EQ(lines[2], "dd");
}

// Button placeholders (tru.exe 0x5A7C20 UIText_ExpandButtonPrompts / 0x8A9EF8 kButtonPromptVirtualButtons) and how the font draws the result (0x476D80 Text_DrawKeyHighlight, 0x476540 Font_DrawText).
TEST(Menus, ButtonPrompts) {
    EXPECT_EQ(ui::promptControl(0x1800), 1);  // X: grapple
    EXPECT_EQ(ui::promptControl(0x1803), 3);  // A: jump
    EXPECT_EQ(ui::promptControl(0x1811), 11); // Back: PDA
    EXPECT_EQ(ui::promptControl(0x1814), 19); // up
    EXPECT_EQ(ui::promptControl(0x1829), 24); // vehicle reverse
    EXPECT_EQ(ui::promptControl(0x182A), 25); // Return
    EXPECT_EQ(ui::promptControl(0x182C), 27); // BackSpace
    EXPECT_EQ(ui::promptControl(0x180C), -1); // left stick icon: stays
    EXPECT_EQ(ui::promptControl(0x182D), -1);
    EXPECT_EQ(ui::promptControl('A'), -1);

    ui::PromptNames names;
    names[1] = "Q", names[3] = "\xE1\xA0\x83"; // jump on the pad: the A icon
    EXPECT_EQ(ui::expandPrompts("Press \xE1\xA0\x80 to fire", names), "Press \x1BQ\x1B to fire");
    EXPECT_EQ(ui::expandPrompts("\xE1\xA0\x83 RESUME", names), "\x1B\xE1\xA0\x83\x1B RESUME");
    EXPECT_EQ(ui::expandPrompts("\xE1\xA0\x89!", names), "\x1B<Unknown>\x1B!"); // d-pad down: unbound
    EXPECT_EQ(ui::expandPrompts("\xE1\xA0\x8D ROTATE \xC3\x96", names), "\xE1\xA0\x8D ROTATE \xC3\x96");

    ui::Art art;
    art.textures[1] = {0, 0, 1, 1, 64, 64};
    art.font.texture = art.font.texture2 = 1;
    art.font.cellHeight = 8;
    for (const uint32_t cp : {uint32_t('Q'), uint32_t('/'), 0x1803u}) art.font.glyphs[cp] = {4, 0, 0, cp >= 0x1800};
    ui::Canvas c(640, 480, &art);
    c.prompts = &names;
    const float w = c.fontText(0, 0, 1, "\x01Q\xE1\xA0\x80\\\xE1\xA0\x83", 0x80112233u); // ctrl, Q, grapple, '\', jump
    ASSERT_EQ(c.vertices.size(), 4u * 6u); // Q, Q (key name), '/', A icon
    EXPECT_EQ(c.vertices[0].color, 0x80112233u);  // plain
    EXPECT_EQ(c.vertices[6].color, 0x80F7D163u);  // key name: highlight, alpha kept
    EXPECT_EQ(c.vertices[12].color, 0x80112233u); // '\' as '/'
    EXPECT_EQ(c.vertices[18].color, 0x80FFFFFFu); // pad icon: white, alpha kept
    EXPECT_FLOAT_EQ(w, 4 * 3.0f);                 // (spacing 0 + width 4) - 1 per glyph
    EXPECT_FLOAT_EQ(c.fontWidth("\x01Q\xE1\xA0\x80\\\xE1\xA0\x83", 1, 2), w + 4 * 2);
}

// promptNames: the default controls as tru.exe names them.
TEST(ChaptersReal, PromptNames) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto strings = locale::loadStrings(gameDir(), locale::Language::English);
    ASSERT_TRUE(strings);
    const game::Controls controls;
    const auto kb = game::promptNames(controls, false, *strings), pad = game::promptNames(controls, true, *strings);
    EXPECT_EQ(kb[1], "Q");
    EXPECT_EQ(kb[3], "Space");
    EXPECT_EQ(kb[4], "G"); // a key before the mouse button
    EXPECT_EQ(kb[25], "Return");
    EXPECT_EQ(kb[13], "T"); // field camera (1278 "Press ᠉ to use the field camera")
    EXPECT_EQ(kb[8], "Q");  // recenter camera
    EXPECT_EQ(pad[13], "\xE1\xA0\x89"); // d-pad down
    EXPECT_EQ(pad[1], "\xE1\xA0\x80"); // X
    EXPECT_EQ(pad[5], "\xE1\xA0\x87"); // right trigger
    EXPECT_EQ(pad[11], "Back Button");
    EXPECT_EQ(pad[19], "\xE1\xA0\x94"); // forward: no pad button, the placeholder's own icon
}

// ---- real data ----------------------------------------------------------------------------------------

// Every chapter start unit loads with a spawn; each chapter's closing cinematic names the next chapter
// (intro ids from the level-end survey, docs/GAMEPLAY.md "Progression").
TEST(ChaptersReal, StartUnitsAndLevelEnds) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    for (const auto& c : game::kChapters) {
        const auto u = game::loadUnitData(bf, std::string(c.unit));
        EXPECT_TRUE(u.spawn && u.spawn->fromIntro) << c.unit;
    }
    const struct { const char* unit; int32_t intro; int from, to; } ends[] = {
        {"l3_main_hall", 4106, 0, 1},          {"l1_cine_ship_sinking", 1005, 1, 2}, {"l2_cliffclimb", 2565, 2, 3},
        {"l3_mansion_exterior_afterburn", 4070, 3, 4}, {"l4_ballcourt", 5483, 4, 5}, {"l5_valaskjalf", 6846, 5, 6},
        {"l6_ship_natla_room", 1387, 6, 7},
    };
    for (const auto& e : ends) {
        const auto u = game::loadUnitData(bf, e.unit);
        const auto it = u.chapterLinks.find(e.intro);
        ASSERT_NE(it, u.chapterLinks.end()) << e.unit;
        EXPECT_EQ(game::nextChapter(e.from, it->second), e.to) << e.unit;
    }
}

// Revisit Location's six campaign choices come from the confirmation dialog argument in the retail PDA.
TEST(ChaptersReal, TreasureHuntEntriesFromPda) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto pda = bf.read("pc-w\\g_pda.drm");
    ASSERT_TRUE(pda);
    const auto drm = cdc::parseDrm(*pda);
    std::vector<std::string> units;
    for (uint32_t i = 0; i < drm.sections.size(); ++i) {
        if (drm.sections[i].type != cdc::SectionType::Script || drm.sections[i].id != 3364) continue;
        for (const auto& fn : script::parseScriptType(drm, i).functions)
            if (fn.vtIndex == 17)
                for (const auto& op : fn.code)
                    if (op.text.size() > 3 && op.text[0] == 'L' && op.text[2] == '_') units.push_back("l" + op.text.substr(1));
    }
    ASSERT_EQ(units.size(), game::kRevisits.size());
    for (size_t i = 0; i < units.size(); ++i) {
        const auto& r = game::kRevisits[i];
        EXPECT_EQ(units[i], r.unit);
        EXPECT_EQ(game::chapterOfUnit(units[i]), r.chapter);
        EXPECT_NE(game::chapterRewards(r.chapter).relic, 0);
    }
}

// Isolated cinematic callback and level-entry fixture. The ending script owns the ReachedLevel write and the
// checkpoint request. This does not stand in for solving the endgame machinery or reaching any collectible.
TEST(ChaptersReal, EndgameSaveAndRevisit) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto load = [&](const std::string& n) { return game::loadUnitData(bf, n); };
    game::World w(load, "l7_monastery", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.chapter = 7;
    w.tick({});
    const auto before = save::parse(save::serialize(save::captureCheckpoint(w)));
    EXPECT_THROW(save::startTreasureHunt(before, w), save::SaveError);
    const auto requests = w.autosaveRequests();
    w.script().screenWipe(true, 0); // the movie has faded to black before handing off to credits
    w.script().call(8138, 60); // 342_hel_endgame's end handler
    w.tick({});
    EXPECT_EQ(w.script().takeMovies(), std::vector<std::string>{"credits"});
    EXPECT_GT(w.autosaveRequests(), requests);
    EXPECT_EQ(w.checkpoint(), (game::CheckpointRef{"l7_monastery", 8138}));
    EXPECT_EQ(w.checkpointSave().at("ticks"), w.ticks());
    using Fields = std::map<uint32_t, uint32_t>;
    const auto committed = save::parse(save::serialize(save::captureCheckpoint(w)));
    const auto& script = committed.checkpointSave.at("script");
    ASSERT_EQ(script.at("runtime").at("fade").at(0), 1.0);
    ASSERT_TRUE(script.contains("globalStickies"));
    EXPECT_EQ(script.at("globalStickies").get<Fields>().at(16), 8u);
    const auto target = committed.checkpointSave.at("saveTarget").get<uint16_t>();
    const auto sea = load("l1_seafloor");
    EXPECT_TRUE(std::ranges::any_of(sea.portals, [&](const auto& p) { return p.toStreamId == target && p.toUnit == "l1_seatop"; }));
    // Explicitly loading the ending autosave honours the same unitref as choosing the main menu item.
    save::apply(committed, w);
    ASSERT_TRUE(w.treasureHunt);
    EXPECT_EQ(w.currentUnit().data.name, "l1_seatop");
    w.tick({});
    EXPECT_FALSE(w.checkpointSave().contains("saveTarget"));
    EXPECT_EQ(w.screenFade(), 0.0f);
    EXPECT_EQ(w.health().value(), w.health().max());
    save::startTreasureHunt(committed, w);
    EXPECT_TRUE(w.treasureHunt);
    EXPECT_EQ(w.currentUnit().data.name, "l1_seatop");
    EXPECT_EQ(w.respawns(), 0u);
    const auto toward = [&w](glm::vec2 delta) {
        const auto d = glm::normalize(delta);
        const float yaw = w.camera().yaw;
        return glm::vec2(d.x * std::sin(yaw) - d.y * std::cos(yaw), d.x * std::cos(yaw) + d.y * std::sin(yaw));
    };
    for (const auto& r : game::kRevisits) {
        SCOPED_TRACE(r.unit);
        if (r.chapter != 1) {
            w.script().screenWipe(true, 0);
            w.startChapter(r.chapter);
        }
        EXPECT_EQ(w.currentUnit().data.name, r.unit);
        EXPECT_EQ(w.screenFade(), 0.0f) << "the previous location's blackout must not cover the playable world";
        EXPECT_TRUE(w.currentUnit().data.spawn && w.currentUnit().data.spawn->fromIntro);
        const int32_t spawner = r.chapter == 4 ? 6699 : r.chapter == 5 ? 6715 : 0;
        const int32_t volume = r.chapter == 4 ? 6700 : 7402;
        int dispatches = 0;
        w.script().onCall = [&](int32_t from, int32_t to, int16_t vt) {
            if (from == volume && to == spawner && vt == 55) ++dispatches;
        };
        for (int i = 0; i < 12; ++i) {
            w.tick({});
            if (spawner) EXPECT_EQ(dispatches, i < 2 ? 0 : 1) << "level frame " << i;
            if (spawner && i == 1) { // reload one tick before the scheduled OnSpawned check
                EXPECT_FALSE(w.born.contains(formats::bornUid(spawner)));
                save::apply(save::parse(save::serialize(save::capture(w))), w);
            }
        }
        w.script().onCall = {};
        if (spawner) {
            const int32_t motorcycle = formats::bornUid(spawner);
            EXPECT_TRUE(w.born.contains(motorcycle));
            ASSERT_TRUE(w.bikes().contains(motorcycle));
            const auto mount = w.bikeMountSpot(motorcycle);
            ASSERT_TRUE(mount);
            EXPECT_EQ(w.bikes().at(motorcycle).unit, r.unit);
            EXPECT_FALSE(w.bikeMountSpot(r.chapter == 4 ? 5482 : 7229));
            const auto slot = save::parse(save::serialize(save::capture(w)));
            save::apply(slot, w);
            for (int i = 0; i < 10; ++i) w.tick({});
            ASSERT_TRUE(w.bikeMountSpot(motorcycle));
            EXPECT_LT(glm::distance(*mount, *w.bikeMountSpot(motorcycle)), 1.0f);
            EXPECT_EQ(w.script().memberBits(spawner, 12), 1u) << "a live load must not repeat OnSpawned";
            // Walk from the real entry point to the parked vehicle. Its marker can be visible yet too
            // far above the ground to mount. Interact drives the regular clip and seat handoff.
            const auto mounts = w.bikeMounts;
            bool mounting = false;
            for (int i = 0; i < 240; ++i) {
                game::Actions input;
                if (!w.ridden()) {
                    const glm::vec2 delta(*mount - w.player().state().pos);
                    if (glm::length(delta) < 120) input.interact = i % 4 == 0;
                    else input.move = toward(delta);
                } else input.interact = true; // hold the mount press through the seat handoff
                w.tick(input);
                if (const auto* bike = w.ridden()) {
                    ASSERT_EQ(bike->uid, motorcycle);
                    if (bike->phase == game::BikePhase::Mount) mounting = true;
                    if (bike->phase == game::BikePhase::Ride) break;
                }
            }
            ASSERT_TRUE(mounting);
            ASSERT_TRUE(w.ridden());
            ASSERT_EQ(w.ridden()->phase, game::BikePhase::Ride);
            EXPECT_EQ(w.bikeMounts, mounts + 1);
            save::apply(save::parse(save::serialize(save::capture(w))), w);
            w.tick(interact(true)); // still held: not a second press
            ASSERT_TRUE(w.ridden());
            EXPECT_EQ(w.ridden()->phase, game::BikePhase::Ride);
            for (int i = 0; i < 30; ++i) w.tick({});
            ASSERT_TRUE(w.ridden());
            EXPECT_EQ(w.ridden()->uid, motorcycle);
            EXPECT_EQ(w.ridden()->phase, game::BikePhase::Ride);
            EXPECT_EQ(w.player().state().state, game::State::Vehicle);
            EXPECT_EQ(w.bikeMounts, mounts + 1);
            EXPECT_EQ(w.health().value(), w.health().max());
            const auto released = save::parse(save::serialize(save::capture(w)));
            const auto roll = w.player().state().roll;
            auto legacy = released;
            legacy.controller.at("interaction").at("tracker").erase(6);
            save::apply(legacy, w);
            w.tick(interact(true)); // old saves suppress the first edge
            ASSERT_TRUE(w.ridden());
            EXPECT_EQ(w.ridden()->phase, game::BikePhase::Ride);
            save::apply(released, w);
            EXPECT_EQ(w.player().state().roll, roll);
            w.tick(interact(true)); // released before save: dismount on the first new press
            ASSERT_TRUE(w.ridden());
            EXPECT_EQ(w.ridden()->phase, game::BikePhase::Dismount);
            EXPECT_EQ(w.bikeMounts, mounts + 1);
        }
        if (r.chapter == 2) {
            // The story intro never wakes the deck marker during a hunt. Swim around the rock
            // into the underwater pocket; no other checkpoint can save this find for us.
            ASSERT_FALSE(w.checkpoint());
            ASSERT_TRUE(w.script().unintroduced(3835));
            ASSERT_FALSE(w.collected.contains(3840));
            const auto previous = w.autosaveRequests();
            auto swim = app::Autopilot::parse(
                "run 43 1\nwait 1\npress drop\nwait 1\ngo -28000 -6500 250\nwait 1\npress drop\nwait 1\n"
                "swim -29400 -2800 -2130 325\nswim -28600 -1240 -1350 280\nswim -26300 -840 -1110 180\n"
                "swim -25200 -650 -1050 155\nswim -25700 280 -1020 165\nswim -27000 750 -1260 150\n"
                "swim -27310 933 -1330 145\nwait .4\npress\nwait 3\n");
            game::StickRateFilter stick(game::moveStickRate(bf).value_or(99));
            for (int i = 0; i < 3600 && !swim.done() && !w.collected.contains(3840); ++i) {
                auto input = swim.step(i, w);
                input.move = stick.step(input.move, 0.5f);
                w.tick(input);
            }
            ASSERT_TRUE(w.collected.contains(3840)) << swim.failure();
            ASSERT_FALSE(w.checkpoint());
            ASSERT_EQ(w.autosaveRequests(), previous + 1);
            const auto earned = save::captureCheckpoint(w);
            EXPECT_EQ(earned.ticks, w.ticks());
            EXPECT_EQ(earned.unit, "l2_cliffclimb");
            save::startTreasureHunt(save::parse(save::serialize(earned)), w);
            EXPECT_TRUE(w.collected.contains(3840));
            EXPECT_FALSE(w.checkpoint());
            w.tick({});
        }
        if (r.chapter == 3) {
            // Kick the missed urn at the Manor entrance and take its treasure by hand. The pickup
            // must recommit 4302 on that very tick: quitting here gives no other autosave edge.
            constexpr int urn = 4305, reward = formats::bornUid(urn);
            for (int i = 0; i < 48; ++i) w.tick({});
            ASSERT_EQ(w.checkpoint(), (game::CheckpointRef{"l3_caverns_start", 4302}));
            ASSERT_EQ(w.prompt().uid, urn);
            ASSERT_FALSE(w.born.contains(reward));
            const auto pickupRequests = w.autosaveRequests();
            const int previousCount = w.found[0];
            w.tick(interact(true));
            for (int i = 0; i < 150; ++i) w.tick({});
            ASSERT_TRUE(w.born.contains(reward));
            ASSERT_FALSE(w.collected.contains(reward));
            const auto origin = w.objectOrigin(urn);
            ASSERT_TRUE(origin);
            const glm::vec2 target(*origin);
            for (int i = 0; i < 90; ++i) {
                const auto delta = target - glm::vec2(w.player().state().pos);
                if (glm::length(delta) < 115) break;
                const auto d = glm::normalize(delta);
                const float yaw = w.camera().yaw;
                game::Actions input;
                input.move = {d.x * std::sin(yaw) - d.y * std::cos(yaw), d.x * std::cos(yaw) + d.y * std::sin(yaw)};
                w.tick(input);
            }
            for (int i = 0; i < 10; ++i) w.tick({});
            for (int i = 0; i < 140 && !w.collected.contains(reward); ++i) w.tick(interact(i == 0));
            ASSERT_TRUE(w.collected.contains(reward));
            ASSERT_EQ(w.autosaveRequests(), pickupRequests + 1);
            const auto earned = save::captureCheckpoint(w);
            ASSERT_EQ(earned.ticks, w.ticks());
            ASSERT_EQ(earned.found[0], previousCount + 1);
            const auto dir = std::filesystem::temp_directory_path() / ("ou_hunt_urn_" + std::to_string(::getpid()));
            std::filesystem::remove_all(dir);
            ASSERT_TRUE(save::archiveTreasureHunt(committed, dir));
            ASSERT_TRUE(save::archiveTreasureHunt(earned, dir));
            save::startTreasureHunt(save::readTreasureHunt(dir), w);
            std::filesystem::remove_all(dir);
            for (int i = 0; i < 60; ++i) w.tick({});
            EXPECT_EQ(w.checkpoint(), (game::CheckpointRef{"l3_caverns_start", 4302}));
            EXPECT_TRUE(w.collected.contains(reward));
            EXPECT_EQ(w.found[0], previousCount + 1);
            ASSERT_TRUE(w.uberState(urn));
            EXPECT_EQ(w.uberState(urn)->at(0), 1u);
            EXPECT_NE(w.prompt().uid, urn);
            ASSERT_TRUE(w.uberState(4837));
            EXPECT_EQ(*w.uberState(4837), (std::vector<uint32_t>{0, 2, 1, 0, 0, 1})) << "unvisited shadow pillars";
        }
        if (r.chapter == 7) {
            // Treasure 181 lies under the shelf. Dive through the trench west of the
            // bridge and approach from below, without crossing another checkpoint.
            constexpr int treasure = 9207;
            ASSERT_EQ(w.checkpoint(), (game::CheckpointRef{"l7_arctic_sea", 9094}));
            ASSERT_FALSE(w.collected.contains(treasure));
            const auto beforeDive = w.found;
            const auto requests = w.autosaveRequests();
            const auto dive = [&](bool firstVisit) {
                auto swim = app::Autopilot::parse(
                    "swim 6508.8 -1624.8 -10701.9 600\nswim -4600 -29300 -18800 400\n"
                    "swim -4600 -29300 -42400 430\nswim -4200 -28700 -46700 280\n"
                    "swim -4065 -19378 -48400 145\nwait .35\npress interact\nwait 2\n");
                game::StickRateFilter stick(game::moveStickRate(bf).value_or(99));
                for (int i = 0; i < 6600 && !swim.done(); ++i) {
                    auto input = swim.step(i, w);
                    input.move = stick.step(input.move, 0.5f);
                    w.tick(input);
                    for (const auto& pickup : w.pickedUp()) {
                        ASSERT_TRUE(firstVisit);
                        EXPECT_EQ(pickup.id, treasure);
                        EXPECT_EQ(pickup.reward, 181);
                        EXPECT_EQ(save::captureCheckpoint(w).ticks, w.ticks());
                    }
                }
                ASSERT_TRUE(swim.done()) << swim.failure();
                ASSERT_FALSE(swim.failed()) << swim.failure();
                ASSERT_LT(w.player().state().pos.z, -48000);
                ASSERT_EQ(w.checkpoint(), (game::CheckpointRef{"l7_arctic_sea", 9094}));
                ASSERT_EQ(w.respawns(), 0u);
            };
            ASSERT_NO_FATAL_FAILURE(dive(true));
            ASSERT_TRUE(w.collected.contains(treasure));
            ASSERT_EQ(w.autosaveRequests(), requests + 1);
            const auto earned = save::captureCheckpoint(w);
            ASSERT_EQ(earned.found[0], beforeDive[0] + 1);
            ASSERT_EQ(earned.found[1], beforeDive[1]);
            save::startTreasureHunt(save::parse(save::serialize(earned)), w);
            ASSERT_TRUE(w.collected.contains(treasure));
            const auto restarted = w.autosaveRequests();
            ASSERT_NO_FATAL_FAILURE(dive(false));
            EXPECT_EQ(w.found, earned.found);
            EXPECT_EQ(w.collected, earned.collected);
            EXPECT_EQ(w.autosaveRequests(), restarted);
        }
        EXPECT_FALSE(w.health().dead());
        EXPECT_TRUE(w.script().playerControl());
        EXPECT_TRUE(w.script().takeMovies().empty());
        const auto live = w.script().serialize();
        EXPECT_EQ(live.at("globalStickies").get<Fields>().at(16), 8u);
        for (const auto& row : live.at("runtime").at("aux")) {
            if (row.at(1) == 5) EXPECT_EQ(row.at(3).get<Fields>().at(16), 8u) << row.at(0);
        }
    }
    auto legacy = script;
    legacy.erase("globalStickies");
    w.script().restore(legacy);
    EXPECT_EQ(w.script().serialize().at("globalStickies").get<Fields>().at(16), 8u);
    w.script().restore(nlohmann::json::object());
    EXPECT_FALSE(w.script().serialize().contains("globalStickies"));

    // Helheim's exit must be open in the story. After the credits, script 19499
    // closes it beyond the last urn, not between the player and reward 202.
    const auto checkExit = [&w](bool blocked) {
        w.enterUnit("l7_helheim01", std::nullopt, 8940);
        for (int i = 0; i < 2; ++i) w.tick({}); // frame 2 applies the terrain toggle
        const auto& room = w.currentUnit();
        ASSERT_EQ(room.data.name, "l7_helheim01");
        const auto lastUrn = std::ranges::find(room.data.pickups, 202, &game::Pickup::reward);
        ASSERT_NE(lastUrn, room.data.pickups.end());
        for (float x : {-500.f, 0.f, 500.f}) {
            const glm::vec3 start = room.offset + glm::vec3(x, -28600, 2700);
            const auto hit = w.collision().playerRayOneSided(start, {0, -1, 0}, 2600);
            ASSERT_EQ(hit.has_value(), blocked) << x;
            if (hit) {
                EXPECT_LT(hit->point.y, room.offset.y + lastUrn->pos.y);
            }
        }
    };
    save::apply(before, w);
    checkExit(false);
    save::startTreasureHunt(committed, w);
    w.startChapter(7);
    checkExit(true);
}

// generalbank.drm menu art: the font table and the hor+ 640x480 mapping reproduce tru.exe's measured layout
// (docs/GAMEPLAY.md "Menus": "PLAY GAME" ink from x 287.0 at 1920x1080, i.e. 66 wide centred on 320).
TEST(MenusReal, ArtAndFontMetrics) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    std::string why;
    const auto art = ui::loadArt(bf, &why);
    ASSERT_TRUE(art) << why;
    EXPECT_EQ(art->font.texture, 109u);
    EXPECT_EQ(art->font.cellHeight, 46);
    const ui::Glyph* a = art->font.find('A');
    ASSERT_TRUE(a);
    EXPECT_EQ(a->width, 29);
    EXPECT_EQ(a->x, 1);
    EXPECT_FALSE(a->second);
    EXPECT_TRUE(art->font.find(0x1800)->second);                 // controller glyphs: second texture
    EXPECT_EQ(art->font.find(0x2603), art->font.find(0x18AF));   // missing -> U+18AF
    for (const uint32_t id : {11u, 12u, 13u, 15u, 17u, 18u, 26u, 50u, 51u, 105u, 106u, 109u, 110u}) EXPECT_TRUE(art->find(id)) << id;
    EXPECT_EQ(art->find(17)->width, 1024);
    ui::Canvas c(1920, 1080, &*art);
    EXPECT_FLOAT_EQ(c.sx(0), 240);
    EXPECT_FLOAT_EQ(c.unit(), 2.25f);
    EXPECT_FLOAT_EQ(c.fontWidth("PLAY GAME", 0.625f), 66.0f);
}

// Graphics rows fit the list: labels end before the slider's left arrow (307.6), values fit between its arrows.
TEST(MenusReal, GraphicsRowsFit) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto art = ui::loadArt(bf);
    ASSERT_TRUE(art);
    const auto strings = locale::loadStrings(gameDir(), locale::Language::English);
    ASSERT_TRUE(strings);
    ui::Canvas c(1920, 1080, &*art);
    ui::Menus m;
    m.graphics.resolutions = {{3840, 2160}};
    for (auto s : {ui::Screen::GfxDisplay, ui::Screen::GfxSettings, ui::Screen::GfxQuality, ui::Screen::GfxRayTracing,
                   ui::Screen::GfxWater, ui::Screen::GfxUpscaling}) {
        m.open(s);
        for (const auto& it : m.items()) {
            if (it.stringId == 469) continue;
            const std::string label = it.stringId ? std::string(strings->get(it.stringId)) : it.label;
            EXPECT_LT(152.4f + c.fontWidth(label, 0.6f), 303.0f) << label;
            for (const auto& v : it.choices) EXPECT_LT(c.fontWidth(v, 0.6f), 152.0f) << v; // 475.6 - 307.6 - two arrow widths
        }
        m.close();
    }
}

// pc-w\image RAW backgrounds (loading screens, PDA frame) and the g_pda picture windows in the atlas.
TEST(MenusReal, RawImagesAndPdaArt) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto art = ui::loadArt(bf);
    ASSERT_TRUE(art);
    for (uint32_t id = 680; id <= 694; ++id) EXPECT_EQ(art->find(id) ? art->find(id)->width : 0, 512) << id;
    const std::pair<const char*, int> raws[] = {{"pda_bg_1280", 1280}, {"pda_bg_960", 960}, {"loading_bg_mansion", 640}};
    for (const auto& [n, w] : raws) {
        const auto img = ui::loadRaw(bf, n);
        ASSERT_TRUE(img) << n;
        EXPECT_EQ(img->width, w) << n;
        EXPECT_EQ(img->rgba.size(), size_t(img->width) * size_t(img->height) * 4) << n;
    }
    for (int c = 0; c < 9; ++c) EXPECT_TRUE(ui::loadRaw(bf, ui::loadingImage(c))) << c;
    const auto rewards = ui::loadRewards(bf); // EXTRAS: every reward's image, the trailers' movies
    ASSERT_TRUE(rewards);
    EXPECT_EQ(rewards->gear.size(), 9u);
    for (const auto* l : {&rewards->environment, &rewards->character, &rewards->gear, &rewards->storyboards, &rewards->trailers})
        for (const auto& w : *l) EXPECT_TRUE(bf.read("pc-w\\image\\" + w.image + ".raw")) << w.image;
    ASSERT_EQ(rewards->trailers.size(), 3u);
    EXPECT_EQ(rewards->trailers[0].movie, "prevontr");
    EXPECT_EQ(rewards->trailers[2].movie, "credits");
    for (const auto& c : ui::kCostumes) { // EXTRAS OUTFITS: each outfit's DRM and the concept shown beside it
        EXPECT_TRUE(bf.read("pc-w\\" + std::string(c.object) + ".drm")) << c.object;
        EXPECT_TRUE(std::any_of(rewards->character.begin(), rewards->character.end(), [&](const auto& w) { return w.name == c.art; }))
            << c.object;
    }
    EXPECT_TRUE(ui::loadRaw(bf, "locked_concept"));
    const auto pda = ui::loadRaw(bf, "pda_bg_1280"); // the bezel is blue: B,G,R,A pixels
    const uint8_t* bar = &pda->rgba[(size_t(600) * 1280 + 640) * 4];
    EXPECT_GT(bar[2], bar[0]);
    EXPECT_FALSE(ui::loadRaw(bf, "no_such_image"));
}

// Chapter ends that run through trigger scripts: the volume around the exit preloads the closing cinematic (vt 63, state 2:
// stream created, nothing plays), the plane beyond it plays it (vt 57); World then plays the stream(s) and starts the next
// chapter. This fixture starts in the preload volume and places Lara on each side of the plane. Count simulation
// ticks from the crossing with synchronous movie callbacks. These are script regression timings, not video durations.
static void endingPlays(const char* unitName, int chapter, int32_t preload, int32_t plane, const std::vector<std::string>& streams,
                        int next, int releaseTick) {
    const cdc::BigfileSet bf(gameDir());
    const auto unit = game::loadUnitData(bf, unitName);
    game::World w(game::UnitLoader([&](const std::string& name) { return game::loadUnitData(bf, name); }), unitName,
                  idleAnims(), game::Spawn{introPos(unit, preload), 0});
    w.script().setBigfile(&bf);
    w.chapter = chapter;
    std::vector<std::string> played;
    w.onCinematic = [&](const std::string& name, bool) { played.push_back(name); };
    for (int i = 0; i < 4; ++i) w.tick({});
    EXPECT_TRUE(played.empty()) << unitName << ": the preload volume plays nothing";
    const auto* t = w.script().find(plane);
    ASSERT_TRUE(t && t->kind == script::Kind::Plane) << unitName;
    const glm::mat3 r = glm::mat3(glm::rotate(glm::mat4(1), t->rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), t->rot.y, {0, 1, 0}) *
                                  glm::rotate(glm::mat4(1), t->rot.z, {0, 0, 1}));
    const vec3 n = r * vec3(0, 1, 0), base = t->pos - vec3(0, 0, script::kTestPointHeight);
    for (const vec3 p : {base - n * 300.0f, base + n * 300.0f}) {
        auto s = w.player().state();
        s.pos = p;
        w.restore(s, 0, 0);
        w.tick({});
    }
    std::vector<int> destinations;
    w.onLevelChange = [&](int destination) { destinations.push_back(destination); };
    std::optional<save::SaveGame> midWait;
    int elapsed = 0;
    for (; elapsed < releaseTick && w.chapter == chapter; ++elapsed) {
        if (elapsed == 90) midWait = save::parse(save::serialize(save::capture(w))); // 4070's state 3
        w.tick({});
    }
    EXPECT_EQ(elapsed, releaseTick);
    EXPECT_EQ(destinations, std::vector<int>{next});
    EXPECT_EQ(played, streams) << unitName;
    ASSERT_EQ(w.chapter, next) << unitName;
    EXPECT_TRUE(w.checkpointSave().is_null()) << "never commit a previous chapter's state under the destination name";
    w.tick({});
    ASSERT_TRUE(w.checkpointSave().is_object());
    const auto destination = save::captureCheckpoint(w);
    EXPECT_EQ(destination.chapter, next);
    EXPECT_EQ(destination.unit, game::kChapters.at(size_t(next)).unit);
    if (midWait) {
        destinations.clear();
        played.clear();
        save::apply(*midWait, w);
        ASSERT_EQ(w.chapter, chapter);
        for (elapsed = 90; elapsed < releaseTick && w.chapter == chapter; ++elapsed) w.tick({});
        EXPECT_EQ(elapsed, releaseTick);
        EXPECT_EQ(w.chapter, next);
        EXPECT_EQ(destinations, std::vector<int>{next});
        EXPECT_TRUE(played.empty()) << "loading the post-cinematic wait must not replay either movie";
    }
}

TEST(ChaptersReal, MediterraneanEndingRunsThroughTriggerScript) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    endingPlays("l1_ship_sinking_hall", 1, 1082, 1074, {"070_med_dive"}, 2, 57);
}

TEST(ChaptersReal, CroftManorEndingRunsBothCinematics) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    endingPlays("l3_main_hall", 3, 4137, 4128, {"160_man_shot", "170_man_exit"}, 4, 206);
}

TEST(ChaptersReal, NatlaShipEndingPassesLoadedGuard) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    endingPlays("l6_ship_engine_hall", 6, 7566, 7565, {"270_shp_escape"}, 7, 69);
}

// The cutscene duck is the cinematic object's script (soundgroup fades), as tru.exe under Wine measured it (CINEMATICS.md "Transitions",
// category volumes read every 10 ms): 030_med_yacht's object (type 5790) cuts world sfx 14 and Lara's / object sounds 64 to 0 at its start and
// leaves game music 10 at 1; at the end all three come back linearly over 2.0 s. Ours had muted the whole Music and Sfx buses instead.
TEST(ChaptersReal, YachtCutsceneDucksWorldSoundAsTheOriginal) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    game::World w([&](const std::string& n) { return game::loadUnitData(bf, n); }, "l3_main_bedroom", game::loadLaraAnims(bf));
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    const auto tree = audio::parseSoundCategories(cdc::parseDrm(*bf.read("pc-w\\globalsoundinfo.drm")));
    std::vector<float> gains;
    w.script().setSoundCategoryHook([&](const std::map<uint32_t, float>& v, float) { gains = audio::categoryGains(tree, v); });
    const auto volume = [&](uint32_t c) {
        const auto& cats = w.script().soundCategories();
        const auto it = cats.find(c);
        return it == cats.end() ? 1.0f : it->second.volume;
    };
    std::map<uint32_t, float> during;
    std::vector<float> gainsDuring;
    w.onCinematic = [&](const std::string& n, bool) {
        if (n != "030_med_yacht") return;
        for (const uint32_t c : {10u, 14u, 64u}) during[c] = volume(c);
        gainsDuring = gains;
    };
    w.startChapter(1);
    for (int i = 0; i < 30 && during.empty(); ++i) w.tick({});
    ASSERT_FALSE(during.empty()) << "030_med_yacht did not play";
    EXPECT_EQ(during, (std::map<uint32_t, float>{{10, 1.0f}, {14, 0.0f}, {64, 0.0f}}));
    // Through the category tree: Lara's footsteps (40) and her vocal efforts (69) are silent, game music (11), the movie (25),
    // help lines (70) and menu sounds (54) play.
    ASSERT_EQ(gainsDuring.size(), 77u);
    for (const int c : {14, 40, 64, 69}) EXPECT_EQ(gainsDuring[size_t(c)], 0.0f) << c;
    for (const int c : {10, 11, 25, 54, 70}) EXPECT_EQ(gainsDuring[size_t(c)], 1.0f) << c;
    // The end handler's 2 s fade: about half way after 1 s of ticks, at 1 after 2 s.
    for (int i = 0; i < 60; ++i) w.tick({});
    EXPECT_NEAR(volume(14), 0.5f, 0.05f);
    EXPECT_NEAR(volume(64), 0.5f, 0.05f);
    for (int i = 0; i < 70; ++i) w.tick({});
    EXPECT_EQ(volume(14), 1.0f);
    EXPECT_EQ(volume(64), 1.0f);
    EXPECT_EQ(gains[40], 1.0f);
}

// The prologue's end (010_pro_surprise, l3_main_hall 11568 vt 60) sets uigamedata 17 before its level change to chapter 1: tru.exe's level
// change then keeps the world sounds and the music (0x5DF760 skips 0x593D10 SOUND_StopAllWorldSounds); ou-game reads the flag at onLevelChange.
TEST(ChaptersReal, PrologueEndKeepsTheWorldSoundThroughTheLevelChange) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto unit = game::loadUnitData(bf, "l3_main_hall");
    game::World w(game::UnitLoader([&](const std::string& name) { return game::loadUnitData(bf, name); }), "l3_main_hall",
                  idleAnims(), game::Spawn{introPos(unit, 4129), 0});
    w.script().setBigfile(&bf);
    w.chapter = 0;
    std::vector<std::string> played;
    w.onCinematic = [&](const std::string& name, bool) { played.push_back(name); };
    std::optional<bool> keep;
    w.onLevelChange = [&](int) { keep = w.script().fadeToWhite(); };
    w.tick({}); // the scripted objects exist from the first tick
    const auto* t = w.script().find(4129); // the prologue's end volume (test_gates' critical gate), entered as there
    ASSERT_TRUE(t);
    const vec3 base = t->pos - vec3(0, 0, script::kTestPointHeight);
    std::vector<vec3> steps{base};
    if (t->kind == script::Kind::Plane) {
        const glm::mat3 r = glm::mat3(glm::rotate(glm::mat4(1), t->rot.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), t->rot.y, {0, 1, 0}) *
                                      glm::rotate(glm::mat4(1), t->rot.z, {0, 0, 1}));
        const vec3 n = r * vec3(0, 1, 0);
        steps = {base - n * 300.0f, base + n * 300.0f};
    }
    for (const vec3 p : steps) {
        auto s = w.player().state();
        s.pos = p;
        w.restore(s, 0, 0);
        w.tick({});
    }
    for (int i = 0; i < 120 && w.chapter == 0; ++i) w.tick({});
    EXPECT_EQ(played, std::vector<std::string>{"010_pro_surprise"});
    ASSERT_TRUE(keep.has_value()) << "no level change";
    EXPECT_TRUE(*keep);
    EXPECT_EQ(w.chapter, 1);
}

TEST(ChaptersReal, PickupsAndMusic) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto pool = game::loadUnitData(bf, "l4_pool");
    int treasures = 0, relics = 0;
    for (const auto& p : pool.pickups) treasures += p.kind == game::PickupKind::Treasure, relics += p.kind == game::PickupKind::Relic;
    EXPECT_GT(treasures, 0);
    EXPECT_EQ(relics, 1); // ca_rw_treasure 5496
    EXPECT_EQ(pool.music, "l4_pool_mus_01");
    const auto seatop = game::loadUnitData(bf, "l1_seatop");
    EXPECT_EQ(seatop.music, "l1_seatop_mus_01");
}

// The PDA's per-chapter reward table matches the units' reward intros (survey in chapterRewards).
TEST(ChaptersReal, RewardTableMatchesUnits) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const std::pair<const char*, int> units[] = {{"l1_kraken_room", 1}, {"l2_maproom", 2}, {"l7_arctic_sea", 7}};
    for (const auto& [name, chapter] : units) {
        const auto& r = game::chapterRewards(chapter);
        for (const auto& p : game::loadUnitData(bf, name).pickups) {
            if (p.kind == game::PickupKind::Relic) {
                EXPECT_EQ(p.id, r.relic) << name;
            } else if (p.kind == game::PickupKind::Treasure) {
                EXPECT_NE(std::find(r.treasures.begin(), r.treasures.end(), p.id), r.treasures.end()) << name << " " << p.id;
            }
        }
    }
    EXPECT_EQ(game::chapterRewards(2).treasures.size(), 30u); // 22 lying in the world + 8 in urns
    EXPECT_EQ(game::chapterRewards(0).relic, 0);
    EXPECT_EQ(&game::chapterRewards(8), &game::chapterRewards(7));
}

// PDA sonar map: l4_trailstart's map is in the unit frame (inside its collision bounds), shows only triangles near
// the reveal points, and renders the revealed part with the grid; the side-view model panel draws a weapon.
// OU_PDA_DUMP=<dir> writes the images as PPM for viewing.
TEST(PdaReal, SonarMapFrameRevealAndModels) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto map = ui::loadSonarMap(bf, "l4_trailstart");
    ASSERT_TRUE(map);
    const auto u = game::loadUnitData(bf, "l4_trailstart");
    vec3 lo(1e30f), hi(-1e30f);
    for (const auto& v : u.col.vertices) lo = glm::min(lo, v), hi = glm::max(hi, v);
    vec3 centre(0);
    for (const auto& v : map->vertices) centre += vec3(v[0], v[1], v[2]) / float(map->vertices.size());
    EXPECT_TRUE(glm::all(glm::greaterThan(centre, lo)) && glm::all(glm::lessThan(centre, hi))) << centre.x << " " << centre.y << " " << centre.z;
    const vec3 lara = u.spawn ? u.spawn->pos : centre;
    const std::vector<vec3> reveal{lara};
    const auto shown = ui::Sonar::revealTriangles(*map, reveal);
    const auto count = std::count(shown.begin(), shown.end(), 1);
    EXPECT_GT(count, 0);
    EXPECT_LT(size_t(count), shown.size());
    const auto none = ui::Sonar::revealTriangles(*map, {});
    EXPECT_EQ(std::count(none.begin(), none.end(), 1), 0);

    ui::SonarCamera cam;
    cam.reset(lara, u.spawn ? u.spawn->yaw : 0);
    ui::Sonar sonar;
    const ui::SonarUnit units[] = {{"l4_trailstart", &*map, vec3(0), &reveal}};
    const auto pawnMesh = ui::viewMesh(formats::loadDrmScene(bf, "pc-w\\ping_map_icon_lara.drm"));
    EXPECT_FALSE(pawnMesh.empty());
    const ui::SonarPawn pawns[] = {{&pawnMesh, glm::translate(glm::mat4(1), lara), {0.1f, 0.8f, 0.55f}}};
    const auto& img = sonar.render(960, 540, cam, units, pawns);
    size_t lit = 0;
    for (size_t i = 0; i < img.rgba.size(); i += 4) lit += img.rgba[i + 1] > 40;
    EXPECT_GT(lit, img.rgba.size() / 4 / 10); // the revealed map fills part of the view

    auto uzi = ui::viewMesh(formats::loadDrmScene(bf, "pc-w\\wp_uzi.drm"));
    EXPECT_FALSE(uzi.empty());
    EXPECT_FALSE(uzi.textures.empty());
    ui::Image panel{std::vector<uint8_t>(426 * 164 * 4, 0), 426, 164};
    ui::drawModelPanel(panel, 0, 0, 426, 164, &uzi);
    if (const char* dir = std::getenv("OU_PDA_DUMP")) {
        auto dump = [&](const ui::Image& im, const std::string& name) {
            std::FILE* f = std::fopen((std::string(dir) + "/" + name).c_str(), "wb");
            std::fprintf(f, "P6\n%d %d\n255\n", im.width, im.height);
            for (size_t i = 0; i < im.rgba.size(); i += 4) std::fwrite(&im.rgba[i], 1, 3, f);
            std::fclose(f);
        };
        dump(img, "sonar.ppm"), dump(panel, "panel.ppm");
    }
}

// Enhanced water colour (render/Water.hpp, docs/RENDERING.md "Water colour"): config value -> setting, unit -> chapter ->
// optical type, and the optics the shaders get.
TEST(WaterColor, ConfigUnitChapterPreset) {
    using render::WaterColor;
    // config: "auto" by default, every spelling accepted (CLI flag, JSON round trip), a bad one throws
    EXPECT_EQ(config::resolve({}).waterColor, 0);
    EXPECT_EQ(render::waterColorSetting(config::resolve({}).waterColor), WaterColor::Auto);
    config::GraphicsConfig g;
    EXPECT_TRUE(config::applyGraphicsFlag(g, "--water-color", "mineral_jade"));
    EXPECT_EQ(render::waterColorSetting(config::resolve(g).waterColor), WaterColor::MineralJade);
    g.waterColor = "original";
    EXPECT_EQ(render::waterColorSetting(config::resolve(g).waterColor), WaterColor::Original);
    for (size_t i = 0; i < config::kWaterColors.size(); ++i) {
        g.waterColor = std::string(config::kWaterColors[i]);
        const WaterColor c = render::waterColorSetting(config::resolve(g).waterColor);
        EXPECT_EQ(render::waterColorName(c), config::kWaterColors[i]); // render and config agree on the order
    }
    g.waterColor = "turquoise";
    EXPECT_THROW(config::resolve(g), std::runtime_error);
    namespace fs = std::filesystem;
    const fs::path p = fs::temp_directory_path() / ("ou_water_color_" + std::to_string(::getpid()) + "/config.json");
    config::Config cfg;
    cfg.graphics.waterColor = "subpolar_slate";
    config::save(p, cfg);
    EXPECT_EQ(config::load(p).graphics.waterColor, "subpolar_slate");
    std::ofstream(p) << R"({"graphics":{"water_color":"lagoon"}})";
    EXPECT_THROW(config::load(p), std::runtime_error);
    fs::remove_all(p.parent_path());
    // the settings menu row maps to and from the same strings
    g.waterColor = "clear";
    auto m = app::graphicsMenu(g, {}, {0, 0});
    EXPECT_EQ(m.waterColor, 7);
    m.waterColor = 3;
    app::Display d;
    app::applyGraphicsMenu(m, g, d);
    EXPECT_EQ(g.waterColor, "coral_lagoon");

    // unit -> chapter (game::chapterOfUnit, as ou-game sets World::chapter for --level) -> type, under "auto"
    const auto autoColor = [](std::string_view unit) {
        return render::waterColorFor(WaterColor::Auto, game::chapterOfUnit(unit));
    };
    EXPECT_EQ(autoColor("l1_seatop"), WaterColor::PelagicCobalt);
    EXPECT_EQ(autoColor("l2_cliffclimb"), WaterColor::CoralLagoon);
    EXPECT_EQ(autoColor("l3_caverns_start"), WaterColor::Clear);
    EXPECT_EQ(autoColor("l4_pool"), WaterColor::MineralJade);
    EXPECT_EQ(autoColor("l5_startsnow"), WaterColor::SubpolarSlate);
    EXPECT_EQ(autoColor("l6_ship_exterior"), WaterColor::PelagicCobalt);
    EXPECT_EQ(autoColor("l7_thin_ice"), WaterColor::SubpolarSlate);
    EXPECT_EQ(autoColor("l7_himalaya_end"), WaterColor::SubpolarSlate); // epilogue (chapter 8)
    EXPECT_EQ(autoColor("frontend"), WaterColor::Original);             // no chapter: the unit's own colours
    EXPECT_EQ(render::waterColorFor(WaterColor::Auto, 0), WaterColor::Clear); // prologue (burning manor)
    for (size_t c = 0; c < game::kChapters.size(); ++c) // every chapter start unit gets a preset
        EXPECT_NE(render::chapterWaterColor(int(c)), WaterColor::Original) << c;
    EXPECT_EQ(render::waterColorFor(WaterColor::Emerald, 5), WaterColor::Emerald); // explicit beats the chapter
    // a level end's chapter change: Thailand -> Croft Manor switches lagoon -> clear
    EXPECT_NE(render::waterColorFor(WaterColor::Auto, 2), render::waterColorFor(WaterColor::Auto, 3));

    // optics: Original = all zero (the shaders keep the unit's colours); presets on, red absorbed first, the Arctic
    // slate murkier than the lagoon, in-scatter hue at luminance 1, Kd below the view extinction
    for (const auto& v : render::waterOptics(WaterColor::Original)) EXPECT_EQ(v, glm::vec4(0.0f));
    const auto lagoon = render::waterOptics(WaterColor::CoralLagoon), slate = render::waterOptics(WaterColor::SubpolarSlate);
    EXPECT_EQ(lagoon[0].w, 1.0f);
    EXPECT_GT(lagoon[0].r, lagoon[0].g);
    EXPECT_GT(lagoon[0].g, lagoon[0].b);
    EXPECT_GT(slate[0].g, lagoon[0].g);
    // NeuralSpecOcean's maldives palette: 0.092 / m green, x 1.16, at kWaterClarity, per unit (290 / m)
    EXPECT_NEAR(lagoon[0].g, 0.092f * 1.16f / (290.0f * render::kWaterClarity), 1e-7f);
    EXPECT_NEAR(glm::dot(glm::vec3(lagoon[1]), glm::vec3(0.2126f, 0.7152f, 0.0722f)), 1.0f, 1e-5f);
    EXPECT_GT(lagoon[1].b, lagoon[1].r); // blue-green, not grey
    for (int i = 0; i < 3; ++i) EXPECT_LT(lagoon[2][i], lagoon[0][i]);
}

// Time of day (render/TimeOfDay.hpp): config spellings and menu rows, where it applies, and the light it gives. The sun
// of l2_cliffclimb (unit record: direction (-0.15, 0.56, -0.82), colour (1.44, 1.46, 1.04), fog 0.44 0.48 0.49).
TEST(TimeOfDay, ConfigUnitsAndLight) {
    config::GraphicsConfig g;
    EXPECT_EQ(config::resolve(g).timeOfDay, 0); // default: the game's own lighting
    g.timeOfDay = "cycle", g.dayLength = 48;
    EXPECT_EQ(config::resolve(g).timeOfDay, 3);
    EXPECT_EQ(config::resolve(g).dayLength, 48.0f);
    g.dayLength = 0.5f;
    EXPECT_THROW(config::resolve(g), std::runtime_error);
    g.dayLength = 24, g.timeOfDay = "dusk";
    EXPECT_THROW(config::resolve(g), std::runtime_error);
    namespace fs = std::filesystem;
    const fs::path p = fs::temp_directory_path() / ("ou_time_of_day_" + std::to_string(::getpid()) + "/config.json");
    config::Config cfg;
    cfg.graphics.timeOfDay = "night", cfg.graphics.dayLength = 30;
    config::save(p, cfg);
    EXPECT_EQ(config::load(p).graphics.timeOfDay, "night");
    EXPECT_EQ(config::load(p).graphics.dayLength, 30.0f);
    fs::remove_all(p.parent_path());
    // menu rows: mode by index; a finer launcher day length stays while its choice is untouched
    g.timeOfDay = "night", g.dayLength = 30;
    auto m = app::graphicsMenu(g, {}, {0, 0});
    EXPECT_EQ(m.timeOfDay, 2);
    EXPECT_EQ(m.dayLength, 1); // nearest: 24 minutes
    app::Display d;
    m.timeOfDay = 3;
    app::applyGraphicsMenu(m, g, d);
    EXPECT_EQ(g.timeOfDay, "cycle");
    EXPECT_EQ(g.dayLength, 30.0f);
    m.dayLength = 3;
    app::applyGraphicsMenu(m, g, d);
    EXPECT_EQ(g.dayLength, 96.0f);

    scene::Environment sun;
    sun.valid = sun.sun = true;
    const glm::vec3 dir = glm::normalize(glm::vec3(-0.15f, 0.56f, -0.82f));
    sun.sunDirection[0] = dir.x, sun.sunDirection[1] = dir.y, sun.sunDirection[2] = dir.z;
    sun.sunColor[0] = 1.44f, sun.sunColor[1] = 1.46f, sun.sunColor[2] = 1.04f;
    sun.fogColor[0] = 0.44f, sun.fogColor[1] = 0.48f, sun.fogColor[2] = 0.49f;
    scene::Environment indoor;
    indoor.valid = true;
    // where: open sky (a sun, exterior terrain or rain cells), never Croft Manor (the prologue's burning manor)
    EXPECT_TRUE(render::timeOfDayApplies("l2_cliffclimb", sun, false, false));
    EXPECT_TRUE(render::timeOfDayApplies("l6_ship_exterior", indoor, true, true));
    EXPECT_FALSE(render::timeOfDayApplies("l1_kraken_room", indoor, false, false));
    EXPECT_FALSE(render::timeOfDayApplies("l3_main_bedroom", indoor, false, true));
    EXPECT_FALSE(render::timeOfDayApplies("l3_main_hall", indoor, true, true));

    // the cycle passes the unit's own sun at its native hour: the default lighting
    const render::SunArc arc = render::sunArc(sun);
    EXPECT_GT(arc.nativeHour, 6.0f);
    EXPECT_LE(arc.nativeHour, 12.0f);
    const auto native = render::timeOfDayLight(sun, arc.nativeHour, true);
    ASSERT_TRUE(native.sky.sun);
    for (int k = 0; k < 3; ++k) {
        EXPECT_NEAR(native.sky.sunDirection[k], dir[k], 1e-3f) << k;
        EXPECT_NEAR(native.sky.sunColor[k], sun.sunColor[k], 1e-3f) << k;
        EXPECT_NEAR(native.ambient[k], 1.0f, 1e-3f) << k;
        EXPECT_NEAR(native.sky.lightMaps[k], 1.0f, 1e-3f) << k;
        EXPECT_NEAR(native.medium[k], 1.0f, 1e-3f) << k; // the under-water medium's own daylight
    }
    EXPECT_NEAR(native.medium[3], 1.0f, 1e-3f);
    EXPECT_FALSE(native.sky.backdropPass()); // nothing to tint by day under this unit's own (bright) fog
    EXPECT_EQ(render::timeOfDayHours(render::TimeOfDay::Cycle, 0, 24, arc.nativeHour), double(arc.nativeHour));
    EXPECT_NEAR(render::timeOfDayHours(render::TimeOfDay::Cycle, 6 * 60, 24, 20.0), 2.0, 1e-9); // a quarter day, wrapped

    // night: moonlight from above in the sun's slot, cool and dimmer than the sun; baked light and fog darkened; stars
    // and the moon only under a clear sky
    const auto night = render::timeOfDayLight(sun, render::timeOfDayHours(render::TimeOfDay::Night, 0, 24, 0), true);
    ASSERT_TRUE(night.sky.sun);
    EXPECT_LT(night.sky.sunDirection[2], -0.3f);                 // shining down
    EXPECT_GT(night.sky.sunColor[2], night.sky.sunColor[0]);     // blue
    EXPECT_GT(night.sky.sunColor[2], 0.2f);                      // bright enough to read
    EXPECT_LT(night.sky.sunColor[1], 0.5f * sun.sunColor[1]);
    for (int k = 0; k < 3; ++k) {
        EXPECT_LT(night.ambient[k], 0.5f) << k;
        EXPECT_LT(night.sky.lightMaps[k], 0.6f) << k;
        EXPECT_LT(night.fog[k], 0.3f) << k;
        EXPECT_LT(night.medium[k], 0.3f) << k; // the under-water medium darkens with it (Enhanced water)
    }
    EXPECT_LT(night.medium[3], 0.01f); // no sun shafts / caustics through the water by moonlight
    EXPECT_GT(night.sky.moonToward[2], 0.3f); // the disc stands where the moonlight comes from
    for (int k = 0; k < 3; ++k) EXPECT_NEAR(night.sky.moonToward[k], -night.sky.sunDirection[k], 1e-4f);
    EXPECT_GT(night.sky.stars, 0.9f);
    EXPECT_GT(night.sky.moon, 0.9f);
    const auto rainy = render::timeOfDayLight(sun, 21.0, false);
    EXPECT_EQ(rainy.sky.stars, 0.0f);
    EXPECT_EQ(rainy.sky.moon, 0.0f);
    // sunset: the sun low and golden (red over blue), still the light source
    const auto dusk = render::timeOfDayLight(sun, 17.5, true);
    EXPECT_GT(dusk.sky.sunColor[0], 1.5f * dusk.sky.sunColor[2]);
    EXPECT_LT(dusk.sky.sunDirection[2], 0.0f);
    // a sunless outdoor unit keeps its (absent) sun and loses less of its lamp-lit light maps
    const auto sunless = render::timeOfDayLight(indoor, 21.0, true);
    EXPECT_FALSE(sunless.sky.sun);
    EXPECT_GT(sunless.sky.lightMaps[0], night.sky.lightMaps[0]);
    EXPECT_LT(sunless.medium[3], 0.05f); // no sun, no moon: no sunlight under water
}

// Play camera FOV: unset follows the preset (Original = tru.exe's 45, camera DTP 0x14 +0x64; Enhanced 60). Configs
// written before the preset default always held "fov": 60, so a saved 60 loads as unset; any other saved value is the
// player's and is kept for both presets. The in-game slider sets it only when moved.
TEST(Config, FovFollowsPresetUntilChosen) {
    namespace fs = std::filesystem;
    const fs::path p = fs::temp_directory_path() / ("ou_fov_" + std::to_string(::getpid()) + "/config.json");
    fs::create_directories(p.parent_path());
    const auto effective = [](const config::Config& c) { return c.fov.value_or(config::defaultFov(c.graphics.preset)); };
    std::ofstream(p) << R"({"fov": 60, "graphics": {"preset": "original"}})"; // a legacy config
    auto c = config::load(p);
    EXPECT_FALSE(c.fov);
    EXPECT_EQ(effective(c), 45.0f);
    c.graphics.preset = "enhanced";
    EXPECT_EQ(effective(c), 60.0f);
    config::save(p, c); // unset is not written
    EXPECT_FALSE(nlohmann::json::parse(std::ifstream(p)).contains("fov"));
    for (const char* preset : {"original", "enhanced"}) { // a chosen FOV is kept and round-trips
        c.graphics.preset = preset, c.fov = 70.0f;
        config::save(p, c);
        EXPECT_EQ(config::load(p).fov, std::optional(70.0f)) << preset;
        EXPECT_EQ(effective(config::load(p)), 70.0f) << preset;
    }
    fs::remove_all(p.parent_path());

    // AUDIO/VISUAL > FIELD OF VIEW: shows the effective value; an untouched slider keeps it unset across a preset switch
    config::GraphicsConfig g;
    g.preset = "original";
    app::Display d;
    auto m = app::graphicsMenu(g, d, {0, 0});
    EXPECT_EQ(m.fov, 45);
    m.preset = 0; // enhanced
    app::applyGraphicsMenu(m, g, d);
    EXPECT_EQ(g.preset, "enhanced");
    EXPECT_FALSE(d.fov);
    EXPECT_EQ(app::graphicsMenu(g, d, {0, 0}).fov, 60);
    m = app::graphicsMenu(g, d, {0, 0});
    m.fov = 75; // moved: the player's from now on
    app::applyGraphicsMenu(m, g, d);
    EXPECT_EQ(d.fov, std::optional(75.0f));
}

// The l1 sea is two stacked water boxes in separate units (l1_seatop z -7177..1400, l1_seafloor -48412..-6295; values
// from the units as loaded): diving from the surface to the bed the eye stays under water (tru.exe 0x5EA200 Water_GetCameraDepthUnderSurface compares the
// camera with Lara's water surface only) and the medium's surface stays the sea's, so its depth, exposure and shaft
// plane change smoothly through the boxes' overlap instead of the look switching off ~30 m down (0.48.0) or the depth
// snapping to ~3 m. A room under a water box, holding no water, stays dry.
TEST(WaterColumn, StackedSeaBoxesStayOneSea) {
    const std::vector<render::WaterVolume> sea{{{-120310, -121405, -7177}, {116810, 108608, 1400}},
                                               {{-119115, -104359, -48412}, {142609, 110838, -6295}}};
    const glm::vec3 lo = {-120310, -121405, -7177}, hi = {116810, 108608, 1400};
    for (float z : {1000.0f, -6000.0f, -7000.0f, -7200.0f, -20000.0f, -40000.0f}) {
        const auto e = render::eyeUnderWater({-16000, -3000, z}, lo, hi, 1400.0f, sea);
        EXPECT_TRUE(e.under) << z;
        EXPECT_FLOAT_EQ(e.height, z - 1400.0f) << z;
    }
    // Lara in the seafloor box (a save at the bed): the eye's surface is still the sea's
    const auto bed = render::eyeUnderWater({-16000, -3000, -5000}, {-119115, -104359, -48412}, {142609, 110838, -6295}, -6295.0f, sea);
    EXPECT_TRUE(bed.under);
    EXPECT_FLOAT_EQ(bed.height, -6400.0f);
    // a dry room under a pool's box: no water holds the eye
    const std::vector<render::WaterVolume> pool{{{0, 0, 1000}, {500, 500, 2000}}};
    EXPECT_FALSE(render::eyeUnderWater({250, 250, 800}, {0, 0, 1000}, {500, 500, 2000}, 2000.0f, pool).under);
    EXPECT_TRUE(render::eyeUnderWater({250, 250, 1500}, {0, 0, 1000}, {500, 500, 2000}, 2000.0f, pool).under);

    // the water block's eye volume (volumes[1].z = ouUwSurfaceZ) and the composite's exposure through the overlap
    render::Underwater uw;
    uw.strength = 1, uw.pass[1][3] = 45000;
    render::FrameOptions fo;
    fo.water = render::WaterQuality::Enhanced, fo.waterDetail = true, fo.underwater = &uw, fo.waterVolumes = sea;
    float lastExposure = 0;
    for (float z = 1000; z > -40000; z -= 50) {
        render::Camera cam;
        cam.position = {-16000, -3000, z};
        const auto wb = render::waterBlock(cam, {1920, 1080}, glm::mat4(1), {}, fo);
        ASSERT_EQ(wb.volumes[1].z, 1400.0f) << z;
        const auto g = render::uwGrade(wb);
        ASSERT_TRUE(g.on) << z;
        if (lastExposure > 0) ASSERT_NEAR(g.exposure, lastExposure, 0.002f) << z;
        lastExposure = g.exposure;
    }
}

// BLOOM: on unless turned off; flag, config file and menu row agree, and off drops only the screen filter's Finish amount.
TEST(Config, Bloom) {
    config::Config cfg;
    EXPECT_TRUE(config::resolve(cfg.graphics).bloom);
    EXPECT_THROW(config::applyGraphicsFlag(cfg.graphics, "--bloom", "no"), std::runtime_error);
    EXPECT_TRUE(config::applyGraphicsFlag(cfg.graphics, "--bloom", "off"));
    EXPECT_FALSE(config::resolve(cfg.graphics).bloom);
    EXPECT_TRUE(cfg.graphics.effects && !cfg.graphics.frameGeneration); // the flags that share its parser
    const std::filesystem::path p = std::filesystem::temp_directory_path() / ("ou_config_bloom_" + std::to_string(::getpid()) + "/config.json");
    config::save(p, cfg);
    EXPECT_FALSE(config::load(p).graphics.bloom);
    std::ofstream(p) << R"({"graphics":{}})"; // a config from before the setting
    EXPECT_TRUE(config::load(p).graphics.bloom);
    std::filesystem::remove_all(p.parent_path());

    auto m = app::graphicsMenu(cfg.graphics, {}, {0, 0});
    EXPECT_FALSE(m.bloom);
    m.bloom = true;
    app::Display d;
    app::applyGraphicsMenu(m, cfg.graphics, d);
    EXPECT_TRUE(cfg.graphics.bloom);

    render::ScreenFilter sf;
    sf.amountC = 0.4f, sf.blurC = 3, sf.alphaA = 0.5f;
    render::FrameOptions fo;
    fo.screenFilter = &sf;
    const auto on = render::waterBlock({}, {1920, 1080}, glm::mat4(1), {}, fo);
    fo.bloom = false;
    const auto off = render::waterBlock({}, {1920, 1080}, glm::mat4(1), {}, fo);
    EXPECT_FLOAT_EQ(on.filter[2].x, 0.4f);
    EXPECT_EQ(off.filter[2].x, 0.0f);
    EXPECT_FLOAT_EQ(off.filter[0].x, 0.5f); // the filter's other blocks stay
}

// ---- collectibles: the reward table, treasure urns, relics, health packs (GAMEPLAY.md "Collectibles") ----------

namespace {

// "urnroom": a treasure inside urn 700 and a health pack; "relicroom": the Mediterranean's relic (id 321) beside Lara.
game::UnitData rewardUnit(const std::string& name) {
    game::UnitData u = unit("plain");
    u.name = name;
    if (name == "urnroom")
        u.pickups = {{formats::bornUid(700), game::PickupKind::Treasure, {100, 0, 0}, 700, 12}, {701, game::PickupKind::HealthPack, {0, 1500, 0}}};
    if (name == "relicroom") u.pickups = {{game::chapterRewards(1).relic, game::PickupKind::Relic, {100, 0, 0}, 0, 10}};
    return u;
}

bool press(game::World& w) {
    w.tick(interact(false));
    w.tick(interact(true));
    return !w.pickedUp().empty();
}

// Interact on a pick-up whose use record has a stand point: Lara first walks / turns to it (tru.exe 0x703B50 Engagement_ComputeSwitchUsePose_guess, docs/GAMEPLAY.md
// "Walking up to a switch"), so the pick-up lands some ticks later; wait up to 4 s for it.
bool pressWalk(game::World& w) {
    press(w);
    for (int i = 0; i < 240 && w.pickedUp().empty(); ++i) w.tick({});
    return !w.pickedUp().empty();
}

void placeLara(game::World& w, vec3 pos) {
    game::PlayerState s;
    s.pos = pos;
    w.restore(s, 0, -0.25f);
    w.script().playerJumped();
}

std::vector<std::string> unitNames(const cdc::BigfileSet& bf) {
    const auto ul = bf.read("\\tr8\\pc-w\\unitlist.txt");
    if (!ul) return {};
    const std::string text(ul->begin(), ul->end());
    std::vector<std::string> units;
    for (size_t pos = text.find('\n') + 1; pos < text.size();) {
        const size_t nl = std::min(text.find('\n', pos), text.size());
        std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) units.push_back(line.substr(line.rfind('\\') + 1));
    }
    return units;
}

} // namespace

TEST(Pickups, SpawnedArtifactIsATreasureAndBornIdsRoundTrip) {
    EXPECT_EQ(game::pickupKind("tp_rw_artifact_spawned"), game::PickupKind::Treasure);
    EXPECT_EQ(game::pickupKind("ar_pt_weightbreak_reward"), std::nullopt); // the urn itself is no pickup
    EXPECT_TRUE(formats::birthParent("sa_pt_weightbreak_reward"));
    EXPECT_FALSE(formats::birthParent("sa_pt_weightbreak_b"));
    const int32_t id = formats::bornUid(9197);
    EXPECT_TRUE(formats::isBornUid(id));
    EXPECT_FALSE(formats::isBornUid(9197));
    EXPECT_EQ(formats::bornParent(id), 9197);
}

// The static per-chapter lists: 179 treasures (101 of them in urns) and 6 relics, no id twice.
TEST(Pickups, ChapterRewardTotals) {
    const size_t treasures[] = {0, 26, 30, 13, 50, 30, 0, 30};
    std::set<int32_t> seen;
    size_t total = 0, relics = 0, urns = 0;
    for (int ch = 0; ch <= 7; ++ch) {
        const auto& r = game::chapterRewards(ch);
        EXPECT_EQ(r.treasures.size(), treasures[ch]) << ch;
        EXPECT_EQ(r.relic != 0, treasures[ch] != 0) << ch;
        total += r.treasures.size(), relics += r.relic != 0;
        if (r.relic) EXPECT_TRUE(seen.insert(r.relic).second);
        for (const int32_t id : r.treasures) {
            EXPECT_TRUE(seen.insert(id).second) << id;
            urns += formats::isBornUid(id);
        }
    }
    EXPECT_EQ(total, 179u);
    EXPECT_EQ(relics, size_t(game::kRelicCount));
    EXPECT_EQ(urns, 101u);
}

// A treasure inside an urn: out of reach until the urn gave birth to it (World::born), then picked up like any other;
// `born` is saved.
TEST(Pickups, BornTreasureWaitsForItsUrn) {
    game::World w(rewardUnit, "urnroom", idleAnims());
    const int32_t id = formats::bornUid(700);
    EXPECT_FALSE(w.introduced(id));
    EXPECT_FALSE(press(w)) << "still inside its urn";
    const uint64_t before = w.bornVersion();
    w.born.insert(id);
    EXPECT_NE(w.bornVersion(), before);
    EXPECT_TRUE(w.introduced(id));

    const auto bytes = save::serialize(save::capture(w)); // mid-way: out of the urn, not yet taken
    game::World w2(rewardUnit, "urnroom", idleAnims());
    save::apply(save::parse(bytes), w2);
    EXPECT_EQ(w2.born, std::set<int32_t>{id});
    EXPECT_TRUE(w2.collected.empty());
    ASSERT_TRUE(press(w2));
    EXPECT_EQ(w2.pickedUp()[0].id, id);
    EXPECT_EQ(w2.pickedUp()[0].parent, 700);
    EXPECT_EQ(w2.pickedUp()[0].reward, 12);
    EXPECT_EQ(w2.found[0], 1);
    EXPECT_FALSE(press(w2));

    const auto after = save::parse(save::serialize(save::capture(w2)));
    EXPECT_EQ(after.born, std::set<int32_t>{id});
    EXPECT_EQ(after.collected, std::set<int32_t>{id});
    EXPECT_EQ(save::serialize(after), save::serialize(save::capture(w2)));
    // a chapter start keeps both, like the urns' own state
    w2.startChapter(1);
    EXPECT_EQ(w2.born, std::set<int32_t>{id});
    EXPECT_EQ(w2.collected, std::set<int32_t>{id});
}

// tru.exe 0x5DB6A0 Rewards_Collect / 0x6E7990 Player_GetMaxHealth: a relic raises the maximum by a sixth of the base at once, health as it is, then heals
// 300, to no more than the new maximum + 50; the excess decays. PLAYER TAILORING's health level multiplies it.
TEST(Pickups, RelicRaisesMaxHealthAndHeals) {
    {
        game::World w(rewardUnit, "relicroom", idleAnims());
        EXPECT_EQ(w.health().max(), 1000);
        w.setHealth(500);
        ASSERT_TRUE(press(w));
        EXPECT_EQ(w.relicsFound(), 1);
        EXPECT_NEAR(w.health().max(), 1000.0f * 7 / 6, 1e-2);
        EXPECT_NEAR(w.health().value(), 800, 1e-2);

        const auto bytes = save::serialize(save::capture(w));
        game::World w2(rewardUnit, "urnroom", idleAnims());
        save::apply(save::parse(bytes), w2);
        EXPECT_NEAR(w2.health().max(), 1000.0f * 7 / 6, 1e-2);
        EXPECT_NEAR(w2.health().value(), 800, 1e-2);
        // tailoring composes: easy = the table's 1.3 (idleAnims' default DifficultyTable), health keeps its fraction
        auto t = w2.tailoring();
        t.laraHealth = 0;
        w2.setTailoring(t);
        EXPECT_NEAR(w2.health().max(), 1300.0f * 7 / 6, 1e-2);
        EXPECT_NEAR(w2.health().value(), 800 * 1.3f, 1e-1);
        // a new game gives the relics up: the chapter starts at the base maximum, full
        w2.collected.clear(), w2.found = {};
        w2.startChapter(1);
        EXPECT_NEAR(w2.health().max(), 1300, 1e-2);
        EXPECT_NEAR(w2.health().value(), 1300, 1e-2);
    }
    {
        game::World w(rewardUnit, "relicroom", idleAnims()); // at full health: 50 over the new maximum, decaying to it
        ASSERT_TRUE(press(w));
        EXPECT_NEAR(w.health().value(), 1000.0f * 7 / 6 + 50, 0.5f); // less the tick's decay
        for (int i = 0; i < 60 * 40; ++i) w.tick({});
        EXPECT_NEAR(w.health().value(), 1000.0f * 7 / 6, 1e-2);
    }
}

// g_healthpack data: at most 100 carried (0x6F5E70 Player_PickupAmmoOrHealthPack leaves the pack when full); a level start gives the unit's
// loadout, which has no packs (0x7198D0 Player_GiveLevelLoadout).
TEST(Pickups, HealthPacksCapAndLevelStart) {
    game::World w(rewardUnit, "urnroom", idleAnims());
    w.found[2] = game::kHealthPackMax;
    placeLara(w, {0, 1500, 0});
    EXPECT_FALSE(press(w));
    w.found[2] = game::kHealthPackMax - 1;
    ASSERT_TRUE(press(w));
    EXPECT_EQ(w.pickedUp()[0].kind, game::PickupKind::HealthPack);
    EXPECT_EQ(w.found[2], game::kHealthPackMax);
    w.startChapter(2);
    EXPECT_EQ(w.found[2], 0);
}

// The game's own reward table (generalbank.drm) against every unit: each treasure, urn and relic intro carries a table
// index of the right category, each index is placed exactly once, and the per-chapter lists (game::chapterRewards, the
// PDA's AREA INFO totals) are the table's groups in index order.
TEST(ChaptersReal, RewardSurveyMatchesTheRewardTable) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto table = game::loadRewardTable(bf);
    ASSERT_TRUE(table);
    EXPECT_EQ(table->types.size(), 206u);
    EXPECT_EQ(table->total(game::kRewardTreasures), 179);
    EXPECT_EQ(table->total(game::kRewardRelics), game::kRelicCount);
    EXPECT_EQ(table->total(0), 20); // 59..78: in the table, placed nowhere
    const int treasures[] = {0, 26, 30, 13, 50, 30, 0, 30}; // reward type = kChapters index
    for (int ch = 1; ch <= 7; ++ch) {
        EXPECT_EQ(table->total(game::kRewardTreasures, ch), treasures[ch]) << ch;
        EXPECT_EQ(table->total(game::kRewardRelics, ch), treasures[ch] ? 1 : 0) << ch;
    }
    EXPECT_EQ(table->heal, (std::array<float, 3>{0, 0, game::kRelicHeal}));
    EXPECT_EQ(table->headroom, (std::array<float, 3>{0, 0, game::kRelicHeadroom}));
    std::map<uint32_t, int> category;
    for (const auto& g : table->groups)
        for (const uint32_t r : g.rewards) EXPECT_TRUE(category.emplace(r, g.category).second) << r;

    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    ASSERT_TRUE(list);
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    std::map<int, std::map<uint16_t, int32_t>> placed; // chapter -> reward index -> pickup id
    std::map<int, int32_t> relic;
    std::map<int, int> packs;
    std::set<uint16_t> indices;
    int urns = 0, plainUrns = 0, scriptlessRewards = 0, scriptlessPlain = 0;
    script::Runtime runtime;
    runtime.setBigfile(&bf);
    for (const auto& name : unitNames(bf)) {
        const int ch = game::chapterOfUnit(name);
        if (ch < 1 || ch > 7 || !bf.read("pc-w\\" + name + ".drm")) continue;
        SCOPED_TRACE(name);
        const auto u = game::loadUnitData(bf, name);
        std::map<int32_t, std::string> intro;
        std::vector<int32_t> breakable;
        for (const auto& in : formats::parseUnit(*u.drm).intros)
            if (const auto n = names.find(in.objectId); n != names.end()) {
                intro[in.uniqueId] = n->second;
                if (n->second.find("_pt_weightbreak") == std::string::npos) continue;
                const bool reward = formats::birthParent(n->second);
                plainUrns += !reward;
                if (!in.scriptId) ++(reward ? scriptlessRewards : scriptlessPlain);
                breakable.push_back(in.uniqueId);
            }
        // A table entry alone cannot be kicked. The live runtime must also introduce the parent,
        // including rooms where none of the reward urns has an attached script.
        if (!breakable.empty()) {
            runtime.setUnits({{name, u.drm, {}}});
            for (const int32_t uid : breakable) {
                const auto* o = runtime.find(uid);
                ASSERT_TRUE(o) << uid;
                EXPECT_EQ(o->name, intro.at(uid));
                EXPECT_FALSE(o->dead);
            }
        }
        EXPECT_EQ(u.births.size(), size_t(std::count_if(intro.begin(), intro.end(), [](const auto& kv) { return formats::birthParent(kv.second); })));
        for (const auto& b : u.births) {
            EXPECT_EQ(names.at(b.intro.objectId), "tp_rw_artifact_spawned");
            EXPECT_TRUE(formats::dormant(b.intro));
            // the urn's birth marker: 79.01 over its base (HInfo marker 0 of model 0), upright urns
            const vec3 urn = introPos(u, b.parent), at(b.intro.position[0], b.intro.position[1], b.intro.position[2]);
            EXPECT_NEAR(glm::length(at - urn), 79.0125f, 0.01f) << b.parent;
        }
        for (const auto& p : u.pickups) {
            if (p.kind == game::PickupKind::HealthPack) { ++packs[ch]; EXPECT_EQ(p.reward, 0); continue; }
            ASSERT_TRUE(category.contains(p.reward)) << p.id;
            EXPECT_EQ(category[p.reward], p.kind == game::PickupKind::Relic ? game::kRewardRelics : game::kRewardTreasures) << p.id;
            EXPECT_EQ(table->types[p.reward], ch) << p.id;
            EXPECT_TRUE(indices.insert(p.reward).second) << "reward " << p.reward << " placed twice";
            if (p.parent) {
                ++urns;
                EXPECT_EQ(p.id, formats::bornUid(p.parent));
                EXPECT_TRUE(formats::birthParent(intro[p.parent])) << intro[p.parent];
            } else {
                EXPECT_FALSE(formats::isBornUid(p.id));
            }
            if (p.kind == game::PickupKind::Relic) relic[ch] = p.id;
            else placed[ch][p.reward] = p.id;
        }
    }
    EXPECT_EQ(indices.size(), 185u);
    EXPECT_EQ(urns, 101);
    EXPECT_EQ(scriptlessRewards, 38);
    EXPECT_EQ(scriptlessPlain, 141);
    EXPECT_EQ(plainUrns, 32 + 48 + 41 + 78 + 50); // the urns without a treasure (GAMEPLAY.md "Breakables")
    for (int ch = 0; ch <= 7; ++ch) {
        std::vector<int32_t> ids;
        for (const auto& [index, id] : placed[ch]) ids.push_back(id);
        EXPECT_EQ(game::chapterRewards(ch).treasures, ids) << ch;
        EXPECT_EQ(game::chapterRewards(ch).relic, relic[ch]) << ch;
    }
    EXPECT_EQ(packs, (std::map<int, int>{{1, 10}, {2, 19}, {3, 5}, {4, 22}, {5, 17}, {6, 3}, {7, 18}}));
}

namespace {

// Breaks treasure urn `urn` of `unitName` (any hit: the urn's transition 0 -> 2 on trigger 17 with parameter 0), saves
// with the treasure lying there, loads, collects it and saves again.
void urnGivesItsTreasure(const char* unitName, int chapter, int32_t urn, uint16_t reward) {
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    const auto make = [&] {
        auto w = std::make_unique<game::World>(load, unitName, anims);
        w->script().setBigfile(&bf);
        w->onCinematic = [](const std::string&, bool) {};
        w->chapter = chapter;
        return w;
    };
    auto w = make();
    for (int i = 0; i < 30; ++i) w->tick({});
    const int32_t id = formats::bornUid(urn);
    const auto& pickups = w->currentUnit().data.pickups;
    const auto pk = std::find_if(pickups.begin(), pickups.end(), [&](const auto& p) { return p.id == id; });
    ASSERT_NE(pk, pickups.end());
    EXPECT_EQ(pk->parent, urn);
    EXPECT_EQ(pk->reward, reward);
    const auto& list = game::chapterRewards(chapter).treasures;
    EXPECT_NE(std::find(list.begin(), list.end(), id), list.end());
    const vec3 at = pk->pos + w->currentUnit().offset;
    ASSERT_TRUE(w->uberState(urn));
    EXPECT_EQ((*w->uberState(urn))[0], 0u);

    placeLara(*w, at + vec3(0, 0, 100)); // on the urn
    EXPECT_FALSE(press(*w)) << "the treasure is inside the whole urn";
    EXPECT_TRUE(w->born.empty());
    w->damageObject(urn, 1, 0); // the hit message every cause sends (0x11C): a bullet's, a kick's, the pound's
    w->tick({});
    EXPECT_EQ((*w->uberState(urn))[0], 2u);
    EXPECT_EQ(w->born, std::set<int32_t>{id}) << "state 2's action 0x13";
    EXPECT_TRUE(w->introduced(id));
    for (int i = 0; i < 70; ++i) w->tick({});
    EXPECT_TRUE(w->removedObjects().contains(urn));
    EXPECT_TRUE(w->collected.empty());
    const auto mid = save::serialize(save::capture(*w));

    auto w2 = make();
    save::apply(save::parse(mid), *w2);
    for (int i = 0; i < 5; ++i) w2->tick({});
    EXPECT_EQ(w2->born, std::set<int32_t>{id});
    EXPECT_TRUE(w2->removedObjects().contains(urn));
    placeLara(*w2, at);
    for (int i = 0; i < 20; ++i) w2->tick({}); // she settles where the urn stood
    EXPECT_LT(glm::length(glm::vec2(w2->player().state().pos - at)), game::kPickupRadius);
    ASSERT_TRUE(pressWalk(*w2));
    EXPECT_EQ(w2->pickedUp()[0].id, id);
    EXPECT_EQ(w2->pickedUp()[0].kind, game::PickupKind::Treasure);
    EXPECT_EQ(w2->found[0], 1);
    EXPECT_TRUE(w2->collected.contains(id));
    for (int i = 0; i < 90; ++i) w2->tick({}); // the pickup clip plays out
    EXPECT_FALSE(press(*w2));

    auto w3 = make();
    save::apply(save::parse(save::serialize(save::capture(*w2))), *w3);
    EXPECT_TRUE(w3->collected.contains(id));
    EXPECT_EQ(w3->born, std::set<int32_t>{id});
    EXPECT_EQ(w3->found[0], 1);
    placeLara(*w3, at);
    EXPECT_FALSE(press(*w3));
}

} // namespace

TEST(PickupsReal, MediterraneanUrnGivesItsTreasure) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    urnGivesItsTreasure("l1_baldrs_sideroom", 1, 94, 12);
}

TEST(PickupsReal, KrakenEntranceUrnGivesItsTreasure) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    urnGivesItsTreasure("l1_kraken_entrance", 1, 679, 17);
}

TEST(PickupsReal, ThailandUrnGivesItsTreasure) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    urnGivesItsTreasure("l2_towerroom", 2, 1909, 53);
}

// Streaming the urn's unit out and in keeps the broken urn and the treasure lying there.
TEST(PickupsReal, BornTreasureSurvivesStreaming) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    game::World w(load, "l1_baldrs_sideroom", anims);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    for (int i = 0; i < 30; ++i) w.tick({});
    w.damageObject(94, 1, 0);
    for (int i = 0; i < 80; ++i) w.tick({});
    const int32_t id = formats::bornUid(94);
    ASSERT_TRUE(w.born.contains(id));
    const auto spawn = w.currentUnit().data.spawn;
    w.enterUnit("l1_seatop", std::nullopt); // another level part: the side room is gone
    for (int i = 0; i < 10; ++i) w.tick({});
    EXPECT_TRUE(std::ranges::none_of(w.units(), [](const auto& u) { return u.data.name == "l1_baldrs_sideroom"; }));
    EXPECT_TRUE(w.born.contains(id));
    w.enterUnit("l1_baldrs_sideroom", spawn);
    for (int i = 0; i < 10; ++i) w.tick({});
    ASSERT_TRUE(w.uberState(94));
    EXPECT_EQ((*w.uberState(94))[0], 1u) << "still broken";
    EXPECT_TRUE(w.removedObjects().contains(94));
    const auto& pickups = w.currentUnit().data.pickups;
    const auto pk = std::find_if(pickups.begin(), pickups.end(), [&](const auto& p) { return p.id == id; });
    ASSERT_NE(pk, pickups.end());
    placeLara(w, pk->pos + w.currentUnit().offset);
    for (int i = 0; i < 20; ++i) w.tick({});
    ASSERT_TRUE(pressWalk(w));
    EXPECT_EQ(w.pickedUp()[0].id, id);
}

// The Mediterranean's relic (l1_kraken_room 321) in the real unit: maximum and health as the exe's reward path.
TEST(PickupsReal, RelicRaisesMaxHealthAndHeals) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const game::UnitLoader load([&](const std::string& n) { return game::loadUnitData(bf, n); });
    game::World w(load, "l1_kraken_room", anims);
    w.script().setBigfile(&bf);
    w.onCinematic = [](const std::string&, bool) {};
    w.chapter = 1;
    for (int i = 0; i < 30; ++i) w.tick({});
    const auto& pickups = w.currentUnit().data.pickups;
    const auto pk = std::find_if(pickups.begin(), pickups.end(), [](const auto& p) { return p.kind == game::PickupKind::Relic; });
    ASSERT_NE(pk, pickups.end());
    EXPECT_EQ(pk->id, game::chapterRewards(1).relic);
    EXPECT_EQ(pk->reward, 10);
    const float base = w.health().max();
    EXPECT_EQ(base, 1000); // Lara's data x the table's medium level
    placeLara(w, pk->pos + w.currentUnit().offset);
    w.setHealth(400);
    ASSERT_TRUE(pressWalk(w));
    EXPECT_EQ(w.pickedUp()[0].kind, game::PickupKind::Relic);
    EXPECT_EQ(w.found[1], 1);
    EXPECT_NEAR(w.health().max(), base * 7 / 6, 1e-2);
    EXPECT_NEAR(w.health().value(), 700, 1.0f); // + 300 (a tick's regeneration at most on top)
    game::World w2(load, "l1_kraken_room", anims);
    w2.script().setBigfile(&bf);
    w2.onCinematic = [](const std::string&, bool) {};
    save::apply(save::parse(save::serialize(save::capture(w))), w2);
    EXPECT_NEAR(w2.health().max(), base * 7 / 6, 1e-2);
    EXPECT_NEAR(w2.health().value(), w.health().value(), 1e-3);
}

// The level scene carries each urn's treasure as a dormant intro of ours (shown once World::introduced).
TEST(PickupsReal, BornTreasureIsInTheLevelScene) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto sc = formats::loadLevelScene(bf, "pc-w\\l1_baldrs_sideroom.drm");
    for (const int32_t urn : {94, 95}) {
        const std::string tag = " @dormant @intro " + std::to_string(formats::bornUid(urn));
        const auto n = std::count_if(sc.meshes.begin(), sc.meshes.end(), [&](const auto& m) { return m.origin.ends_with(tag); });
        EXPECT_GT(n, 0) << urn;
    }
}

// Every object DRM's uber data: state action 0x13 (formats::UberBirth) occurs on the treasure urns, which give birth to
// tp_rw_artifact_spawned at HInfo marker 0 of model 0, and on props that leave debris or effects (the ship's ms_uo_*
// cases -> *_spawned, the exploding barrel, the tentacle gears' squibs, revisit_motorcycle_spawner); nothing else gives
// birth to a pickup, so formats::birthParent's name test covers them all.
TEST(ObjectsReal, OnlyRewardUrnsGiveBirthToPickups) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    ASSERT_TRUE(list);
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    std::map<std::string, std::vector<std::string>> births;
    for (const auto& [id, name] : names) {
        const auto bytes = bf.read("pc-w\\" + name + ".drm");
        if (!bytes) continue;
        std::optional<formats::UberObjectData> uber;
        try { uber = formats::loadUberObject(cdc::parseDrm(*bytes)); } catch (const cdc::FormatError&) {}
        if (!uber) continue;
        for (const auto& b : uber->births) {
            const auto n = names.find(b.object);
            births[name].push_back(n != names.end() ? n->second : "?");
            if (formats::birthParent(name)) {
                EXPECT_EQ(b.model, 0) << name;
                EXPECT_EQ(b.marker, 0) << name;
            }
        }
    }
    int urns = 0;
    for (const auto& [name, born] : births) {
        const bool pickup = std::ranges::any_of(born, [](const auto& n) { return game::pickupKind(n).has_value(); });
        EXPECT_EQ(pickup, formats::birthParent(name)) << name;
        if (!formats::birthParent(name)) continue;
        ++urns;
        EXPECT_EQ(born, std::vector<std::string>{"tp_rw_artifact_spawned"}) << name;
    }
    EXPECT_EQ(urns, 4); // ar_ (l1 / l5 / l7 share it), sa_, ma_, ca_
    EXPECT_TRUE(births.contains("sh_ei_exploading_barrel"));
}

// ---- per-chapter checkpoints and objectives (docs/CHECKPOINTS.md, tools/re/chapter_data.py; brief W4-1) ----------

namespace {

struct CheckpointRow {
    int chapter = 0;
    std::string unit;
    int32_t uid = 0;
    vec3 pos{0};
    float yaw = 0;      // degrees
    std::string result; // "stays", else the documented reason she does not (respawn test)
};
struct ObjectiveRow {
    int chapter = 0, number = 0;
    std::string hint, answer;
};
struct ChapterDoc {
    std::vector<std::vector<std::string>> routes; // chapter -> route units
    std::vector<CheckpointRow> checkpoints;
    std::vector<ObjectiveRow> objectives;
};

std::vector<std::string> splitCells(const std::string& line) {
    std::vector<std::string> out;
    size_t at = line.find('|') + 1;
    for (size_t next; (next = line.find(" | ", at)) != std::string::npos; at = next + 3) out.push_back(line.substr(at, next - at));
    out.push_back(line.substr(at, line.rfind(" |") - at));
    for (auto& c : out) {
        while (!c.empty() && c.front() == ' ') c.erase(c.begin());
        while (!c.empty() && c.back() == ' ') c.pop_back();
    }
    return out;
}

ChapterDoc chapterDoc() {
    ChapterDoc d;
    std::ifstream f(OU_SOURCE_DIR "/docs/CHECKPOINTS.md");
    int chapter = -1;
    bool objectives = false;
    for (std::string line; std::getline(f, line);) {
        if (line.starts_with("## Chapter ")) {
            chapter = std::stoi(line.substr(11));
            d.routes.resize(size_t(chapter) + 1);
            objectives = false;
        } else if (line.starts_with("### Objectives")) {
            objectives = true;
        } else if (chapter >= 0 && line.starts_with("Route units: ")) {
            const std::string list = line.substr(13, line.find(". Walkthrough") - 13);
            for (size_t at = 0; at < list.size();) {
                const size_t next = std::min(list.find(" → ", at), list.size());
                d.routes[size_t(chapter)].push_back(list.substr(at, next - at));
                at = next + std::string_view(" → ").size();
            }
        } else if (chapter >= 0 && line.starts_with("| " + std::to_string(chapter) + ".")) {
            const auto c = splitCells(line);
            const int number = std::stoi(c[0].substr(c[0].find('.') + 1));
            if (objectives) d.objectives.push_back({chapter, number, c.at(1), c.at(2)});
            else d.checkpoints.push_back({chapter, c.at(1), std::stoi(c.at(2)), {std::stof(c.at(4)), std::stof(c.at(5)), std::stof(c.at(6))},
                                          std::stof(c.at(7)), c.at(9)});
        }
    }
    return d;
}

bool standsOrTreads(game::State s) {
    using game::State;
    return s == State::Idle || s == State::SwimTread || s == State::SwimSurface || s == State::SwimUnder;
}

} // namespace

// The committed list is the data: every route unit's checkpoint intros (game::loadUnitData, the respawn's own list)
// appear with their uid, position and heading, and nothing else does. Regenerate with tools/re/chapter_data.py.
TEST(ChaptersReal, CheckpointListMatchesTheData) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const ChapterDoc doc = chapterDoc();
    ASSERT_EQ(doc.routes.size(), game::kChapters.size());
    std::set<std::pair<std::string, int32_t>> unique;
    for (size_t ch = 0; ch < doc.routes.size(); ++ch) {
        ASSERT_FALSE(doc.routes[ch].empty()) << ch;
        EXPECT_EQ(doc.routes[ch].front(), game::kChapters[ch].unit) << "a route starts at its chapter's start unit";
        for (const auto& name : doc.routes[ch]) {
            ASSERT_TRUE(bf.read("pc-w\\" + name + ".drm")) << name;
            const game::UnitData u = game::loadUnitData(bf, name);
            std::vector<const CheckpointRow*> rows;
            for (const auto& r : doc.checkpoints)
                if (r.chapter == int(ch) && r.unit == name) rows.push_back(&r);
            ASSERT_EQ(rows.size(), u.checkpoints.size()) << "chapter " << ch << " " << name;
            for (const auto& c : u.checkpoints) {
                const auto it = std::find_if(rows.begin(), rows.end(), [&](const CheckpointRow* r) { return r->uid == c.id; });
                ASSERT_NE(it, rows.end()) << name << " checkpoint " << c.id << " missing";
                EXPECT_LT(glm::distance((*it)->pos, c.pos), 0.11f) << name << " " << c.id;
                EXPECT_NEAR(std::remainder((*it)->yaw - glm::degrees(c.yaw), 360.0f), 0.0f, 0.06f) << name << " " << c.id;
                unique.emplace(name, c.id);
            }
        }
    }
    EXPECT_EQ(unique.size(), 309u) << "checkpoint intros on the chapter routes";
    for (size_t ch = 0; ch + 1 < doc.routes.size(); ++ch)
        EXPECT_TRUE(std::any_of(doc.checkpoints.begin(), doc.checkpoints.end(), [&](const auto& r) { return r.chapter == int(ch); })) << ch;
}

// Objectives = the chapter's help-on-demand lines (AUDIO.md §9.5): each listed hint / answer is a generalbank
// single-stream line vo\lara\sc_CC_NN_hint|answer (CC = the chapter) whose English subtitle is the listed text.
TEST(ChaptersReal, ObjectiveListMatchesTheHelpLines) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const ChapterDoc doc = chapterDoc();
    audio::PlexBank bank;
    bank.add(std::make_shared<const cdc::Drm>(cdc::parseDrm(*bf.read("pc-w\\generalbank.drm"))));
    std::map<std::string, std::string> lines; // stream -> English subtitle
    for (uint32_t id = 200; id < 1000; ++id)
        if (const audio::Plex* p = bank.find(id); p && p->type == audio::PlexType::Assignment && p->children.size() == 1 &&
                                                  p->children[0].type == audio::PlexType::Stream) {
            std::string text;
            if (auto m = bf.read("pc-w\\audio\\streams\\" + p->children[0].stream + ".mul"))
                for (const auto& s : audio::decodeMul(*m).subtitles)
                    if (const auto t = s.text(0); !t.empty()) text += (text.empty() ? "" : " ") + std::string(t);
            lines.emplace(p->children[0].stream, text);
        }
    const auto shown = [](std::string s) {
        for (char& c : s)
            if (c == '\t' || c == '\n' || c == '\r') c = ' ';
        std::replace(s.begin(), s.end(), '|', '/');
        while (!s.empty() && s.back() == ' ') s.pop_back();
        return s.empty() ? std::string("(no subtitle)") : s;
    };
    std::map<int, int> perChapter;
    for (const auto& o : doc.objectives) {
        char base[32];
        std::snprintf(base, sizeof base, "vo\\lara\\sc_%02d_%02d_", o.chapter, o.number);
        const auto check = [&](const char* kind, const std::string& listed) {
            const auto it = lines.find(std::string(base) + kind);
            EXPECT_EQ(it == lines.end() ? std::string("(no line)") : shown(it->second), listed) << base << kind;
        };
        check("hint", o.hint), check("answer", o.answer);
        ++perChapter[o.chapter];
    }
    for (int ch = 0; ch <= 7; ++ch) EXPECT_GT(perChapter[ch], 0) << "chapter " << ch << " has help lines";
    EXPECT_EQ(perChapter.count(8), 0u) << "the epilogue has none";
    std::set<std::string> numbers; // sc_CC_NN of every line
    for (const auto& [stream, text] : lines)
        if (stream.starts_with("vo\\lara\\sc_")) numbers.insert(stream.substr(0, stream.rfind('_')));
    EXPECT_EQ(numbers.size(), doc.objectives.size()) << "every help line is listed";
}

TEST(ChaptersReal, DormantCheckpointCannotSaveByProximity) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto load = [&](const std::string& n) { return game::loadUnitData(bf, n); };
    // The walkway behind the first serpent, inside the proximity cylinder before the pole closes its jaw.
    game::World w(load, "l4_pool", game::loadLaraAnims(bf), game::Spawn{{-2900, 4292, 2844}, 0});
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    w.chapter = 4;
    w.tick({});
    ASSERT_TRUE(w.script().unintroduced(5505));
    EXPECT_FALSE(w.health().dead());
    EXPECT_FALSE(w.checkpoint());
    EXPECT_FALSE(save::captureCheckpoint(w).checkpoint);
}

// The eight cinematic UIDs in the original PC slots. Exercise the retail Cine_End callback in isolation:
// it commits its own intro, not a proximity checkpoint or the stream tail (even with warpLara off in l4_pool).
TEST(ChaptersReal, CinematicCheckpointRestore) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    const auto load = [&](const std::string& n) { return game::loadUnitData(bf, n); };
    constexpr struct { int chapter; const char* unit; int uid; } slots[] = {
        {1, "l1_baldrs_tomb", 42}, {1, "l1_ship_natla_room", 1288}, {2, "l2_puzzleroom", 2936},
        {2, "l2_maproom", 2626}, {4, "l4_ballcourt", 6400}, {4, "l4_pool", 5548},
        {7, "l7_helheim01", 8950}, {7, "l7_yggdrasil_end", 8261},
    };
    for (const auto& [chapter, name, uid] : slots) {
        SCOPED_TRACE(name);
        game::World w(load, name, anims);
        w.chapter = chapter;
        w.script().setBigfile(&bf);
        w.enemies().setBigfile(&bf);
        w.script().setPlayerObjects(game::chapterGear(chapter));
        const auto& data = w.currentUnit().data;
        const auto intro = std::ranges::find(data.markers, uid, &game::UnitData::IntroMarker::uid);
        ASSERT_NE(intro, data.markers.end());
        const vec3 pos = intro->pos;
        const float yaw = intro->rotation.z - glm::radians(90.0f);
        const game::CheckpointRef checkpoint{name, uid};
        w.tick({});
        w.script().cinematicEvent(uid, 1);
        for (int i = 0; i < 30 && w.checkpoint() != checkpoint; ++i) w.tick({}); // includes the warp waits
        ASSERT_EQ(w.checkpoint(), checkpoint);
        const auto saved = save::parse(save::serialize(save::captureCheckpoint(w)));
        save::apply(saved, w);
        const auto checkBirth = [&] {
            EXPECT_EQ(w.checkpoint(), checkpoint);
            EXPECT_TRUE(w.checkpointSave() == saved.checkpointSave);
            const auto& born = w.player().state();
            EXPECT_LT(glm::length(glm::vec2(born.pos - pos)), 1.0f);
            EXPECT_NEAR(born.pos.z, pos.z, 128.0f); // floor correction
            EXPECT_NEAR(born.yaw, yaw, 0.001f);
            w.tick({});
            EXPECT_EQ(w.checkpoint(), checkpoint);
            // Fresh l4_pool still has the lethal eitr and the unspent belt trigger: reaching the
            // intro fires it and the tail placement again. An earned checkpoint follows both drains.
            if (uid == 5548) {
                EXPECT_TRUE(w.health().dead());
            } else {
                EXPECT_FALSE(w.health().dead());
                EXPECT_LT(glm::length(glm::vec2(w.player().state().pos - pos)), 64.0f);
            }
        };
        checkBirth();
        w.respawn();
        checkBirth();
    }
}

// Every listed checkpoint, loaded the way a death loads it: the checkpoint goes through a save game (CheckpointRef round
// trip, docs/SAVES.md) into World::setCheckpoint and World::respawn births Lara on its intro (tru.exe 0x5D40C0 LEVEL_SpawnPlayerAtCheckpoint) in a
// fresh load of its unit, in a World of its own (no script state from another checkpoint) carrying the chapter's gear.
// Every row: she is born in that unit on the intro's vertical, at most pushed 128 up out of the floor. "Stays": after the
// first tick (which poses decks and platforms) she is swimming or not falling with a walkable floor face right under her
// feet (normal within 52 degrees of up, tru.exe 0x5DCE20 Instance_GroundCheck), and 60 ticks without input later she is alive and still there
// (standing within 64 of the intro and of that floor, or swimming within 128 of the intro's height: tru.exe under Wine
// births her afloat on an under-water intro, l1_seafloor 234 settling 13 in 0.9 s, BUGS OU-SAV-002). Rows docs/CHECKPOINTS.md gives
// another result with its reason are asserted not to stay, so the list cannot go stale.
class CheckpointRespawn : public ::testing::TestWithParam<int> {};

TEST_P(CheckpointRespawn, PlacesLaraOnSolidGround) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const int ch = GetParam();
    const ChapterDoc doc = chapterDoc();
    std::vector<CheckpointRow> rows;
    for (const auto& r : doc.checkpoints)
        if (r.chapter == ch) rows.push_back(r);
    if (ch == 8) {
        EXPECT_TRUE(rows.empty()) << "the epilogue has no checkpoint";
        return;
    }
    ASSERT_FALSE(rows.empty());
    const cdc::BigfileSet bf(gameDir());
    const auto anims = game::loadLaraAnims(bf);
    // "ou_test_floor" = a plain floor: the World is built without loading a game unit, the respawn loads the checkpoint's.
    const game::UnitLoader load([&](const std::string& n) { return n == "ou_test_floor" ? unit(n) : game::loadUnitData(bf, n); });
    const float minFloorNormalZ = game::defaultTuning().minFloorNormalZ;
    int stayed = 0;
    for (const auto& r : rows) {
        SCOPED_TRACE(r.unit + " checkpoint " + std::to_string(r.uid));
        game::World w(load, "ou_test_floor", anims);
        w.script().setBigfile(&bf);
        w.enemies().setBigfile(&bf);
        std::string cines;
        w.onCinematic = [&](const std::string& c, bool) { cines += c + ","; };
        w.chapter = ch;
        w.script().setPlayerObjects(game::chapterGear(ch));
        w.setCheckpoint(game::CheckpointRef{r.unit, r.uid});
        const auto saved = save::parse(save::serialize(save::capture(w)));
        ASSERT_TRUE(saved.checkpoint);
        EXPECT_EQ(*saved.checkpoint, (game::CheckpointRef{r.unit, r.uid}));
        w.setCheckpoint(saved.checkpoint);
        w.setCheckpointSave(nullptr); // the unit as it loads: the respawn of a death before any save
        w.respawn();
        ASSERT_EQ(w.currentUnit().data.name, r.unit);
        const vec3 born = w.player().state().pos;
        EXPECT_LT(glm::length(glm::vec2(born - r.pos)), 1.0f) << "born on the intro's vertical";
        EXPECT_LE(born.z - r.pos.z, 128.0f) << "at most pushed out of the floor";
        w.tick({}); // the first tick poses the unit's objects (decks, platforms) and finds her medium
        const game::PlayerState b = w.player().state(); // a copy: compared with tick 60
        const auto floor = w.collision().groundProbe(b.pos + vec3(0, 0, 40), 80);
        const bool supported = b.water >= 0 || (floor && floor->normal.z >= minFloorNormalZ && b.state != game::State::Fall);
        const std::string under = b.water >= 0 ? "water" : floor ? std::format("floor normal z {:.2f}", floor->normal.z) : "no floor within 40";
        for (int i = 1; i < 60; ++i) w.tick({});
        const auto& s = w.player().state();
        const bool water = s.state == game::State::SwimTread || s.state == game::State::SwimSurface || s.state == game::State::SwimUnder;
        const float dxy = glm::length(glm::vec2(s.pos - r.pos)), dz = s.pos.z - r.pos.z;
        const bool stays = supported && !w.health().dead() && dxy < 64 &&
                           (water ? std::abs(dz) <= 128 : s.state == game::State::Idle && std::abs(s.pos.z - b.pos.z) < 64);
        std::string nearest = "none";
        float nearestD = 1500;
        for (const auto& e : w.enemies().all())
            if (const float d = glm::distance(e->position(), s.pos); d < nearestD) nearestD = d, nearest = std::format("{} {} at {:.0f}", e->type().name, e->uid(), d);
        const std::string what = std::format("tick 1 {} on {}; tick 60 {}{} dxy {:.0f} dz {:.0f}, health {:.0f}; cinematics [{}]; enemy within 1500: {}",
                                             game::stateName(b.state), under, game::stateName(s.state), w.health().dead() ? " (dead)" : "", dxy,
                                             dz, w.health().value(), cines, nearest);
        std::fprintf(stderr, "ou-test: checkpoint %d %s %d: %s; %s\n", ch, r.unit.c_str(), r.uid, stays ? "stays" : "does not stay",
                     what.c_str());
        if (r.result == "stays") EXPECT_TRUE(stays) << what;
        else EXPECT_FALSE(stays) << "listed as \"" << r.result << "\" but she stays now: update tools/re/chapter_data.py; " << what;
        stayed += stays;
    }
    std::fprintf(stderr, "ou-test: chapter %d: %d of %zu checkpoints stay\n", ch, stayed, rows.size());
}

INSTANTIATE_TEST_SUITE_P(ChaptersReal, CheckpointRespawn, ::testing::Range(0, int(game::kChapters.size())),
                         [](const ::testing::TestParamInfo<int>& i) { return "ch" + std::to_string(i.param); });
