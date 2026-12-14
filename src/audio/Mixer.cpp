#include "audio/Mixer.hpp"

#include <SDL3/SDL.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ou::audio {

Mixer::Mixer(uint32_t outputRate) : rate_(outputRate), reverb_(outputRate) {}

Mixer::~Mixer() { closeDevice(); }

bool Mixer::openDevice() {
    if (stream_) return true;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, int(rate_)};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, sdlCallback, this);
    if (!stream_ || !SDL_ResumeAudioStreamDevice(stream_)) {
        closeDevice();
        return false;
    }
    return true;
}

void Mixer::closeDevice() {
    if (!stream_) return;
    SDL_DestroyAudioStream(stream_); // also closes the device it opened
    stream_ = nullptr;
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

void Mixer::sdlCallback(void* self, SDL_AudioStream* s, int additional, int) {
    auto* m = static_cast<Mixer*>(self);
    const size_t frames = size_t(std::max(additional, 0)) / (2 * sizeof(float));
    if (!frames) return;
    if (m->scratch_.size() < frames * 2) m->scratch_.resize(frames * 2);
    m->mix(m->scratch_.data(), frames);
    SDL_PutAudioStreamData(s, m->scratch_.data(), int(frames * 2 * sizeof(float)));
}

void Mixer::mix(float* out, size_t frames) {
    std::fill(out, out + frames * 2, 0.f);
    std::lock_guard lock(mutex_);
    glm::vec3 right = glm::cross(listener_.forward, listener_.up);
    const float rl = glm::length(right);
    right = rl > 1e-6f ? right / rl : glm::vec3(1, 0, 0);
    const bool reverb = reverb_.active();
    if (voiceBuf_.size() < frames * 2) voiceBuf_.resize(frames * 2), send_.resize(frames * 2);
    if (reverb) std::fill(send_.begin(), send_.begin() + std::ptrdiff_t(frames * 2), 0.f);

    for (Voice& v : voices_) {
        const Pcm& p = *v.pcm;
        const size_t n = p.frames(), ch = p.channels;
        if (!n || v.done) {
            v.done = true;
            continue;
        }
        if (worldPaused_ && v.params.world && v.params.bus != Bus::Voice) continue; // held: no output, no advance
        // Per-channel stereo gains (header layout or default), times music stem gains.
        float gl[12], gr[12];
        for (size_t c = 0; c < ch && c < 12; ++c) {
            gl[c] = c < p.volLeft.size() ? p.volLeft[c] : (ch == 1 || c % 2 == 0) ? 1.f : 0.f;
            gr[c] = c < p.volRight.size() ? p.volRight[c] : (ch == 1 || c % 2 == 1) ? 1.f : 0.f;
            const float stem = c / 2 < v.stemGains.size() ? v.stemGains[c / 2] : 1.f;
            gl[c] *= stem;
            gr[c] *= stem;
        }
        const size_t chUsed = std::min<size_t>(ch, 12);
        float g = v.params.volume * bus_[size_t(v.params.bus)];
        float pan = v.params.pan;
        if (v.params.position) {
            const glm::vec3 rel = *v.params.position - listener_.position;
            const float d = glm::length(rel);
            g *= atten_ ? atten_(d, v.params.minDistance, v.params.maxDistance)
                        : v.params.minDistance / std::clamp(d, std::max(v.params.minDistance, 1e-6f),
                                                            std::max(v.params.minDistance, v.params.maxDistance));
            if (d > 1e-4f) pan += glm::dot(rel / d, right);
        }
        pan = std::clamp(pan, -1.f, 1.f);
        float pl, pr;
        if (ch == 1) { // equal power
            const float a = (pan + 1) * std::numbers::pi_v<float> / 4;
            pl = std::cos(a);
            pr = std::sin(a);
        } else { // balance
            pl = std::min(1.f, 1 - pan);
            pr = std::min(1.f, 1 + pan);
        }
        pl *= g;
        pr *= g;
        v.step = double(p.sampleRate) * v.params.pitch / rate_;
        // Looping voices wrap at loopEnd (or the end) back to loopStart (or 0).
        const size_t end = v.params.loop && p.loopEnd > 0 && size_t(p.loopEnd) < n ? size_t(p.loopEnd) : n;
        const size_t loopStart = p.loopStart >= 0 && size_t(p.loopStart) < end ? size_t(p.loopStart) : 0;
        const int16_t* s = p.samples.data();
        // Sound category volume (setCategoryGains), ramped per frame as categories_ moves below.
        const CategoryGain* cat = v.params.category >= 0 && size_t(v.params.category) < categories_.size() ? &categories_[size_t(v.params.category)] : nullptr;
        float cg = cat ? cat->value : 1.f;

        float* o = voiceBuf_.data();
        std::fill(o, o + frames * 2, 0.f);
        for (size_t i = 0; i < frames; ++i) {
            if (v.pos >= double(end)) {
                if (!v.params.loop) {
                    v.done = true;
                    break;
                }
                v.pos = loopStart + std::fmod(v.pos - double(end), double(end - loopStart));
            }
            const size_t i0 = size_t(v.pos);
            const size_t i1 = i0 + 1 < end ? i0 + 1 : v.params.loop ? loopStart : i0;
            const float t = float(v.pos - double(i0));
            float L = 0, R = 0;
            for (size_t c = 0; c < chUsed; ++c) {
                const float a = s[i0 * ch + c], b = s[i1 * ch + c];
                const float x = (a + (b - a) * t) * (1.f / 32768.f);
                L += x * gl[c];
                R += x * gr[c];
            }
            o[2 * i] += L * pl * v.fade * cg;
            o[2 * i + 1] += R * pr * v.fade * cg;
            if (cat && cat->step != 0) cg = cat->step > 0 ? std::min(cg + cat->step, cat->target) : std::max(cg + cat->step, cat->target);
            if (v.fadeStep != 0) {
                v.fade += v.fadeStep;
                if ((v.fadeStep > 0) == (v.fade >= v.fadeTarget)) {
                    v.fade = v.fadeTarget;
                    v.fadeStep = 0;
                    if (v.stopAtSilence && v.fade <= 0) {
                        v.done = true;
                        break;
                    }
                }
            }
            v.pos += v.step;
            v.played += v.step;
        }
        for (auto& d : v.dsp) d->process(o, frames);
        for (size_t i = 0; i < frames * 2; ++i) out[i] += o[i];
        if (reverb && v.params.world && v.params.bus != Bus::Music)
            for (size_t i = 0; i < frames * 2; ++i) send_[i] += o[i];
    }
    if (reverb) reverb_.process(send_.data(), out, frames);
    for (CategoryGain& c : categories_)
        if (c.step != 0) {
            c.value += c.step * float(frames);
            if ((c.step > 0) == (c.value >= c.target)) c.value = c.target, c.step = 0;
        }
    std::erase_if(voices_, [](const Voice& v) { return v.done; });
}

void Mixer::addSound(uint32_t id, std::shared_ptr<const Pcm> pcm) {
    std::lock_guard lock(mutex_);
    sounds_[id] = std::move(pcm);
}

static size_t decodeWaves(const cdc::Drm& drm, auto emit) {
    size_t count = 0;
    for (const auto& s : drm.sections)
        if (s.type == cdc::SectionType::Wave) {
            emit(s.id, std::make_shared<const Pcm>(decodeWave(s.data)));
            ++count;
        }
    return count;
}

DecodedWaves::DecodedWaves(const cdc::Drm& drm) {
    decodeWaves(drm, [&](uint32_t id, auto pcm) { samples.emplace_back(id, std::move(pcm)); });
}

size_t Mixer::addWaves(const cdc::Drm& drm) {
    return decodeWaves(drm, [&](uint32_t id, auto pcm) { addSound(id, std::move(pcm)); });
}

size_t Mixer::addWaves(const DecodedWaves& waves) {
    const std::lock_guard lock(mutex_);
    for (const auto& [id, pcm] : waves.samples) sounds_[id] = pcm;
    return waves.samples.size();
}

bool Mixer::hasSound(uint32_t id) const {
    std::lock_guard lock(mutex_);
    return sounds_.contains(id);
}

std::shared_ptr<const Pcm> Mixer::sound(uint32_t id) const {
    std::lock_guard lock(mutex_);
    const auto it = sounds_.find(id);
    return it == sounds_.end() ? nullptr : it->second;
}

VoiceId Mixer::start(std::shared_ptr<const Pcm> pcm, const PlayParams& p, float fadeIn) {
    if (!pcm || !pcm->frames()) return 0;
    Voice v{.id = nextId_++, .pcm = std::move(pcm), .params = p};
    if (nextId_ == 0) nextId_ = 1;
    for (const Effect& e : v.params.effects)
        if (auto d = makeDsp(e, rate_)) v.dsp.push_back(std::move(d));
    if (fadeIn > 0) {
        v.fade = 0;
        fadeTo(v, 1, fadeIn, false);
    }
    voices_.push_back(std::move(v));
    return voices_.back().id;
}

VoiceId Mixer::play(uint32_t soundId, const PlayParams& p) {
    std::lock_guard lock(mutex_);
    const auto it = sounds_.find(soundId);
    return it == sounds_.end() ? 0 : start(it->second, p, 0);
}

VoiceId Mixer::play(std::shared_ptr<const Pcm> pcm, const PlayParams& p) {
    std::lock_guard lock(mutex_);
    return start(std::move(pcm), p, 0);
}

VoiceId Mixer::playVoice(std::shared_ptr<const Pcm> pcm, float volume) {
    return play(std::move(pcm), PlayParams{.volume = volume, .bus = Bus::Voice});
}

Mixer::Voice* Mixer::find(VoiceId id) {
    for (Voice& v : voices_)
        if (v.id == id && !v.done) return &v;
    return nullptr;
}
const Mixer::Voice* Mixer::find(VoiceId id) const { return const_cast<Mixer*>(this)->find(id); }

void Mixer::fadeTo(Voice& v, float target, float seconds, bool stopAfter) {
    v.fadeTarget = target;
    v.stopAtSilence = stopAfter;
    if (seconds <= 0 || v.fade == target) {
        v.fade = target;
        v.fadeStep = 0;
        if (stopAfter && target <= 0) v.done = true;
        return;
    }
    v.fadeStep = (target - v.fade) / (seconds * float(rate_));
}

void Mixer::stop(VoiceId id, float fadeSeconds) {
    std::lock_guard lock(mutex_);
    if (Voice* v = find(id)) fadeTo(*v, 0, fadeSeconds, true);
}

bool Mixer::playing(VoiceId id) const {
    std::lock_guard lock(mutex_);
    return find(id) != nullptr;
}

std::optional<double> Mixer::position(VoiceId id) const {
    // Mixed-ahead audio still queued for the device has not been heard (taken outside mutex_: the SDL callback holds the stream's lock).
    const double queued = stream_ ? double(std::max(SDL_GetAudioStreamQueued(stream_), 0)) / (2 * sizeof(float)) : 0.0;
    std::lock_guard lock(mutex_);
    const Voice* v = find(id);
    if (!v || !v->pcm || !v->pcm->sampleRate) return std::nullopt;
    return std::max(0.0, v->played - queued * v->step) / v->pcm->sampleRate;
}

void Mixer::setVolume(VoiceId id, float volume) {
    std::lock_guard lock(mutex_);
    if (Voice* v = find(id)) v->params.volume = volume;
}

void Mixer::setPosition(VoiceId id, glm::vec3 position) {
    std::lock_guard lock(mutex_);
    if (Voice* v = find(id)) v->params.position = position;
}

void Mixer::setPitch(VoiceId id, float pitch) {
    std::lock_guard lock(mutex_);
    if (Voice* v = find(id)) v->params.pitch = pitch;
}

VoiceId Mixer::playMusic(std::shared_ptr<const Pcm> pcm, float gain, std::vector<float> stemGains, int32_t category) {
    std::lock_guard lock(mutex_);
    const bool loop = pcm && pcm->loopStart >= 0;
    const VoiceId id = start(std::move(pcm), PlayParams{.loop = loop, .bus = Bus::Music, .category = category}, 0);
    if (Voice* v = find(id)) v->fade = v->fadeTarget = gain, v->stemGains = std::move(stemGains);
    return id;
}

void Mixer::setMusic(VoiceId id, float gain, std::vector<float> stemGains, float rampSeconds) {
    std::lock_guard lock(mutex_);
    if (Voice* v = find(id)) fadeTo(*v, gain, rampSeconds, false), v->stemGains = std::move(stemGains);
}

void Mixer::setWorldPaused(bool paused) {
    std::lock_guard lock(mutex_);
    worldPaused_ = paused;
}

void Mixer::stopWorld(float fadeSeconds) {
    std::lock_guard lock(mutex_);
    for (Voice& v : voices_)
        if (v.params.world && !v.done) fadeTo(v, 0, worldPaused_ ? 0 : fadeSeconds, true); // a held voice cannot fade
}

void Mixer::setListener(const Listener& l) {
    std::lock_guard lock(mutex_);
    listener_ = l;
}

void Mixer::setBusVolume(Bus b, float volume) {
    std::lock_guard lock(mutex_);
    bus_[size_t(b)] = volume;
}

void Mixer::setCategoryGains(const std::vector<float>& gains, float rampSeconds) {
    std::lock_guard lock(mutex_);
    if (categories_.size() < gains.size()) categories_.resize(gains.size());
    for (size_t i = 0; i < categories_.size(); ++i) {
        CategoryGain& c = categories_[i];
        c.target = i < gains.size() ? gains[i] : 1.f;
        c.step = rampSeconds > 0 && c.target != c.value ? (c.target - c.value) / (rampSeconds * float(rate_)) : 0.f;
        if (c.step == 0) c.value = c.target;
    }
}

void Mixer::setAttenuation(Attenuation a) {
    std::lock_guard lock(mutex_);
    atten_ = std::move(a);
}

size_t Mixer::activeVoices() const {
    std::lock_guard lock(mutex_);
    return size_t(std::count_if(voices_.begin(), voices_.end(), [](const Voice& v) { return !v.done; }));
}

void Mixer::setReverb(const SfxReverbProps& p) {
    std::lock_guard lock(mutex_);
    if (p != reverb_.props()) reverb_.set(p);
}

SfxReverbProps Mixer::reverb() const {
    std::lock_guard lock(mutex_);
    return reverb_.props();
}

} // namespace ou::audio
