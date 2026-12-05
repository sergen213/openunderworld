// Animation overrides (anim/AnimOverrides.hpp): clip encoding, JSON, DRM patching, the read filter. The real-data cases
// need OU_GAME_DIR and skip without it.
#include "anim/AnimOverrides.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <cstring>

using namespace ou;

namespace {
anim::Clip syntheticClip() {
    anim::Clip c;
    c.id = 7, c.keyCount = 4, c.timePerKey = 100;
    c.alignPos = {1, 2, 3}, c.alignRot = {0.25f, 0.5f, 0.75f};
    c.tracks.resize(3);
    c.tracks[0][anim::RotX] = {0.0f, 0.5f, 1.0f, 1.5f};
    c.tracks[0][anim::RotZ] = {0.25f, 0.25f, 0.25f, 0.25f}; // constant
    c.tracks[2][anim::TransZ] = {10, 9, 8, 7};
    return c;
}

const char* gameDir() { return std::getenv("OU_GAME_DIR"); }

std::optional<cdc::Drm> readDrm(const cdc::BigfileSet& big, const char* path) {
    auto b = big.read(path);
    if (!b) return std::nullopt;
    return cdc::parseDrm(std::move(*b));
}
const cdc::Section* animSection(const cdc::Drm& d, uint32_t id) {
    for (const auto& s : d.sections)
        if (s.type == cdc::SectionType::Animation && s.id == id) return &s;
    return nullptr;
}
struct Guard { ~Guard() { anim::clearAnimOverrides(); } };
} // namespace

TEST(AnimOverrides, ClipEncodesAndDecodesBack) {
    const auto c = syntheticClip();
    const auto d = anim::encodeClip(c);
    const auto back = anim::decodeClip(d);
    EXPECT_EQ(back, c);
}

TEST(AnimOverrides, InvalidClipsAreRefused) {
    auto c = syntheticClip();
    c.tracks[0][anim::RotX].pop_back();
    EXPECT_THROW(anim::encodeClip(c), cdc::FormatError); // a track shorter than keyCount
    c = syntheticClip();
    c.keyCount = 0;
    EXPECT_THROW(anim::encodeClip(c), cdc::FormatError);
    c = syntheticClip();
    c.tracks[2][anim::TransZ][1] = std::nanf("");
    EXPECT_THROW(anim::encodeClip(c), cdc::FormatError);
}

TEST(AnimOverrides, JsonRoundTripIsExact) {
    anim::ObjectAnimEdits e;
    anim::ClipEdit ce;
    ce.animId = 7, ce.name = "my_clip", ce.clip = syntheticClip();
    ce.commands = std::vector<anim::ClipCommand>{anim::ClipCommand::make(12, 0x21), anim::ClipCommand::make(30, 0x05)};
    e.clips.push_back(ce);
    anim::PatternEdit pe;
    pe.index = 3, pe.pattern.anims = {2, 9}, pe.pattern.rate = 1.5f, pe.pattern.mode = 2, pe.pattern.blend = 4, pe.pattern.start = 1;
    pe.pattern.nextBlend = 0xFF, pe.pattern.mirror = true, pe.pattern.blendType = 3, pe.pattern.window = 2;
    e.patterns.push_back(pe);
    const std::string text = anim::writeObjectAnimEdits("lara", e);
    std::string object;
    const auto back = anim::readObjectAnimEdits(text, &object);
    EXPECT_EQ(object, "lara");
    EXPECT_EQ(back, e);
    EXPECT_THROW(anim::readObjectAnimEdits("{\"format\":\"ou-anim-overrides\",\"version\":99}"), cdc::FormatError);
    EXPECT_THROW(anim::readObjectAnimEdits("{"), cdc::FormatError);
}

// Every one of Lara's 1744 clips survives decode -> encode (header kept from the original) -> decode, and the extra
// channels after the bones' own are carried over.
TEST(AnimOverridesReal, EveryLaraClipReencodesExactly) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet big(gameDir());
    const auto drm = readDrm(big, "pc-w\\lara.drm");
    ASSERT_TRUE(drm);
    size_t n = 0;
    for (const auto& s : drm->sections) {
        if (s.type != cdc::SectionType::Animation) continue;
        const auto c = anim::decodeClip(s.data);
        const auto enc = anim::encodeClip(c, s.data);
        ASSERT_EQ(anim::decodeClip(enc), c) << "clip " << s.id;
        // header bytes the Clip does not model are identical; so is the extra-channel tail
        ASSERT_TRUE(std::equal(s.data.begin(), s.data.begin() + 0x3C, enc.begin())) << s.id;
        const size_t ot = 0x3C + *reinterpret_cast<const uint32_t*>(s.data.data() + 0x3C), et = 0x3C + *reinterpret_cast<const uint32_t*>(enc.data() + 0x3C);
        ASSERT_TRUE(std::equal(s.data.begin() + std::ptrdiff_t(ot), s.data.end(), enc.begin() + std::ptrdiff_t(et), enc.end())) << s.id;
        ++n;
    }
    EXPECT_GT(n, 1000u);
}

TEST(AnimOverridesReal, NoSetMeansUntouchedBytes) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    anim::clearAnimOverrides();
    const cdc::BigfileSet big(gameDir());
    const auto plain = big.read("pc-w\\lara.drm");
    ASSERT_TRUE(plain);
    {
        Guard g;
        anim::AnimOverrideSet set; // an edit for another object leaves lara.drm alone
        anim::ObjectAnimEdits e;
        e.patterns.push_back({0, {}});
        set["motorcycle"] = e;
        anim::setAnimOverrides(set);
        EXPECT_EQ(*big.read("pc-w\\lara.drm"), *plain);
    }
    EXPECT_EQ(*big.read("pc-w\\lara.drm"), *plain);
}

// A replaced clip, an added clip with commands, an edited and an appended pattern: everything else is untouched.
TEST(AnimOverridesReal, PatchesClipsListPatternsAndCommands) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    Guard guard;
    const cdc::BigfileSet big(gameDir());
    const auto orig = readDrm(big, "pc-w\\lara.drm");
    ASSERT_TRUE(orig);
    const auto list = anim::animList(*orig);
    const auto pats = anim::animPatterns(*orig);
    ASSERT_GT(list.size(), 100u);
    ASSERT_GT(pats.size(), 50u);

    const uint32_t editId = list[5].animId;
    const auto* editSec = animSection(*orig, editId);
    ASSERT_NE(editSec, nullptr);
    auto edited = anim::decodeClip(editSec->data);
    for (auto& seg : edited.tracks)
        for (auto& ch : seg) std::ranges::fill(ch, ch.empty() ? 0.0f : ch[0]);
    edited.tracks[1][anim::RotX].assign(edited.keyCount, 0.75f);

    anim::ClipEdit replaced;
    replaced.animId = editId, replaced.clip = edited;
    anim::ClipEdit added;
    added.animId = 30001, added.name = "ed_test_clip", added.clip = edited;
    added.clip.keyCount = 6, added.clip.timePerKey = 50;
    for (auto& seg : added.clip.tracks)
        for (auto& ch : seg)
            if (!ch.empty()) ch.assign(6, ch[0]);
    added.commands = std::vector<anim::ClipCommand>{anim::ClipCommand::make(2, 0x33)};
    anim::ClipEdit dup = added; // same name: refused
    dup.animId = 30002;
    anim::PatternEdit editedPat, appended, gap;
    editedPat.index = 7, editedPat.pattern = pats[7], editedPat.pattern.rate = 2.0f, editedPat.pattern.blend = 9;
    editedPat.pattern.anims = {uint16_t(list.size())}; // the added clip (list index = original count)
    appended.index = uint32_t(pats.size()), appended.pattern.anims = {3, uint16_t(list.size())}, appended.pattern.mode = 2, appended.pattern.rate = 0.5f;
    gap.index = uint32_t(pats.size() + 5);

    anim::AnimOverrideSet set;
    set["lara"].clips = {replaced, added, dup};
    set["lara"].patterns = {editedPat, appended, gap};
    anim::setAnimOverrides(set);

    const auto patched = readDrm(big, "pc-w\\lara.drm");
    ASSERT_TRUE(patched);
    const auto warnings = anim::animOverrideWarnings();
    ASSERT_TRUE(warnings.contains("lara"));
    EXPECT_EQ(warnings.at("lara").size(), 2u) << "duplicate name and the pattern gap"; // each skipped edit says why

    // the clip
    const auto* ps = animSection(*patched, editId);
    ASSERT_NE(ps, nullptr);
    EXPECT_EQ(anim::decodeClip(ps->data), [&] { auto c = edited; c.id = editId; return c; }());
    // every other clip is byte for byte as before
    size_t same = 0;
    for (const auto& s : orig->sections) {
        if (s.type != cdc::SectionType::Animation || s.id == editId) continue;
        const auto* o = animSection(*patched, s.id);
        ASSERT_NE(o, nullptr);
        ASSERT_TRUE(std::equal(s.data.begin(), s.data.end(), o->data.begin(), o->data.end())) << s.id;
        ++same;
    }
    EXPECT_GT(same, 1000u);
    // the list: the original entries, then the added clip
    const auto plist = anim::animList(*patched);
    ASSERT_EQ(plist.size(), list.size() + 1);
    for (size_t i = 0; i < list.size(); ++i) {
        EXPECT_EQ(plist[i].animId, list[i].animId);
        EXPECT_EQ(plist[i].name, list[i].name);
    }
    EXPECT_EQ(plist.back().name, "ed_test_clip");
    EXPECT_EQ(plist.back().animId, 30001u);
    const auto* as = animSection(*patched, 30001);
    ASSERT_NE(as, nullptr);
    EXPECT_EQ(anim::decodeClip(as->data).keyCount, 6);
    EXPECT_EQ(anim::decodeClip(as->data).timePerKey, 50);
    // the patterns
    const auto ppats = anim::animPatterns(*patched);
    ASSERT_EQ(ppats.size(), pats.size() + 1);
    for (size_t i = 0; i < pats.size(); ++i)
        if (i != 7) EXPECT_EQ(ppats[i], pats[i]) << i;
    EXPECT_EQ(ppats[7].anims, editedPat.pattern.anims);
    EXPECT_FLOAT_EQ(ppats[7].rate, 2.0f);
    EXPECT_EQ(ppats[7].blend, 9);
    EXPECT_EQ(ppats[7].mode, pats[7].mode); // unedited fields come from the original
    EXPECT_EQ(ppats.back().anims, appended.pattern.anims);
    EXPECT_EQ(ppats.back().mode, 2);
    EXPECT_FLOAT_EQ(ppats.back().rate, 0.5f);
    // the added clip's command record sits in a new event DTP the list entry names
    const auto* obj = [&] {
        for (const auto& s : patched->sections)
            if (s.type == cdc::SectionType::Object) {
                const uint32_t id = *reinterpret_cast<const uint32_t*>(s.data.data());
                for (const auto& d : patched->sections)
                    if (d.type == cdc::SectionType::DtpData && d.id == id) return &d;
            }
        return static_cast<const cdc::Section*>(nullptr);
    }();
    ASSERT_NE(obj, nullptr);
    const uint32_t at = *cdc::internalPointer(*obj, 0x58) + 12 * uint32_t(list.size());
    const uint32_t ev = *reinterpret_cast<const uint32_t*>(obj->data.data() + at + 4);
    ASSERT_NE(ev, 0u);
    const cdc::Section* evs = nullptr;
    for (const auto& s : patched->sections)
        if (s.type == cdc::SectionType::DtpData && s.id == ev) evs = &s;
    ASSERT_NE(evs, nullptr);
    uint16_t info = 0, frame = 0;
    std::memcpy(&info, evs->data.data() + 4, 2), std::memcpy(&frame, evs->data.data() + 6, 2);
    EXPECT_EQ(info & 3, 2);
    EXPECT_EQ(frame, 2);
    EXPECT_EQ(evs->data[4 + 8], 0x33);
}

// Command edits on a clip that already has an event list: other records and the list's pointers survive.
TEST(AnimOverridesReal, CommandEditsKeepOtherEventRecords) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    Guard guard;
    const cdc::BigfileSet big(gameDir());
    const auto orig = readDrm(big, "pc-w\\lara.drm");
    ASSERT_TRUE(orig);
    const auto list = anim::animList(*orig);
    // an object DTP list entry whose event list has a relocation (an effect record)
    const cdc::Section* obj = nullptr;
    for (const auto& s : orig->sections)
        if (s.type == cdc::SectionType::Object) {
            const uint32_t id = *reinterpret_cast<const uint32_t*>(s.data.data());
            for (const auto& d : orig->sections)
                if (d.type == cdc::SectionType::DtpData && d.id == id) obj = &d;
        }
    ASSERT_NE(obj, nullptr);
    const uint32_t lo = *cdc::internalPointer(*obj, 0x58);
    size_t pick = SIZE_MAX;
    const cdc::Section* evOrig = nullptr;
    for (size_t i = 0; i < list.size() && pick == SIZE_MAX; ++i) {
        const uint32_t ev = *reinterpret_cast<const uint32_t*>(obj->data.data() + lo + 12 * i + 4);
        for (const auto& s : orig->sections)
            if (s.type == cdc::SectionType::DtpData && s.id == ev && ev && s.relocations.size() > 20 + 8 * 4) pick = i, evOrig = &s;
    }
    ASSERT_NE(pick, SIZE_MAX);
    anim::ClipEdit e;
    e.animId = list[pick].animId;
    e.clip = anim::decodeClip(animSection(*orig, e.animId)->data);
    e.commands = std::vector<anim::ClipCommand>{anim::ClipCommand::make(1, 0x41), anim::ClipCommand::make(9, 0x42)};
    anim::AnimOverrideSet set;
    set["lara"].clips = {e};
    anim::setAnimOverrides(set);
    const auto patched = readDrm(big, "pc-w\\lara.drm");
    ASSERT_TRUE(patched);
    EXPECT_TRUE(anim::animOverrideWarnings().at("lara").empty());
    const cdc::Section* evNew = nullptr;
    for (const auto& s : patched->sections)
        if (s.type == cdc::SectionType::DtpData && s.id == evOrig->id) evNew = &s;
    ASSERT_NE(evNew, nullptr);
    // walk both: the non-command records are the same bytes in the same order; the commands are the two new ones
    auto records = [](const cdc::Section& s, bool commands) {
        std::vector<std::vector<uint8_t>> out;
        for (size_t at = 4; at + 8 <= s.data.size();) {
            uint16_t info;
            std::memcpy(&info, s.data.data() + at, 2);
            if (info == 0xFFFF) break;
            const size_t len = 8 + size_t(info >> 12) * 4;
            if (((info & 3) == 2) == commands) out.emplace_back(s.data.begin() + std::ptrdiff_t(at), s.data.begin() + std::ptrdiff_t(at + len));
            at += len;
        }
        return out;
    };
    // pointer words inside the records hold a sentinel, so the bytes compare equal while the relocations move with them
    EXPECT_EQ(records(*evNew, false), records(*evOrig, false));
    const auto cmds = records(*evNew, true);
    ASSERT_EQ(cmds.size(), 2u);
    EXPECT_EQ(cmds[0][8], 0x41);
    EXPECT_EQ(cmds[1][8], 0x42);
    // every relocation target of the new section lies inside it
    uint32_t count = 0;
    std::memcpy(&count, evNew->relocations.data(), 4);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t off, target;
        std::memcpy(&off, evNew->relocations.data() + 20 + 8 * i, 4), std::memcpy(&target, evNew->relocations.data() + 24 + 8 * i, 4);
        EXPECT_LT(off, evNew->data.size());
        EXPECT_LE(target, evNew->data.size());
    }
    EXPECT_EQ(count, [&] { uint32_t c; std::memcpy(&c, evOrig->relocations.data(), 4); return c; }());
}
