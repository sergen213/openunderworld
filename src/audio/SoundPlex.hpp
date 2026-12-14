// TR8 SoundPlex sound graphs (DTP data), sfxmarker ambient emitters and a player that runs them on the Mixer.
// Layouts and evidence: docs/formats/AUDIO.md §9.
#pragma once

#include "audio/Dsp.hpp"
#include "audio/Mixer.hpp"

#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace ou::audio {

// Node type = tru.exe SoundPlexCollection::Create (0x5920B0 SoundPlexCollection_Create) switch case.
enum class PlexType : uint8_t {
    Silence = 0, Reference, Wave, Stream, Assignment, Envelope, ChoiceList, MaterialList, Selector, Reaction,
    Sequence, Overlap, Effect, Oscillator,
};
struct Plex {
    PlexType type = PlexType::Silence;
    uint32_t id = 0;        // Reference: DTP id; Wave: Wave section id
    std::string stream;     // Stream: .mul path without extension ("vo\\lara\\sc_01_05_hint")
    float volume = 1, volumeVar = 0; // Assignment: volume ± variance; Stream: u16 +6 percent / 100
    float delay = 0, delayVar = 0;   // Assignment start delay (s); Silence / Oscillator: duration in `delay`
    float semitones = 0, semitonesVar = 0; // Assignment [5..6]: pitch offset ± variance (0x590970 calls 0x582CA0 Sound_VarySemitones on them; 0x591480 plays the voice at its Wave's default frequency x 2^(offset / 12))
    float maxDistance = 0;  // Assignment float [14] when > 0 [I]
    uint32_t category = 0;  // Assignment [16]: globalsoundinfo sound category (0x590970 cdc::SoundPlexAssignment::SoundPlexAssignment; its DSP: SoundCategories)
    uint8_t mode = 0;       // ChoiceList pick: 0 random, 1 random without repeat, 2 shuffle, 3 in order (0x587920 SoundPlex_CreateChoiceList);
                            // Oscillator: FMOD waveform 0 sine, 1 square, 2 saw up, 3 saw down, 4 triangle, 5 noise
    float rate = 0;         // Oscillator: tone frequency (Hz)
    Effect effect;          // Effect (0x58DEF0 cdc::SoundPlexEffect::SoundPlexEffect): {Plex* child, u16 type, u16, params*} -> one FMOD DSP over the child
    std::vector<Plex> children;
    std::vector<std::pair<float, float>> delays; // Overlap per-child start delay {value, variance}
    // MaterialList (0x583960 SoundPlexMaterialList_FindEntry) / Selector (0x583490 SoundPlex_SelectorPick): children are References to DTP ids, picked by key (surface
    // material; Selector: 0xFFFFFFFF = default entry).
    std::vector<uint32_t> keys;
    // Envelope (0x590CE0 cdc::SoundPlexEnvelope::SoundPlexEnvelope / 0x587A90 cdc::SoundPlexEnvelope::StepCurveKey / 0x587B80 cdc::SoundPlexEnvelope::Stop): curves of {time s, value} keys from key 0, linear between keys; param 0
    // = volume [I: shape]. Reaching key loopEnd while not released jumps back to loopStart (loopStart == loopEnd: holds
    // there = sustain); loopEnd without loopStart only marks the release point. Stopping releases: `release` curves
    // (u16 +2 == 0) go on from loopEnd (else the last key) towards the following keys; an envelope without such a curve
    // or a sustain stops at once. A volume curve past its last key with value 0 ends the voice.
    struct Curve {
        uint16_t param = 0;
        bool release = false;
        int32_t loopStart = -1, loopEnd = -1; // header ints, overridden by key flags bit 0 / bit 1
        std::vector<std::pair<float, float>> keys;
        float value(float t, float releasedAt, bool* ended = nullptr) const; // at t s after the envelope started
    };
    std::vector<Curve> curves;
    // Reaction (0x590F30 cdc::SoundPlexReaction::SoundPlexReaction / 0x592640 cdc::SoundPlexReaction::Update / 0x587FF0 SoundPlexReaction_MapValue): game parameters (SoundPlayer::setParam) mapped onto the child's
    // volume (output 0) / pitch in semitones (output 1): x in [inMin, inMax] -> normalised -> piecewise-linear curve ->
    // outMin + (outMax - outMin) * y; `add` combines additively (map bit 0x100), else multiplies.
    struct Map {
        uint8_t input = 0, output = 0;
        bool add = false, random = false; // random: input byte 0xFF, a uniform pick in [outMin, outMax]
        bool absolute = true, negate = false; // map bits 12-13: 0 negative inputs use |x|, 2 always negated
        bool zeroBelow = false, zeroAbove = false; // map bits 0x4000 / 0x8000: 0 outside [inMin, inMax]
        float inMin = 0, inMax = 1, outMin = 0, outMax = 1;
        std::vector<std::pair<float, float>> keys;
    };
    std::vector<Map> maps;
    mutable std::array<uint32_t, 2> counter{}; // per-source ChoiceList state (last pick / shuffle mask), as data +0x10 in the exe
};
// Node {i32 type, ptr data} at `offset` of drm.sections[section]. Throws FormatError.
Plex parsePlex(const cdc::Drm& drm, uint32_t section, uint32_t offset);

// DTP id -> SoundPlex graph at offset 0 of that DTP section, parsed on first use.
class PlexBank {
public:
    // Indexes its DTP sections (first DRM added wins an id; `replace`: this DRM's win, e.g. the worn outfit's copies of
    // lara.drm's sound DTPs). Graphs parsed before a replace stay alive (playing sounds point into them).
    void add(std::shared_ptr<const cdc::Drm> drm, bool replace = false);
    const Plex* find(uint32_t dtpId);              // null if unknown or not a SoundPlex
private:
    std::map<uint32_t, std::pair<std::shared_ptr<const cdc::Drm>, uint32_t>> sections_;
    std::map<uint32_t, std::unique_ptr<Plex>> parsed_;
    std::vector<std::unique_ptr<Plex>> retired_; // graphs a replace superseded
};

// ---- sfxmarker (unit data +0xAC sfxMarkerCount count / +0xB0 sfxMarkers pointers, 0x3C bytes each; trigger update 0x594A80 SfxMarker_UpdateTrigger) ----
struct SfxTrigger {
    enum Condition : uint8_t { Init = 0, Enter = 1, Exit = 2 };
    enum Action : uint8_t { Start = 0, End = 1, SetVariable = 2, IncVariable = 3, DecVariable = 4 };
    uint8_t condition = Init, action = Start;
    float radius = 0;
    bool always = false;        // perimeter bAlways: may fire more than once
    std::vector<int32_t> refs;  // Start/End: indices into SfxMarker::sounds
    uint8_t variable = 0, value = 0; // music variable actions
};
struct SfxMarker {
    glm::vec3 position{0}; // unit frame
    uint32_t id = 0;       // +0x20
    std::vector<Plex> sounds;
    std::vector<SfxTrigger> triggers;
};
std::vector<SfxMarker> parseSfxMarkers(const cdc::Drm& unit); // Throws FormatError

// Perimeter state machine of every trigger. update() returns the triggers that fire this frame.
class SfxMarkerTriggers {
public:
    explicit SfxMarkerTriggers(const std::vector<SfxMarker>& markers);
    struct Fired { size_t marker, trigger; };
    std::vector<Fired> update(const std::vector<SfxMarker>& markers, glm::vec3 player); // player in the unit frame
private:
    struct State { bool armed = false, inside = false; uint8_t count = 0; };
    std::vector<std::vector<State>> state_;
};

// 3D distance rolloff, tru.exe 0x5850E0 Sound_Compute3DAttenuation -> 0x585070 Sound_RolloffCurve with globalsoundinfo.drm's object data +0x28 {f32 max distance 3160.56,
// f32 min distance 158.03, f32 curve 1.0}: f = (max - d) / (max - min) clamped to [0, 1], gain = (f² - f)·curve + f (= f²).
// An Assignment's distance [14] replaces the max (0x5850E0 Sound_Compute3DAttenuation: the emitter's +0 when > 0). The listener is halfway between
// the camera and Lara (0x57FD50 SoundListener_Update with globalsoundinfo +0x20 listenerToPlayer = 0.5; pan weight +0x24 panWeight = 0).
inline constexpr float kSoundMinDistance = 158.028f, kSoundMaxDistance = 3160.56f, kSoundListenerToPlayer = 0.5f;
float rolloff(float distance, float minDistance, float maxDistance); // Mixer::setAttenuation for the game's sounds
// FMOD_DSP_TYPE_OSCILLATOR's tone as mono PCM at `rate`: `seconds` of waveform `wave` (0 sine, 1 square, 2 saw up, 3 saw
// down, 4 triangle, 5 noise from `seed`) at `hz`, full scale [I: FMOD's amplitude]. SoundPlex Oscillator nodes play it.
Pcm oscillator(uint8_t wave, float hz, float seconds, uint32_t rate, uint32_t seed = 0);

// globalsoundinfo.drm object data (ObjectBase +0xC8) +4 count, +8 {0x84 bytes}[count]: the sound categories, +0x68 parent i32
// parent (-1 root), +0x7C an effect {u16 type, u16, params*} on the category's channel group (0x58DD80 SoundCategories_Update). Assignments name
// one ([16]); a voice runs its category's DSP, then each parent's [V-exe 0x58DD80 SoundCategories_Update / 0x5832C0 SoundCategory_IsDescendantOf; I: the group order].
struct SoundCategory { int32_t parent = -1; Effect effect; };
std::vector<SoundCategory> parseSoundCategories(const cdc::Drm& globalsoundinfo); // Throws FormatError
// globalsoundinfo's category index ([[0xCCDEA0]+0x24]): +0x0C game music 10 (music stems, 0x591C30), +0x10 game sfx 14, +0x14 movie 25
// (cinematic streams, 0x5B2460 CinStream_Create) [O exe]. A SoundPlex voice whose Assignments name no category plays in game sfx [I].
inline constexpr int32_t kCategoryGameMusic = 10, kCategoryGameSfx = 14, kCategoryMovie = 25;
// Mixer::setCategoryGains' gains: per category its volume (`volumes`, missing = 1) times every parent's in `tree` [I: FMOD's nested channel groups].
std::vector<float> categoryGains(const std::vector<SoundCategory>& tree, const std::map<uint32_t, float>& volumes);
// generalbank's GlobalInfo (object data, tru.exe 0xE7EE50 g_GlobalInfo) +4 {i16 n, i16* ids}: the player outfit object ids
// (retail: 8..35) whose index is the Selector key (SoundPlayer::selectorKey). Throws FormatError.
std::vector<uint16_t> parseOutfitList(const cdc::Drm& generalbank);

// Help on demand (AUDIO.md §9.5): generalbank's line for the unit script's "hint_NN" condition, vo\lara\sc_CC_NN_hint|answer
// with CC = the kChapters index being played (sc_00 = the burning manor prologue, whose l3 units share the level digit
// with Croft Manor's sc_03 lines). Empty when the condition is not "hint_NN" or the chapter has no lines (0..7 only).
std::string helpLinePath(int chapter, const std::string& condition, bool answer);

// ---- player ----
class SoundPlayer {
public:
    using Resolve = std::function<const Plex*(uint32_t dtpId)>;
    using LoadStream = std::function<std::shared_ptr<const Mul>(const std::string& path)>; // null = missing
    SoundPlayer(Mixer& mixer, Resolve resolve, LoadStream stream) : mixer_(mixer), resolve_(std::move(resolve)),
                                                                 stream_(std::move(stream)) {}
    // A script can wait for the chosen clip's end. Render-dependent effects must not advance its choices.
    enum class Source { World, Script };
    using Handle = uint32_t; // 0 = nothing started
    // `material`: the surface material MaterialList nodes pick by (sound instance +0x44, AUDIO.md §9.7); `semitones`: a
    // pitch offset of the whole sound (instance +0x18); `delay`: seconds before it starts (0x5935D0 Sound_CreateInstance's time-in).
    Handle start(const Plex& p, std::optional<glm::vec3> position = {}, float volume = 1, uint16_t material = 0,
                 float semitones = 0, double delay = 0, Source source = Source::World);
    void stop(Handle h, float fadeSeconds = 0.2f);
    void stopAll(float fadeSeconds = 0); // every sound, pending parts too (leaving play: tru.exe 0x593D10 SOUND_StopAllWorldSounds)
    bool active(Handle h) const; // a voice still plays or a delayed/sequenced part is pending
    // Game-time view (update()'s clock, not the mixer's): the sound's started parts have not reached the end of their
    // data yet (looping Waves never do; a stop ends it). What scripts wait on (`sound` 1 / 2 sequences, AUDIO.md §9.3).
    bool busy(Handle h) const;
    void setParam(Handle h, size_t index, float value); // Reaction input (game parameter) of a running sound
    void setPosition(Handle h, glm::vec3 position);     // a 3D sound's emitter moved
    void update(double seconds);
    void setCategories(std::vector<SoundCategory> c) { categories_ = std::move(c); } // globalsoundinfo's (DSPs per category)
    const std::vector<SoundCategory>& categories() const { return categories_; }
    // Started streams (voice lines): path plus its subtitle text in `language` (locale::Language index), oldest first;
    // cleared by the caller.
    struct Line { std::string path, subtitle; };
    std::vector<Line> lines;
    uint32_t language = 0;
    // Selector key (tru.exe 0x583490 SoundPlex_SelectorPick with 0x583440 SoundPlex_GetOutfitSelectorKey): the index of the worn outfit (gameTracker +0x140, 0xE7F1C8 g_PlayerOutfitId) in
    // GlobalInfo's outfit list (+4 {i16 n, i16* object ids}: ids 8..35, so object id - 8) [O decomp]. Lara's effort
    // DTPs pick per outfit (lara.drm DTP 2296: indices 10 / 11 = the Arctic drysuit / the Mediterranean wetsuit -> 2462,
    // 1 -> silent, any other -> 2276).
    uint32_t selectorKey = 0;
    std::vector<std::string> waves; // "0x<id>" of every wave started, for logs; cleared by the caller
private:
    // An Envelope / Reaction / Effect above a voice and when it started; also an Assignment with a max distance or a
    // category (innermost wins).
    struct Mod { const Plex* plex; double start; float semitones = 0; }; // semitones: an Assignment's rolled pitch offset
    using Mods = std::vector<Mod>;
    struct Pending { double at; const Plex* plex; float volume; size_t index; Mods mods; };
    struct Voice { VoiceId id; float volume; Mods mods; };
    struct Instance {
        Source source = Source::World;
        std::optional<glm::vec3> position;
        uint16_t material = 0;
        std::array<float, 16> params{};  // Reaction inputs (sound instance +0x28)
        std::vector<Voice> voices;
        std::vector<Pending> pending;
        double released = -1; // stop() time while release envelopes play out
        float semitones = 0;  // start(): instance +0x18
    };
    bool apply(Instance& in, Voice& v); // the voice's Envelope / Reaction volume and pitch; false when an envelope ended
    float mapValue(const Plex::Map& m, float x);
    double fire(Instance& in, const Plex& p, float volume, double at, const Mods& mods, int depth = 0); // returns the duration
    Mixer& mixer_;
    Resolve resolve_;
    LoadStream stream_;
    std::map<Handle, Instance> instances_;
    std::map<Handle, double> ends_; // busy(): when each sound's parts end (update()'s clock), kept past the instance
    void extend(Handle h, double end);
    Handle next_ = 1;
    double now_ = 0;
    std::vector<SoundCategory> categories_;
    std::mt19937 rng_{0x50D}, scriptRng_{0x50D}; // fixed seed: replays pick the same variations
};

} // namespace ou::audio
