// ui::Hud: HUD space (5 % safe margin, height-relative units, 2/3 unit per texel) at several aspect ratios,
// HUD script health colour bands, display-group fades.
#include "ui/Art.hpp"
#include "ui/Ui.hpp"
#include "cdc/Cdc.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <tuple>
#include <unistd.h>

using namespace ou;

namespace {

// Art with the HUD textures at their generalbank sizes (atlas uv unused).
ui::Art hudArt() {
    ui::Art a;
    a.width = a.height = 1;
    a.rgba.assign(4, 255);
    for (const auto& [id, w, h] : {std::tuple{78u, 512, 128}, {75u, 64, 128}, {91u, 128, 128}})
        a.textures[id] = {0, 0, 1, 1, w, h};
    return a;
}

// Screen rect (x, y, w, h) of the first image quad drawn with texture size (w, h) in units.
struct Quad { float x, y, w, h; };
Quad quad(const std::vector<render::TextVertex>& v, size_t index) {
    const auto& a = v[index * 6];
    const auto& c = v[index * 6 + 2];
    return {a.x, a.y, c.x - a.x, c.y - a.y};
}

} // namespace

TEST(Hud, SpaceKeepsTheSafeMarginAtEveryAspect) {
    const ui::Art art = hudArt();
    for (const auto& [w, h] : {std::pair{1920, 1080}, {1024, 768}, {3440, 1440}, {5120, 1440}, {1280, 1024}}) {
        SCOPED_TRACE(std::to_string(w) + "x" + std::to_string(h));
        const float u = float(h) / 480;
        EXPECT_FLOAT_EQ(ui::Hud::unit(h), u);
        EXPECT_FLOAT_EQ(ui::Hud::originX(w), 0.05f * float(w));
        EXPECT_FLOAT_EQ(ui::Hud::originY(h, false), 0.05f * float(h));
        EXPECT_FLOAT_EQ(ui::Hud::originY(h, true), 0.95f * float(h));

        ui::Hud hud;
        ui::HudState s;
        s.drawn = true, s.gearItem = 2;
        for (int i = 0; i < 30; ++i) hud.update(s, 1.0 / 60); // fully faded in
        ui::Canvas c(w, h, &art);
        hud.draw(c);
        // panel 78 first: 512 x 128 texels at 2/3 unit each, top-left (-5.3, -3.1) from the margin
        const Quad panel = quad(c.vertices, 0);
        EXPECT_NEAR(panel.x, 0.05f * float(w) - 5.3f * u, 1e-3f);
        EXPECT_NEAR(panel.y, 0.05f * float(h) - 3.1f * u, 1e-3f);
        EXPECT_NEAR(panel.w, 512 * 2.0f / 3 * u, 1e-3f);
        EXPECT_NEAR(panel.h, 128 * 2.0f / 3 * u, 1e-3f);
        // the d-pad cross 91 hangs from the bottom margin, centred (104, -73) units from (5 % W, 95 % H)
        bool found = false;
        for (size_t q = 0; q < c.vertices.size() / 6; ++q) {
            const Quad r = quad(c.vertices, q);
            if (std::abs(r.w - 128 * 2.0f / 3 * u) > 1e-3f || std::abs(r.h - r.w) > 1e-3f) continue;
            EXPECT_NEAR(r.x + r.w / 2, 0.05f * float(w) + 104 * u, 1e-3f);
            EXPECT_NEAR(r.y + r.h / 2, 0.95f * float(h) - 73 * u, 1e-3f);
            EXPECT_LE(r.y + r.h, 0.95f * float(h));
            found = true;
        }
        EXPECT_TRUE(found);
    }
}

TEST(Hud, HealthColourBands) {
    // HUD script: 2000-1500 (0, v, 1), 1500-1000 green, 1000-500 (v, 1, 0), 500-0 red; 0xAABBGGRR
    EXPECT_EQ(ui::Hud::healthColor(1000), 0xFF00FF00u); // full health on Normal: the captures' (0, 255, 0)
    EXPECT_EQ(ui::Hud::healthColor(1250), 0xFF00FF00u);
    EXPECT_EQ(ui::Hud::healthColor(1500), 0xFF00FF00u);
    EXPECT_EQ(ui::Hud::healthColor(750), 0xFF00FF80u);  // halfway to yellow
    EXPECT_EQ(ui::Hud::healthColor(500), 0xFF0000FFu);  // the red band starts at 500
    EXPECT_EQ(ui::Hud::healthColor(501), 0xFF00FFFEu);  // almost yellow at the band's end
    EXPECT_EQ(ui::Hud::healthColor(100), 0xFF0000FFu);
    EXPECT_EQ(ui::Hud::healthColor(0), 0xFF0000FFu);
    EXPECT_EQ(ui::Hud::healthColor(1750), 0xFFFF8000u); // (0, 0.5, 1)
    EXPECT_EQ(ui::Hud::healthColor(2000), 0xFFFF0000u);
}

TEST(Hud, GroupsShowOnTriggersAndFadeOut) {
    ui::Hud hud;
    ui::HudState s;
    auto run = [&](double seconds) {
        for (int i = 0; i < int(seconds * 60); ++i) hud.update(s, 1.0 / 60);
    };
    run(1);
    for (int g = 0; g < ui::Hud::kGroups; ++g) EXPECT_EQ(hud.alpha(ui::Hud::Group(g)), 0.0f); // idle: hidden
    s.health = 900; // damage: HEALTH only
    run(0.5);
    EXPECT_EQ(hud.alpha(ui::Hud::Health), 1.0f);
    EXPECT_EQ(hud.alpha(ui::Hud::Weapons), 0.0f);
    run(4); // held, then faded
    EXPECT_EQ(hud.alpha(ui::Hud::Health), 0.0f);
    s.breath = 0.5f; // under water: shown for as long as the breath bar is not full
    run(10);
    EXPECT_EQ(hud.alpha(ui::Hud::Health), 1.0f);
    s.breath = 1, s.drawn = true, s.gearItem = 2; // draw: all three
    run(0.5);
    for (int g = 0; g < ui::Hud::kGroups; ++g) EXPECT_EQ(hud.alpha(ui::Hud::Group(g)), 1.0f);
    s.gearItem = -1;
    run(5);
    EXPECT_EQ(hud.alpha(ui::Hud::Gear), 0.0f);
    EXPECT_EQ(hud.alpha(ui::Hud::Weapons), 1.0f); // while drawn
    s.dead = true;
    run(1);
    for (int g = 0; g < ui::Hud::kGroups; ++g) EXPECT_EQ(hud.alpha(ui::Hud::Group(g)), 0.0f);
}

// Under water without scuba gear the breath meter takes the adrenaline meter's place even while it is full (tru.exe
// 0x7572F0 Player_SwimUpdate: HUD element 2 shown); with the tanks, or out of the water, the bar is the adrenaline meter.
TEST(Hud, BreathBarReplacesAdrenalineUnderWater) {
    const ui::Art art = hudArt();
    const auto barHeight = [&](bool breathBar) {
        ui::Hud hud;
        ui::HudState s;
        s.adrenaline = 0.25f, s.breath = 1.0f, s.breathBar = breathBar;
        hud.update(s, 1.0 / 60); // the first state is not a change
        s.health = 900;          // HEALTH group in
        for (int i = 0; i < 60; ++i) hud.update(s, 1.0 / 60);
        EXPECT_EQ(hud.alpha(ui::Hud::Health), 1.0f);
        ui::Canvas c(1920, 1080, &art);
        hud.draw(c);
        return quad(c.vertices, 1).h; // panel 78, then the bar's fill
    };
    const float u = ui::Hud::unit(1080);
    EXPECT_NEAR(barHeight(false), 44 * 0.25f * u, 0.01f) << "the adrenaline meter";
    EXPECT_NEAR(barHeight(true), 44 * 1.0f * u, 0.01f) << "the breath meter, full";
    ui::Hud hud;
    ui::HudState s;
    hud.update(s, 1.0 / 60);
    s.breathBar = true; // going under shows the group though nothing else changed
    for (int i = 0; i < 6 * 60; ++i) hud.update(s, 1.0 / 60);
    EXPECT_EQ(hud.alpha(ui::Hud::Health), 1.0f) << "held for as long as she is under water";
}

// ---- UI.md "Validation": synthetic rejections of the art loaders ----------------------------------------------
namespace {
void put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back(uint8_t(x >> (8 * i))); }
// Single-part bigfile.000 in `dir` holding {path, bytes} records (one 2 KiB sector each from sector 1, sorted by hash).
void writeBigfile(const std::filesystem::path& dir, std::vector<std::pair<std::string, std::vector<uint8_t>>> recs) {
    std::ranges::sort(recs, {}, [](const auto& r) { return cdc::pathHash(r.first); });
    std::vector<uint8_t> v;
    put32(v, uint32_t(recs.size()));
    for (const auto& r : recs) put32(v, cdc::pathHash(r.first));
    for (size_t i = 0; i < recs.size(); ++i)
        for (uint32_t x : {uint32_t(recs[i].second.size()), uint32_t(1 + i), ~0u, 0u}) put32(v, x);
    for (size_t i = 0; i < recs.size(); ++i) {
        v.resize(2048 * (1 + i), 0);
        v.insert(v.end(), recs[i].second.begin(), recs[i].second.end());
    }
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "bigfile.000", std::ios::binary).write(reinterpret_cast<const char*>(v.data()), std::streamsize(v.size()));
}
} // namespace

// parseFont: header {texture, texture2, cell, count, -> glyphs, i16 spacing, f32 sx, sy}; 12-byte glyph records whose
// last pad byte is not stored. Short DTP, unrelocated table, count 0 or a table past the section -> nullopt + reason.
TEST(Art, ParseFontRejectsBrokenDtps) {
    std::vector<uint8_t> d;
    for (uint32_t x : {109u, 110u, 46u, 2u, 0u, 0u, 0x3F800000u, 0x3F800000u}) put32(d, x);
    for (uint32_t code : {uint32_t('A'), 0x1800u}) {
        put32(d, code);
        d.insert(d.end(), {29, 0, 1, 0, 0, 0, 0, 0}); // width 29, x 1, y 0, pad
    }
    d.pop_back(); // the last record's pad byte
    std::vector<uint8_t> rel;
    for (uint32_t x : {1u, 0u, 0u, 0u, 0u, 16u, 32u}) put32(rel, x);
    const std::vector<uint8_t> noRel(20, 0);
    const auto parse = [&](const std::vector<uint8_t>& data, const std::vector<uint8_t>& relocs, std::string* why, uint32_t id = 46) {
        cdc::Drm drm;
        cdc::Section s{};
        s.type = cdc::SectionType::DtpData, s.id = 46, s.data = data, s.relocations = relocs;
        drm.sections.push_back(s);
        return ui::parseFont(drm, id, why);
    };
    std::string why;
    const auto f = parse(d, rel, &why);
    ASSERT_TRUE(f) << why;
    EXPECT_EQ(f->glyphs.size(), 2u);
    EXPECT_EQ(f->find('A')->width, 29);
    EXPECT_TRUE(f->find(0x1800)->second);
    const auto rejects = [&](const std::vector<uint8_t>& data, const std::vector<uint8_t>& relocs, const char* what, uint32_t id = 46) {
        std::string reason;
        EXPECT_FALSE(parse(data, relocs, &reason, id)) << what;
        EXPECT_FALSE(reason.empty()) << what;
    };
    rejects(d, rel, "section not found", 47);
    rejects(std::vector<uint8_t>(d.begin(), d.begin() + 31), rel, "DTP under 32 bytes");
    rejects(d, noRel, "glyph table not relocated");
    rejects(std::vector<uint8_t>(d.begin(), d.end() - 1), rel, "last record cut");
    auto bad = d;
    bad[12] = 0;
    rejects(bad, rel, "count 0");
    bad[12] = 3;
    rejects(bad, rel, "count past the section");
}

// decodeUtf8: invalid leads, lone or bad continuation bytes and truncated sequences become U+FFFD, one per bad byte.
TEST(Art, DecodeUtf8EdgeCases) {
    EXPECT_EQ(ui::decodeUtf8("A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"), U"A\u00E9\u20AC\U0001F600");
    EXPECT_EQ(ui::decodeUtf8("\x80"), U"\uFFFD");
    EXPECT_EQ(ui::decodeUtf8("\xF8" "A"), U"\uFFFDA");
    EXPECT_EQ(ui::decodeUtf8("\xC3" "A"), U"\uFFFDA");        // bad continuation: the lead alone is replaced
    EXPECT_EQ(ui::decodeUtf8("\xE2\x82"), U"\uFFFD\uFFFD");   // truncated at the end
    EXPECT_EQ(ui::decodeUtf8(""), U"");
}

// loadRaw ("!WAR", header size, pixel bytes, 3, 0x10, width, height, ...; B,G,R,A): bad magic, short records, sizes
// that disagree, pixels past the record and implausible dimensions -> nullopt; a good one swaps to R,G,B,255.
TEST(Art, LoadRawRejectsBrokenImages) {
    const auto dir = std::filesystem::temp_directory_path() / ("ou_hud_raw_" + std::to_string(::getpid()));
    const auto raw = [](uint32_t w, uint32_t h, uint32_t size, size_t pixels, const char* magic = "!WAR") {
        std::vector<uint8_t> v(magic, magic + 4);
        for (uint32_t x : {32u, size, 3u, 0x10u, w, h, 4 * w}) put32(v, x);
        for (size_t i = 0; i < pixels; ++i) v.push_back(uint8_t(i + 1));
        return v;
    };
    std::vector<std::pair<std::string, std::vector<uint8_t>>> recs{
        {"good", raw(2, 1, 8, 8)},         {"magic", raw(2, 1, 8, 8, "WAR!")}, {"short", std::vector<uint8_t>(16, 0)},
        {"size", raw(2, 1, 12, 12)},       {"past", raw(2, 1, 8, 4)},          {"zero", raw(0, 1, 0, 0)},
        {"huge", raw(9000, 1, 36000, 0)}};
    for (auto& [name, bytes] : recs) name = "pc-w\\image\\" + name + ".raw";
    writeBigfile(dir, std::move(recs));
    const cdc::BigfileSet bf(dir);
    const auto good = ui::loadRaw(bf, "good");
    ASSERT_TRUE(good);
    EXPECT_EQ(good->width, 2);
    EXPECT_EQ(good->rgba, (std::vector<uint8_t>{3, 2, 1, 255, 7, 6, 5, 255}));
    for (const char* name : {"magic", "short", "size", "past", "zero", "huge", "missing"})
        EXPECT_FALSE(ui::loadRaw(bf, name)) << name;
    std::filesystem::remove_all(dir);
}

namespace {
struct Sec { uint8_t type; std::vector<uint8_t> relocs, data; uint32_t id = 0; };
std::vector<uint8_t> drm(const std::vector<Sec>& secs) { // DRM v19: header, section headers, then relocs + data each
    std::vector<uint8_t> v;
    for (uint32_t x : {19u, 0u, 0u, 0u, 0u, uint32_t(secs.size())}) put32(v, x);
    for (const auto& s : secs) {
        put32(v, uint32_t(s.data.size()));
        v.insert(v.end(), {s.type, 0, 0, 0});
        put32(v, uint32_t(s.relocs.size()) << 8), put32(v, s.id), put32(v, ~0u);
    }
    for (const auto& s : secs) v.insert(v.end(), s.relocs.begin(), s.relocs.end()), v.insert(v.end(), s.data.begin(), s.data.end());
    return v;
}
std::vector<uint8_t> relocs(std::vector<std::pair<uint32_t, uint32_t>> in, std::vector<std::array<uint32_t, 3>> ex) {
    std::vector<uint8_t> r;
    for (uint32_t x : {uint32_t(in.size()), uint32_t(ex.size()), 0u, 0u, 0u}) put32(r, x);
    for (auto [p, t] : in) put32(r, p), put32(r, t);
    for (auto [p, s, t] : ex) put32(r, s | (p / 4 & 0x3FFFF) << 14), put32(r, (p / 4 >> 18) | t << 6);
    return r;
}
} // namespace

// loadSonarMap (pc-w\<unit>_map.drm): two PDA_MAP sections; section 0 +0 -> the header in section 1 {bbox, +0x30 ->
// vertices (16 bytes), +0x34 -> triangles (20 bytes), +0x44 / +0x48 counts}. Absent, unparseable or truncated DRMs, a
// non-PDA section 0, fewer than 2 sections, missing pointers and arrays past the section -> nullopt; a triangle with
// an index >= the vertex count is dropped.
TEST(Art, LoadSonarMapRejectsBrokenMaps) {
    std::vector<uint8_t> head(0xA8, 0);
    const auto set = [&](size_t o, uint32_t x) { std::memcpy(&head[o], &x, 4); };
    set(0x44, 2), set(0x48, 3);                              // 2 triangles, 3 vertices
    const float one = 1;
    std::memcpy(&head[0x50 + 16], &one, 4);                  // vertex 1 = (1, 0, 0)
    set(0x80 + 4, 1), set(0x80 + 8, 2);                      // triangle 0 = {0, 1, 2}
    set(0x80 + 20 + 4, 1), set(0x80 + 20 + 8, 5);            // triangle 1 = {0, 1, 5}: index out of range
    const auto top = relocs({}, {{0, 1, 0}}), ptrs = relocs({{0x30, 0x50}, {0x34, 0x80}}, {}), none = relocs({}, {});
    constexpr uint8_t kPda = 13, kDtp = 7;
    auto pastHead = head;
    pastHead[0x48] = 100;                                    // 100 vertices: past the section
    const auto good = drm({{kPda, top, {0, 0, 0, 0}}, {kPda, ptrs, head}});
    std::vector<std::pair<std::string, std::vector<uint8_t>>> recs{
        {"good", good},
        {"notpda", drm({{kDtp, top, {0, 0, 0, 0}}, {kPda, ptrs, head}})},
        {"one", drm({{kPda, none, {0, 0, 0, 0}}})},
        {"nohead", drm({{kPda, none, {0, 0, 0, 0}}, {kPda, ptrs, head}})},
        {"noverts", drm({{kPda, top, {0, 0, 0, 0}}, {kPda, relocs({{0x34, 0x80}}, {}), head}})},
        {"past", drm({{kPda, top, {0, 0, 0, 0}}, {kPda, ptrs, pastHead}})},
        {"cut", std::vector<uint8_t>(good.begin(), good.end() - 8)},
        {"version", std::vector<uint8_t>{18, 0, 0, 0}}};
    for (auto& [name, bytes] : recs) name = "pc-w\\" + name + "_map.drm";
    const auto dir = std::filesystem::temp_directory_path() / ("ou_hud_sonar_" + std::to_string(::getpid()));
    writeBigfile(dir, std::move(recs));
    const cdc::BigfileSet bf(dir);
    const auto m = ui::loadSonarMap(bf, "good");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->vertices.size(), 3u);
    EXPECT_EQ(m->vertices[1][0], 1.0f);
    EXPECT_EQ(m->triangles.size(), 1u) << "the triangle with index 5 is dropped";
    for (const char* unit : {"notpda", "one", "nohead", "noverts", "past", "cut", "version", "missing"})
        EXPECT_FALSE(ui::loadSonarMap(bf, unit)) << unit;
    std::filesystem::remove_all(dir);
}

// loadArt / loadRewards: without generalbank.drm both return nullopt; loadArt without the font DTP 46 too (with a
// reason); loadRewards needs DTP 36 with all five lists (index 6, 5, 7, 4: 0x1C-byte records; 9: 0x18) non-empty.
TEST(Art, LoadArtAndRewardsRejectMissingData) {
    std::vector<uint8_t> rewards(0x50 + 4 * 0x1C + 0x18, 0);
    std::vector<std::pair<uint32_t, uint32_t>> lists;
    uint32_t at = 0x50;
    const uint32_t one = 1; // one record per list
    for (uint32_t index : {4u, 5u, 6u, 7u, 9u}) {
        std::memcpy(&rewards[8 * index], &one, 4);
        lists.push_back({8 * index + 4, at});
        at += index == 9 ? 0x18 : 0x1C;
    }
    auto missingList = lists;
    missingList.erase(missingList.begin() + 2); // list 6 (environment) unrelocated
    constexpr uint8_t kDtp = 7;
    const auto bank = [&](const std::vector<std::pair<uint32_t, uint32_t>>& ptrs) {
        return drm({{kDtp, relocs(ptrs, {}), rewards, 36}});
    };
    const auto dir = std::filesystem::temp_directory_path() / ("ou_hud_art_" + std::to_string(::getpid()));
    writeBigfile(dir / "none", {{"pc-w\\other.drm", {1}}});
    writeBigfile(dir / "full", {{"pc-w\\generalbank.drm", bank(lists)}});
    writeBigfile(dir / "short", {{"pc-w\\generalbank.drm", bank(missingList)}});
    std::string why;
    EXPECT_FALSE(ui::loadArt(cdc::BigfileSet(dir / "none"), &why));
    EXPECT_NE(why.find("generalbank"), std::string::npos) << why;
    why.clear();
    EXPECT_FALSE(ui::loadArt(cdc::BigfileSet(dir / "full"), &why)) << "no font DTP 46";
    EXPECT_FALSE(why.empty());
    EXPECT_FALSE(ui::loadRewards(cdc::BigfileSet(dir / "none")));
    const auto r = ui::loadRewards(cdc::BigfileSet(dir / "full"));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->trailers.size(), 1u);
    EXPECT_FALSE(ui::loadRewards(cdc::BigfileSet(dir / "short"))) << "an empty list";
    std::filesystem::remove_all(dir);
}
