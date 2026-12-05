// Non-destructive animation edits: replaced and added clips, edited anim patterns and clip command events, keyed by
// object (pc-w\<object>.drm) and animation id. Opt-in: the editor / `ou-game --project` publishes a set with
// setAnimOverrides(); the game never does, and with none published every read is byte for byte the original.
//
// How it reaches every consumer: the set installs a cdc::ReadFilter, so a read of pc-w\<object>.drm returns a patched
// raw DRM (clip sections re-encoded, the object DTP's animation list and pattern table extended, command events spliced
// into the clip's event DTP). Lara and her outfits / weapon / vehicle clips, enemies, script objects, the chart and its
// shadow durations, the viewer all parse the same patched DRM, so they cannot disagree. docs/EDITOR_HOOKS.md
// "Animation overrides".
#pragma once

#include "anim/Anim.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ou::anim {

// A clip command event record (event DTP record with info & 3 == 2, tru.exe 0x716F30): the record's bytes from +4 on,
// 4 + 4 n bytes (n = info >> 12). The command id is the byte at record +8 (body[4]). Edited lists replace all of a
// clip's plain command records; other event records (effects, sounds) are left as they are.
struct ClipCommand {
    uint16_t frame = 0;  // 30 Hz frame
    uint16_t info = 0x1002; // flag bits 2..11 as stored; the low two bits (2) and the word count are set when applied
    std::vector<uint8_t> body = std::vector<uint8_t>(8, 0);
    int command() const { return body.size() > 4 ? body[4] : 0; }
    void setCommand(int c) { if (body.size() > 4) body[4] = uint8_t(c); }
    static ClipCommand make(uint16_t frame, int command);
    bool operator==(const ClipCommand&) const = default;
};

// A replaced clip (animId is a section of the object's DRM) or an added one (animId is new and `name` unique in the
// object's list; its list index is the original count + its order among the added clips).
struct ClipEdit {
    uint32_t animId = 0;
    std::string name;                  // added clips only
    Clip clip;                         // clip.id is set to animId when applied
    std::optional<std::vector<ClipCommand>> commands; // replaces the clip's command records
    bool operator==(const ClipEdit&) const = default;
};

// Pattern `index` of the object's pattern table (anim::animPatterns order); indexes beyond the original count append
// (they must follow on: count, count + 1, ...). Weights of the sub-clips are kept by position (new positions: 1 for the
// first, else 0). `anims` index the final animation list (original + added clips).
struct PatternEdit {
    uint32_t index = 0;
    AnimPattern pattern;
    bool operator==(const PatternEdit&) const = default;
};

struct ObjectAnimEdits {
    std::vector<ClipEdit> clips;
    std::vector<PatternEdit> patterns;
    bool empty() const { return clips.empty() && patterns.empty(); }
    bool operator==(const ObjectAnimEdits&) const = default;
};

// Re-encodes `clip` as a DRM section payload. `original` (the section being replaced, if any) lends the header fields
// the Clip does not model and the trailing extra channels. Channels are written constant (mode 1) or per key (mode 0).
// Throws cdc::FormatError for an invalid clip (no keys, a track that is not keyCount long, non-finite values).
std::vector<uint8_t> encodeClip(const Clip& clip, std::span<const uint8_t> original = {});

// Applies `edits` to the raw (or CDRM) bytes of an object DRM; returns the patched raw DRM. Edits that cannot apply are
// skipped with a reason in `warnings` (unknown pattern index, duplicate clip name, invalid clip ...).
std::vector<uint8_t> patchObjectDrm(std::span<const uint8_t> drmBytes, const ObjectAnimEdits& edits, std::vector<std::string>* warnings = nullptr);

// ---- the process-wide set ---------------------------------------------------------------------
// object -> edits; the key is the DRM's stem, lower case ("lara", "ms_ei_switch_oneway_wall"). The edits of "lara" also apply
// to every `lara_*` outfit DRM that has no entry of its own (the outfits' clips and patterns are lara.drm's).
using AnimOverrideSet = std::map<std::string, ObjectAnimEdits>;

// Publishes `set` (empty = clearAnimOverrides). Immutable once published and swapped atomically; the streaming worker
// may read at any time. Already loaded data keeps what it loaded: a running World re-reads with World::reloadAnims().
void setAnimOverrides(AnimOverrideSet set);
void clearAnimOverrides();
std::shared_ptr<const AnimOverrideSet> animOverrides(); // null when none is set
uint64_t animOverridesVersion();                        // +1 per set / clear
// Names of the clips the published set adds to `object` ("lara" for lara_* outfits without an entry): libraries that
// load a fixed clip list (Lara's) load these too.
std::vector<std::string> addedClipNames(std::string_view object);
// Warnings of the last patch of each object (skipped edits), by object.
std::map<std::string, std::vector<std::string>> animOverrideWarnings();

// ---- persistence ------------------------------------------------------------------------------
// One JSON document per object (`anim/<object>.json` in an editor project), versioned. Clip tracks are compact: a channel
// is null (the default), a number (constant) or a base64 string of keyCount little-endian f32.
inline constexpr int kAnimOverridesVersion = 1;
std::string writeObjectAnimEdits(const std::string& object, const ObjectAnimEdits& edits);
// Throws cdc::FormatError on malformed or newer-version documents; `object` receives the document's object name.
ObjectAnimEdits readObjectAnimEdits(std::string_view json, std::string* object = nullptr);
// Reads every `<dir>/*.json` (the object is the document's own). Missing directory = empty set. Problems are appended
// to `warnings`.
AnimOverrideSet loadAnimOverrides(const std::string& dir, std::vector<std::string>* warnings = nullptr);

} // namespace ou::anim
