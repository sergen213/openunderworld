// ou-game sound events (docs/formats/AUDIO.md §9): SoundPlex graphs started by unit sfxmarkers (perimeter
// enter/exit), by script "sound" natives and by Lara drowning; voice-line subtitles on the two-line ticker;
// music-variable changes (gamebase natives) logged for the Mus! sequencer.
#pragma once

#include "audio/SoundPlex.hpp"
#include "fx/Fx.hpp"
#include "game/Game.hpp"
#include "locale/Locale.hpp"
#include "ui/Ui.hpp"

#include <array>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace ou::app {

class GameSound {
public:
    GameSound(const cdc::BigfileSet& bigfile, audio::Mixer& mixer); // loads lara.drm + generalbank.drm graphs
    void attach(game::World& world); // script "sound" native hook; call once after the world exists
    void tick(game::World& world);   // after World::tick: units, sfxmarkers, drowning, scheduled parts, subtitles
    void reset(); // stop and forget everything playing (quit to menu, new game, load)
    // After a load (script::Runtime::AudioState): the SFX reverb of the soundvolume Lara stands in, which ours does not
    // enter again (the music is ou-game's Music's).
    void resume(const game::World& world);
    // A menu sound: generalbank DTP (Assignment -> Wave) on the Sfx bus, not held by the pause menu (AUDIO.md §9.11).
    void menuSound(uint32_t dtp);
    const locale::SubtitleTicker& subtitles() const { return ticker_; }
    void setLanguage(locale::Language l) { player_.language = uint32_t(l); } // voice-line subtitles from now on
    // Help on demand (PDA Hint / Answer): plays audio::helpLinePath(World::chapter, …) = vo\lara\sc_<chapter>_<NN>_hint|answer
    // for the unit script's current "hint_NN" condition (script::Runtime::helpCondition); false (and a log line) when none.
    bool playHelp(const game::World& world, bool answer);
    // A sound record of an animation / one-shot event list (fx::System::sound; AUDIO.md §9.7) at a world position.
    void addObject(const fx::ObjectFx& fx); // its DTPs join the bank, its Waves the mixer (once; animSound does it too)
    void animSound(const fx::ObjectFx& fx, const fx::Event& e, glm::vec3 position, uint8_t material, uint64_t tick);
    // An instance's SoundComponent slot (fx::System::slotSound; AUDIO.md §9.14): action 0 releases it, 1 starts it unless
    // it plays, others restart it. ownerGone: the instance left (streamed out, removed); its slots stop.
    void slotSound(const fx::ObjectFx& fx, uint8_t slot, uint8_t action, int32_t owner, glm::vec3 position, uint8_t material, uint64_t tick);
    void ownerGone(int32_t owner);
    // --self-test (step.sounds): with `record` set, every sound started is appended to `started` as "<source>:<id>"
    // ("script:<owner>:<member>", "slot:<object>:<slot>", "anim:<object>:<dtp>", "marker:<unit>:<marker id>:<sound>",
    // "bark:<uid>:<category>", "joint:<uid>:<joint>", "voice:<stream path>", "drown", "engine"); the caller clears it.
    bool record = false;
    std::vector<std::string> started;
    // Whether the script sound of (owner, member) still plays, in game time (the `sound` wait sequences, AUDIO.md §9.3).
    bool scriptSoundBusy(int32_t owner, uint32_t member) const;

private:
    void note(std::string what) {
        if (record) started.push_back(std::move(what));
    }
    // Physics joint sounds (game::World::jointSounds, AUDIO.md §9.16): per (uid, joint) the rolling voice (tru.exe channel
    // 1: Reaction parameters 1 / 2 = linear / angular speed) and the impact voice (channel 0: parameter 0).
    struct JointVoice { audio::SoundPlayer::Handle roll = 0, impact = 0; float impactSpeed = 0; };
    void jointSounds(const game::World& world);
    const audio::Plex* jointPlex(const std::string& object, cdc::Pointer at); // null: silent or not loadable
    std::map<std::pair<int32_t, int32_t>, JointVoice> jointVoices_;
    std::map<std::string, std::shared_ptr<const cdc::Drm>> jointDrms_; // object DRMs holding joint sounds (bank + waves)
    struct UnitSfx {
        std::shared_ptr<const cdc::Drm> drm;
        std::vector<audio::SfxMarker> markers;
        audio::SfxMarkerTriggers triggers;
        std::map<std::pair<size_t, size_t>, audio::SoundPlayer::Handle> handles; // (marker, sound)
        std::vector<audio::SoundPlayer::Handle> releasing; // End frees the trigger slot before the envelope finishes
        std::map<std::string, std::vector<uint32_t>> barks; // enemy chatter DTPs by category ("vo\\enemy\\merc\\b_M11_ADV_g_01": ADV)
    };
    const audio::Plex* objectPlex(const fx::ObjectFx& fx, cdc::Pointer at); // an inline graph of an object DRM (cached)
    void reverb(const game::World& world, const std::string& unit, cdc::Pointer at); // `reverb` 1 (AUDIO.md §9.15)
    void syncUnits(const game::World& world);
    const cdc::BigfileSet& bf_;
    audio::Mixer& mixer_;
    audio::PlexBank bank_;
    audio::SoundPlayer player_;
    std::map<std::string, std::shared_ptr<const audio::Mul>> streams_;
    std::map<std::string, UnitSfx> units_;
    std::map<std::pair<int32_t, uint32_t>, audio::SoundPlayer::Handle> scriptHandles_; // (owner, member)
    std::map<std::tuple<std::string, uint32_t, uint32_t>, std::unique_ptr<audio::Plex>> scriptPlex_; // inline graphs
    uint64_t unitsVersion_ = ~0ull;
    audio::SoundPlayer::Handle drown_ = 0;
    audio::SoundPlayer::Handle engine_ = 0; // the bike's engine graph while ridden
    std::shared_ptr<const audio::Pcm> yachtLoop_; // the yacht's engine loop, cut on the first drive (Sound.cpp)
    bool yachtLoopTried_ = false, yachtLogged_ = false;
    audio::VoiceId yachtEngine_ = 0;              // its voice while she holds a wheel
    std::array<uint8_t, 256> lastVars_{};
    locale::SubtitleTicker ticker_;
    std::map<std::string, uint32_t> helpLines_; // generalbank stream path -> its DTP
    audio::SoundPlayer::Handle help_ = 0;
    std::string lastCondition_;
    std::vector<uint16_t> outfitIds_;           // GlobalInfo's outfit list (audio::parseOutfitList)
    std::map<std::string, uint16_t> objectIds_; // objectlist.txt name -> id
    std::string outfit_;                        // the outfit whose sounds and Selector key are set
    std::map<std::string, std::shared_ptr<const cdc::Drm>> outfitDrms_; // pc-w\<outfit>.drm, loaded when first worn
    std::map<std::tuple<const cdc::Drm*, uint32_t, uint32_t>, std::unique_ptr<audio::Plex>> eventPlex_; // kind-0 graphs
    std::set<const cdc::Drm*> eventDrms_; // object DRMs whose DTPs / Waves joined the bank and the mixer
    std::map<std::tuple<int32_t, const cdc::Drm*, uint8_t>, audio::SoundPlayer::Handle> slots_; // (owner, object, slot)
    std::mt19937 rng_{0x5B28}; // kind-3 weighted picks (fixed seed: replays repeat)
};

// The two-line subtitle ticker (cutscenes and gameplay voice lines), drawn by ui::Hud::subtitles.
void drawSubtitles(ui::Canvas& canvas, const locale::SubtitleTicker& ticker);

} // namespace ou::app
