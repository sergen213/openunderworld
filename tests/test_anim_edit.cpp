// Animation overrides reaching the game (anim/AnimOverrides.hpp): Lara's library, a running world's hot reload, the
// event graph's clip action. Skipped without OU_GAME_DIR.
#include "anim/AnimOverrides.hpp"
#include "game/EventGraph.hpp"
#include "app/game/PlayProject.hpp"
#include "game/ai/Enemy.hpp"
#include "game/Game.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>

#include <unistd.h>

using namespace ou;

namespace {
const char* gameDir() { return std::getenv("OU_GAME_DIR"); }
struct Guard { ~Guard() { anim::clearAnimOverrides(); } };

// An edit of the lara.drm clip `name`: every translation of the root segment shifted up by `lift`.
anim::ClipEdit liftedClip(const cdc::BigfileSet& bf, std::string_view name, float lift) {
    const auto drm = cdc::parseDrm(*bf.read("pc-w\\lara.drm"));
    for (const auto& e : anim::animList(drm))
        if (e.name == name)
            for (const auto& s : drm.sections)
                if (s.type == cdc::SectionType::Animation && s.id == e.animId) {
                    anim::ClipEdit c;
                    c.animId = e.animId, c.clip = anim::decodeClip(s.data);
                    auto& z = c.clip.tracks[0][anim::TransZ];
                    if (z.empty()) z.assign(c.clip.keyCount, 0.0f);
                    for (float& v : z) v += lift;
                    return c;
                }
    ADD_FAILURE() << name << " not in lara.drm";
    return {};
}
} // namespace

TEST(AnimEditReal, LaraLibraryReadsEditedAndAddedClips) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    Guard guard;
    const cdc::BigfileSet bf(gameDir());
    const auto plain = game::loadLaraAnims(bf, "lara", true);
    ASSERT_TRUE(plain.find("ng_idle"));
    auto edit = liftedClip(bf, "ng_idle", 10.0f);
    anim::ClipEdit added;
    added.animId = 30010, added.name = "ed_clip", added.clip = edit.clip;
    added.clip.keyCount = 9;
    for (auto& seg : added.clip.tracks)
        for (auto& ch : seg)
            if (!ch.empty()) ch.assign(9, ch[0]);
    anim::AnimOverrideSet set;
    set["lara"].clips = {edit, added};
    anim::setAnimOverrides(set);
    const auto lib = game::loadLaraAnims(bf, "lara", true);
    ASSERT_TRUE(lib.find("ng_idle"));
    EXPECT_EQ(lib.find("ng_idle")->tracks[0][anim::TransZ], edit.clip.tracks[0][anim::TransZ]);
    EXPECT_NE(lib.find("ng_idle")->tracks[0][anim::TransZ], plain.find("ng_idle")->tracks[0][anim::TransZ]);
    ASSERT_TRUE(lib.find("ed_clip"));
    EXPECT_EQ(lib.find("ed_clip")->keyCount, 9);
    EXPECT_EQ(lib.clips.size(), plain.clips.size() + 1);
    for (const auto& [name, clip] : plain.clips) // every other clip is the original
        if (name != "ng_idle") EXPECT_EQ(lib.clips.at(name), clip) << name;
    EXPECT_EQ(lib.patterns.size(), plain.patterns.size());
    anim::clearAnimOverrides();
    const auto back = game::loadLaraAnims(bf, "lara", true);
    EXPECT_EQ(back.clips, plain.clips);
}

// A running world re-reads the edit in place: pointers to library clips stay valid, Lara keeps playing, the added clip
// is playable by name (World::playLaraClip, the "Play Lara Clip" graph action).
TEST(AnimEditReal, RunningWorldReloadsAnimsMidClip) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    Guard guard;
    const cdc::BigfileSet bf(gameDir());
    game::World w(game::UnitLoader([&bf](const std::string& n) { return game::loadUnitData(bf, n); }), "l4_ballcourt", game::loadLaraAnims(bf),
                  game::Spawn{{-20066, 14150, 3540}, 0});
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    for (int i = 0; i < 30; ++i) w.tick({});
    const anim::Clip* idle = w.anims().find("ng_idle");
    ASSERT_NE(idle, nullptr);
    const anim::Clip before = *idle;
    auto edit = liftedClip(bf, "ng_idle", 25.0f);
    edit.clip.keyCount = 4; // shorter than the original: Lara is mid-clip past its end
    for (auto& seg : edit.clip.tracks)
        for (auto& ch : seg)
            if (!ch.empty()) ch.resize(4);
    anim::ClipEdit added = edit;
    added.animId = 30011, added.name = "ed_clip";
    anim::AnimOverrideSet set;
    set["lara"].clips = {edit, added};
    anim::setAnimOverrides(set);
    ASSERT_TRUE(w.reloadAnims());
    EXPECT_EQ(w.anims().find("ng_idle"), idle) << "the clip keeps its address (controllers point at it)";
    EXPECT_EQ(w.anims().find("ng_idle")->keyCount, 4);
    ASSERT_NE(w.anims().find("ed_clip"), nullptr);
    for (int i = 0; i < 120; ++i) w.tick({});
    EXPECT_TRUE(std::isfinite(w.player().state().pos.z));
    EXPECT_TRUE(w.playLaraClip("ed_clip"));
    EXPECT_EQ(w.player().state().state, game::State::Melee);
    for (int i = 0; i < 120; ++i) w.tick({});
    EXPECT_EQ(w.player().state().state, game::State::Idle) << "the clip ended, Lara stands";
    EXPECT_FALSE(w.playLaraClip("no_such_clip"));
    // a reloaded world (PIE Stop) reads the overrides too, and clearing them restores the original
    anim::clearAnimOverrides();
    ASSERT_TRUE(w.reloadAnims());
    EXPECT_EQ(w.anims().find("ng_idle")->keyCount, before.keyCount);
    EXPECT_EQ(*w.anims().find("ng_idle"), before);
}

TEST(AnimEditReal, ReloadedWorldPicksUpOverridesPublishedSinceItLoaded) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    Guard guard;
    const cdc::BigfileSet bf(gameDir());
    game::World w(game::UnitLoader([&bf](const std::string& n) { return game::loadUnitData(bf, n); }), "l4_ballcourt", game::loadLaraAnims(bf),
                  game::Spawn{{-20066, 14150, 3540}, 0});
    w.script().setBigfile(&bf);
    w.enemies().setBigfile(&bf);
    anim::AnimOverrideSet set;
    set["lara"].clips = {liftedClip(bf, "ng_idle", 7.0f)};
    anim::setAnimOverrides(set);
    const auto fresh = w.reloaded("l4_ballcourt", game::Spawn{{-20066, 14150, 3540}, 0});
    EXPECT_NE(*fresh->anims().find("ng_idle"), *w.anims().find("ng_idle"));
    EXPECT_EQ(fresh->anims().find("ng_idle")->tracks[0][anim::TransZ], set["lara"].clips[0].clip.tracks[0][anim::TransZ]);
}

TEST(AnimEditReal, GraphPlaysLaraClips) {
    const auto* spec = game::graph::nodeSpec("action.laraClip");
    ASSERT_NE(spec, nullptr);
    EXPECT_EQ(spec->category, game::graph::Category::Action);
    const auto n = game::graph::makeNode(1, "action.laraClip");
    EXPECT_EQ(n.params["clip"], "");
}

// Enemies load their clips from their own object DRM: the same edit reaches them through the same read.
TEST(AnimEditReal, EnemyTypeReadsEditedClip) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    Guard guard;
    const cdc::BigfileSet bf(gameDir());
    const auto plain = game::ai::loadEnemyType(bf, "cat_panther");
    const std::string idle = plain->roles[size_t(game::ai::Role::Idle)];
    ASSERT_FALSE(idle.empty());
    const auto drm = cdc::parseDrm(*bf.read("pc-w\\cat_panther.drm"));
    anim::ClipEdit e;
    for (const auto& a : anim::animList(drm))
        if (a.name == idle)
            for (const auto& s : drm.sections)
                if (s.type == cdc::SectionType::Animation && s.id == a.animId) e.animId = a.animId, e.clip = anim::decodeClip(s.data);
    ASSERT_NE(e.animId, 0u);
    e.clip.timePerKey = uint16_t(e.clip.timePerKey * 2); // a slow-motion idle
    anim::AnimOverrideSet set;
    set["cat_panther"].clips = {e};
    anim::setAnimOverrides(set);
    const auto edited = game::ai::loadEnemyType(bf, "cat_panther");
    EXPECT_EQ(edited->clips.at(idle).timePerKey, e.clip.timePerKey);
    EXPECT_NE(edited->clips.at(idle).timePerKey, plain->clips.at(idle).timePerKey);
    for (const auto& [name, clip] : plain->clips)
        if (name != idle) EXPECT_EQ(edited->clips.at(name), clip) << name;
}

// `ou-game --project`: DIR/anim/<object>.json is published before the first World and is part of the project id.
TEST(AnimEditProject, PlayProjectPublishesAnimOverrides) {
    namespace fs = std::filesystem;
    Guard guard;
    const fs::path dir = fs::temp_directory_path() / ("ou_anim_project_" + std::to_string(::getpid()));
    fs::create_directories(dir / "animations");
    fs::create_directories(dir / "levels");
    { std::ofstream(dir / "project.json") << R"({"schema":"ou-editor-project","name":"t"})"; }
    anim::ObjectAnimEdits e;
    anim::PatternEdit p;
    p.index = 0;
    e.patterns.push_back(p);
    { std::ofstream(dir / "animations" / "lara.json") << anim::writeObjectAnimEdits("lara", e); }
    const char* g = gameDir();
    if (!g) { fs::remove_all(dir); GTEST_SKIP() << "OU_GAME_DIR not set"; }
    const cdc::BigfileSet bf(g);
    const auto a = app::loadPlayProject(dir, bf);
    EXPECT_EQ(a.animObjects, 1u);
    ASSERT_NE(anim::animOverrides(), nullptr);
    EXPECT_TRUE(anim::animOverrides()->contains("lara"));
    e.patterns[0].pattern.rate = 2;
    { std::ofstream(dir / "animations" / "lara.json") << anim::writeObjectAnimEdits("lara", e); }
    EXPECT_NE(app::loadPlayProject(dir, bf).id, a.id);
    { std::ofstream(dir / "animations" / "broken.json") << "{"; }
    anim::clearAnimOverrides();
    EXPECT_THROW(app::loadPlayProject(dir, bf), std::runtime_error);
    EXPECT_EQ(anim::animOverrides(), nullptr) << "a malformed document publishes nothing";
    fs::remove_all(dir);
}
