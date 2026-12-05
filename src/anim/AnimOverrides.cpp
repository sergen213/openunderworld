#include "anim/AnimOverrides.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>

namespace ou::anim {
namespace {

using cdc::FormatError;
using nlohmann::json;

constexpr uint32_t kSentinel = 0xBEEBBEEBu; // what a loaded pointer field holds on disk (the relocation names the target)

template <class T> T rd(std::span<const uint8_t> d, size_t o) {
    T v{};
    if (o + sizeof(T) <= d.size()) std::memcpy(&v, d.data() + o, sizeof(T));
    return v;
}
template <class T> void wr(std::vector<uint8_t>& d, size_t o, T v) {
    if (o + sizeof(T) > d.size()) d.resize(o + sizeof(T));
    std::memcpy(d.data() + o, &v, sizeof(T));
}
template <class T> void push(std::vector<uint8_t>& d, T v) {
    const size_t o = d.size();
    d.resize(o + sizeof(T));
    std::memcpy(d.data() + o, &v, sizeof(T));
}
void align4(std::vector<uint8_t>& d) { while (d.size() % 4) d.push_back(0); }

// ---- clip encoding ----------------------------------------------------------------------------
std::vector<uint8_t> encodeClipImpl(const Clip& c, std::span<const uint8_t> orig) {
    if (c.keyCount == 0 || c.timePerKey == 0) throw FormatError("clip without keys or key time");
    if (c.tracks.size() > 255) throw FormatError("clip with more than 255 segments");
    for (size_t s = 0; s < c.tracks.size(); ++s)
        for (size_t ch = 0; ch < kChannels; ++ch) {
            const auto& v = c.tracks[s][ch];
            if (v.empty()) continue;
            if (v.size() != c.keyCount) throw FormatError("segment " + std::to_string(s) + " channel " + std::to_string(ch) + " has " + std::to_string(v.size()) + " values, the clip " + std::to_string(c.keyCount) + " keys");
            for (const float f : v)
                if (!std::isfinite(f)) throw FormatError("non-finite track value");
        }
    for (const auto* a : {&c.alignPos, &c.alignRot})
        for (const float f : *a)
            if (!std::isfinite(f)) throw FormatError("non-finite alignment");
    const size_t segments = c.tracks.size();
    std::vector<uint8_t> d(0x44, 0);
    if (orig.size() >= 0x44) std::copy_n(orig.begin(), 0x44, d.begin());
    wr<int16_t>(d, 0x30, int16_t(c.id));
    wr<uint16_t>(d, 0x32, c.keyCount);
    wr<uint16_t>(d, 0x34, c.timePerKey);
    wr<uint8_t>(d, 0x36, uint8_t(segments));
    wr<uint8_t>(d, 0x37, 1);
    for (int i = 0; i < 3; ++i) wr<float>(d, 0x18 + 4 * size_t(i), c.alignPos[size_t(i)]), wr<float>(d, 0x24 + 4 * size_t(i), c.alignRot[size_t(i)]);
    // Component masks: per group (rot, scale, trans) a stream of 3 bits per segment, present only when any segment uses it.
    const size_t streamBytes = ((segments * 3 + 7) & ~size_t(7)) / 8;
    std::array<std::vector<uint8_t>, 3> streams;
    uint8_t present = 0;
    for (int g = 0; g < 3; ++g) {
        streams[size_t(g)].assign(streamBytes, 0);
        for (size_t s = 0; s < segments; ++s)
            for (int comp = 0; comp < 3; ++comp)
                if (!c.tracks[s][size_t(g * 3 + comp)].empty()) {
                    const size_t bit = s * 3 + size_t(comp);
                    streams[size_t(g)][bit / 8] |= uint8_t(1u << (bit % 8));
                    present |= uint8_t(1u << g);
                }
    }
    const size_t flagsAt = 0x44 + 4;
    d.resize(flagsAt);
    d.push_back(present);
    for (int g = 0; g < 3; ++g)
        if (present & (1 << g)) d.insert(d.end(), streams[size_t(g)].begin(), streams[size_t(g)].end());
    align4(d);
    wr<uint32_t>(d, 0x44, uint32_t(d.size() - 0x44));
    for (size_t s = 0; s < segments; ++s)
        for (size_t ch = 0; ch < kChannels; ++ch) { // decodeClip's order: segment, group, component
            const auto& v = c.tracks[s][ch];
            if (v.empty()) continue;
            const bool constant = std::all_of(v.begin(), v.end(), [&](float f) { return std::memcmp(&f, &v[0], 4) == 0; });
            push<int16_t>(d, constant ? 1 : 0);
            push<int16_t>(d, 0);
            if (constant) push<float>(d, v[0]);
            else for (const float f : v) push<float>(d, f);
        }
    // The extra (non-bone) channels after the clip's own: kept from the original.
    std::vector<uint8_t> tail;
    if (orig.size() >= 0x40) {
        const size_t at = 0x3C + rd<uint32_t>(orig, 0x3C);
        if (at <= orig.size()) tail.assign(orig.begin() + std::ptrdiff_t(at), orig.end());
    }
    wr<uint32_t>(d, 0x3C, uint32_t(d.size() - 0x3C));
    d.insert(d.end(), tail.begin(), tail.end());
    return d;
}

// ---- DRM image editing helpers ----------------------------------------------------------------
using Sec = cdc::DrmImage::Sec;

void sortInternal(Sec& s) {
    if (!s.relocations) return;
    std::ranges::stable_sort(s.relocations->internal, {}, &cdc::Relocations::Internal::offset);
}
void setInternal(Sec& s, uint32_t offset, uint32_t target) {
    if (!s.relocations) s.relocations.emplace();
    for (auto& r : s.relocations->internal)
        if (r.offset == offset) { r.target = target; return; }
    s.relocations->internal.push_back({offset, target});
}
std::optional<uint32_t> internalAt(const Sec& s, uint32_t offset) {
    if (s.relocations)
        for (const auto& r : s.relocations->internal)
            if (r.offset == offset) return r.target;
    return std::nullopt;
}
// A pointer field: the sentinel in the data, the target in the relocation table.
void putPointer(Sec& s, uint32_t at, uint32_t target) {
    wr<uint32_t>(s.data, at, kSentinel);
    setInternal(s, at, target);
}
// Every offset / target >= `pos` moves by `delta` (insertion: delta > 0 at `pos`; removal of [pos, pos - delta): delta < 0).
void shiftRelocs(Sec& s, uint32_t pos, int32_t delta) {
    if (!s.relocations) return;
    auto mv = [&](uint32_t& v) { if (v >= pos) v = uint32_t(int64_t(v) + delta); };
    for (auto& r : s.relocations->internal) mv(r.offset), mv(r.target);
    for (auto& r : s.relocations->external) mv(r.offset);
    for (auto& r : s.relocations->kind2) mv(r.offset);
    for (auto& r : s.relocations->resource32) mv(r.offset);
    for (auto& r : s.relocations->resource16) mv(r.offset);
}
bool anyRelocIn(const Sec& s, uint32_t lo, uint32_t hi) {
    if (!s.relocations) return false;
    const auto in = [&](uint32_t o) { return o >= lo && o < hi; };
    const auto& r = *s.relocations;
    return std::ranges::any_of(r.internal, [&](auto& x) { return in(x.offset); }) || std::ranges::any_of(r.external, [&](auto& x) { return in(x.offset); }) ||
           std::ranges::any_of(r.kind2, [&](auto& x) { return in(x.offset); }) || std::ranges::any_of(r.resource32, [&](auto& x) { return in(x.offset); }) ||
           std::ranges::any_of(r.resource16, [&](auto& x) { return in(x.offset); });
}

// ---- command events ---------------------------------------------------------------------------
std::vector<uint8_t> commandRecord(const ClipCommand& c) {
    std::vector<uint8_t> body = c.body;
    if (body.size() < 4) body.resize(4);
    body.resize(4 + (body.size() - 4 + 3) / 4 * 4);
    const size_t words = (body.size() - 4) / 4;
    const uint16_t info = uint16_t((c.info & 0x0FFC) | 2 | (words << 12));
    std::vector<uint8_t> r;
    push<uint16_t>(r, info);
    push<uint16_t>(r, c.frame);
    r.insert(r.end(), body.begin(), body.end());
    return r;
}
// Terminator position of an event DTP's record list (record list starts at 4), nullopt when it has none.
std::optional<size_t> eventTerminator(const std::vector<uint8_t>& d) {
    for (size_t at = 4; at + 8 <= d.size();) {
        const uint16_t info = rd<uint16_t>(d, at);
        if (info == 0xFFFF) return at;
        at += 8 + size_t(info >> 12) * 4;
    }
    return std::nullopt;
}
// Replaces the plain command records (info & 3 == 2, no relocation inside) of the event DTP by `cmds`.
bool setCommands(Sec& ev, const std::vector<ClipCommand>& cmds) {
    if (!eventTerminator(ev.data)) return false;
    // remove
    for (size_t at = 4; at + 8 <= ev.data.size();) {
        const uint16_t info = rd<uint16_t>(ev.data, at);
        if (info == 0xFFFF) break;
        const size_t len = 8 + size_t(info >> 12) * 4;
        if ((info & 3) == 2 && !anyRelocIn(ev, uint32_t(at), uint32_t(at + len))) {
            ev.data.erase(ev.data.begin() + std::ptrdiff_t(at), ev.data.begin() + std::ptrdiff_t(at + len));
            shiftRelocs(ev, uint32_t(at + len), -int32_t(len));
            continue; // the next record now starts at `at`
        }
        at += len;
    }
    // insert, each before the first record with a later frame (else before the terminator)
    for (const auto& c : cmds) {
        const auto rec = commandRecord(c);
        size_t pos = 0;
        for (size_t at = 4; at + 8 <= ev.data.size();) {
            const uint16_t info = rd<uint16_t>(ev.data, at);
            if (info == 0xFFFF) { pos = at; break; }
            if (!pos && rd<uint16_t>(ev.data, at + 2) > c.frame) { pos = at; break; }
            at += 8 + size_t(info >> 12) * 4;
        }
        shiftRelocs(ev, uint32_t(pos), int32_t(rec.size()));
        ev.data.insert(ev.data.begin() + std::ptrdiff_t(pos), rec.begin(), rec.end());
    }
    sortInternal(ev);
    return true;
}
std::vector<uint8_t> newEventData(const std::vector<ClipCommand>& cmds) {
    std::vector<uint8_t> d;
    push<uint32_t>(d, 0);
    std::vector<const ClipCommand*> sorted;
    for (const auto& c : cmds) sorted.push_back(&c);
    std::ranges::stable_sort(sorted, {}, [](auto* c) { return c->frame; });
    for (const auto* c : sorted) {
        const auto r = commandRecord(*c);
        d.insert(d.end(), r.begin(), r.end());
    }
    push<uint16_t>(d, 0xFFFF);
    push<uint16_t>(d, 0);
    return d;
}

std::string stem(std::string_view path) {
    std::string p(path);
    std::ranges::transform(p, p.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return p;
}

} // namespace

ClipCommand ClipCommand::make(uint16_t frame, int command) {
    ClipCommand c;
    c.frame = frame;
    c.body.assign(8, 0);
    c.body[4] = uint8_t(command);
    return c;
}

std::vector<uint8_t> encodeClip(const Clip& clip, std::span<const uint8_t> original) { return encodeClipImpl(clip, original); }

// ---- patching an object DRM -------------------------------------------------------------------
std::vector<uint8_t> patchObjectDrm(std::span<const uint8_t> bytes, const ObjectAnimEdits& edits, std::vector<std::string>* warnings) {
    const auto warn = [&](std::string w) { if (warnings) warnings->push_back(std::move(w)); };
    const cdc::Drm drm = cdc::parseDrm(std::vector<uint8_t>(bytes.begin(), bytes.end()));
    // The object DTP: the Object section's resource relocation at +0 names it (anim::animList does the same).
    std::optional<size_t> objIdx;
    for (const auto& s : drm.sections)
        if (s.type == cdc::SectionType::Object && cdc::resourceRefType(s, 0) == int(cdc::SectionType::DtpData) && s.data.size() >= 4) {
            const uint32_t id = rd<uint32_t>(s.data, 0);
            for (size_t i = 0; i < drm.sections.size(); ++i)
                if (drm.sections[i].type == cdc::SectionType::DtpData && drm.sections[i].id == id) objIdx = i;
            break;
        }
    cdc::DrmImage img = cdc::toDrmImage(drm);
    if (!objIdx) {
        warn("no object DTP");
        return cdc::serializeDrm(img);
    }
    Sec* obj = &img.sections[*objIdx];
    const auto findSec = [&](cdc::SectionType t, uint32_t id) -> size_t {
        for (size_t i = 0; i < img.sections.size(); ++i)
            if (img.sections[i].type == t && img.sections[i].id == id) return i;
        return SIZE_MAX;
    };

    // The animation list as entries {animId, second s16, event DTP id, name target}.
    struct Entry { int16_t animId, second; uint32_t evId; std::optional<uint32_t> name; std::string nameText; };
    std::vector<Entry> list;
    const uint32_t listCount = rd<uint32_t>(obj->data, 0x54);
    const auto listAt = internalAt(*obj, 0x58);
    if (listAt && listCount <= 65535)
        for (uint32_t i = 0; i < listCount; ++i) {
            const uint32_t e = *listAt + 12 * i;
            Entry en{rd<int16_t>(obj->data, e), rd<int16_t>(obj->data, e + 2), rd<uint32_t>(obj->data, e + 4), internalAt(*obj, e + 8), {}};
            if (en.name)
                for (size_t k = *en.name; k < obj->data.size() && obj->data[k]; ++k) en.nameText += char(obj->data[k]);
            list.push_back(std::move(en));
        }
    const size_t originalListSize = list.size();
    bool listChanged = false;

    uint32_t nextEvent = 0;
    for (const auto& s : img.sections)
        if (s.type == cdc::SectionType::DtpData) nextEvent = std::max(nextEvent, s.id + 1);
    const auto makeEventSection = [&](std::vector<uint8_t> data) {
        Sec s;
        s.type = cdc::SectionType::DtpData;
        // The same section header bits as the event DTPs the list already names.
        const Sec* tmpl = obj;
        for (const auto& en : list)
            if (en.evId)
                if (const size_t k = findSec(cdc::SectionType::DtpData, en.evId); k != SIZE_MAX) { tmpl = &img.sections[k]; break; }
        s.flags = tmpl->flags, s.versionId = tmpl->versionId, s.packedLow = tmpl->packedLow, s.specMask = tmpl->specMask;
        s.id = nextEvent++;
        s.data = std::move(data);
        img.sections.push_back(std::move(s));
        obj = &img.sections[*objIdx]; // push_back may have moved the vector
        return img.sections.back().id;
    };

    // ---- clips
    std::set<uint32_t> usedIds;
    for (const auto& s : img.sections)
        if (s.type == cdc::SectionType::Animation) usedIds.insert(s.id);
    std::set<std::string> names;
    for (const auto& en : list) names.insert(en.nameText);
    for (const auto& e : edits.clips) {
        const std::string label = e.name.empty() ? "clip " + std::to_string(e.animId) : "clip '" + e.name + "'";
        Clip c = e.clip;
        c.id = e.animId;
        if (e.animId > 0x7FFF) { warn(label + ": animation id above 0x7FFF"); continue; }
        std::vector<uint8_t> data;
        const size_t existing = findSec(cdc::SectionType::Animation, e.animId);
        try { data = encodeClip(c, existing == SIZE_MAX ? std::span<const uint8_t>{} : std::span<const uint8_t>(img.sections[existing].data)); }
        catch (const FormatError& x) { warn(label + ": " + x.what()); continue; }
        if (existing != SIZE_MAX) {
            img.sections[existing].data = std::move(data);
        } else {
            if (e.name.empty()) { warn(label + ": an added clip needs a name"); continue; }
            if (names.contains(e.name)) { warn(label + ": the name is already in the animation list"); continue; }
            if (!listAt) { warn(label + ": the object has no animation list"); continue; }
            const auto tmpl = std::ranges::find(img.sections, cdc::SectionType::Animation, &Sec::type);
            if (tmpl == img.sections.end()) { warn(label + ": the object has no animation section to copy the header from"); continue; }
            Sec s;
            s.type = cdc::SectionType::Animation;
            s.flags = tmpl->flags, s.versionId = tmpl->versionId, s.packedLow = tmpl->packedLow, s.specMask = tmpl->specMask;
            s.id = e.animId;
            s.data = std::move(data);
            img.sections.push_back(std::move(s));
            obj = &img.sections[*objIdx];
            names.insert(e.name);
            list.push_back({int16_t(e.animId), -1, 0, std::nullopt, e.name});
            listChanged = true;
        }
        if (e.commands) {
            auto entry = std::ranges::find_if(list, [&](const Entry& en) { return uint32_t(uint16_t(en.animId)) == e.animId; });
            if (entry == list.end()) { warn(label + ": no entry in the animation list for its commands"); continue; }
            const size_t ev = entry->evId ? findSec(cdc::SectionType::DtpData, entry->evId) : SIZE_MAX;
            if (ev != SIZE_MAX) {
                if (!setCommands(img.sections[ev], *e.commands)) warn(label + ": its event list has no terminator");
            } else if (!e.commands->empty()) {
                entry->evId = makeEventSection(newEventData(*e.commands));
                listChanged = true;
            }
        }
    }

    // ---- the list, rewritten at the end of the object DTP when entries were added or got an event list
    if (listChanged && listAt) {
        align4(obj->data);
        const uint32_t base = uint32_t(obj->data.size());
        obj->data.resize(base + 12 * list.size());
        std::vector<std::pair<uint32_t, std::string>> newNames;
        for (size_t i = 0; i < list.size(); ++i) {
            const uint32_t e = base + 12 * uint32_t(i);
            wr<int16_t>(obj->data, e, list[i].animId);
            wr<int16_t>(obj->data, e + 2, list[i].second);
            wr<uint32_t>(obj->data, e + 4, list[i].evId);
            if (list[i].name) putPointer(*obj, e + 8, *list[i].name);
            else if (i >= originalListSize) newNames.emplace_back(e + 8, list[i].nameText);
            else wr<uint32_t>(obj->data, e + 8, 0);
        }
        for (const auto& [at, text] : newNames) {
            const uint32_t s = uint32_t(obj->data.size());
            obj->data.insert(obj->data.end(), text.begin(), text.end());
            obj->data.push_back(0);
            putPointer(*obj, at, s);
        }
        align4(obj->data);
        wr<uint32_t>(obj->data, 0x54, uint32_t(list.size()));
        putPointer(*obj, 0x58, base);
    }

    // ---- patterns
    if (!edits.patterns.empty()) {
        const uint32_t count = rd<uint32_t>(obj->data, 0x5C);
        const auto tableAt = internalAt(*obj, 0x60);
        if (!tableAt || count > 65535) {
            warn("the object has no pattern table");
        } else {
            struct Rec { std::vector<uint8_t> bytes; std::vector<std::pair<uint32_t, uint32_t>> ptrs; std::vector<uint8_t> anims; bool edited = false; };
            std::vector<Rec> recs;
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t at = *tableAt + 0x24 * i;
                Rec r;
                r.bytes.assign(obj->data.begin() + at, obj->data.begin() + at + 0x24);
                for (const auto& x : obj->relocations->internal)
                    if (x.offset >= at && x.offset < at + 0x24) r.ptrs.emplace_back(x.offset - at, x.target);
                if (const auto a = internalAt(*obj, at + 0xC)) {
                    const uint32_t n = std::min<uint32_t>(rd<uint32_t>(r.bytes, 0x10), 255);
                    if (*a + 4 * n <= obj->data.size()) r.anims.assign(obj->data.begin() + *a, obj->data.begin() + *a + 4 * n);
                }
                recs.push_back(std::move(r));
            }
            for (const auto& p : edits.patterns) {
                if (p.index > recs.size()) { warn("pattern " + std::to_string(p.index) + ": appended patterns must follow on (next index " + std::to_string(recs.size()) + ")"); continue; }
                if (p.pattern.anims.size() > 255) { warn("pattern " + std::to_string(p.index) + ": more than 255 sub-clips"); continue; }
                if (p.index == recs.size()) recs.push_back({std::vector<uint8_t>(0x24, 0), {}, {}, true});
                Rec& r = recs[p.index];
                const AnimPattern& a = p.pattern;
                wr<uint16_t>(r.bytes, 0x14, uint16_t(std::clamp(std::lround(a.rate * 4096.0f), 0l, 65535l)));
                r.bytes[0x16] = a.mode, r.bytes[0x17] = a.blendType, r.bytes[0x18] = a.window;
                r.bytes[0x19] = a.blend, r.bytes[0x1A] = a.start, r.bytes[0x1B] = a.nextBlend;
                r.bytes[0x20] = uint8_t((r.bytes[0x20] & 0x7F) | (a.mirror ? 0x80 : 0));
                std::vector<uint8_t> arr(4 * a.anims.size(), 0);
                for (size_t k = 0; k < a.anims.size(); ++k) {
                    wr<uint16_t>(arr, 4 * k, a.anims[k]);
                    arr[4 * k + 2] = 4 * k + 2 < r.anims.size() ? r.anims[4 * k + 2] : uint8_t(k == 0 ? 1 : 0);
                }
                r.anims = std::move(arr);
                wr<uint32_t>(r.bytes, 0x10, uint32_t(a.anims.size()));
                r.edited = true;
            }
            align4(obj->data);
            const uint32_t base = uint32_t(obj->data.size());
            obj->data.resize(base + 0x24 * recs.size());
            for (size_t i = 0; i < recs.size(); ++i) {
                const uint32_t at = base + 0x24 * uint32_t(i);
                std::copy(recs[i].bytes.begin(), recs[i].bytes.end(), obj->data.begin() + at);
                if (recs[i].edited) {
                    align4(obj->data);
                    const uint32_t arr = uint32_t(obj->data.size());
                    obj->data.insert(obj->data.end(), recs[i].anims.begin(), recs[i].anims.end());
                    putPointer(*obj, at + 4, arr), putPointer(*obj, at + 0xC, arr);
                    // other pointers of the record keep their targets
                    for (const auto& [off, target] : recs[i].ptrs)
                        if (off != 4 && off != 0xC) putPointer(*obj, at + off, target);
                } else {
                    for (const auto& [off, target] : recs[i].ptrs) putPointer(*obj, at + off, target);
                }
            }
            align4(obj->data);
            wr<uint32_t>(obj->data, 0x5C, uint32_t(recs.size()));
            putPointer(*obj, 0x60, base);
        }
    }
    sortInternal(*obj);
    return cdc::serializeDrm(img);
}

// ---- the registry -----------------------------------------------------------------------------
namespace {
struct Registry {
    AnimOverrideSet set;
    std::mutex mu;
    std::map<std::string, std::shared_ptr<const std::vector<uint8_t>>> patched;
    std::map<std::string, std::vector<std::string>> warnings;
};
std::atomic<std::shared_ptr<Registry>> g_registry;
std::atomic<uint64_t> g_version{0};

// pc-w\<object>.drm (also with the \tr8\ prefix) -> "object", else empty.
std::string objectOfPath(std::string_view path) {
    std::string p = stem(path);
    if (p.starts_with("\\tr8\\")) p.erase(0, 5);
    if (!p.starts_with("pc-w\\") || !p.ends_with(".drm")) return {};
    p = p.substr(5, p.size() - 9);
    return p.find('\\') == std::string::npos ? p : std::string();
}
} // namespace

void setAnimOverrides(AnimOverrideSet set) {
    std::erase_if(set, [](const auto& kv) { return kv.second.empty(); });
    ++g_version;
    if (set.empty()) return clearAnimOverrides();
    auto reg = std::make_shared<Registry>();
    std::map<std::string, ObjectAnimEdits> keyed;
    for (auto& [k, v] : set) keyed[stem(k)] = std::move(v);
    reg->set = std::move(keyed);
    g_registry.store(reg);
    cdc::setReadFilter(std::make_shared<const cdc::ReadFilter>([reg](std::string_view path, std::vector<uint8_t>& bytes) {
        const std::string object = objectOfPath(path);
        if (object.empty()) return;
        auto it = reg->set.find(object);
        // Lara's outfits (lara_casual, lara_wetsuit_warm ...) carry the same 1744 clips and 1502 patterns as lara.drm: the
        // edits of "lara" are theirs too unless the outfit has an entry of its own.
        if (it == reg->set.end() && object.starts_with("lara_")) it = reg->set.find("lara");
        if (it == reg->set.end()) return;
        std::shared_ptr<const std::vector<uint8_t>> out;
        {
            std::lock_guard lock(reg->mu);
            auto& slot = reg->patched[object];
            if (!slot) {
                std::vector<std::string> w;
                try {
                    slot = std::make_shared<const std::vector<uint8_t>>(patchObjectDrm(bytes, it->second, &w));
                } catch (const FormatError& x) {
                    w.push_back(std::string("not patched: ") + x.what());
                    slot = std::make_shared<const std::vector<uint8_t>>(bytes);
                }
                reg->warnings[object] = std::move(w);
            }
            out = slot;
        }
        bytes = *out;
    }));
}

void clearAnimOverrides() {
    ++g_version;
    g_registry.store(nullptr);
    cdc::setReadFilter(nullptr);
}

std::shared_ptr<const AnimOverrideSet> animOverrides() {
    const auto r = g_registry.load();
    return r ? std::shared_ptr<const AnimOverrideSet>(r, &r->set) : nullptr;
}
uint64_t animOverridesVersion() { return g_version.load(); }
std::vector<std::string> addedClipNames(std::string_view object) {
    const auto r = g_registry.load();
    std::vector<std::string> out;
    if (!r) return out;
    const std::string key = stem(object);
    auto it = r->set.find(key);
    if (it == r->set.end() && key.starts_with("lara_")) it = r->set.find("lara");
    if (it != r->set.end())
        for (const auto& c : it->second.clips)
            if (!c.name.empty()) out.push_back(c.name);
    return out;
}
std::map<std::string, std::vector<std::string>> animOverrideWarnings() {
    const auto r = g_registry.load();
    if (!r) return {};
    std::lock_guard lock(r->mu);
    return r->warnings;
}

// ---- JSON -------------------------------------------------------------------------------------
namespace {
constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string b64(std::span<const uint8_t> d) {
    std::string o;
    for (size_t i = 0; i < d.size(); i += 3) {
        const uint32_t v = uint32_t(d[i]) << 16 | (i + 1 < d.size() ? uint32_t(d[i + 1]) << 8 : 0) | (i + 2 < d.size() ? d[i + 2] : 0u);
        o += kB64[v >> 18 & 63], o += kB64[v >> 12 & 63];
        o += i + 1 < d.size() ? kB64[v >> 6 & 63] : '=';
        o += i + 2 < d.size() ? kB64[v & 63] : '=';
    }
    return o;
}
std::vector<uint8_t> unb64(const std::string& s) {
    std::vector<uint8_t> o;
    uint32_t acc = 0;
    int bits = 0;
    for (const char ch : s) {
        if (ch == '=') break;
        const char* p = std::strchr(kB64, ch);
        if (!p || !ch) throw FormatError("bad base64");
        acc = acc << 6 | uint32_t(p - kB64);
        bits += 6;
        if (bits >= 8) bits -= 8, o.push_back(uint8_t(acc >> bits));
    }
    return o;
}
json floatsJson(const std::vector<float>& v) {
    if (v.empty()) return nullptr;
    if (std::all_of(v.begin(), v.end(), [&](float f) { return std::memcmp(&f, &v[0], 4) == 0; })) return double(v[0]);
    return b64({reinterpret_cast<const uint8_t*>(v.data()), v.size() * 4});
}
std::vector<float> floatsFrom(const json& j, size_t keys) {
    if (j.is_null()) return {};
    if (j.is_number()) return std::vector<float>(keys, j.get<float>());
    const auto raw = unb64(j.get<std::string>());
    if (raw.size() != keys * 4) throw FormatError("a track does not hold keyCount values");
    std::vector<float> v(keys);
    std::memcpy(v.data(), raw.data(), raw.size());
    return v;
}
} // namespace

std::string writeObjectAnimEdits(const std::string& object, const ObjectAnimEdits& edits) {
    json j;
    j["format"] = "ou-anim-overrides";
    j["version"] = kAnimOverridesVersion;
    j["object"] = object;
    json clips = json::array();
    for (const auto& e : edits.clips) {
        json c;
        c["animId"] = e.animId;
        if (!e.name.empty()) c["name"] = e.name;
        c["keyCount"] = e.clip.keyCount;
        c["timePerKey"] = e.clip.timePerKey;
        c["alignPos"] = e.clip.alignPos;
        c["alignRot"] = e.clip.alignRot;
        json segs = json::array();
        for (const auto& seg : e.clip.tracks) {
            const bool any = std::ranges::any_of(seg, [](const auto& v) { return !v.empty(); });
            if (!any) { segs.push_back(nullptr); continue; }
            json chans = json::array();
            for (const auto& v : seg) chans.push_back(floatsJson(v));
            segs.push_back(std::move(chans));
        }
        c["tracks"] = std::move(segs);
        if (e.commands) {
            json cmds = json::array();
            for (const auto& k : e.commands.value()) cmds.push_back({{"frame", k.frame}, {"info", k.info}, {"body", b64(k.body)}});
            c["commands"] = std::move(cmds);
        }
        clips.push_back(std::move(c));
    }
    j["clips"] = std::move(clips);
    json pats = json::array();
    for (const auto& p : edits.patterns) {
        const auto& a = p.pattern;
        pats.push_back({{"index", p.index}, {"anims", a.anims}, {"rate", a.rate}, {"mode", a.mode}, {"blend", a.blend}, {"start", a.start},
                        {"nextBlend", a.nextBlend}, {"mirror", a.mirror}, {"blendType", a.blendType}, {"window", a.window}});
    }
    j["patterns"] = std::move(pats);
    return j.dump(1) + "\n";
}

ObjectAnimEdits readObjectAnimEdits(std::string_view text, std::string* object) {
    json j;
    try { j = json::parse(text); } catch (const json::exception& x) { throw FormatError(std::string("animation overrides: ") + x.what()); }
    try {
        if (j.value("format", std::string()) != "ou-anim-overrides") throw FormatError("animation overrides: not an ou-anim-overrides document");
        if (j.at("version").get<int>() > kAnimOverridesVersion) throw FormatError("animation overrides: version " + std::to_string(j.at("version").get<int>()) + " is newer than this build reads");
        if (object) *object = j.value("object", std::string());
        ObjectAnimEdits out;
        for (const auto& c : j.value("clips", json::array())) {
            ClipEdit e;
            e.animId = c.at("animId").get<uint32_t>();
            e.name = c.value("name", std::string());
            e.clip.id = e.animId;
            e.clip.keyCount = c.at("keyCount").get<uint16_t>();
            e.clip.timePerKey = c.at("timePerKey").get<uint16_t>();
            e.clip.alignPos = c.at("alignPos").get<std::array<float, 3>>();
            e.clip.alignRot = c.at("alignRot").get<std::array<float, 3>>();
            for (const auto& seg : c.at("tracks")) {
                auto& t = e.clip.tracks.emplace_back();
                if (seg.is_null()) continue;
                if (!seg.is_array() || seg.size() != kChannels) throw FormatError("animation overrides: a segment needs 9 channels");
                for (size_t ch = 0; ch < kChannels; ++ch) t[ch] = floatsFrom(seg[ch], e.clip.keyCount);
            }
            if (c.contains("commands")) {
                auto& cmds = e.commands.emplace();
                for (const auto& k : c["commands"]) cmds.push_back({k.at("frame").get<uint16_t>(), k.at("info").get<uint16_t>(), unb64(k.at("body").get<std::string>())});
            }
            out.clips.push_back(std::move(e));
        }
        for (const auto& p : j.value("patterns", json::array())) {
            PatternEdit e;
            e.index = p.at("index").get<uint32_t>();
            auto& a = e.pattern;
            a.anims = p.at("anims").get<std::vector<uint16_t>>();
            a.rate = p.at("rate").get<float>(), a.mode = p.at("mode").get<uint8_t>(), a.blend = p.at("blend").get<uint8_t>();
            a.start = p.at("start").get<uint8_t>(), a.nextBlend = p.at("nextBlend").get<uint8_t>(), a.mirror = p.at("mirror").get<bool>();
            a.blendType = p.at("blendType").get<uint8_t>(), a.window = p.at("window").get<uint8_t>();
            out.patterns.push_back(std::move(e));
        }
        return out;
    } catch (const json::exception& x) {
        throw FormatError(std::string("animation overrides: ") + x.what());
    }
}

AnimOverrideSet loadAnimOverrides(const std::string& dir, std::vector<std::string>* warnings) {
    AnimOverrideSet set;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return set;
    std::vector<std::filesystem::path> files;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec))
        if (e.is_regular_file() && e.path().extension() == ".json") files.push_back(e.path());
    std::ranges::sort(files);
    for (const auto& f : files) {
        try {
            std::ifstream in(f, std::ios::binary);
            std::stringstream ss;
            ss << in.rdbuf();
            std::string object;
            auto edits = readObjectAnimEdits(ss.str(), &object);
            if (object.empty()) object = f.stem().string();
            set[stem(object)] = std::move(edits);
        } catch (const FormatError& x) {
            if (warnings) warnings->push_back(f.filename().string() + ": " + x.what());
        }
    }
    return set;
}

} // namespace ou::anim
