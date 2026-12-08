#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>

#include <cstdio>
#include <unistd.h>

#include <gtest/gtest.h>

#include "cdc/Cdc.hpp"
#include "locale/Locale.hpp"
#include "video/Movie.hpp"

using namespace ou::locale;
using ou::cdc::FormatError;

namespace {

void put32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
}
void set32(std::vector<uint8_t>& b, size_t o, uint32_t v) { std::memcpy(b.data() + o, &v, 4); }
void putStr(std::vector<uint8_t>& b, std::string_view s) { b.insert(b.end(), s.begin(), s.end()); }

std::vector<uint8_t> table(uint32_t lang, const std::vector<std::optional<std::string>>& strings) {
    std::vector<uint8_t> b;
    put32(b, lang);
    put32(b, uint32_t(strings.size()));
    b.resize(8 + 4 * strings.size());
    for (size_t i = 0; i < strings.size(); ++i) {
        if (!strings[i]) continue;
        set32(b, 8 + 4 * i, uint32_t(b.size()));
        putStr(b, *strings[i]);
        b.push_back(0);
    }
    return b;
}

// RFC 3629: no overlongs, surrogates or code points above U+10FFFF.
bool strictUtf8(std::string_view s) {
    for (size_t i = 0; i < s.size();) {
        const uint8_t c = uint8_t(s[i]);
        int n;
        uint32_t cp;
        if (c < 0x80) n = 0, cp = c;
        else if ((c & 0xE0) == 0xC0) n = 1, cp = c & 0x1F;
        else if ((c & 0xF0) == 0xE0) n = 2, cp = c & 0x0F;
        else if ((c & 0xF8) == 0xF0) n = 3, cp = c & 0x07;
        else return false;
        if (i + n >= s.size() + (n == 0)) return false;
        for (int k = 1; k <= n; ++k) {
            if ((uint8_t(s[i + k]) & 0xC0) != 0x80) return false;
            cp = cp << 6 | (uint8_t(s[i + k]) & 0x3F);
        }
        static constexpr uint32_t kMin[] = {0, 0x80, 0x800, 0x10000};
        if (cp < kMin[n] || (cp >= 0xD800 && cp < 0xE000) || cp > 0x10FFFF) return false;
        i += n + 1;
    }
    return true;
}

const char* gameDir() { return std::getenv("OU_GAME_DIR"); }

} // namespace

TEST(Strings, DecodesSyntheticTableWithExeSemantics) {
    const Strings s(table(3, {std::nullopt, "Complete", "Gr\xC3\xBC\xC3\x9F" "e", "\xC0\x80", ""}));
    EXPECT_EQ(s.size(), 5u);
    EXPECT_EQ(s.headerLanguage(), 3u);
    EXPECT_EQ(s.get(0), "");
    EXPECT_EQ(s.get(1), "Complete");
    EXPECT_EQ(s.get(2), "Gr\xC3\xBC\xC3\x9F" "e");
    EXPECT_EQ(s.get(3), "Invalid UTF8 encoding");
    EXPECT_EQ(s.get(4), "");
    EXPECT_EQ(s.get(5), "ERROR OUT OF TABLE RANGE");
    EXPECT_EQ(s.get(-1), "ERROR OUT OF TABLE RANGE");
    EXPECT_FALSE(s.valid(0));
    EXPECT_TRUE(s.valid(2));
    EXPECT_FALSE(s.valid(3));
}

TEST(Strings, RejectsTruncation) {
    EXPECT_THROW(Strings(std::vector<uint8_t>{0, 0, 0, 0, 1, 0}), FormatError); // header
    auto b = table(0, {"abc", "de"});
    EXPECT_THROW(Strings(std::vector<uint8_t>(b.begin(), b.begin() + 12)), FormatError); // offset table
    EXPECT_THROW(Strings(std::vector<uint8_t>(b.begin(), b.end() - 1)), FormatError);    // last NUL missing
    auto past = b;
    set32(past, 12, uint32_t(past.size()));
    EXPECT_THROW(Strings(std::move(past)), FormatError); // offset at end of file
    auto huge = b;
    set32(huge, 4, 0x40000000);
    EXPECT_THROW(Strings(std::move(huge)), FormatError);
    EXPECT_NO_THROW(Strings(std::move(b)));
}

TEST(Strings, EncodeLocalsLayoutAndRoundTrip) {
    const std::vector<std::optional<std::string>> in{std::nullopt, "Complete", "", std::nullopt, "Termin\xC3\xA9"};
    const auto bytes = encodeLocals(3, in);
    // Table directly followed by the strings in id order; offset 0 = absent (an empty string still gets an offset).
    ASSERT_EQ(bytes.size(), 8u + 4 * 5 + 9 + 1 + 9);
    uint32_t off[5];
    std::memcpy(off, bytes.data() + 8, sizeof off);
    EXPECT_EQ(off[0], 0u);
    EXPECT_EQ(off[1], 28u);
    EXPECT_EQ(off[2], 37u);
    EXPECT_EQ(off[3], 0u);
    EXPECT_EQ(off[4], 38u);
    const Strings s{std::vector<uint8_t>(bytes)};
    EXPECT_EQ(s.headerLanguage(), 3u);
    EXPECT_EQ(s.get(1), "Complete");
    EXPECT_FALSE(s.raw(0));
    EXPECT_EQ(s.raw(2), "");
    EXPECT_FALSE(s.raw(5));
    std::vector<std::optional<std::string>> back;
    for (int i = 0; i < int(s.size()); ++i) back.emplace_back(s.raw(i) ? std::optional<std::string>(*s.raw(i)) : std::nullopt);
    EXPECT_EQ(encodeLocals(s.headerLanguage(), back), bytes);
    EXPECT_THROW(encodeLocals(0, std::vector<std::optional<std::string>>{std::string("a\0b", 3)}), FormatError);
}

TEST(Strings, ExeUtf8Check) {
    EXPECT_TRUE(exeUtf8Valid("plain"));
    EXPECT_TRUE(exeUtf8Valid("\xC3\xA9\xE2\x80\xA6\xF0\x9F\x98\x80"));
    EXPECT_FALSE(exeUtf8Valid("\xC3"));         // truncated sequence
    EXPECT_FALSE(exeUtf8Valid("\xE2\x80" "a")); // continuation without top bit
    EXPECT_FALSE(exeUtf8Valid("\xC1\xBF"));     // forbidden lead
    EXPECT_FALSE(exeUtf8Valid("\xF5\x80\x80\x80"));
    EXPECT_FALSE(exeUtf8Valid("\x80"));          // stray continuation
    EXPECT_TRUE(exeUtf8Valid("\xC3\xC3"));       // the exe only tests the top bit of continuations
}

TEST(Language, ParsesCodesNamesAndIndices) {
    EXPECT_EQ(parseLanguage("en"), Language::English);
    EXPECT_EQ(parseLanguage("german"), Language::German);
    EXPECT_EQ(parseLanguage("lang_dutch"), Language::Dutch);
    EXPECT_EQ(parseLanguage("3"), Language::Italian);
    EXPECT_FALSE(parseLanguage("13"));
    EXPECT_FALSE(parseLanguage("klingon"));
    EXPECT_EQ(specMask(Language::Dutch), 1u << 11);
    EXPECT_EQ(languageName(Language::Portuguese), "lang_portugese"); // the exe's spelling
}

TEST(MovieSchema, ParsesTimedCuesPerLanguage) {
    const std::string sch = "Version 1\r\nTextEntry\r\nline0\r\n"
                            "lang_english 2008-08-25 10:59:38 \"A\\(1.5)B\\nC\\(3)D \\\"q\\\"\"\r\n"
                            "LANG_FRENCH 2008 \"X\"\r\n";
    const auto en = parseMovieSchema(sch, Language::English);
    ASSERT_EQ(en.size(), 3u);
    EXPECT_EQ(en[0].start, 0);
    EXPECT_EQ(en[0].text, "A");
    EXPECT_DOUBLE_EQ(en[1].start, 1.5);
    EXPECT_EQ(en[1].text, "B\nC");
    EXPECT_EQ(en[2].start, 3);
    EXPECT_EQ(en[2].text, "D \"q\"");
    const auto fr = parseMovieSchema(sch, Language::French); // key match is case-insensitive
    ASSERT_EQ(fr.size(), 1u);
    EXPECT_EQ(fr[0].text, "X");
    EXPECT_TRUE(parseMovieSchema(sch, Language::German).empty());
}

// TEXT.md "Validation": the .sch reader is lenient like 0x4A0720 MovieSubtitles_Load / 0x4A0910 MovieSubtitle_Update and never throws. Lines without a quote
// pair are skipped (the next matching line is used); a bad or unclosed time marker reads as 0 / the rest of the text;
// a trailing backslash is kept; empty input gives no cues.
TEST(MovieSchema, MalformedLinesAreSkippedNotFatal) {
    const std::string sch = "lang_english no quote here\r\n"
                            "LANG_ENGLISH \"only one quote\r\n"
                            "lang_english \"A\\(x)B\\(2.5\"\r\n"
                            "lang_french \"C\\\"\r\n"
                            "lang_german \"\"\r\n"
                            "lang_italian \"\\(";
    const auto en = parseMovieSchema(sch, Language::English);
    ASSERT_EQ(en.size(), 2u);
    EXPECT_EQ(en[0].text, "A");
    EXPECT_EQ(en[1].text, "B");
    EXPECT_EQ(en[1].start, 0) << "\\(x) is not a number: 0";
    const auto fr = parseMovieSchema(sch, Language::French);
    ASSERT_EQ(fr.size(), 1u);
    EXPECT_EQ(fr[0].text, "C\\");
    EXPECT_TRUE(parseMovieSchema(sch, Language::German).empty());
    EXPECT_TRUE(parseMovieSchema(sch, Language::Italian).empty()) << "one quote and an unclosed marker";
    EXPECT_TRUE(parseMovieSchema("", Language::English).empty());
    EXPECT_TRUE(parseMovieSchema("\n\n\"", Language::English).empty());
}

TEST(Subtitles, TickerScrollsLikeTheExe) {
    MovieSubtitles m({{0, "A"}, {1, "B\nC"}});
    m.update(0, 0);
    EXPECT_EQ(m.ticker().top(), "");
    EXPECT_EQ(m.ticker().bottom(), "A");
    m.update(0.5, 10);
    EXPECT_EQ(m.ticker().bottom(), "A");
    m.update(1.0, 1);
    EXPECT_EQ(m.ticker().top(), "B");
    EXPECT_EQ(m.ticker().bottom(), "C");
    m.update(2.0, 90); // 90 ticks: bottom line moves up
    EXPECT_EQ(m.ticker().top(), "C");
    EXPECT_EQ(m.ticker().bottom(), "");
    m.update(3.0, 90);
    EXPECT_EQ(m.ticker().top(), "");
}

TEST(Subtitles, CineLinesDropSpeaker) {
    EXPECT_EQ(cineSubtitleLines("Lara: Hello\n\nAmanda: Hi: there"), (std::vector<std::string>{"Hello", "Hi: there"}));
    EXPECT_EQ(cineSubtitleLines("Odd: "), (std::vector<std::string>{"Odd: "}));
}

TEST(Subtitles, CineBlobHasEveryLanguage) {
    std::vector<CineSubtitle> out;
    appendCineSubtitles(" 0\rLara: Hello\r1\rBonjour\r", 7, out);
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0].frame, 7);
    EXPECT_EQ(out[0].language, 0);
    EXPECT_EQ(out[0].text, "Lara: Hello");
    EXPECT_EQ(out[1].language, 1);
    EXPECT_EQ(out[1].text, "Bonjour");
    out.clear();
    appendCineSubtitles("0\r" + std::string(300, 'x') + "\r", 0, out); // cut at 255 bytes
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].text.size(), 255u);
}

// ---- Real data (skipped without OU_GAME_DIR) -------------------------------------------

TEST(LocaleRealData, AllLocalsBinVariantsDecode) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    struct Want { Language lang; uint32_t header; const char* first; };
    const Want want[] = {{Language::English, 0, "Complete"}, {Language::French, 1, "Termin\xC3\xA9"},
                         {Language::German, 3, "Erledigt"},  {Language::Italian, 2, "Completato"},
                         {Language::Spanish, 4, "Finalizado"}, {Language::Dutch, 5, "Voltooid"}};
    for (const Want& w : want) {
        SCOPED_TRACE(std::string(languageName(w.lang)));
        const auto s = loadStrings(gameDir(), w.lang);
        ASSERT_TRUE(s);
        EXPECT_EQ(s->size(), 5136u);
        EXPECT_EQ(s->headerLanguage(), w.header);
        EXPECT_EQ(s->get(1), w.first);
        size_t nonEmpty = 0;
        for (size_t i = 0; i < s->size(); ++i) {
            const std::string_view t = s->get(int(i));
            nonEmpty += !t.empty();
            EXPECT_TRUE(strictUtf8(t)) << "string " << i;
            EXPECT_NE(t, "Invalid UTF8 encoding") << "string " << i;
        }
        EXPECT_EQ(nonEmpty, 1448u); // 3688 offsets are 0 in every variant
    }
}

// Every locals.bin record (6 languages in bigfile.000, 6 in patch.000) rebuilt from its strings is byte-identical.
TEST(LocaleRealData, LocalsBinRoundTrip) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    size_t files = 0, identical = 0, strings = 0;
    for (const char* archive : {"bigfile.000", "patch.000"}) {
        const auto path = std::filesystem::path(gameDir()) / archive;
        if (!std::filesystem::exists(path)) continue;
        const ou::cdc::Bigfile bf(path);
        for (const auto& rec : bf.find(ou::cdc::pathHash("pc-w\\local\\locals.bin"))) {
            auto bytes = bf.read(rec);
            const Strings s{std::vector<uint8_t>(bytes)};
            std::vector<std::optional<std::string>> table;
            for (int i = 0; i < int(s.size()); ++i) {
                const auto r = s.raw(i);
                table.emplace_back(r ? std::optional<std::string>(*r) : std::nullopt);
                strings += r.has_value();
            }
            ++files;
            const bool same = encodeLocals(s.headerLanguage(), table) == bytes;
            identical += same;
            EXPECT_TRUE(same) << archive << " specMask " << std::hex << rec.specMask;
        }
    }
    std::printf("[ round trip ] locals.bin: %zu files, %zu identical, %zu strings\n", files, identical, strings);
    EXPECT_EQ(files, 12u); // CONTAINERS.md §5: six languages in bigfile.000, six updated copies in patch.000
}

TEST(LocaleRealData, PrevontrMovieSubtitles) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto sch = ou::cdc::BigfileSet(gameDir()).read(movieSchemaPath("prevontr"));
    ASSERT_TRUE(sch);
    const std::string_view text(reinterpret_cast<const char*>(sch->data()), sch->size());
    const auto en = parseMovieSchema(text, Language::English);
    ASSERT_EQ(en.size(), 21u); // text before the first marker + 20 "\(t)" markers
    EXPECT_EQ(en[0].start, 0);
    EXPECT_EQ(en[0].text, "You never have to be cold, my Lara, if you don't want to be.");
    EXPECT_DOUBLE_EQ(en[1].start, 6);
    EXPECT_EQ(en.back().text, "AVALON! She's not dead!");
    for (int l = 0; l < kLanguageCount; ++l) {
        const Language lang = Language(l);
        const bool present = lang != Language::Japanese && lang != Language::Portuguese && lang != Language::UkEnglish;
        EXPECT_EQ(!parseMovieSchema(text, lang).empty(), present) << languageName(lang);
    }
}

// VIDEO.md "Validation": video::Movie throws std::runtime_error (ou-game logs it and plays nothing) for a missing file,
// an empty file, a truncated Bink header and bytes no demuxer accepts as video.
TEST(Video, RejectsMissingAndCorruptFiles) {
    const auto dir = std::filesystem::temp_directory_path() / ("ou_video_corrupt_" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    const auto write = [&](const char* name, const std::vector<uint8_t>& bytes) {
        const auto p = dir / name;
        std::FILE* f = std::fopen(p.c_str(), "wb");
        if (!bytes.empty()) std::fwrite(bytes.data(), 1, bytes.size(), f);
        std::fclose(f);
        return p;
    };
    std::vector<uint8_t> noise(4096);
    uint32_t x = 12345;
    for (auto& b : noise) x = x * 1103515245u + 12345u, b = uint8_t(x >> 16);
    std::vector<uint8_t> bink{'B', 'I', 'K', 'i', 0x00, 0x10, 0, 0, 1, 0, 0, 0}; // "BIKi", size, 1 frame, then cut
    EXPECT_THROW(ou::video::Movie(dir / "missing.bik"), std::runtime_error);
    EXPECT_THROW(ou::video::Movie(write("empty.bik", {})), std::runtime_error);
    EXPECT_THROW(ou::video::Movie(write("cut.bik", bink)), std::runtime_error);
    EXPECT_THROW(ou::video::Movie(write("noise.bik", noise)), std::runtime_error);
    std::filesystem::remove_all(dir);
}

TEST(VideoRealData, DecodesBinkVideoAndAudio) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto dir = std::filesystem::path(gameDir()) / "Movies";
    ou::video::Movie m(dir / "explode.bik");
    const auto& i = m.info();
    EXPECT_EQ(i.format, "bink");
    EXPECT_EQ(i.videoCodec, "binkvideo");
    EXPECT_EQ(i.width, 1280);
    EXPECT_EQ(i.height, 720);
    EXPECT_NEAR(i.fps, 29.97, 0.01);
    ASSERT_NE(m.audioTrack(), nullptr);
    EXPECT_EQ(m.audioTrack()->sampleRate, 44100);
    EXPECT_EQ(m.audioTrack()->channels, 2);

    ou::video::VideoFrame f;
    std::vector<float> audio;
    double lastPts = -1;
    int64_t frames = 0;
    uint64_t lumaSum = 0;
    while (m.next(f, audio)) {
        EXPECT_EQ(f.index, frames++);
        EXPECT_GT(f.pts, lastPts);
        lastPts = f.pts;
        ASSERT_EQ(f.rgba.size(), size_t(1280) * 720 * 4);
        if (f.index == 150)
            for (size_t p = 0; p < f.rgba.size(); p += 4) lumaSum += f.rgba[p] + f.rgba[p + 1] + f.rgba[p + 2];
    }
    const double videoSeconds = double(frames) / i.fps;
    const double audioSeconds = double(audio.size()) / 2 / 44100;
    EXPECT_NEAR(videoSeconds, i.duration, 0.05);
    EXPECT_NEAR(audioSeconds, videoSeconds, 0.25);
    EXPECT_GT(lumaSum, 0u); // frame 150 is not black
    for (float s : audio) ASSERT_TRUE(std::isfinite(s) && std::abs(s) <= 1.5f);
}

TEST(VideoRealData, SelectsAudioTrackByLanguage) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto dir = std::filesystem::path(gameDir()) / "Movies";
    ou::video::Movie prev(dir / "prevontr.bik", static_cast<int>(Language::German));
    ASSERT_EQ(prev.info().audio.size(), 5u);
    for (int t = 0; t < 5; ++t) EXPECT_EQ(prev.info().audio[t].id, t);
    ASSERT_NE(prev.audioTrack(), nullptr);
    EXPECT_EQ(prev.audioTrack()->id, 2);
    // intro.bik has a single track (id 0): other languages fall back to it, as tru.exe does.
    ou::video::Movie intro(dir / "intro.bik", static_cast<int>(Language::Dutch));
    ASSERT_NE(intro.audioTrack(), nullptr);
    EXPECT_EQ(intro.audioTrack()->id, 0);
    EXPECT_EQ(intro.audioTrack()->sampleRate, 48000);
    ou::video::Movie silent(dir / "intro.bik", -1);
    EXPECT_EQ(silent.audioTrack(), nullptr);
}

// Every language a TRU install can be set to (kInstallLanguages, LANGUAGE names 110..119): its spec mask picks its own
// locals.bin (EN FR DE IT ES NL) and voice records (EN FR DE IT ES; the rest English's), it has movie subtitles, and its
// text table is textLanguage's.
TEST(LocaleRealData, InstallLanguagesMapToTheirRecords) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    struct Want { Language lang; uint32_t text, voice, header; const char* name; };
    const Want want[] = {{Language::English, 0xFFFFF7E1, 0xFFFFFFE1, 0, "ENGLISH"},   {Language::French, 0xFFFFF7E2, 0xFFFFE002, 1, "French"},
                         {Language::Italian, 0xFFFFF7E8, 0xFFFFE008, 2, "Italian"},   {Language::German, 0xFFFFF7E4, 0xFFFFE004, 3, "German"},
                         {Language::Spanish, 0xFFFFF7F0, 0xFFFFE010, 4, "Spanish"},   {Language::Russian, 0xFFFFF7E1, 0xFFFFFFE1, 0, "Russian"},
                         {Language::Polish, 0xFFFFF7E1, 0xFFFFFFE1, 0, "Polish"},     {Language::Czech, 0xFFFFF7E1, 0xFFFFFFE1, 0, "Czech"},
                         {Language::Hungarian, 0xFFFFF7E1, 0xFFFFFFE1, 0, "Hungarian"}, {Language::Dutch, 0xFFFFFFE0, 0xFFFFFFE1, 5, "Dutch"}};
    ASSERT_EQ(std::size(want), kInstallLanguages.size());
    const std::filesystem::path dir(gameDir());
    const ou::cdc::Bigfile patch(dir / "patch.000"), base(dir / "bigfile.000");
    const auto sch = ou::cdc::BigfileSet(gameDir()).read(movieSchemaPath("prevontr"));
    ASSERT_TRUE(sch);
    for (size_t i = 0; i < kInstallLanguages.size(); ++i) {
        const Want& w = want[i];
        SCOPED_TRACE(std::string(languageName(w.lang)));
        EXPECT_EQ(kInstallLanguages[i], w.lang);
        EXPECT_EQ(languageStringId(w.lang), int16_t(110 + i));
        EXPECT_EQ(parseLanguage(languageCode(w.lang)), w.lang);
        const auto text = patch.find("pc-w\\local\\locals.bin", specMask(textLanguage(w.lang)));
        ASSERT_TRUE(text);
        EXPECT_EQ(text->specMask, w.text);
        const auto strings = loadStrings(gameDir(), textLanguage(w.lang));
        ASSERT_TRUE(strings);
        EXPECT_EQ(strings->headerLanguage(), w.header);
        if (textLanguage(w.lang) == Language::English) EXPECT_EQ(strings->get(languageStringId(w.lang)), w.name); // the English names
        const auto voice = base.find("pc-w\\audio\\streams\\vo\\lara\\sc_04_01_answer.mul", specMask(w.lang));
        ASSERT_TRUE(voice);
        EXPECT_EQ(voice->specMask, w.voice);
        EXPECT_TRUE(ou::cdc::BigfileSet(gameDir(), specMask(w.lang)).read("pc-w\\cinstream\\060_med_natla.mul"));
        EXPECT_FALSE(parseMovieSchema({reinterpret_cast<const char*>(sch->data()), sch->size()}, w.lang).empty());
    }
}
