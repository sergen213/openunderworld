// Audit of every Lara animation-event sound (docs/formats/AUDIO.md §9.16): for each outfit object DRM worn over lara.drm
//   event  <outfit> <source drm> <clip> <frame> <kind> <dtp> <volume> <semitones> <semitonesVar> <delay> <leaf>...
// with the leaves the DTP's graph reaches for that outfit's Selector key, as
//   W<id>/<rate>Hz/<channels>ch/<frames>f[/loop][/own]   a DRM Wave (own: the outfit DRM's copy replaced lara.drm's)
//   S<stream>/<rate>Hz/<channels>ch/<frames>f             a .mul stream
//   !<what>                                               a node the walk could not resolve
//   wave   <outfit> <id> <rate> <channels> <frames> <loop> <drm> <FSB4 default rate> <FSB4 sample name> <bank bytes: tru.exe's Wave +0x10>   with --waves: every Wave of the outfit + lara.drm
//   collision <wave id> <lara drm> <other record hash and name> <other drm size>   with --collisions: a Wave of lara.drm / an outfit DRM that another
//                 DRM in the bigfile also defines with different data (a different sound under the same id: the Mixer keeps one Wave per id, the last DRM added wins)
//   decode <id> <path.wav>                                  with --wav DIR: writes DIR/<drm>_<id>.wav (tools/re/lara_voice_f0.py reads them)
// Tab separated. Built by CMake as ou-lara-voice. Run: OU_GAME_DIR=... ou-lara-voice [--outfit NAME] [--waves] [--wav DIR]
#include "audio/Audio.hpp"
#include "audio/Mixer.hpp"
#include "audio/SoundPlex.hpp"
#include "cdc/Cdc.hpp"
#include "formats/Formats.hpp"
#include "fx/Fx.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace ou;

namespace {
using DrmPtr = std::shared_ptr<const cdc::Drm>;

DrmPtr load(const cdc::BigfileSet& bf, const std::string& path) {
    auto d = bf.read(path);
    return d ? std::make_shared<const cdc::Drm>(cdc::parseDrm(std::move(*d))) : nullptr;
}

void writeWav(const std::filesystem::path& path, const audio::Pcm& p) {
    std::ofstream o(path, std::ios::binary);
    const uint32_t dataBytes = uint32_t(p.samples.size() * 2), rate = p.sampleRate, byteRate = rate * p.channels * 2;
    const uint16_t ch = uint16_t(p.channels), align = uint16_t(p.channels * 2), bits = 16, fmt = 1;
    const uint32_t riff = 36 + dataBytes, sixteen = 16;
    o.write("RIFF", 4), o.write(reinterpret_cast<const char*>(&riff), 4), o.write("WAVEfmt ", 8), o.write(reinterpret_cast<const char*>(&sixteen), 4);
    o.write(reinterpret_cast<const char*>(&fmt), 2), o.write(reinterpret_cast<const char*>(&ch), 2), o.write(reinterpret_cast<const char*>(&rate), 4);
    o.write(reinterpret_cast<const char*>(&byteRate), 4), o.write(reinterpret_cast<const char*>(&align), 2), o.write(reinterpret_cast<const char*>(&bits), 2);
    o.write("data", 4), o.write(reinterpret_cast<const char*>(&dataBytes), 4);
    o.write(reinterpret_cast<const char*>(p.samples.data()), dataBytes);
}

struct Ctx {
    audio::PlexBank& bank;
    audio::Mixer& mixer;
    const cdc::BigfileSet& bf;
    const std::set<uint32_t>& own; // Wave ids the outfit DRM defines
    uint32_t key;                   // Selector key of the outfit
};

// Leaves of a graph for the outfit's key. An Assignment's pitch offset (semitones ± variance, 0x590970 cdc::SoundPlexAssignment::SoundPlexAssignment) is appended to the leaves under it as "@+3st~1".
void leaves(Ctx& c, const audio::Plex& p, std::vector<std::string>& out, int depth = 0) {
    char buf[256];
    if (p.type == audio::PlexType::Assignment && (p.semitones != 0 || p.semitonesVar != 0)) {
        const size_t from = out.size();
        audio::Plex q = p;
        q.semitones = q.semitonesVar = 0;
        leaves(c, q, out, depth);
        std::snprintf(buf, sizeof buf, "@%+gst~%g", p.semitones, p.semitonesVar);
        for (size_t i = from; i < out.size(); ++i)
            if (out[i][0] == 'W' || out[i][0] == 'S') out[i] += buf;
        return;
    }
    if (depth > 32) return out.push_back("!depth");
    switch (p.type) {
    case audio::PlexType::Reference:
        if (const audio::Plex* q = c.bank.find(p.id)) return leaves(c, *q, out, depth + 1);
        std::snprintf(buf, sizeof buf, "!dtp%u", p.id), out.push_back(buf);
        return;
    case audio::PlexType::Wave:
        if (const auto pcm = c.mixer.sound(p.id))
            std::snprintf(buf, sizeof buf, "W%u/%uHz/%uch/%zuf%s%s", p.id, pcm->sampleRate, pcm->channels, pcm->frames(), pcm->loopEnd > 0 ? "/loop" : "",
                          c.own.contains(p.id) ? "/own" : "");
        else std::snprintf(buf, sizeof buf, "!wave%u", p.id);
        return out.push_back(buf);
    case audio::PlexType::Stream: {
        const auto d = c.bf.read("pc-w\\audio\\streams\\" + p.stream + ".mul");
        if (!d) return out.push_back("!stream " + p.stream);
        const auto h = audio::parseMulHeader(*d);
        std::snprintf(buf, sizeof buf, "S%s/%uHz/%uch/%uf", p.stream.c_str(), h.sampleRate, h.channels, h.numSamples);
        return out.push_back(buf);
    }
    case audio::PlexType::Selector: case audio::PlexType::MaterialList: {
        // every entry (materials all matter); mark the one this outfit's key takes
        for (size_t k = 0; k < p.children.size(); ++k) {
            const bool taken = p.type == audio::PlexType::Selector && p.keys[k] == c.key;
            std::vector<std::string> sub;
            if (p.type == audio::PlexType::Selector && !taken && p.keys[k] != ~0u) continue;
            leaves(c, p.children[k], sub, depth + 1);
            if (p.type == audio::PlexType::Selector && p.keys[k] == ~0u && std::count(p.keys.begin(), p.keys.end(), c.key)) continue; // default unused
            out.insert(out.end(), sub.begin(), sub.end());
        }
        return;
    }
    default: break;
    }
    for (const auto& ch : p.children) leaves(c, ch, out, depth + 1);
}

bool differs(const audio::Pcm& a, const audio::Pcm& b) { return a.sampleRate != b.sampleRate || a.samples != b.samples; }

// Every DRM record of both archives: Wave ids shared with lara.drm or an outfit DRM whose bytes differ.
// Who defines the DTP ids Lara's graphs reference that no Lara DRM holds: every DRM holding it, with its first Wave leaf.
int findDtp(const std::filesystem::path& dir, const std::set<uint32_t>& want) {
    for (const char* a : {"patch.000", "bigfile.000"}) {
        if (!std::filesystem::exists(dir / a)) continue;
        const cdc::Bigfile big(dir / a);
        for (const auto& r : big.records()) {
            auto d = big.read(r);
            if (!cdc::isCdrm(d) && !(d.size() >= 4 && d[0] == 19 && !d[1] && !d[2] && !d[3])) continue;
            cdc::Drm drm;
            try { drm = cdc::parseDrm(std::move(d)); } catch (const std::exception&) { continue; }
            audio::PlexBank bank;
            bank.add(std::make_shared<const cdc::Drm>(std::move(drm)));
            for (uint32_t id : want)
                if (const audio::Plex* p = bank.find(id)) std::printf("dtp\t%u\t%08x\ttype %d children %zu\n", id, r.hash, int(p->type), p->children.size());
        }
    }
    return 0;
}

int findCollisions(const std::filesystem::path& dir, const cdc::BigfileSet& bf, const DrmPtr& general, const DrmPtr& lara,
                   const std::vector<uint16_t>& outfitIds, const std::map<uint16_t, std::string>& names) {
    std::map<uint32_t, std::pair<std::string, audio::Pcm>> mine; // wave id -> (owner, bytes)
    const auto take = [&](const std::string& owner, const DrmPtr& d) {
        if (d)
            for (const auto& s : d->sections)
                if (s.type == cdc::SectionType::Wave) mine.try_emplace(s.id, owner, audio::decodeWave(s.data));
    };
    take("lara", lara), take("generalbank", general);
    std::set<uint32_t> ownHashes{cdc::pathHash("pc-w\\lara.drm"), cdc::pathHash("pc-w\\generalbank.drm")};
    for (uint16_t id : outfitIds)
        if (const auto n = names.find(id); n != names.end()) {
            ownHashes.insert(cdc::pathHash("pc-w\\" + n->second + ".drm"));
            take(n->second, load(bf, "pc-w\\" + n->second + ".drm"));
        }
    std::map<uint32_t, std::string> known; // record hash -> DRM name (objectlist + unitlist)
    for (const auto& [id, n] : names) known.try_emplace(cdc::pathHash("pc-w\\" + n + ".drm"), n);
    if (const auto ul = bf.read("\\tr8\\pc-w\\unitlist.txt")) {
        std::string t(ul->begin(), ul->end()), line;
        for (char ch : t + "\n") {
            if (ch != '\n' && ch != '\r') { line += ch; continue; }
            if (const size_t at = line.rfind('\\'); at != std::string::npos) known.try_emplace(cdc::pathHash("pc-w\\" + line.substr(at + 1) + ".drm"), line.substr(at + 1));
            line.clear();
        }
    }
    size_t scanned = 0, clashes = 0;
    for (const char* a : {"patch.000", "bigfile.000"}) {
        if (!std::filesystem::exists(dir / a)) continue;
        const cdc::Bigfile big(dir / a);
        for (const auto& r : big.records()) {
            if (ownHashes.contains(r.hash)) continue;
            auto d = big.read(r);
            if (!cdc::isCdrm(d) && !(d.size() >= 4 && d[0] == 19 && !d[1] && !d[2] && !d[3])) continue;
            cdc::Drm drm;
            try { drm = cdc::parseDrm(std::move(d)); } catch (const std::exception&) { continue; }
            ++scanned;
            for (const auto& s : drm.sections)
                if (s.type == cdc::SectionType::Wave)
                    if (const auto it = mine.find(s.id); it != mine.end() && differs(audio::decodeWave(s.data), it->second.second)) {
                        std::printf("collision\t%u\t%s\t%08x %s\t%u\n", s.id, it->second.first.c_str(), r.hash, known.contains(r.hash) ? known[r.hash].c_str() : "?", r.size), ++clashes;
                    }
        }
    }
    std::printf("collisions\t%zu DRMs scanned\t%zu clashes\n", scanned, clashes);
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    std::string onlyOutfit, wavDir;
    bool waves = false, collisions = false, pitch = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--outfit" && i + 1 < argc) onlyOutfit = argv[++i];
        else if (a == "--wav" && i + 1 < argc) wavDir = argv[++i];
        else if (a == "--waves") waves = true;
        else if (a == "--collisions") collisions = true;
        else if (a == "--pitch") pitch = true;
    }
    const char* dir = std::getenv("OU_GAME_DIR");
    if (!dir) return std::fputs("OU_GAME_DIR not set\n", stderr), 2;
    try {
        const cdc::BigfileSet bf(dir);
        const auto general = load(bf, "pc-w\\generalbank.drm"), lara = load(bf, "pc-w\\lara.drm");
        const auto outfitIds = audio::parseOutfitList(*general);
        const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
        const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
        if (!wavDir.empty()) std::filesystem::create_directories(wavDir);
        if (const char* w = std::getenv("FINDDTP")) {
            std::set<uint32_t> want;
            for (const char* q = w; *q;) { want.insert(uint32_t(std::strtoul(q, const_cast<char**>(&q), 10))); if (*q == ',') ++q; }
            return findDtp(dir, want);
        }
        if (collisions) return findCollisions(dir, bf, general, lara, outfitIds, names);
        for (size_t key = 0; key < outfitIds.size(); ++key) {
            const auto nm = names.find(outfitIds[key]);
            if (nm == names.end() || (!onlyOutfit.empty() && nm->second != onlyOutfit)) continue;
            const std::string& outfit = nm->second;
            const auto drm = load(bf, "pc-w\\" + outfit + ".drm");
            if (!drm) { std::printf("outfit\t%s\tkey %zu\tno DRM\n", outfit.c_str(), key); continue; }
            audio::PlexBank bank; // the game's order: generalbank + lara.drm, then the worn outfit replacing
            bank.add(general), bank.add(lara), bank.add(drm, true);
            audio::Mixer mixer;
            mixer.addWaves(*general), mixer.addWaves(*lara), mixer.addWaves(*drm);
            std::set<uint32_t> own;
            for (const auto& s : drm->sections)
                if (s.type == cdc::SectionType::Wave) own.insert(s.id);
            Ctx c{bank, mixer, bf, own, uint32_t(key)};
            std::printf("outfit\t%s\tobject %u\tkey %zu\n", outfit.c_str(), unsigned(outfitIds[key]), key);
            if (pitch) { // every pitch-affecting node of every DTP the outfit bank holds
                const auto walk = [&](const auto& self, uint32_t dtp, const audio::Plex& p) -> void {
                    for (const auto& m : p.maps)
                        if (m.output == 1) std::printf("pitch\t%s\t%u\tReaction param %u -> semitones %.2f..%.2f%s\n", outfit.c_str(), dtp, m.input, m.outMin, m.outMax, m.add ? " add" : "");
                    if (p.type == audio::PlexType::Effect && p.effect.type == audio::DspType::PitchShift)
                        std::printf("pitch\t%s\t%u\tEffect PitchShift %.3f\n", outfit.c_str(), dtp, p.effect.param[0]);
                    for (const auto& ch : p.children) self(self, dtp, ch);
                };
                for (uint32_t id = 1; id < 20000; ++id)
                    if (const audio::Plex* p = bank.find(id)) walk(walk, id, *p);
            }
            if (waves)
                for (const auto& [src, d] : {std::pair{std::string("lara"), lara}, std::pair{outfit, drm}})
                    for (const auto& s : d->sections) {
                        if (s.type != cdc::SectionType::Wave) continue;
                        const auto pcm = mixer.sound(s.id);
                        const audio::Wave w = audio::parseWave(s.data);
                        std::printf("wave\t%s\t%u\t%u\t%u\t%zu\t%u\t%s%s\t%d\t%s\t%zu\n", outfit.c_str(), s.id, pcm ? pcm->sampleRate : 0, pcm ? pcm->channels : 0,
                                    pcm ? pcm->frames() : 0, pcm ? unsigned(pcm->loopEnd > 0) : 0, src.c_str(), own.contains(s.id) && src == "lara" ? " (replaced)" : "",
                                    int(w.bank.samples[0].defaultRate), w.bank.samples[0].name.c_str(), s.data.size() - 16);
                        if (!wavDir.empty() && pcm && (src != "lara" || outfit == "lara")) writeWav(std::filesystem::path(wavDir) / (outfit + "_" + std::to_string(s.id) + ".wav"), *pcm);
                    }
            for (const auto& [src, d] : {std::pair{std::string("lara"), lara}, std::pair{outfit, drm}}) {
                const auto fx = fx::parseObjectFx(*d);
                if (!fx) continue;
                const auto dump = [&](const std::string& clip, const std::vector<fx::Event>& events) {
                    for (const auto& e : events) {
                        if (!e.isSound()) continue;
                        const auto& s = e.sound;
                        std::vector<std::string> out;
                        uint32_t dtp = s.dtp[0];
                        if (s.kind == 0) {
                            try {
                                const audio::Plex root = audio::parsePlex(*d, s.plex.section, s.plex.offset);
                                leaves(c, root, out);
                            } catch (const std::exception& ex) { out.push_back(std::string("!") + ex.what()); }
                        } else {
                            for (int k = 0; k < (s.kind == 3 ? 3 : 1); ++k)
                                if (const audio::Plex* p = bank.find(s.dtp[k])) leaves(c, *p, out);
                                else out.push_back("!dtp" + std::to_string(s.dtp[k]));
                        }
                        std::printf("event\t%s\t%s\t%s\t%u\t%u\t%u\t%.3f\t%.3f\t%.3f\t%.3f", outfit.c_str(), src.c_str(), clip.c_str(), e.frame, s.kind, dtp,
                                    s.volume, s.semitones, s.semitonesVar, s.delay);
                        for (const auto& l : out) std::printf("\t%s", l.c_str());
                        std::printf("\n");
                    }
                };
                dump("(object)", fx->events);
                for (const auto& [clip, ev] : fx->clips) dump(clip, ev);
            }
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ou-lara-voice: %s\n", e.what());
        return 1;
    }
}
