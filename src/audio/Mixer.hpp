// Software mixer on an SDL3 audio stream: sound registry (DRM Wave sections by section id),
// voices with volume / pan / pitch / loop, 3D attenuation + panning from a listener, buses,
// and music voices with a master gain and per-stem gains (.mul music = stereo stem pairs).
// mix() is renderer-style pure code; openDevice() attaches it to the default playback device.
#pragma once

#include "audio/Audio.hpp"
#include "audio/Dsp.hpp"

#include <glm/vec3.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

struct SDL_AudioStream;

namespace ou::audio {

using VoiceId = uint32_t; // 0 = invalid

enum class Bus : uint8_t { Sfx, Voice, Music, Count };

struct PlayParams {
    float volume = 1;
    float pan = 0;   // -1 left .. 1 right; added to the 3D pan
    float pitch = 1; // playback-rate multiplier
    bool loop = false; // wraps at Pcm::loopEnd (or the end) to Pcm::loopStart (or 0)
    Bus bus = Bus::Sfx;
    std::optional<glm::vec3> position{}; // world position; nullopt = 2D
    float minDistance = 1, maxDistance = 10000; // FSB4 defaults seen in every TRU bank
    // In-world voice (default): setWorldPaused / stopWorld act on it. Menu sounds and the main menu's movie sound
    // pass false.
    bool world = true;
    // DSPs over this voice's stereo output, in order (SoundPlex Effect nodes, its sound category's DSP).
    std::vector<Effect> effects{};
    // globalsoundinfo sound category (AUDIO.md §9.15) whose volume, scaled by its parents', multiplies this voice
    // (setCategoryGains); -1: none, never ducked.
    int32_t category = -1;
};

struct Listener {
    glm::vec3 position{0}, forward{0, 1, 0}, up{0, 0, 1}; // game frame is Z-up
};

// gain = f(distance, minDistance, maxDistance). Default: FMOD-style inverse rolloff,
// min / clamp(d, min, max).
using Attenuation = std::function<float(float, float, float)>;

// A streamed room can decode its samples without registering sound IDs before it joins.
struct DecodedWaves {
    explicit DecodedWaves(const cdc::Drm& drm);
    std::vector<std::pair<uint32_t, std::shared_ptr<const Pcm>>> samples;
};

class Mixer {
public:
    explicit Mixer(uint32_t outputRate = 48000);
    ~Mixer();
    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;

    // Opens the default SDL playback device (inits the SDL audio subsystem). False on failure;
    // SDL_GetError() has the reason. mix() works without a device.
    bool openDevice();
    void closeDevice();
    uint32_t outputRate() const { return rate_; }

    // Renders `frames` interleaved stereo float frames into out[0 .. 2*frames) (overwrites).
    void mix(float* out, size_t frames);

    // ---- sounds by id (game: Wave section ids) ----
    void addSound(uint32_t id, std::shared_ptr<const Pcm> pcm);
    size_t addWaves(const cdc::Drm& drm); // every Wave section, keyed by section id; returns count
    size_t addWaves(const DecodedWaves& waves);
    bool hasSound(uint32_t id) const;
    std::shared_ptr<const Pcm> sound(uint32_t id) const; // null if unknown

    VoiceId play(uint32_t soundId, const PlayParams& p = {}); // 0 if the id is unknown
    VoiceId play(std::shared_ptr<const Pcm> pcm, const PlayParams& p = {});
    // Voice lines (.mul decoded with decodeMul): Bus::Voice, 2D.
    VoiceId playVoice(std::shared_ptr<const Pcm> pcm, float volume = 1);
    void stop(VoiceId v, float fadeSeconds = 0);
    bool playing(VoiceId v) const;
    // Seconds of the voice's source played so far, every loop pass counted (its playback clock: what tru.exe's music
    // clock 0x595250 Music_UpdateStreamClock reads from the stream, Wine-measured not to restart at the .mul loop), nullopt once it ended.
    std::optional<double> position(VoiceId v) const;
    void setVolume(VoiceId v, float volume);
    void setPosition(VoiceId v, glm::vec3 position);
    void setPitch(VoiceId v, float pitch);

    // ---- music: a world voice on Bus::Music per playing track (audio::MusicPlayer drives one per slot) ----
    // Loops from Pcm::loopStart when it has one. gain: the voice's master (the exe's Mus slot +0x38 masterVolume); stemGains: per
    // stereo pair (channels 2k, 2k+1), missing entries = 1. setMusic ramps the master linearly over rampSeconds (the
    // caller's tick, so per-tick gain steps do not click) and sets the stem gains at once. stop() ends it.
    VoiceId playMusic(std::shared_ptr<const Pcm> pcm, float gain = 1, std::vector<float> stemGains = {}, int32_t category = -1);
    void setMusic(VoiceId v, float gain, std::vector<float> stemGains, float rampSeconds = 0);

    // The pause menu / PDA: world voices of the Sfx and Music buses hold their position and stay silent (tru.exe
    // 0x5874B0 SOUND_PauseWorldSound pauses the sound categories globalsoundinfo lists: music, sfx, movie; the voice category is not in the
    // list, so Bus::Voice plays on). Quit to menu / new game / load: stopWorld ends every world voice (0x593D10 SOUND_StopAllWorldSounds).
    void setWorldPaused(bool paused);
    void stopWorld(float fadeSeconds = 0);

    void setListener(const Listener& l);
    void setBusVolume(Bus b, float volume);
    // Per sound category, the volume its voices play at: the category's own volume times its parents' (the exe's
    // nested FMOD channel groups, 0x58DD80 SoundCategories_Update; script `soundgroup` fades, AUDIO.md §9.15). Index =
    // category, missing = 1. Each gain moves linearly over rampSeconds of output (the caller's tick, as setMusic).
    void setCategoryGains(const std::vector<float>& gains, float rampSeconds = 0);
    void setAttenuation(Attenuation a);
    size_t activeVoices() const;
    // The SFX reverb environment (script `reverb` native; AUDIO.md §9.15). World voices of the Sfx and Voice buses feed it
    // [I: the exe hangs the unit on the master group's DSP head]; kReverbOff (the default) is silent.
    void setReverb(const SfxReverbProps& p);
    SfxReverbProps reverb() const;

private:
    struct Voice {
        VoiceId id;
        std::shared_ptr<const Pcm> pcm;
        PlayParams params;
        double pos = 0, step = 1; // source frames
        double played = 0;        // source frames advanced, every loop pass counted (position())
        float fade = 1, fadeTarget = 1, fadeStep = 0; // per output frame
        bool stopAtSilence = false, done = false;
        std::vector<float> stemGains{};
        std::vector<std::unique_ptr<Dsp>> dsp{};
    };
    VoiceId start(std::shared_ptr<const Pcm> pcm, const PlayParams& p, float fadeIn); // locked
    Voice* find(VoiceId v);
    const Voice* find(VoiceId v) const;
    void fadeTo(Voice& v, float target, float seconds, bool stopAfter);
    static void sdlCallback(void* self, SDL_AudioStream* s, int additional, int total);

    uint32_t rate_;
    mutable std::mutex mutex_;
    std::vector<Voice> voices_;
    std::unordered_map<uint32_t, std::shared_ptr<const Pcm>> sounds_;
    VoiceId nextId_ = 1;
    Listener listener_;
    float bus_[size_t(Bus::Count)] = {1, 1, 1};
    struct CategoryGain { float value = 1, target = 1, step = 0; }; // step per output frame
    std::vector<CategoryGain> categories_;
    bool worldPaused_ = false;
    Attenuation atten_;
    SDL_AudioStream* stream_ = nullptr;
    std::vector<float> scratch_;
    std::vector<float> voiceBuf_, send_; // per-voice render and reverb send (mix thread)
    SfxReverb reverb_;
};

} // namespace ou::audio
