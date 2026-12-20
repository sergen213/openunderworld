// src/cine: CINE stream decode, playback (camera, bones, cuts, subtitles), unit cinematic binding.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <set>

#include <gtest/gtest.h>
#include <glm/gtc/matrix_transform.hpp>
#include <SDL3/SDL.h>
#include <glm/gtc/type_ptr.hpp>
#include <nlohmann/json.hpp>

#include "anim/Anim.hpp"
#include "cdc/Cdc.hpp"
#include "cine/Cine.hpp"
#include "cine/Dump.hpp"
#include "cine/Inventory.hpp"
#include "cine/Mirror.hpp"
#include "formats/Formats.hpp"
#include "app/game/CineInspect.hpp"
#include "app/game/Cinematic.hpp"

using namespace ou;
using cdc::FormatError;

namespace {

const char* gameDir() { return std::getenv("OU_GAME_DIR"); }

void put32(std::vector<uint8_t>& b, uint32_t v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    b.insert(b.end(), p, p + 4);
}
void putF(std::vector<uint8_t>& b, float f) {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    put32(b, v);
}
void set32(std::vector<uint8_t>& b, size_t o, uint32_t v) { std::memcpy(b.data() + o, &v, 4); }

// Channels: marker 0-8, instance 9-39 (3 + 2 bones x 14), camera 40-55, event 56.
constexpr uint32_t kInst = 9, kBone0 = kInst + 3, kBone1 = kBone0 + 14, kCam = 40, kEvent = 56, kChannels = 57;
constexpr int kFrames = 4;

float synthValue(uint32_t c, int f) {
    if (c < 3 || (c >= kBone0 && c < kBone0 + 3) || (c >= kBone1 && c < kBone1 + 3) || (c >= kCam && c < kCam + 3)) return 1; // scales
    if (c == kBone0 + 6) return 100.0f * float(f);             // bone 0 walks along +x
    if (c == kBone1 + 7) return 10;                            // bone 1 sits 10 along its parent's y
    if (c == kBone1 + 5) return float(f) * 0.25f;              // and turns about z
    if (c == kCam + 3) return 1.5707964f;                      // camera Rx(90): looks along +Y
    if (c == kCam + 7) return f >= 2 ? 1000.0f : -500.0f + f;  // cut at frame 2
    if (c == kCam + 8) return 100;
    if (c == kCam + 9) return 1.0f;                            // horizontal FOV
    if (c == kCam + 10) return f == 2 ? 13.0f : 12.0f;         // bit 0 = cut
    if (c == kEvent) return f >= 1 ? 1.0f : 0.0f;
    return 0;
}

std::vector<uint8_t> syntheticCine(float (*channel)(uint32_t, int) = synthValue) {
    std::vector<uint8_t> b;
    b.insert(b.end(), {'E', 'N', 'I', 'C'});
    put32(b, 9);
    put32(b, 0); // header size, patched below
    std::string name = "l1_test";
    name.resize(64);
    b.insert(b.end(), name.begin(), name.end());
    put32(b, 44);                                   // unit id
    put32(b, 1); put32(b, 44); put32(b, 1364); put32(b, 0); // marker
    put32(b, 1);                                    // instances
    put32(b, ~0u); put32(b, ~0u); put32(b, 2); put32(b, kInst);
    for (int bone = 0; bone < 2; ++bone)            // bone fix as the file stores it: identity, bone 1 the stream->skeleton map Rz(90), applied as its inverse Rz(-90) (+ translation, dropped)
        for (int i = 0; i < 16; ++i) {
            const float rz[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 7, 7, 7, 1};
            putF(b, bone ? rz[i] : (i % 5 == 0 ? 1.0f : 0.0f));
        }
    put32(b, 0); put32(b, kInst + 31);              // lights
    put32(b, 0); put32(b, kInst + 31);              // vars
    put32(b, 1); put32(b, kCam);                    // cameras
    put32(b, 44); put32(b, 1); put32(b, 77); put32(b, kEvent); // events
    put32(b, 0);
    putF(b, 1); putF(b, 2); putF(b, 3); putF(b, 0); putF(b, 0); putF(b, 0.5f); put32(b, 44); // instance tail
    set32(b, 8, uint32_t(b.size() - 8));
    for (int f = 0; f < kFrames; ++f) {
        const size_t start = b.size();
        put32(b, 0);
        put32(b, uint32_t(f));
        for (uint32_t c = 0; c < kChannels; ++c) { // channel c: one animated run over all frames when odd, else per frame
            if (c % 2) {
                if (f == 0) put32(b, uint32_t(kFrames) | 0x10000000u);
            } else {
                put32(b, 1); // a fresh constant run every frame
            }
            putF(b, channel(c, f));
        }
        const std::string sub = f == 1 ? "0\rLara: Hello\r1\rBonjour\r" : "";
        put32(b, uint32_t(sub.size()));
        b.insert(b.end(), sub.begin(), sub.end());
        b.resize((b.size() + 15) / 16 * 16);
        set32(b, start, uint32_t(b.size() - start - 4));
    }
    for (int k = 0; k < 2; ++k) { put32(b, 12); put32(b, ~0u); put32(b, 0); put32(b, 0); } // terminator + mux padding
    return b;
}

scene::Skeleton skeleton3() { // bone 2 is not animated by the stream: it rides on bone 1
    scene::Skeleton s;
    s.bones.resize(3);
    s.bones[1].parent = 0;
    s.bones[2].parent = 1, s.bones[2].pivot[2] = 5;
    return s;
}

void expectNear(glm::vec3 a, glm::vec3 b, float eps = 1e-3f) {
    EXPECT_NEAR(a.x, b.x, eps);
    EXPECT_NEAR(a.y, b.y, eps);
    EXPECT_NEAR(a.z, b.z, eps);
}

} // namespace

TEST(Cine, DemuxesAndParsesSyntheticStream) {
    const auto cine = syntheticCine();
    std::vector<uint8_t> mul(2048);
    auto packet = [&](uint32_t type, std::span<const uint8_t> data) {
        put32(mul, type), put32(mul, uint32_t(data.size())), put32(mul, 0), put32(mul, 0);
        mul.insert(mul.end(), data.begin(), data.end());
    };
    packet(1, std::span(cine).first(100));
    packet(0, std::vector<uint8_t>(48, 0x55));
    packet(1, std::span(cine).subspan(100));
    EXPECT_EQ(cine::demux(mul), cine);
    mul.resize(mul.size() - 1);
    EXPECT_THROW(cine::demux(mul), FormatError);

    const auto s = cine::scan(cine);
    const auto& h = s.header;
    EXPECT_EQ(h.version, 9u);
    EXPECT_EQ(h.unitName, "l1_test");
    EXPECT_EQ(h.unitId, 44u);
    ASSERT_EQ(h.markers.size(), 1u);
    EXPECT_EQ(h.markers[0].intro, 1364);
    ASSERT_EQ(h.instances.size(), 1u);
    EXPECT_EQ(h.instances[0].intro, -1);
    EXPECT_EQ(h.instances[0].boneChannel(1), kBone1);
    EXPECT_EQ(h.instances[0].boneFix[1][3], glm::vec4(0, 0, 0, 1)); // translation dropped
    ASSERT_TRUE(h.instances[0].endPos);
    EXPECT_EQ(*h.instances[0].endPos, glm::vec3(1, 2, 3));
    EXPECT_EQ(h.cameras, std::vector<uint32_t>{kCam});
    ASSERT_EQ(h.events.size(), 1u);
    EXPECT_EQ(h.events[0].id, 77u);
    EXPECT_EQ(h.channels, kChannels);
    EXPECT_EQ(s.frames, kFrames);
    EXPECT_TRUE(s.cleanEnd);
    ASSERT_EQ(s.subtitles.size(), 2u);
    EXPECT_EQ(s.subtitles[0].frame, 1);
    EXPECT_EQ(s.subtitles[1].text, "Bonjour");

    cine::Decoder d(cine, h);
    for (int f = 0; f < kFrames; ++f) {
        ASSERT_TRUE(d.next());
        for (uint32_t c = 0; c < kChannels; ++c) ASSERT_EQ(d.values()[c], synthValue(c, f)) << "frame " << f << " channel " << c;
    }
    EXPECT_FALSE(d.next());
    EXPECT_TRUE(d.terminated());

    auto bad = cine;
    bad[0] = 'X';
    EXPECT_THROW(cine::scan(bad), FormatError);
    bad = cine;
    set32(bad, h.framesOffset + 4, 5); // frame number out of sequence
    EXPECT_THROW(cine::scan(bad), FormatError);
}

// Every truncation before the -1 frame throws FormatError, except a cut at a frame boundary (voice-line streams
// end that way), which yields the frames before it. Once the -1 frame's header is read the rest is ignored.
TEST(Cine, TruncationThrowsOrEndsAtAFrame) {
    const auto cine = syntheticCine();
    const auto full = cine::scan(cine);
    std::vector<size_t> boundaries{full.header.framesOffset};
    cine::Decoder d(cine, full.header);
    while (d.next()) boundaries.push_back(d.offset());
    const size_t terminator = boundaries.back();
    for (size_t n = 0; n < cine.size(); ++n) {
        SCOPED_TRACE(n);
        const auto at = std::find(boundaries.begin(), boundaries.end(), n);
        if (n >= terminator + 8) {
            EXPECT_EQ(cine::scan(std::span(cine).first(n)).frames, kFrames);
        } else if (at != boundaries.end()) {
            const auto s = cine::scan(std::span(cine).first(n));
            EXPECT_EQ(s.frames, int(at - boundaries.begin()));
            EXPECT_TRUE(s.cleanEnd);
        } else {
            EXPECT_THROW(cine::scan(std::span(cine).first(n)), FormatError);
        }
    }
}

TEST(Cine, PlayerInterpolatesCutsAndPoses) {
    cine::Player p(syntheticCine());
    const auto& in = p.header().instances[0];
    const auto sk = skeleton3();

    EXPECT_TRUE(p.seek(0.5));
    auto bones = p.bones(in, sk);
    expectNear(glm::vec3(bones[0][3]), {50, 0, 0}); // halfway between frames 0 and 1
    // Bone 1: Rz(0.125) then the fix Rz(-90) (the stored matrix inverted); position from the unfixed matrix.
    expectNear(glm::vec3(bones[1][3]), {50, 10, 0});
    const glm::mat4 r = glm::rotate(glm::mat4(1), 0.125f - 1.5707964f, glm::vec3(0, 0, 1));
    expectNear(glm::vec3(bones[1][0]), glm::vec3(r[0]));
    // Bone 2 rides on bone 1 (fixed matrix) at its pivot.
    expectNear(glm::vec3(bones[2][3]), glm::vec3(bones[1] * glm::vec4(0, 0, 5, 1)));
    auto cam = p.camera();
    expectNear(cam.forward, {0, 1, 0});
    expectNear(cam.up, {0, 0, 1});
    expectNear(cam.position, {0, -499.5f, 100});
    EXPECT_NEAR(cam.verticalFov(1.0f), 1.0f, 1e-5f);
    EXPECT_NEAR(cam.verticalFov(2.0f), 2 * std::atan(std::tan(0.5f) / 2), 1e-5f);
    ASSERT_EQ(p.newSubtitles().size(), 2u); // frame 1 is decoded at pos 0.5
    EXPECT_EQ(p.newSubtitles()[0].frame, 1);

    EXPECT_TRUE(p.seek(1.5)); // frame 2 starts a new shot: frame 1 is held, no smear across the cut
    expectNear(p.camera().position, {0, -499, 100});
    expectNear(glm::vec3(p.bones(in, sk)[0][3]), {100, 0, 0});
    EXPECT_TRUE(p.newSubtitles().empty());
    EXPECT_TRUE(p.seek(2.25));
    expectNear(p.camera().position, {0, 1000, 100});
    EXPECT_TRUE(p.camera().cut == false);

    p.origin = glm::translate(glm::mat4(1), glm::vec3(0, 0, 1000)); // scene origin moves everything
    expectNear(glm::vec3(p.bones(in, sk)[0][3]), {225, 0, 1000});
    expectNear(p.camera().position, {0, 1000, 1100});

    EXPECT_FALSE(p.seek(10)); // past the end: last frame
    EXPECT_TRUE(p.finished());
    EXPECT_EQ(p.frame(), kFrames - 1);
    expectNear(glm::vec3(p.bones(in, sk)[0][3]), {300, 0, 1000});
}

TEST(Cine, RenderCameraFollowsSubframePanAndCutFarFromOrigin) {
    cine::Player p(syntheticCine([](uint32_t c, int f) {
        if (c == kCam + 5) return f < 2 ? 0.12f + 0.003f * f : -0.6f;
        return synthValue(c, f);
    }));
    p.origin = glm::translate(glm::mat4(1), glm::vec3(40000, -35000, 10000));
    for (int i = 0; i <= 8; ++i) { // 120 Hz: pan for four samples, hold frame 1, cut at frame 2
        SCOPED_TRACE(i);
        ASSERT_TRUE(p.seek(i / 4.0));
        const auto cam = app::cinematicCamera(p.camera(), 16.0f / 9.0f);
        const float angle = i == 8 ? -0.6f : 0.12f + 0.003f * std::min(i / 4.0f, 1.0f);
        expectNear(cam.forward(), {-std::sin(angle), std::cos(angle), 0}, 1e-6f);
    }
}

// Seeking backwards (the inspector's seek, ou-game F9): restart() decodes again from frame 0, as a fresh player.
TEST(Cine, PlayerRestartsAsFresh) {
    cine::Player p(syntheticCine()), fresh(syntheticCine());
    const auto& in = p.header().instances[0];
    const auto sk = skeleton3();
    EXPECT_FALSE(p.seek(10));
    p.restart();
    EXPECT_FALSE(p.finished());
    EXPECT_EQ(p.frame(), 0);
    EXPECT_TRUE(p.seek(0.5));
    EXPECT_TRUE(fresh.seek(0.5));
    expectNear(glm::vec3(p.bones(in, sk)[0][3]), glm::vec3(fresh.bones(in, sk)[0][3]));
    expectNear(p.camera().position, fresh.camera().position);
    EXPECT_EQ(p.newSubtitles().size(), fresh.newSubtitles().size()); // frame 0's and 1's subtitles come again
}

// The frame dump (ou-game --cine-dump): one record per frame number with the channels' values; what nobody drew stays null.
TEST(Cine, FrameDumpRecordsTheChannelValues) {
    const glm::mat4 rotation = glm::rotate(glm::mat4(1), 0.3f, glm::vec3(0, 0, 1)) * glm::rotate(glm::mat4(1), 0.2f, glm::vec3(0, 1, 0)) *
                               glm::rotate(glm::mat4(1), 0.1f, glm::vec3(1, 0, 0));
    expectNear(cine::eulerXyzOfRotation(glm::scale(rotation, glm::vec3(2, 3, 4))), {0.1f, 0.2f, 0.3f}, 1e-5f); // R = Rz Ry Rx, scale ignored

    cine::Player p(syntheticCine());
    cine::FrameDump dump("synthetic", 0);
    const uint32_t eventSent[] = {8};
    for (int f = 0; f < kFrames; ++f) {
        p.seek(f);
        dump.record(p, {}, 2.0f, f == 1 ? std::span<const uint32_t>(eventSent) : std::span<const uint32_t>{});
        p.seek(f);
        dump.record(p, {}, 2.0f, {}); // the same frame number again (a held frame): not recorded twice
    }
    const auto& frames = dump.json()["frames"];
    ASSERT_EQ(frames.size(), size_t(kFrames));
    for (int f = 0; f < kFrames; ++f) {
        SCOPED_TRACE(f);
        const auto& record = frames[size_t(f)];
        EXPECT_EQ(record["cutscene_id"], "synthetic");
        EXPECT_EQ(record["frame"], f);
        EXPECT_NEAR(record["time"].get<double>(), f / 30.0, 1e-9);
        ASSERT_EQ(record["actors"].size(), 1u);
        const auto& actor = record["actors"][0];
        EXPECT_EQ(actor["instance_id"], -1);
        EXPECT_TRUE(actor["object"].is_null());
        EXPECT_TRUE(actor["model"].is_null());
        EXPECT_EQ(actor["bone_count"], 2);
        EXPECT_NEAR(actor["root_position"][0].get<float>(), 100.0f * f, 1e-3f); // bone 0 walks along +x
        for (int axis = 0; axis < 3; ++axis) EXPECT_NEAR(actor["root_rotation_euler"][axis].get<float>(), 0.0f, 1e-5f);
        const auto& camera = record["camera"];
        EXPECT_NEAR(camera["position"][1].get<float>(), f >= 2 ? 1000.0f : -500.0f + f, 1e-3f);
        EXPECT_NEAR(camera["position"][2].get<float>(), 100.0f, 1e-3f);
        EXPECT_NEAR(camera["rotation_euler"][0].get<float>(), 1.5707964f, 1e-5f); // Rx(90)
        EXPECT_NEAR(camera["fov_h"].get<float>(), 1.0f, 1e-6f);
        EXPECT_NEAR(camera["fov_v"].get<float>(), 2 * std::atan(std::tan(0.5f) / 2), 1e-5f);
        EXPECT_EQ(camera["flags"], f == 1 ? 13 : 12); // the frame ahead's flags, as Player::camera reads them: frame 2 cuts
        EXPECT_EQ(camera["cut"], f == 1);
        EXPECT_TRUE(camera["depth_of_field"].is_null());
        EXPECT_EQ(record["events"], f == 1 ? nlohmann::json::array({8}) : nlohmann::json::array());
        ASSERT_EQ(record["subtitles"].size(), f == 1 ? 1u : 0u); // language 0 only, at its own frame
        if (f == 1) EXPECT_EQ(record["subtitles"][0]["text"], "Lara: Hello");
    }

    cine::Player drawnPlayer(syntheticCine());
    cine::FrameDump drawnDump("synthetic", 0);
    const cine::DumpActor drawn[] = {{&drawnPlayer.header().instances[0], "co_test", 42u}};
    drawnPlayer.seek(0);
    drawnDump.record(drawnPlayer, drawn, 1.0f, {});
    EXPECT_EQ(drawnDump.json()["frames"][0]["actors"][0]["object"], "co_test");
    EXPECT_EQ(drawnDump.json()["frames"][0]["actors"][0]["model"], 42);
}

namespace {
SDL_Event keyDown(SDL_Keycode key) {
    SDL_Event e{};
    e.type = SDL_EVENT_KEY_DOWN;
    e.key.key = key;
    return e;
}
} // namespace

// The cutscene inspector's keys (ou-game F9, app/game/CineInspect.hpp) driven as the playback loop does (Cinematic.cpp: its time
// replaces the clock's, then the player seeks to it), on the 4-frame synthetic stream.
TEST(CineInspect, KeysHoldStepSeekAndRestart) {
    const auto cine = syntheticCine();
    std::vector<uint8_t> mul(2048);
    put32(mul, 1), put32(mul, uint32_t(cine.size())), put32(mul, 0), put32(mul, 0);
    mul.insert(mul.end(), cine.begin(), cine.end());
    cine::Player player(cine::demux(mul));
    app::CineInspect inspect("synthetic", mul, {}, nullptr, 0, false);
    double clockSeconds = 0;
    bool restarted = false;
    auto playFrame = [&] { // one drawn frame at 30 Hz; returns the stream frame shown
        constexpr double dt = 1.0 / 30;
        clockSeconds += dt;
        double seconds = clockSeconds;
        if (const auto timing = inspect.streamTimeOverride(player, dt)) {
            if (timing->restart) clockSeconds = 0, restarted = true;
            seconds = timing->seconds;
        }
        player.seek(seconds * cine::kFps);
        return player.frame();
    };
    auto press = [&](SDL_Keycode key) { return inspect.handleEvent(keyDown(key)); };

    EXPECT_FALSE(press(SDLK_SPACE)); // hidden: only F9 is taken
    EXPECT_EQ(playFrame(), 1);
    EXPECT_TRUE(press(SDLK_F9));
    EXPECT_TRUE(inspect.shown());
    EXPECT_FALSE(inspect.drivesStreamTime()); // shown alone changes nothing
    EXPECT_EQ(playFrame(), 2);

    EXPECT_TRUE(press(SDLK_SPACE)); // pause: held on frame 2
    EXPECT_EQ(playFrame(), 2);
    EXPECT_TRUE(inspect.drivesStreamTime());
    EXPECT_EQ(playFrame(), 2);
    EXPECT_TRUE(press(SDLK_LEFT)); // one frame back (decoded again from frame 0)
    EXPECT_EQ(playFrame(), 1);
    EXPECT_TRUE(press(SDLK_RIGHT));
    EXPECT_EQ(playFrame(), 2);
    EXPECT_TRUE(press(SDLK_HOME));
    EXPECT_EQ(playFrame(), 0);
    EXPECT_TRUE(press(SDLK_3)); // digits + Enter: seek
    EXPECT_TRUE(press(SDLK_RETURN));
    EXPECT_EQ(playFrame(), 3);
    EXPECT_TRUE(press(SDLK_1));
    EXPECT_TRUE(press(SDLK_BACKSPACE)); // typed and erased: no seek
    EXPECT_TRUE(press(SDLK_RETURN));
    EXPECT_EQ(playFrame(), 3);
    EXPECT_TRUE(press(SDLK_SPACE)); // play on from the last frame: held there instead of ending
    EXPECT_EQ(playFrame(), 3);
    EXPECT_TRUE(inspect.drivesStreamTime());
    std::vector<std::string> overlay;
    std::vector<render::DebugLine> lines;
    inspect.draw(player, {}, locale::SubtitleTicker{}, {}, overlay, lines);
    ASSERT_GE(overlay.size(), 2u);
    EXPECT_EQ(overlay[1].rfind("frame 3 / 4", 0), 0u) << overlay[1];

    EXPECT_TRUE(press(SDLK_R)); // restart: frame 0, back on the clock
    EXPECT_EQ(playFrame(), 0);
    EXPECT_TRUE(restarted);
    EXPECT_FALSE(inspect.drivesStreamTime());
    EXPECT_EQ(playFrame(), 1);
    EXPECT_FALSE(press(SDLK_ESCAPE)); // Esc still reaches the loop (skip)
    EXPECT_TRUE(press(SDLK_F9));
    EXPECT_FALSE(inspect.shown());
}

TEST(Cine, OriginFromMarker) {
    cine::Player p(syntheticCine());
    const glm::mat4 intro = glm::translate(glm::mat4(1), glm::vec3(5, 6, 7));
    expectNear(glm::vec3(p.originFromMarker(p.header().markers[0], intro)[3]), {5, 6, 7});
}

// The frame clock follows the sound track's playback position (updated in mixer chunks), runs on by wall time between
// chunks for at most kSlack, never backwards, and on wall time alone without a track.
TEST(Cine, ClockFollowsTheSoundTrack) {
    cine::Clock c;
    EXPECT_DOUBLE_EQ(c.update(0, 0.0), 0.0);
    EXPECT_NEAR(c.update(0.016, 0.0), 0.016, 1e-3);       // no new chunk yet: wall time
    EXPECT_NEAR(c.update(0.5, 0.0464), 0.0464 + cine::Clock::kSlack, 1e-9); // a stalled track holds the clock at the slack
    const double behind = c.update(0.016, 0.1);           // audio behind the clock: no step back, runs on slowly
    EXPECT_GT(behind, 0.1464);
    EXPECT_LT(behind, 0.1464 + 0.016);
    EXPECT_NEAR(c.update(0.016, 2.0), 2.0, 1e-12);        // a render hitch: the audio pulls the frames along
    EXPECT_NEAR(c.update(0.25, std::nullopt), 2.25, 1e-12); // the track ended: wall time
    // Driven by an audio clock of 1024-frame chunks at 44.1 kHz while frames render at 60 Hz, the frame clock stays within
    // kSlack of the audio position, never goes back, and steps evenly (the chunks alone would give 5-21 ms steps).
    cine::Clock d;
    double wall = 0, worst = 0, prev = 0, lo = 1, hi = 0;
    for (int i = 0; i < 1200; ++i) {
        wall += 1.0 / 60;
        const double audio = std::floor(wall * 44100 / 1024) * 1024 / 44100;
        const double t = d.update(1.0 / 60, audio);
        worst = std::max(worst, std::abs(t - audio));
        EXPECT_GE(t, prev);
        if (i > 120) lo = std::min(lo, t - prev), hi = std::max(hi, t - prev);
        prev = t;
    }
    EXPECT_LE(worst, cine::Clock::kSlack + 1e-9);
    EXPECT_GT(lo, 0.0145);
    EXPECT_LT(hi, 0.0190);
}

// tru.exe 0x4545C0 Cine_ComputeDepthOfField: blur 4 / f-stop, the in-focus band around focus x 3.1605 and an alpha curve that is 0 at the focus
// and saturates away from it; focus nearer than the focal length gives no curve (all the retail non-DOF cameras).
TEST(Cine, DepthOfFieldAsTheExe) {
    const auto d = cine::depthOfField(100, 1, 70);
    EXPECT_FLOAT_EQ(d.blur, 4.0f);
    const double f = 0.4 * 1 * 30 / 4900.0;
    EXPECT_NEAR(d.near, 100 / (1 + f) * 3.1605, 1e-3);
    EXPECT_NEAR(d.far, 100 / (1 - f) * 3.1605, 1e-3);
    EXPECT_GE(d.curve[0], 254);
    EXPECT_GE(d.curve[255], 250);
    EXPECT_LE(d.curve[128], 2);
    for (int i = 1; i < 128; ++i) EXPECT_LE(d.curve[size_t(i)], d.curve[size_t(i - 1)]) << i;
    EXPECT_FLOAT_EQ(cine::depthOfField(100, 14.8f, 35).blur, 4.0f / 14.8f);
    const auto none = cine::depthOfField(5, 5.6f, 45);
    for (const uint8_t v : none.curve) EXPECT_EQ(v, 0);
}

// ---- real data (skipped without OU_GAME_DIR) ----------------------------------------------------------------

namespace {

// Every pc-w\cinstream\*.mul (the cinematic tables of the units, docs/formats/CINEMATICS.md).
const char* const kStreams[] = {
    "001_pro_corridor", "010_pro_surprise", "030_med_yacht", "040_med_ruin", "045_med_kraken", "049_med_kraken_death",
    "050_med_thor", "051_med_thor2", "052_med_shipapproach", "055_med_merc", "060_med_natla", "070_med_dive",
    "080_tha_yacht", "090_tha_ruins", "091_tha_naga", "092_tha_arch", "095_tha_powerup", "100_tha_thor",
    "105_tha_powerdown", "110_tha_yachtexit", "120_man_vault", "130_man_study", "145_man_powerdown", "150_man_pinned",
    "160_man_shot", "170_man_exit", "180_mex_intro", "185_mex_calendar", "186_mex_calendar_mirror", "190_mex_mayan",
    "195_mex_lords", "198_mex_thralls", "200_mex_serpent", "210_mex_belt", "220_mex_exit", "230_val_intro",
    "235_val_shaft", "240_val_gate", "242_val_traps", "245_val_yeti", "250_val_hammer", "260_ship_intro",
    "270_shp_escape", "275_hel_explosion", "280_hel_intro", "290_hel_gate", "300_hel_mother", "310_hel_saved",
    "320_hel_boss", "330_hel_thralls", "340_hel_endgame", "342_hel_endgame", "343_hel_engame",
};

std::vector<uint8_t> stream(const cdc::BigfileSet& bf, const std::string& name) {
    const auto mul = bf.read("pc-w\\cinstream\\" + name + ".mul");
    if (!mul) throw std::runtime_error(name + ".mul missing");
    return cine::demux(*mul);
}

bool strictUtf8(std::string_view s) {
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!n || i + n > s.size()) return false;
        for (size_t k = 1; k < n; ++k)
            if ((static_cast<unsigned char>(s[i + k]) >> 6) != 2) return false;
        i += n;
    }
    return true;
}

} // namespace

TEST(CineReal, AllStreamsDecodeToTheEnd) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    size_t subtitles = 0, framesWithText = 0;
    for (const char* name : kStreams) {
        SCOPED_TRACE(name);
        const auto s = cine::scan(stream(bf, name));
        EXPECT_TRUE(s.cleanEnd);
        EXPECT_GE(s.frames, 100);
        EXPECT_FALSE(s.header.cameras.empty());
        EXPECT_FALSE(s.header.markers.empty());
        EXPECT_FALSE(s.header.instances.empty());
        for (const auto& in : s.header.instances) EXPECT_TRUE(in.endPos.has_value());
        std::set<int> frames;
        for (const auto& t : s.subtitles) {
            EXPECT_TRUE(strictUtf8(t.text));
            frames.insert(t.frame);
        }
        subtitles += s.subtitles.size(), framesWithText += frames.size();
    }
    EXPECT_EQ(subtitles, 3253u); // docs/formats/TEXT.md
    EXPECT_EQ(framesWithText, 845u);
}

TEST(CineReal, NatlaSubtitlesCameraAndVoiceLines) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto s = cine::scan(stream(bf, "060_med_natla"));
    EXPECT_EQ(s.header.unitName, "l1_ship_natla_room");
    EXPECT_EQ(s.frames, 3181);
    EXPECT_EQ(s.header.channels, 6933u);
    const auto en = std::find_if(s.subtitles.begin(), s.subtitles.end(), [](const auto& t) { return t.language == 0; });
    ASSERT_NE(en, s.subtitles.end());
    EXPECT_EQ(en->frame, 109);
    EXPECT_EQ(en->text, "Damn, it's too small...");

    // Camera continuity: per-frame steps inside a shot stay small; the jumps are exactly the cut frames.
    cine::Player p(stream(bf, "060_med_natla"));
    glm::vec3 last = p.camera().position, lastFwd = p.camera().forward;
    float maxStep = 0, maxTurn = 0;
    int cuts = 0;
    for (int f = 1; f < s.frames; ++f) {
        p.seek(f);
        const auto c = p.camera();
        // At integer positions the values are frame f exactly; the cut flag sits on the frame that starts a shot.
        if ((int(std::lround(p.value(s.header.cameras[0] + 10))) & 1) != 0) ++cuts;
        else {
            maxStep = std::max(maxStep, glm::distance(c.position, last));
            maxTurn = std::max(maxTurn, glm::degrees(std::acos(std::clamp(glm::dot(c.forward, lastFwd), -1.0f, 1.0f))));
        }
        last = c.position, lastFwd = c.forward;
    }
    EXPECT_EQ(cuts, 24);
    EXPECT_LT(maxStep, 10.0f); // units per frame (measured 8.9)
    EXPECT_LT(maxTurn, 1.5f);  // degrees per frame (measured 1.04)

    // Voice-line streams: scene-less CINE header (0 channels), no -1 terminator.
    const auto vo = bf.read("pc-w\\audio\\streams\\vo\\lara\\sc_04_01_answer.mul");
    ASSERT_TRUE(vo);
    const auto v = cine::scan(cine::demux(*vo));
    EXPECT_EQ(v.header.channels, 0u);
    EXPECT_TRUE(v.cleanEnd);
    ASSERT_FALSE(v.subtitles.empty());
    EXPECT_EQ(v.subtitles[0].language, 0);
    EXPECT_EQ(v.subtitles[0].text, "\"I need to find an ancient Mayan Ball Court.\"");
}

// The cinematic each chapter's closing cinematic_object plays (its "cinematic" member indexes the unit's table).
TEST(CineReal, ChapterEndCinematics) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const struct { const char* unit; int32_t intro; const char* cine; } ends[] = {
        {"l3_main_hall", 4106, "010_pro_surprise"},     {"l1_cine_ship_sinking", 1005, "070_med_dive"},
        {"l2_cliffclimb", 2565, "110_tha_yachtexit"},   {"l3_mansion_exterior_afterburn", 4070, "170_man_exit"},
        {"l4_ballcourt", 5483, "220_mex_exit"},         {"l5_valaskjalf", 6846, "250_val_hammer"},
        {"l6_ship_natla_room", 1387, "270_shp_escape"},
    };
    for (const auto& e : ends) {
        SCOPED_TRACE(e.unit);
        const auto drm = cdc::parseDrm(*bf.read(std::string("pc-w\\") + e.unit + ".drm"));
        const auto unit = formats::parseUnit(drm);
        const auto in = std::find_if(unit.intros.begin(), unit.intros.end(), [&](const auto& i) { return i.uniqueId == e.intro; });
        ASSERT_NE(in, unit.intros.end());
        EXPECT_EQ(cine::introCinematic(drm, in->scriptId), e.cine);
        std::string n = cine::parseHeader(stream(bf, e.cine)).unitName;
        for (auto& c : n) c = char(std::tolower(static_cast<unsigned char>(c)));
        EXPECT_EQ(n, e.unit);
    }
    const auto ballcourt = cdc::parseDrm(*bf.read("pc-w\\l4_ballcourt.drm"));
    EXPECT_EQ(cine::unitCinematics(ballcourt),
              (std::vector<std::string>{"185_mex_calendar", "190_mex_mayan", "220_mex_exit", "186_mex_calendar_mirror"}));
}

// Every stream as ou-game plays it, headless: each instance's intro is in the stream's unit and resolves to a model
// (cine::actorScene, as app/game/Cinematic.cpp) whose skeleton holds the animated bones, every frame poses finite
// bones, and the stream runs to its -1 frame. Prints which unit lists each stream and which intro plays it.
TEST(CineReal, EveryStreamPlaysWithItsActors) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    const auto ul = bf.read("\\tr8\\pc-w\\unitlist.txt");
    ASSERT_TRUE(list && ul);
    const std::string text(ul->begin(), ul->end());
    std::map<std::string, std::vector<formats::Intro>> intros;    // unit -> intros
    std::map<std::string, std::vector<std::string>> listed, plays; // stream -> units listing it / intros playing it
    for (size_t pos = text.find('\n') + 1; pos < text.size();) {
        const size_t nl = std::min(text.find('\n', pos), text.size());
        std::string u = text.substr(pos, nl - pos);
        pos = nl + 1;
        while (!u.empty() && (u.back() == '\r' || u.back() == ' ')) u.pop_back();
        if (u.empty()) continue;
        u = u.substr(u.rfind('\\') + 1);
        const auto bytes = bf.read("pc-w\\" + u + ".drm");
        if (!bytes) continue;
        const auto drm = cdc::parseDrm(*bytes);
        for (const auto& c : cine::unitCinematics(drm)) listed[c].push_back(u);
        auto& in = intros[u] = formats::parseUnit(drm).intros;
        for (const auto& i : in)
            if (i.scriptId)
                if (auto c = cine::introCinematic(drm, i.scriptId); !c.empty()) {
                    const auto n = names.find(i.objectId);
                    plays[c].push_back(u + ":" + std::to_string(i.uniqueId) + (n == names.end() ? "" : " " + n->second));
                }
    }
    std::vector<std::string> warnings;
    const auto lara = anim::decodeSkeletons(cdc::parseDrm(*bf.read("pc-w\\lara.drm")), warnings);
    ASSERT_FALSE(lara.empty());
    const scene::Skeleton one{{scene::Bone{}}, 0, {}};
    for (const char* name : kStreams) {
        SCOPED_TRACE(name);
        cine::Player p(stream(bf, name));
        const auto& h = p.header();
        std::string unit = h.unitName;
        for (auto& c : unit) c = char(std::tolower(static_cast<unsigned char>(c)));
        ASSERT_TRUE(intros.contains(unit)) << unit;
        std::vector<std::pair<const cine::Instance*, scene::Skeleton>> actors;
        for (const auto& inst : h.instances) {
            if (inst.intro == -1) {
                EXPECT_LE(inst.bones, lara[0].bones.size());
                actors.emplace_back(&inst, lara[0]);
                continue;
            }
            const auto& ui = intros[unit];
            const auto i = std::find_if(ui.begin(), ui.end(), [&](const auto& x) { return x.uniqueId == inst.intro; });
            if (i == ui.end()) { ADD_FAILURE() << "intro " << inst.intro << " not in " << unit; continue; }
            const auto obj = names.find(i->objectId);
            if (obj == names.end()) { ADD_FAILURE() << "intro " << inst.intro << " object " << i->objectId; continue; }
            const auto s = cine::actorScene(bf, obj->second, inst.bones);
            // Effect proxies (oflags 0x40000000, 0x5B5CA0 cdc::InstanceDrawable::GetDrawFlags) draw nothing: no meshes, the skeleton carries their effects.
            const bool proxy = formats::objectFlags(cdc::parseDrm(*bf.read("pc-w\\" + obj->second + ".drm"))) & formats::kObjectNoInstanceDraw;
            if (proxy) EXPECT_TRUE(s.meshes.empty()) << obj->second;
            const bool rig = s.meshes.empty() && (proxy || !inst.lights.empty()) && !s.skeletons.empty();
            EXPECT_TRUE(!s.meshes.empty() || rig) << obj->second << " (intro " << inst.intro << ") has no model";
            const int skel = rig ? 0 : s.meshes.empty() ? -1 : s.meshes[0].skeleton;
            if (skel >= 0) EXPECT_LE(inst.bones, s.skeletons[size_t(skel)].bones.size()) << obj->second; // else 0x454BD0 CinematicHandlerImpl::PoseInstance skips it
            actors.emplace_back(&inst, skel >= 0 ? s.skeletons[size_t(skel)] : one);
        }
        int frames = 0;
        for (bool more = true; more; ++frames) {
            more = p.seek(frames);
            const auto cam = p.camera();
            ASSERT_TRUE(std::isfinite(cam.position.x) && std::isfinite(cam.forward.x)) << "frame " << frames;
            for (const auto& [inst, sk] : actors)
                for (const auto& m : p.bones(*inst, sk))
                    ASSERT_TRUE(std::isfinite(m[3].x) && std::isfinite(m[3].y) && std::isfinite(m[3].z)) << "intro " << inst->intro << " frame " << frames;
        }
        EXPECT_TRUE(p.finished());
        EXPECT_EQ(p.frame(), cine::scan(stream(bf, name)).frames - 1);
        std::string by, in;
        for (const auto& x : plays[name]) by += (by.empty() ? "" : ", ") + x;
        for (const auto& x : listed[name]) in += (in.empty() ? "" : ", ") + x;
        std::printf("%-26s %5d frames %2zu actors  unit %-30s listed in [%s]  played by [%s]\n", name, p.frame() + 1, actors.size(),
                    unit.c_str(), in.c_str(), by.c_str());
    }
}

// Lara's cinematic skeleton is lara.drm's: the animated bone offsets match the bind pivots.
TEST(CineReal, LaraBonesMatchHerSkeleton) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    std::vector<std::string> warnings;
    const auto skeletons = anim::decodeSkeletons(cdc::parseDrm(*bf.read("pc-w\\lara.drm")), warnings);
    ASSERT_FALSE(skeletons.empty());
    const auto& sk = skeletons[0];
    cine::Player p(stream(bf, "001_pro_corridor"));
    const auto lara = std::find_if(p.header().instances.begin(), p.header().instances.end(), [](const auto& i) { return i.intro == -1; });
    ASSERT_NE(lara, p.header().instances.end());
    EXPECT_LE(lara->bones, sk.bones.size());
    int compared = 0, close = 0;
    for (uint32_t b = 1; b < lara->bones; ++b) {
        const uint32_t c = lara->boneChannel(b) + 6;
        const float a = glm::length(glm::vec3(p.raw(c), p.raw(c + 1), p.raw(c + 2)));
        const float bind = glm::length(glm::vec3(sk.bones[b].pivot[0], sk.bones[b].pivot[1], sk.bones[b].pivot[2]));
        if (bind < 1) continue;
        ++compared;
        close += std::abs(a - bind) < 0.05f * bind + 0.5f;
    }
    EXPECT_GT(compared, 60);
    EXPECT_GT(close, compared * 9 / 10) << close << "/" << compared;
}

// Light rigs (co_light_rig*): each light rides on a rig bone with matrix bone x Rx(180 deg), i.e. a spot shines along
// the bone's -Z. Lit spots aim at the actors: an actor root lies inside 89 % of the lit cones (2179 / 2444 samples),
// 35 % with the axis flipped (the cones are wide, up to 160 degrees).
TEST(CineReal, LightRigsAimAtTheActors) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    ASSERT_TRUE(list);
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    const scene::Skeleton one{{scene::Bone{}}, 0, {}};
    int lit = 0, inside = 0, insideFlipped = 0;
    for (const char* n : {"001_pro_corridor", "010_pro_surprise", "030_med_yacht", "220_mex_exit"}) {
        cine::Player p(stream(bf, n));
        std::string unit = p.header().unitName;
        for (auto& ch : unit) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        const auto intros = formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\" + unit + ".drm"))).intros;
        std::vector<std::pair<const cine::Instance*, scene::Skeleton>> rigs;
        for (const auto& in : p.header().instances) {
            if (in.lights.empty()) continue;
            const auto i = std::find_if(intros.begin(), intros.end(), [&](const auto& x) { return x.uniqueId == in.intro; });
            ASSERT_NE(i, intros.end()) << n;
            std::vector<std::string> warnings;
            const auto sk = anim::decodeSkeletons(cdc::parseDrm(*bf.read("pc-w\\" + names.at(i->objectId) + ".drm")), warnings);
            ASSERT_FALSE(sk.empty()) << names.at(i->objectId);
            EXPECT_GE(sk[0].bones.size(), in.bones) << names.at(i->objectId);
            rigs.emplace_back(&in, sk[0]);
        }
        ASSERT_FALSE(rigs.empty()) << n;
        for (double pos = 0; !p.finished(); pos += 10) {
            p.seek(pos);
            std::vector<glm::vec3> actors;
            for (const auto& in : p.header().instances)
                if (in.lights.empty()) actors.emplace_back(p.bones(in, one)[0][3]);
            for (const auto& [in, sk] : rigs)
                for (const auto& l : p.lights(*in, p.bones(*in, sk))) {
                    if (!l.on || l.type != 1 || l.intensity <= 0) continue;
                    ++lit;
                    const glm::vec3 at(l.matrix[3]), axis = glm::normalize(glm::vec3(l.matrix[2]));
                    float best = 4, bestFlipped = 4;
                    for (const auto& a : actors) {
                        const glm::vec3 to = glm::normalize(a - at);
                        best = std::min(best, std::acos(std::clamp(glm::dot(axis, to), -1.0f, 1.0f)));
                        bestFlipped = std::min(bestFlipped, std::acos(std::clamp(-glm::dot(axis, to), -1.0f, 1.0f)));
                    }
                    inside += best < l.coneOuter * 0.5f;
                    insideFlipped += bestFlipped < l.coneOuter * 0.5f;
                }
        }
    }
    std::printf("light rigs: %d lit spot samples, %d with an actor inside the cone, %d with the axis flipped\n", lit, inside, insideFlipped);
    EXPECT_GT(lit, 500);
    EXPECT_GT(inside, lit * 85 / 100);
    EXPECT_LT(insideFlipped, lit * 4 / 10);
}

// The per-bone fix matrices (0x453630 CineReader_ReadBoneMatrix) turn the stream's bone frames into the skeleton's: a child's joint, posed by its own
// palette matrix and by its parent's, lands on one point. Zip's arm chain (stream +z along the bone, skeleton +x) tore the sleeve, hand and
// face of every co_* actor apart while the matrices were applied transposed.
TEST(CineReal, BoneFixJoinsTheJoints) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    cine::Player p(stream(bf, "010_pro_surprise"));
    const auto& h = p.header();
    std::string unit = h.unitName;
    for (auto& c : unit) c = char(std::tolower(static_cast<unsigned char>(c)));
    const auto intros = formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\" + unit + ".drm"))).intros;
    for (int k = 0; k < 220; ++k) p.seek(k);
    int checked = 0;
    for (const auto& inst : h.instances) {
        const auto i = std::find_if(intros.begin(), intros.end(), [&](const auto& x) { return x.uniqueId == inst.intro; });
        if (inst.intro == -1 || i == intros.end() || names.at(i->objectId) != "zip") continue;
        const auto s = cine::actorScene(bf, "zip", inst.bones);
        ASSERT_FALSE(s.meshes.empty());
        const auto& sk = s.skeletons[size_t(s.meshes[0].skeleton)];
        std::vector<glm::vec3> bind(sk.bones.size());
        for (size_t b = 0; b < sk.bones.size(); ++b)
            bind[b] = (sk.bones[b].parent >= 0 ? bind[size_t(sk.bones[b].parent)] : glm::vec3(0)) + glm::vec3(sk.bones[b].pivot[0], sk.bones[b].pivot[1], sk.bones[b].pivot[2]);
        const auto pal = anim::skinPalette(sk, p.bones(inst, sk));
        for (const size_t b : {46, 47, 48, 49, 77, 78, 79, 80}) { // forearm / hand bones of both arms, bone frames turned a quarter
            const size_t par = size_t(sk.bones[b].parent);
            EXPECT_LT(glm::length(glm::vec3(pal[b] * glm::vec4(bind[b], 1)) - glm::vec3(pal[par] * glm::vec4(bind[b], 1))), 1.0f) << "bone " << b;
            ++checked;
        }
    }
    EXPECT_EQ(checked, 8);
}

// ---- in-cutscene monitors (formats::Intro::Monitor, render::MonitorView) ----

// The three yacht cutscenes with the call: their laptop (co_zip_laptop) is a camera-mode monitor (intro data type 18) on one of its unit's camera
// records, and the partners it shows (zip, co_alister) are instances of the same stream.
TEST(CineReal, VideoCallStreamsCarryMonitorAndPartners) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    ASSERT_TRUE(list);
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    for (const char* name : {"030_med_yacht", "080_tha_yacht", "110_tha_yachtexit"}) {
        SCOPED_TRACE(name);
        const auto h = cine::parseHeader(stream(bf, name));
        std::string unit = h.unitName;
        for (auto& c : unit) c = char(std::tolower(static_cast<unsigned char>(c)));
        const auto u = formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\" + unit + ".drm")));
        std::set<std::string> objects;
        for (const auto& inst : h.instances)
            for (const auto& in : u.intros)
                if (in.uniqueId == inst.intro && names.contains(in.objectId)) {
                    objects.insert(names.at(in.objectId));
                    if (names.at(in.objectId) != "co_zip_laptop") continue;
                    ASSERT_TRUE(in.monitor);
                    EXPECT_FALSE(in.monitor->mirrorMode);
                    EXPECT_GE(in.monitor->cameraRecord, 0);
                    EXPECT_LT(size_t(in.monitor->cameraRecord), u.cameraRecords.size());
                }
        ASSERT_TRUE(objects.contains("co_zip_laptop"));
        for (const char* partner : {"zip", "co_alister"}) EXPECT_TRUE(objects.contains(partner)) << partner;
    }
}

// The cutscene inventory (docs/formats/cinematics/): the streams the units' cinematic tables list are exactly the 53, the
// totals hold, and the TSVs in the docs are what `ou-asset cine-inventory <gameDir> --tsv docs/formats/cinematics` writes now.
TEST(CineReal, InventoryMatchesTheDocs) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const auto inventory = cine::inventory(gameDir());
    EXPECT_EQ(inventory.streamCount, std::size(kStreams));
    EXPECT_EQ(inventory.movieCount, 5u);       // Movies\*.bik, VIDEO.md
    EXPECT_EQ(inventory.triggered, 52u);       // 310_hel_saved: no cinematic_object names it
    EXPECT_EQ(inventory.instances, 469u);
    EXPECT_EQ(inventory.players, 51u);         // 049_med_kraken_death and 330_hel_thralls have no Lara instance
    EXPECT_EQ(inventory.fixInstances, 248u);   // CINEMATICS.md §4 "Instances"
    EXPECT_EQ(inventory.lights, 306u);         // 6 per stream except 091, 242 (Lara alone)
    EXPECT_EQ(inventory.subtitles, 3253u);
    std::set<std::string> listed;
    std::istringstream rows(inventory.streams);
    std::string line;
    std::getline(rows, line);
    while (std::getline(rows, line))
        if (line.rfind("Movies", 0) != 0) listed.insert(line.substr(0, line.find('\t')));
    EXPECT_EQ(listed, std::set<std::string>(std::begin(kStreams), std::end(kStreams)));
    const auto doc = [](const char* file) {
        std::ifstream f(std::string(OU_SOURCE_DIR "/docs/formats/cinematics/") + file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), {});
    };
    EXPECT_EQ(doc("inventory.tsv"), inventory.streams) << "regenerate: ou-asset cine-inventory <gameDir> --tsv docs/formats/cinematics";
    EXPECT_EQ(doc("actors.tsv"), inventory.actors) << "regenerate: ou-asset cine-inventory <gameDir> --tsv docs/formats/cinematics";
}

// ---- tru.exe runtime captures (tests/data/cine/wine_*.json, tools/wine-ref/sessions/cine_capture.sh) -----------------------------------
// Per game frame tru.exe 1.1 (under Wine) recorded what 0x455910 CinematicHandlerImpl::UpdateCamera and 0x454BD0 CinematicHandlerImpl::PoseInstance computed: the
// frame position (+0xD4), the origin (+0x80), the active camera's transform M (0x454A90), world = origin * M * Rx(-90 deg), the horizontal / vertical FOV, and per
// track its intro id, the bound instance's unique id and its first bone matrices (*(instance + 0x90)). Our player is fed the same frame position and origin, so
// these compare our decode / interpolation / pose math alone. Matrices are the exe's row-major floats, i.e. glm's column-major layout.

namespace {

// Tolerances: positions are 1e4..2e5 units (030_med_yacht at z ~1.9e5, float32 step 0.016) and the products run in another order: 0.05 units. Rotation elements:
// 2e-4 (0.01 degree), under the ~5e-4 per-frame step the exe's slerp snap (0x49D860, Cine.cpp slerp()) makes, so a missing snap fails.
constexpr float kPositionTolerance = 0.05f, kRotationTolerance = 2e-4f, kFovTolerance = 1e-5f;

const char* const kWineCaptures[] = {"001_pro_corridor", "030_med_yacht"};

nlohmann::json wineCapture(const std::string& stream) {
    std::ifstream f(std::string(OU_SOURCE_DIR "/tests/data/cine/wine_") + stream + ".json");
    return nlohmann::json::parse(f);
}

glm::mat4 capturedMatrix(const nlohmann::json& a) {
    float m[16];
    for (int i = 0; i < 16; ++i) m[i] = a[size_t(i)].get<float>();
    return glm::make_mat4(m);
}

struct MatrixDifference {
    float rotation = 0, position = 0;
};
MatrixDifference difference(const glm::mat4& a, const glm::mat4& b) {
    MatrixDifference d;
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r) d.rotation = std::max(d.rotation, std::abs(a[c][r] - b[c][r]));
    d.position = glm::length(glm::vec3(a[3]) - glm::vec3(b[3]));
    return d;
}

// Skeleton per header instance as app/game/Cinematic.cpp binds it: Lara's from lara.drm, others from their object's actor scene.
std::map<int32_t, scene::Skeleton> actorSkeletons(const cdc::BigfileSet& bf, const cine::Header& h) {
    std::vector<std::string> warnings;
    std::map<int32_t, scene::Skeleton> out;
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    std::string unit = h.unitName;
    for (auto& c : unit) c = char(std::tolower(static_cast<unsigned char>(c)));
    const auto intros = formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\" + unit + ".drm"))).intros;
    for (const auto& inst : h.instances) {
        if (inst.intro == -1) {
            out[-1] = anim::decodeSkeletons(cdc::parseDrm(*bf.read("pc-w\\lara.drm")), warnings).at(0);
            continue;
        }
        const auto i = std::find_if(intros.begin(), intros.end(), [&](const auto& x) { return x.uniqueId == inst.intro; });
        if (i == intros.end() || !names.contains(i->objectId)) continue;
        const auto s = cine::actorScene(bf, names.at(i->objectId), inst.bones);
        const int skeleton = s.meshes.empty() ? (s.skeletons.empty() ? -1 : 0) : s.meshes[0].skeleton;
        if (skeleton >= 0) out[inst.intro] = s.skeletons[size_t(skeleton)];
    }
    return out;
}

} // namespace

// The exe binds every header instance: track intro id == the runtime instance's unique id (0x5B38D0 Unit_LookupIntroId), Lara's track (-1) holds the
// player instance, and the tracks are exactly the header's instances.
TEST(CineReal, WineCaptureBindsTheHeaderIntros) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    for (const char* name : kWineCaptures) {
        SCOPED_TRACE(name);
        const auto capture = wineCapture(name);
        cine::Player player(stream(bf, name));
        std::set<int32_t> header, captured;
        for (const auto& inst : player.header().instances) header.insert(inst.intro);
        for (const auto& frame : capture["frames"])
            for (const auto& actor : frame["actors"]) {
                const int32_t intro = actor["intro"];
                captured.insert(intro);
                EXPECT_EQ(actor["uniqueId"].get<int32_t>(), intro);
                EXPECT_EQ(actor["isPlayer"].get<bool>(), intro == -1) << intro;
                EXPECT_TRUE(actor["trackHoldsInstance"].get<bool>()) << intro;
            }
        EXPECT_EQ(captured, header);
    }
}

// Camera: the active camera channel, its transform M, world = origin * M * Rx(-90 deg), our camera() position / forward / up / horizontal FOV, and
// the vertical FOV the exe derives for its aspect, all at the exe's frame positions (cut holds included).
TEST(CineReal, WineCaptureCameraMatchesOurs) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const glm::mat4 rotateXMinus90 = glm::rotate(glm::mat4(1.0f), -glm::half_pi<float>(), glm::vec3(1, 0, 0));
    for (const char* name : kWineCaptures) {
        SCOPED_TRACE(name);
        const auto capture = wineCapture(name);
        cine::Player player(stream(bf, name));
        MatrixDifference worst;
        float worstFov = 0;
        int frames = 0, holds = 0;
        for (const auto& frame : capture["frames"]) {
            const double position = frame["framePosition"];
            player.seek(position);
            player.origin = capturedMatrix(frame["origin"]);
            const uint32_t channel = frame["activeCameraChannel"];
            const auto camera = player.camera();
            SCOPED_TRACE("frame position " + std::to_string(position));
            // the active camera is the one camera() picked: same transform
            const auto& cameras = player.header().cameras;
            ASSERT_NE(std::find(cameras.begin(), cameras.end(), channel), cameras.end()) << channel;
            const MatrixDifference m = difference(player.transform(channel), capturedMatrix(frame["streamTransform"]));
            const glm::mat4 ours = player.origin * player.transform(channel) * rotateXMinus90, world = capturedMatrix(frame["world"]);
            const MatrixDifference w = difference(ours, world);
            EXPECT_LE(m.rotation, kRotationTolerance);
            EXPECT_LE(m.position, kPositionTolerance);
            EXPECT_LE(w.rotation, kRotationTolerance);
            EXPECT_LE(w.position, kPositionTolerance);
            EXPECT_LE(glm::length(camera.position - glm::vec3(world[3])), kPositionTolerance);
            EXPECT_LE(glm::length(camera.forward - glm::normalize(glm::vec3(world[1]))), kRotationTolerance); // the exe camera looks along +Y
            EXPECT_LE(glm::length(camera.up - glm::normalize(glm::vec3(world[2]))), kRotationTolerance);
            const float fov = std::abs(camera.horizontalFov - frame["horizontalFov"].get<float>());
            EXPECT_LE(fov, kFovTolerance);
            EXPECT_NEAR(camera.verticalFov(frame["aspect"].get<float>()), frame["verticalFov"].get<float>(), kFovTolerance);
            worst.rotation = std::max({worst.rotation, m.rotation, w.rotation}), worst.position = std::max({worst.position, m.position, w.position});
            worstFov = std::max(worstFov, fov);
            ++frames, holds += frame["cutHold"].get<int>();
        }
        EXPECT_GT(frames, 20);
        std::printf("%s: %d frames (%d cut holds), worst rotation %.2g, position %.3g, fov %.2g\n", name, frames, holds, worst.rotation, worst.position, worstFov);
    }
}

// Bones: the exe's *(instance + 0x90) bone matrices (world * fix, world's translation) for bones 0..2 of every actor, against cine::Player::bones() with
// the captured origin.
TEST(CineReal, WineCaptureBonesMatchOurs) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    for (const char* name : kWineCaptures) {
        SCOPED_TRACE(name);
        const auto capture = wineCapture(name);
        cine::Player player(stream(bf, name));
        const auto skeletons = actorSkeletons(bf, player.header());
        MatrixDifference worst;
        int compared = 0;
        for (const auto& frame : capture["frames"]) {
            const double position = frame["framePosition"];
            player.seek(position);
            player.origin = capturedMatrix(frame["origin"]);
            for (const auto& actor : frame["actors"]) {
                const int32_t intro = actor["intro"];
                const auto inst = std::find_if(player.header().instances.begin(), player.header().instances.end(), [&](const auto& i) { return i.intro == intro; });
                ASSERT_NE(inst, player.header().instances.end()) << intro;
                const auto skeleton = skeletons.find(intro);
                ASSERT_NE(skeleton, skeletons.end()) << intro;
                const auto ours = player.bones(*inst, skeleton->second);
                const auto& bones = actor["bones"];
                for (size_t b = 0; b < bones.size() && b < ours.size(); ++b) {
                    const MatrixDifference d = difference(ours[b], capturedMatrix(bones[b]));
                    EXPECT_LE(d.rotation, kRotationTolerance) << "intro " << intro << " bone " << b << " frame position " << position;
                    EXPECT_LE(d.position, kPositionTolerance) << "intro " << intro << " bone " << b << " frame position " << position;
                    worst.rotation = std::max(worst.rotation, d.rotation), worst.position = std::max(worst.position, d.position);
                    ++compared;
                }
            }
        }
        EXPECT_GT(compared, 100);
        std::printf("%s: %d bone matrices, worst rotation %.2g, position %.3g\n", name, compared, worst.rotation, worst.position);
    }
}

// ---- Cinematic characters: every bone of every actor against tru.exe ----------------------------------------------------------------------------------
// tests/data/cine/wine_bones_<stream>.json (tools/wine-ref/py/cine_bones_capture.py, hook 0x4550ED right after both bone loops of 0x454BD0
// CinematicHandlerImpl::PoseInstance): all *(instance + 0x90) matrices of each actor with at least 50 stream bones: the stream bones and the tail the exe
// fills up to the model's bone-table count (0x432430) with parent * translate(pivot). 242_val_traps: Lara's 98-bone stream (another rig, posed
// index-for-index: her torn arm is the original's too). 270_shp_escape adds amanda, co_doppelganger, co_natla and co_natla_cell_b_shatter. Both are
// started by `play` after a `goto` from the prologue, so Lara still wears lara_casual (the JSON's laraOutfit).

namespace {

const char* const kWineBoneCaptures[] = {"001_pro_corridor", "030_med_yacht", "242_val_traps", "270_shp_escape"};
// Deep chains (fingers ~8 levels, hair strands 15 links) round more often than bones 0..2: at z ~1.9e5 (float step 0.016) they land up to 4 steps
// (0.0625) from the exe.
constexpr float kDeepBonePositionTolerance = 0.1f;

// As actorSkeletons, but Lara's skeleton is her outfit's render model (World rigOutfit: the largest skeleton): the stream unit's (Level DTP +0x294),
// or `outfit` when the capture says she wore another (a `goto` keeps the outfit worn before). Outfits differ in the hair pivots 116..122.
std::map<int32_t, scene::Skeleton> cinematicSkeletons(const cdc::BigfileSet& bf, const cine::Header& h, std::string outfit = {}) {
    auto out = actorSkeletons(bf, h);
    std::string unit = h.unitName;
    for (auto& c : unit) c = char(std::tolower(static_cast<unsigned char>(c)));
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    const auto outfitId = formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\" + unit + ".drm"))).playerObjectId;
    if (outfit.empty()) outfit = outfitId && names.contains(outfitId) ? names.at(outfitId) : "lara";
    std::vector<std::string> warnings;
    auto skeletons = anim::decodeSkeletons(cdc::parseDrm(*bf.read("pc-w\\" + outfit + ".drm")), warnings);
    out[-1] = *std::max_element(skeletons.begin(), skeletons.end(), [](const auto& a, const auto& b) { return a.bones.size() < b.bones.size(); });
    return out;
}

} // namespace

TEST(CineReal, WineCaptureAllBonesMatchOurs) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    for (const char* name : kWineBoneCaptures) {
        SCOPED_TRACE(name);
        std::ifstream f(std::string(OU_SOURCE_DIR "/tests/data/cine/wine_bones_") + name + ".json");
        const auto capture = nlohmann::json::parse(f);
        cine::Player player(stream(bf, name));
        const auto skeletons = cinematicSkeletons(bf, player.header(), capture.value("laraOutfit", std::string()));
        MatrixDifference worst;
        int compared = 0, tail = 0;
        for (const auto& frame : capture["frames"]) {
            const double position = frame["framePosition"];
            player.seek(position);
            if (!frame.value("compare", true)) continue; // decoded as the exe did, not compared (a `play` start's first frame: open item)
            player.origin = capturedMatrix(frame["origin"]);
            for (const auto& actor : frame["actors"]) {
                const int32_t intro = actor["intro"];
                const auto inst = std::find_if(player.header().instances.begin(), player.header().instances.end(), [&](const auto& i) { return i.intro == intro; });
                ASSERT_NE(inst, player.header().instances.end()) << intro;
                const auto skeleton = skeletons.find(intro);
                ASSERT_NE(skeleton, skeletons.end()) << intro;
                const auto ours = player.bones(*inst, skeleton->second);
                // the exe fills exactly as many matrices as our skeleton has: stream bones, then the model's remaining bones
                EXPECT_EQ(actor["trackBones"].get<uint32_t>(), inst->bones) << intro;
                ASSERT_EQ(actor["boneCount"].get<size_t>(), ours.size()) << intro;
                const auto& bones = actor["bones"];
                ASSERT_EQ(bones.size(), ours.size()) << intro;
                for (size_t b = 0; b < ours.size(); ++b) {
                    const MatrixDifference d = difference(ours[b], capturedMatrix(bones[b]));
                    EXPECT_LE(d.rotation, kRotationTolerance) << "intro " << intro << " bone " << b << " frame position " << position;
                    EXPECT_LE(d.position, kDeepBonePositionTolerance) << "intro " << intro << " bone " << b << " frame position " << position;
                    worst.rotation = std::max(worst.rotation, d.rotation), worst.position = std::max(worst.position, d.position);
                    ++compared, tail += b >= inst->bones;
                }
            }
        }
        EXPECT_GT(tail, 100);
        std::printf("%s: %d bone matrices (%d past the stream bones), worst rotation %.2g, position %.3g\n", name, compared, tail, worst.rotation, worst.position);
    }
}

// ---- Cinematic characters: chain cloth of the other actors ----------------------------------------------------------------------------------------------
// tru.exe gives every instance whose object base +0x94 is set a chain cloth (0x5BA810 -> 0x45D0D0) and steps it in cutscenes too; the actors run its
// own solver (cine::ChainCloth, docs/formats/CINEMATICS.md "Characters: tru.exe's chain cloth solver").

TEST(CineReal, ActorClothDecodedFromObject) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    auto cloth = [&](const char* object, uint32_t bones) {
        const auto s = cine::actorScene(bf, object, bones);
        const auto m = std::find_if(s.meshes.begin(), s.meshes.end(), [](const auto& m) { return m.skeleton >= 0; });
        EXPECT_NE(m, s.meshes.end()) << object;
        return cine::actorCloth(cdc::parseDrm(*bf.read(std::string("pc-w\\") + object + ".drm")), s.skeletons[size_t(m->skeleton)]);
    };
    // amanda (+0x94 -> section 3 offset 0x23C): mode 0 = set 0 {9.8 m/s^2, damping 0.2, iterations 4 / 3, 3 substeps, drive 0.15, bone mode 2,
    // groups 0 2 1}, shape list 0: sphere on HInfo marker 1 (head 17, per link), capsule bone 17 -> bone 16, capsule marker 4 (head 17) -> bone 17
    const auto amanda = cloth("amanda", 106);
    ASSERT_EQ(amanda.groups().size(), 3u);
    for (const auto& g : amanda.groups()) {
        EXPECT_TRUE(g.active);
        EXPECT_NEAR(g.gravity, -9.8f * 100.0f * 3.1605f / 900.0f, 1e-5f);
        EXPECT_EQ(g.damping, 0.2f);
        EXPECT_EQ(g.drive, 0.15f);
        EXPECT_EQ(g.velocityIterations, 4);
        EXPECT_EQ(g.positionIterations, 3);
        EXPECT_EQ(g.substeps, 3);
        EXPECT_EQ(g.boneMode, 2);
        ASSERT_EQ(g.shapes.size(), 3u);
        EXPECT_EQ(g.shapes[0].kind, 0);
        EXPECT_EQ(g.shapes[0].impulse, 1);
        EXPECT_EQ(g.shapes[0].a.bone, 17u);
        EXPECT_NEAR(glm::distance(g.shapes[0].a.offset, glm::vec3(0, -20.4f, 2.6f)), 0, 0.1f);
        EXPECT_EQ(g.shapes[0].radius, 24.0f);
        EXPECT_EQ(g.shapes[1].a.bone, 17u);
        EXPECT_EQ(g.shapes[1].b.bone, 16u);
        EXPECT_NEAR(glm::distance(g.shapes[2].a.offset, glm::vec3(-0.6f, -8.5f, 23.4f)), 0, 0.1f);
        EXPECT_EQ(g.shapes[2].b.bone, 17u);
    }
    // group 0: 8 strands of 4 (L 4), 84 links; the roots pinned to the head (invMass 0), the rest heavier towards the root: 1 / (1 - depth / 8)
    const auto& g0 = amanda.groups()[0];
    ASSERT_EQ(g0.particles.size(), 32u);
    EXPECT_EQ(g0.strand, 4);
    EXPECT_EQ(g0.links.size(), 84u);
    for (const auto& p : g0.particles) {
        EXPECT_EQ(p.pinned, p.depth == 0);
        EXPECT_FLOAT_EQ(p.invMass, p.pinned ? 0.0f : 1.0f / (1.0f - float(p.depth) / 8.0f));
        if (!p.pinned) EXPECT_EQ(g0.particles[size_t(p.pred)].depth + 1, p.depth);
    }
    for (size_t k = 1; k < g0.order.size(); ++k) EXPECT_LE(g0.particles[g0.order[k - 1]].depth, g0.particles[g0.order[k]].depth);
    // co_natla: 3 particles on bones 195 (pinned to bone 9) / 196 / 197, bone mode 1 (bind directions of 2 links each and their cross products)
    const auto natla = cloth("co_natla", 195);
    ASSERT_FALSE(natla.empty());
    EXPECT_EQ(natla.groups()[0].boneMode, 1);
    ASSERT_EQ(natla.groups()[0].particles.size(), 3u);
    EXPECT_EQ(natla.groups()[0].particles[0].influences.at(0).bone, 9u);
    for (const char* outfit : {"lara", "lara_casual"}) {
        std::vector<std::string> warnings;
        auto skeletons = anim::decodeSkeletons(cdc::parseDrm(*bf.read(std::string("pc-w\\") + outfit + ".drm")), warnings);
        const auto& skeleton = *std::max_element(skeletons.begin(), skeletons.end(), [](const auto& a, const auto& b) { return a.bones.size() < b.bones.size(); });
        const auto lara = cine::actorCloth(cdc::parseDrm(*bf.read(std::string("pc-w\\") + outfit + ".drm")), skeleton);
        // Lara (cutscenes run it; play keeps game::laraHair): the ponytail 116.. (7 in one strand, bone mode 2, damping 0.1, 9 shapes) and the two
        // front strands 123.. / 138.. (15 particles, strands of 5, bone mode 1, damping 0.25, 4 shapes); 4 / 2 iterations, 3 substeps, no drive
        ASSERT_EQ(lara.groups().size(), 3u) << outfit;
        for (size_t k = 0; k < 3; ++k) {
            const auto& g = lara.groups()[k];
            EXPECT_EQ(g.particles.size(), k ? 15u : 7u) << outfit << " group " << k;
            EXPECT_EQ(g.strand, k ? 5 : 7);
            EXPECT_EQ(g.boneMode, k ? 1 : 2);
            EXPECT_EQ(g.damping, k ? 0.25f : 0.1f);
            EXPECT_EQ(g.shapes.size(), k ? 4u : 9u);
            EXPECT_EQ(g.particles.at(0).bone, k == 0 ? 116u : k == 1 ? 123u : 138u);
            EXPECT_EQ(g.velocityIterations, 4);
            EXPECT_EQ(g.positionIterations, 2);
            EXPECT_EQ(g.substeps, 3);
            EXPECT_EQ(g.drive, 0.0f);
        }
    }
    EXPECT_FALSE(cloth("co_amelia_temp", 113).empty());
    // +0x94 null: rigid as in the exe (030_med_yacht's co_alister: Wine tail bones on parent * pivot)
    EXPECT_TRUE(cloth("co_alister", 93).empty());
    EXPECT_TRUE(cloth("zip", 118).empty());
}

// tests/data/cine/wine_cloth_<stream>.json (tools/wine-ref/py/cine_bones_capture.py clothdata, the captures of wine_bones_<stream>.json): every
// game frame's stream position and, per actor (270: amanda 1386, Natla 1400, the doppelganger 1393, Lara; 001: Lara), the chain bones' distance from
// the stream's rigid pose (median and 90th percentile over 6 400 / 440 game frames), the length of each bone's two nearest neighbour links against
// its rigid length (median, 95th percentile), and every bone's distance from the rigid pose on the game frames of the resets (270: 27; settled 15
// frames: 0x45CA90; 001's capture predates the reset field). Lara's hair is her outfit's chain cloth as everyone's (ponytail mode 2, front mode 1).
TEST(CineReal, ActorClothMatchesTheExePerBone) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    for (const std::string name : {"270_shp_escape", "001_pro_corridor"}) {
        SCOPED_TRACE(name);
        std::ifstream f(OU_SOURCE_DIR "/tests/data/cine/wine_cloth_" + name + ".json");
        const auto wine = nlohmann::json::parse(f);
        cine::Player player(stream(bf, name));
        std::map<int, std::string> objects{{1386, "amanda"}, {1400, "co_natla"}, {1393, "co_doppelganger"}};
        { // Lara: the capture's outfit, else the stream unit's (as cinematicSkeletons)
            std::string unit = player.header().unitName;
            for (auto& c : unit) c = char(std::tolower(static_cast<unsigned char>(c)));
            const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
            const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
            const auto outfitId = formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\" + unit + ".drm"))).playerObjectId;
            objects[-1] = wine.value("laraOutfit", outfitId && names.contains(outfitId) ? names.at(outfitId) : std::string("lara"));
        }
        const auto laraSkeleton = cinematicSkeletons(bf, player.header(), objects[-1]).at(-1);
        struct Actor {
            const nlohmann::json* wine;
            const cine::Instance* inst;
            scene::Skeleton skeleton;
            cine::ActorCloth cloth;
            std::vector<std::vector<float>> offsets;            // per bone, per compared frame
            std::vector<std::vector<float>> ratios;             // per Wine link
            std::map<int, std::vector<float>> afterReset;       // game frame -> per bone
        };
        std::vector<Actor> actors;
        for (const auto& a : wine["actors"]) {
            const int intro = a["intro"];
            const auto inst = std::find_if(player.header().instances.begin(), player.header().instances.end(), [&](const auto& i) { return i.intro == intro; });
            ASSERT_NE(inst, player.header().instances.end());
            scene::Skeleton skeleton = laraSkeleton;
            if (intro != -1) {
                const auto scene = cine::actorScene(bf, objects.at(intro), inst->bones);
                const auto mesh = std::find_if(scene.meshes.begin(), scene.meshes.end(), [](const auto& m) { return m.skeleton >= 0; });
                ASSERT_NE(mesh, scene.meshes.end());
                skeleton = scene.skeletons[size_t(mesh->skeleton)];
            }
            Actor& x = actors.emplace_back(Actor{&a, &*inst, std::move(skeleton), {}, {}, {}, {}});
            x.cloth.chain = cine::actorCloth(cdc::parseDrm(*bf.read("pc-w\\" + objects.at(intro) + ".drm")), x.skeleton);
            ASSERT_FALSE(x.cloth.chain.empty());
            x.offsets.resize(x.skeleton.bones.size() - a["firstBone"].get<size_t>());
            x.ratios.resize(a["links"].size());
        }
        std::set<int> resetFrames;
        for (const auto& r : wine["actors"][0]["afterReset"]) resetFrames.insert(r["gameFrame"].get<int>());
        for (const auto& frame : wine["frames"]) { // the exe's game frames: its stream position each
            const int game = frame[0];
            const double position = frame[1];
            player.seek(position);
            for (auto& x : actors) {
                auto bones = player.bones(*x.inst, x.skeleton);
                const std::vector<glm::mat4> rigid = bones;
                x.cloth.pose(bones, 1.0 / 60, player);
                const size_t first = (*x.wine)["firstBone"];
                std::vector<float> off;
                for (size_t b = first; b < bones.size(); ++b) {
                    off.push_back(glm::distance(glm::vec3(bones[b][3]), glm::vec3(rigid[b][3])));
                    ASSERT_TRUE(std::isfinite(off.back())) << "game frame " << game << " bone " << b;
                }
                if (resetFrames.contains(game)) x.afterReset[game] = off;
                if (position < 2) continue;
                for (size_t b = 0; b < off.size(); ++b) x.offsets[b].push_back(off[b]);
                for (size_t l = 0; l < x.ratios.size(); ++l) {
                    const auto& link = (*x.wine)["links"][l];
                    const size_t a = link[0], b = link[1];
                    x.ratios[l].push_back(glm::distance(glm::vec3(bones[a][3]), glm::vec3(bones[b][3])) / glm::distance(glm::vec3(rigid[a][3]), glm::vec3(rigid[b][3])));
                }
            }
        }
        auto quantile = [](std::vector<float> v, double q) {
            std::ranges::sort(v);
            return v.empty() ? 0.0f : v[std::min(v.size() - 1, size_t(q * double(v.size())))];
        };
        for (auto& x : actors) {
            const int intro = (*x.wine)["intro"];
            const size_t first = (*x.wine)["firstBone"];
            float worstMedian = 0, worstHigh = 0, worstReset = 0, worstStretch = 0, worstStretchHigh = 0, largestStretch = 0;
            std::vector<float> oursMedians, exeMedians;
            for (size_t b = 0; b < x.offsets.size(); ++b) {
                const float ours = quantile(x.offsets[b], 0.5), exe = (*x.wine)["offset"][b][0];
                oursMedians.push_back(ours), exeMedians.push_back(exe);
                worstMedian = std::max(worstMedian, std::fabs(ours - exe));
                worstHigh = std::max(worstHigh, std::fabs(quantile(x.offsets[b], 0.9) - (*x.wine)["offset"][b][1].get<float>()));
                EXPECT_NEAR(ours, exe, 0.5f) << objects.at(intro) << " bone " << first + b << ": median distance from the rigid pose";
                EXPECT_NEAR(quantile(x.offsets[b], 0.9), (*x.wine)["offset"][b][1].get<float>(), 2.0f) << objects.at(intro) << " bone " << first + b;
            }
            for (size_t l = 0; l < x.ratios.size(); ++l) {
                const auto& link = (*x.wine)["links"][l];
                const float median = quantile(x.ratios[l], 0.5), high = quantile(x.ratios[l], 0.95);
                worstStretch = std::max(worstStretch, std::fabs(median - link[3].get<float>()));
                worstStretchHigh = std::max(worstStretchHigh, std::fabs(high - link[4].get<float>()) / link[4].get<float>());
                largestStretch = std::max(largestStretch, link[4].get<float>());
                EXPECT_NEAR(median, link[3].get<float>(), 0.01f) << objects.at(intro) << " link " << link[0] << "-" << link[1] << ": median length / rigid";
                EXPECT_NEAR(high, link[4].get<float>(), link[4].get<float>() * 0.05f) << objects.at(intro) << " link " << link[0] << "-" << link[1];
            }
            int resets = 0;
            for (const auto& r : (*x.wine)["afterReset"]) {
                const int game = r["gameFrame"];
                if (!x.afterReset.contains(game)) continue;
                ++resets;
                for (size_t b = 0; b < r["offsets"].size(); ++b) {
                    const float ours = x.afterReset[game][b], exe = r["offsets"][b];
                    worstReset = std::max(worstReset, std::fabs(ours - exe));
                    // the first: the exe's last-frame matrices are the intro placement's (0x4561C0), ours this pose [U]: up to 1.7 on the doppelganger's tips
                    const float tolerance = game == wine["frames"][0][0].get<int>() ? 2.5f : 1.5f;
                    EXPECT_NEAR(ours, exe, tolerance) << objects.at(intro) << " bone " << first + b << " settled at the reset of game frame " << game;
                }
            }
            EXPECT_EQ(resets, int((*x.wine)["afterReset"].size()));
            std::printf("%s: distance from the rigid pose, median over bones ours %.1f exe %.1f, worst bone median %.2f / 90th %.2f; link length / rigid "
                        "worst median %.4f, 95th %.1f%% (exe up to %.2f); settled after the resets worst bone %.2f\n",
                        objects.at(intro).c_str(), quantile(oursMedians, 0.5), quantile(exeMedians, 0.5), worstMedian, worstHigh, worstStretch,
                        worstStretchHigh * 100, largestStretch, worstReset);
        }
    }
}

// Wine capture of tru.exe 1.1.0.0 playing 270_shp_escape (tools/wine-ref/sessions/cine_bones_capture.sh, pose hook at 0x454BD0): the frames each
// track's cloth reset is armed for (+0x3C), all armed while the decoded frame (handler +0x2C) is one less (0x457100 on CinePlayer_IsCutAhead).
// Where each reset leaves the cloth: ActorClothMatchesTheExePerBone (the reset keeps the links' accumulated impulses: 0x45BAA0 writes particles only).
constexpr int kExeClothResetFrames270[] = {2,    655,  782,  1284, 1514, 1552, 1601, 1733, 1891, 1959, 2033, 2132, 2177, 2195,
                                           2243, 2291, 2332, 2353, 2395, 2476, 2518, 2568, 2758, 2831, 2876, 2926, 3053};

TEST(CineReal, ActorClothResetsAtTheExesCutFrames) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    cine::Player player(stream(bf, "270_shp_escape"));
    const auto inst = std::find_if(player.header().instances.begin(), player.header().instances.end(), [](const auto& i) { return i.intro == 1386; });
    ASSERT_NE(inst, player.header().instances.end());
    const auto scene = cine::actorScene(bf, "amanda", inst->bones);
    const auto mesh = std::find_if(scene.meshes.begin(), scene.meshes.end(), [](const auto& m) { return m.skeleton >= 0; });
    ASSERT_NE(mesh, scene.meshes.end());
    const auto& skeleton = scene.skeletons[size_t(mesh->skeleton)];
    const auto object = cdc::parseDrm(*bf.read("pc-w\\amanda.drm"));
    cine::ActorCloth cloth;
    cloth.chain = cine::actorCloth(object, skeleton);
    std::vector<int> armed;
    int lastArmed = -1, resets = 0;
    for (int step = 0; step <= 2 * 3100; ++step) { // the exe's 60 Hz game frames: half a stream frame each
        player.seek(step * 0.5);
        if (const int cut = player.clothResetFrame(); cut != lastArmed && cut > 0) {
            EXPECT_EQ(cut, player.decodedFrame() + 1) << "armed at decoded frame " << player.decodedFrame();
            armed.push_back(cut), lastArmed = cut;
        }
        auto bones = player.bones(*inst, skeleton);
        if (player.decodedFrame() == lastArmed && cloth.consumedReset != lastArmed) ++resets;
        cloth.pose(bones, 0.5 / cine::kFps, player);
        if (player.decodedFrame() >= lastArmed) EXPECT_EQ(cloth.consumedReset, lastArmed) << "decoded frame " << player.decodedFrame(); // reset there
    }
    EXPECT_EQ(armed, std::vector<int>(std::begin(kExeClothResetFrames270), std::end(kExeClothResetFrames270)));
    EXPECT_EQ(resets, int(std::size(kExeClothResetFrames270)) - 1); // frame 2: the start already settled it
}

// The yacht laptop's picture (docs/formats/CINEMATICS.md "Lara's outfit and carried items"): the camera records its monitors film through are
// left-handed, so tru.exe (0x6D1680 copies the record into the camera matrix) shows the mirror image of a look/up camera.
TEST(CineReal, LaptopCameraRecordsMirrorThePicture) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    for (const char* name : {"030_med_yacht", "080_tha_yacht", "110_tha_yachtexit"}) {
        SCOPED_TRACE(name);
        const auto h = cine::parseHeader(stream(bf, name));
        std::string unit = h.unitName;
        for (auto& c : unit) c = char(std::tolower(static_cast<unsigned char>(c)));
        const auto u = formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\" + unit + ".drm")));
        int monitors = 0;
        for (const auto& inst : h.instances)
            for (const auto& in : u.intros)
                if (in.uniqueId == inst.intro && in.monitor && !in.monitor->mirrorMode && in.monitor->cameraRecord >= 0) {
                    EXPECT_TRUE(cine::recordMirrorsPicture(u.cameraRecords.at(size_t(in.monitor->cameraRecord))));
                    ++monitors;
                }
        EXPECT_EQ(monitors, 1);
    }
    std::array<float, 16> rightHanded{};
    rightHanded[0] = 1, rightHanded[6] = 1, rightHanded[9] = 1, rightHanded[15] = 1; // right x, up z, look y: right = look x up (the gameplay camera)
    EXPECT_FALSE(cine::recordMirrorsPicture(rightHanded));
}

// Mirroring a screen's picture flips u on the screen's vertices only: a vertex the frame also draws is copied, the frame keeps its own.
TEST(Cine, MonitorPictureMirrorsOnlyTheScreen) {
    scene::MeshData m;
    for (const float u : {0.1f, 0.9f, 0.9f, 0.5f}) {
        scene::Vertex v{};
        v.uv[0] = u, v.uv[1] = 0.25f;
        m.vertices.push_back(v);
    }
    m.skin.resize(4);
    m.skin[2].bone[0] = 7;
    m.indices = {0, 1, 2, 2, 1, 3}; // screen: 0 1 2, frame: 2 1 3 (shares 1 and 2)
    m.submeshes.resize(2);
    m.submeshes[0].firstIndex = 0, m.submeshes[0].indexCount = 3;
    m.submeshes[1].firstIndex = 3, m.submeshes[1].indexCount = 3;
    m.key = 42;
    const std::vector<size_t> screen{0};
    cine::mirrorPictureU(m, screen);
    ASSERT_EQ(m.vertices.size(), 6u);
    ASSERT_EQ(m.skin.size(), 6u);
    EXPECT_FLOAT_EQ(m.vertices[m.indices[0]].uv[0], 0.9f);
    EXPECT_FLOAT_EQ(m.vertices[m.indices[1]].uv[0], 0.1f);
    EXPECT_FLOAT_EQ(m.vertices[m.indices[2]].uv[0], 0.1f);
    EXPECT_EQ(m.skin[m.indices[2]].bone[0], 7);
    for (int k = 3; k < 6; ++k) EXPECT_EQ(m.indices[size_t(k)], std::vector<uint32_t>({2, 1, 3})[size_t(k - 3)]);
    EXPECT_FLOAT_EQ(m.vertices[1].uv[0], 0.9f);
    EXPECT_FLOAT_EQ(m.vertices[3].uv[0], 0.5f);
    EXPECT_EQ(m.key, 0u);
}

// The cutscene light-probe colour (Player::probeColour, CINEMATICS.md "Cutscene light probes"): the light rig's var channels 0-2, which tru.exe
// writes to 0xAD7CB0 (0x773190 -> 0xFAE690 -> 0x773BF0) and multiplies every sampled probe by. Read under Wine (CineLight23): 080_tha_yacht
// frames 450, 800 and 1000 hold 0.2730 0.2740 0.2721, 220_mex_exit frames 106 and 355 hold 1. Up to 0.71 cutscenes left the probes at full strength.
TEST(CineReal, ProbeColourMatchesTheExe) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    cine::Player yacht(stream(bf, "080_tha_yacht"));
    for (const double frame : {450.0, 800.0, 1000.0}) {
        yacht.seek(frame);
        const glm::vec3 c = yacht.probeColour();
        EXPECT_NEAR(c.r, 0.2730f, 5e-4f) << frame;
        EXPECT_NEAR(c.g, 0.2740f, 5e-4f) << frame;
        EXPECT_NEAR(c.b, 0.2721f, 5e-4f) << frame;
    }
    cine::Player ending(stream(bf, "220_mex_exit"));
    for (const double frame : {106.0, 355.0}) {
        ending.seek(frame);
        EXPECT_EQ(ending.probeColour(), glm::vec3(1.0f)) << frame;
    }
}

// Unit lights reach cutscene actors through their record mask (scene::Light::recordMask, 0x5C6530 Light_ApplyRecordOverrides; CINEMATICS.md
// "Cutscene lighting"). Under Wine (CineLight23) the actors of 080_tha_yacht frame 450 (receiver mask = instance ch2 = 16) get the 5 rig lights and
// no unit light: the unit's lights carry 0x8300000F. Up to 0.71 unit lights had every bit and lit the actors too.
TEST(CineReal, UnitLightMasksMissTheActors) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    for (const char* n : {"080_tha_yacht", "030_med_yacht"}) {
        cine::Player p(stream(bf, n));
        p.seek(0);
        std::string unit = p.header().unitName;
        for (auto& ch : unit) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        const auto lights = formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\" + unit + ".drm"))).environment.lights;
        ASSERT_FALSE(lights.empty()) << n;
        const auto lara = std::find_if(p.header().instances.begin(), p.header().instances.end(), [](const auto& in) { return in.intro == -1; });
        ASSERT_NE(lara, p.header().instances.end()) << n;
        const uint32_t receiver = uint32_t(std::lround(p.raw(lara->channel + 2)));
        EXPECT_EQ(receiver, 16u) << n;
        int standard = 0;
        for (const auto& l : lights) {
            EXPECT_EQ(l.recordMask & receiver, 0u) << n << " light mask " << std::hex << l.recordMask;
            standard += l.recordMask == 0x8300000Fu;
        }
        if (std::string(n) == "080_tha_yacht") EXPECT_EQ(standard, int(lights.size()));
        else EXPECT_GT(standard, int(lights.size()) / 2) << n;
    }
}

// A posed rig light is a shadow light (light-set slots 0-2, at most 3) only with ch7 set (cine::poseLight; 0x50A080 CastsShadows = +0xC5 bit 2, set
// through 0x50A3A0 from ch7, AND the template DTP's +0x144C). 220_mex_exit frame 106: lights 0 and 1 have ch7 = 1, lights 2-5 are plain. Up to 0.71
// all 6 counted as shadow lights (the template has +0x144C), so the actors kept 3 and lost the cool fill lights 3-5.
TEST(CineReal, RigShadowLightsFollowChannel7) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    cine::Player p(stream(bf, "220_mex_exit"));
    p.seek(106);
    const scene::Skeleton one{{scene::Bone{}}, 0, {}};
    std::vector<bool> shadow, plainTemplate;
    for (const auto& in : p.header().instances)
        for (const auto& pose : p.lights(in, p.bones(in, one))) {
            scene::Light l;
            cine::poseLight(l, true, pose);
            shadow.push_back(l.shadow);
            cine::poseLight(l, false, pose);
            plainTemplate.push_back(l.shadow);
        }
    EXPECT_EQ(shadow, (std::vector<bool>{true, true, false, false, false, false}));
    EXPECT_EQ(plainTemplate, std::vector<bool>(6, false));
}
// ---- Level instances' birth animation (CineCharacters23) -------------------------------------------------------
// tru.exe 0x5BA810 INSTANCE_InitFromObject starts every instance on its object's default animation (ObjectBase +0xB8, frame 0). l7_yggdrasil's
// co_amelia_temp 8790 (at the 310_hel_saved stream origin) holds clip "pose" frame 0, whose root track carries her 2449 units off her
// intro: Wine reads her bone-0 / bone-1 matrices at (36.28, 4610.10, -683.21) / (42.85, 2161.55, -354.81) [O]. Ours drew her in the bind pose at the intro, a T-pose figure behind
// 310's fighters.
TEST(CineReal, LevelInstanceStandsInItsBirthAnimation) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto sc = formats::loadLevelScene(bf, "pc-w\\l7_yggdrasil.drm");
    const scene::MeshData* amelia = nullptr;
    for (const auto& m : sc.meshes)
        if (m.origin.ends_with(" @intro 8790") && !m.skin.empty()) amelia = &m;
    ASSERT_NE(amelia, nullptr);
    ASSERT_GT(amelia->birthPalette.size(), 1u);
    const glm::mat4 skin = glm::make_mat4(amelia->birthPalette[1].data()); // bone 1's bind origin: pivot (0, 0, 325.72) over bone 0
    const glm::vec3 bone1 = glm::vec3(glm::make_mat4(amelia->transform) * skin * glm::vec4(0, 0, 325.72f, 1));
    // Wine's bone 1 less its bone 0 (the intro, 36.28 4610.10 -683.21 in Wine's world; unit-local (0, 0, 0) here)
    EXPECT_NEAR(bone1.x, 42.85f - 36.28f, 0.05f);
    EXPECT_NEAR(bone1.y, 2161.55f - 4610.10f, 0.05f);
    EXPECT_NEAR(bone1.z, -354.81f + 683.21f, 0.05f);
}

// ---- rigid bodies with several models: atoms hinged on the first ride it (formats::rigidBodyModelsOnBody) ----
// 195_mex_lords f75 (Wine): the seated statue on throne 5711 (ca_rb_active_throne_b) holds a sceptre, its model 1 (hinge marker 1 on
// atom 0). Ours drew only model 0. The other multi-model rigid bodies keep model 0 alone (no marker per model, or no hinge on atom 0).
TEST(CineScenes, ThroneStatueHoldsItsSceptre) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const auto models = [&](const char* object) { return formats::rigidBodyModelsOnBody(cdc::parseDrm(*bf.read(std::string("pc-w\\") + object + ".drm"))); };
    EXPECT_EQ(models("ca_rb_active_throne_b"), std::vector<uint32_t>{1});
    EXPECT_EQ(formats::rigidBodyModelsOnBody(cdc::parseDrm(*bf.read("pc-w\\ca_rb_active_throne_b.drm")), true),
              (std::vector<uint32_t>{1, 2, 3}));
    for (const char* other : {"ca_rb_crusher_slim", "ca_rb_calendar_center_a", "ar_rb_falling_bridge", "ms_rb_tomb_gate"})
        EXPECT_TRUE(models(other).empty()) << other;
    const auto sc = formats::loadLevelScene(bf, "pc-w\\l4_traprooms.drm");
    size_t sceptre = 0;
    for (const auto& m : sc.meshes)
        if (m.origin.ends_with(" @intro 5711 @section 1") && m.vertices.size() == 688) ++sceptre; // model 1 on its own hinge
    EXPECT_EQ(sceptre, 1u);
}
