// Read-only parsers for Tomb Raider: Underworld (cdc engine, "TR8") PC containers.
// Format notes and evidence: docs/formats/CONTAINERS.md.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ou::cdc {

struct FormatError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// CRC32 used for bigfile path hashes: MSB-first, poly 0x04C11DB7, init/xorout 0xFFFFFFFF,
// path lower-cased. Verified: "pc-w\\lara.drm" and "pc-w\\local\\locals.bin" resolve.
uint32_t pathHash(std::string_view path);

// ---- Bigfile (bigfile.000..00N, patch.000) --------------------------------------------
struct BigfileRecord {
    uint32_t hash;
    uint32_t size;
    uint32_t sector;    // file offset = sector << 11, spanning split parts
    uint32_t specMask;  // specialisation (language etc.); 0xFFFFFFFF = all
    uint32_t compressedSize; // 0 in every observed TRU PC record
};

// Specialisation (language) masks. tru.exe opens archives with mask 1 (InitArchive 0x473840) and
// then sets 1 << Language for every mounted archive (0x49A900); bits 0-4 = EN FR DE IT ES.
inline constexpr uint32_t kSpecEnglish = 1u << 0, kSpecFrench = 1u << 1, kSpecGerman = 1u << 2,
                          kSpecItalian = 1u << 3, kSpecSpanish = 1u << 4;

class Bigfile {
public:
    // `firstPart` is e.g. ".../bigfile.000". Split parts are found by replacing the extension.
    explicit Bigfile(std::filesystem::path firstPart, uint64_t partAlignment = kPartAlignment);

    static constexpr uint64_t kPartAlignment = 0x7FF00000; // verified against CDRM magics

    const std::vector<BigfileRecord>& records() const { return records_; }
    // All records with this hash (several specialisations may share one hash).
    std::span<const BigfileRecord> find(uint32_t hash) const;
    // First record whose mask contains every bit of `specMask`, as ArchiveFileSystem_FindEntry
    // 0x4726E0 does: (record.specMask & specMask) == specMask.
    std::optional<BigfileRecord> find(std::string_view path, uint32_t specMask = kSpecEnglish) const;

    std::vector<uint8_t> read(const BigfileRecord& r) const;
    // Bytes [offset, offset + length) of the record, clamped to its size (headers without reading whole records).
    std::vector<uint8_t> read(const BigfileRecord& r, uint64_t offset, uint64_t length) const;
    std::filesystem::path partPath(uint32_t part) const;
    const std::filesystem::path& path() const { return first_; }

private:
    std::filesystem::path first_;
    uint64_t alignment_;
    std::vector<BigfileRecord> records_; // sorted by hash (as stored)
};

// The archives the game mounts: patch.000 (if present) in front of bigfile.000, so a path present
// in both comes from the patch (InitPatchArchive 0x478930 adds at the front; the multi-FS lookup
// 0x472B70 takes the first archive that has the file). The exe aborts without patch.000; we accept
// installs without it.
// Process-wide, opt-in rewrite of a read file's bytes (the editor's animation overrides: anim/AnimOverrides.hpp). Called by
// BigfileSet::read on every successful read with the bigfile path and the bytes as stored; it may replace them (e.g. with
// a patched raw DRM). Immutable once published; replaced as a whole; null (the game's state) leaves every read untouched.
// Archive-level reads (Bigfile::read(record), asset catalogs) are not filtered. Called from any thread (unit streaming).
using ReadFilter = std::function<void(std::string_view path, std::vector<uint8_t>& bytes)>;
void setReadFilter(std::shared_ptr<const ReadFilter> filter);
// While alive, reads on THIS thread bypass the filter (the editor's Animation panel shows retail clips beside the edited ones).
struct UnfilteredReads {
    UnfilteredReads();
    ~UnfilteredReads();
    UnfilteredReads(const UnfilteredReads&) = delete;
    UnfilteredReads& operator=(const UnfilteredReads&) = delete;
};

class BigfileSet {
public:
    explicit BigfileSet(const std::filesystem::path& gameDir, uint32_t specMask = kSpecEnglish);
    std::optional<std::vector<uint8_t>> read(std::string_view path) const;
    bool hasPatch() const { return archives_.size() > 1; }
    uint32_t specMask() const { return specMask_.load(std::memory_order_relaxed); }
    // Live language switch (tru.exe 0x49A900 sets 1 << language on every mounted archive): later reads use `mask`.
    // Atomic: the unit streamer thread reads meanwhile.
    void setSpecMask(uint32_t mask) { specMask_.store(mask, std::memory_order_relaxed); }
    const std::vector<Bigfile>& archives() const { return archives_; } // lookup order (patch first)

private:
    std::vector<Bigfile> archives_; // lookup order
    std::atomic<uint32_t> specMask_;
};

// ---- CDRM: zlib block container wrapping DRM files ------------------------------------
bool isCdrm(std::span<const uint8_t> data);
// Returns decompressed payload. Throws FormatError on truncation / bad zlib / size mismatch.
std::vector<uint8_t> decompressCdrm(std::span<const uint8_t> data);

// ---- DRM (version 19): section list ---------------------------------------------------
enum class SectionType : uint8_t {
    General = 0, Empty = 1, Animation = 2, PushBufferWC = 3, PushBuffer = 4, Texture = 5,
    Wave = 6, DtpData = 7, Script = 8, ShaderLib = 9, Material = 10, Object = 11,
    RenderResource = 12, PdaMap = 13,
};
std::string_view sectionTypeName(SectionType t);

struct Section {
    SectionType type;
    uint8_t flags;            // byte after type; meaning unknown
    uint16_t versionId;
    uint32_t packed;          // bit0 debug info, bits1-7 resource type, bits 8-31 reloc bytes
    uint32_t id;
    uint32_t specMask;
    uint32_t resourceType() const { return (packed >> 1) & 0x7F; }
    uint32_t relocBytes() const { return packed >> 8; }
    std::span<const uint8_t> relocations; // raw relocation table bytes
    std::span<const uint8_t> data;        // section payload
};

struct Drm {
    uint32_t version = 0;
    std::vector<std::string> dependencies; // names stored in header (objects, then units)
    std::vector<Section> sections;         // spans point into `bytes`
    std::vector<uint8_t> bytes;
};

inline constexpr uint32_t kDrmVersion = 19;
// Accepts raw DRM or CDRM-wrapped bytes.
Drm parseDrm(std::vector<uint8_t> bytes);

// A DRM's header without its section payloads (asset catalogs): version, dependency names and the section table.
struct DrmHeader {
    struct Entry {
        SectionType type;
        uint32_t size, relocBytes, id, specMask;
        uint8_t resourceType;
    };
    uint32_t version = 0;
    std::vector<std::string> dependencies; // as Drm::dependencies
    std::vector<Entry> sections;
    uint64_t bytes = 0; // the whole DRM, decompressed
};
// Reads only the leading bytes / CDRM blocks of record `r` that the header needs. Throws FormatError like parseDrm.
DrmHeader readDrmHeader(const Bigfile& archive, const BigfileRecord& r);

// Resolve a 32-bit pointer stored at `offset` inside section `s` via its internal
// relocation table. Returns the target offset within the same section's data if relocated.
std::optional<uint32_t> internalPointer(const Section& s, uint32_t offset);
// Resource relocations (5th relocation table): {offset/4 : 25 bits, section type : 7 bits}. Returns the
// section type referenced at `offset` (the id stays in the data), or -1.
int resourceRefType(const Section& s, uint32_t offset);

// Internal and external relocations of `drm.sections[index]`: patch offset -> target
// {section index in drm.sections, offset in its data}.
struct Pointer { uint32_t section, offset; };
std::unordered_map<uint32_t, Pointer> sectionPointers(const Drm& drm, uint32_t index);

// ---- Writers (round trip; docs/formats/CONTAINERS.md §8) ------------------------------
// They rebuild every container byte from decoded fields; the parsers above stay the reference readers.

// Bigfile index: u32 count, hash[count], {size, sector, specMask, compressedSize}[count], zero padding to the next
// 2048-byte sector (where the first payload starts). `records` in stored order.
std::vector<uint8_t> encodeBigfileIndex(std::span<const BigfileRecord> records);
// Sectors of payloads written one after another in `sizes` order from `firstSector`: each payload starts at the next
// 2048-byte boundary, and one that would cross a part boundary (`partAlignment`) starts at the next part instead.
std::vector<uint32_t> layoutBigfileSectors(std::span<const uint32_t> sizes, uint32_t firstSector,
                                           uint64_t partAlignment = Bigfile::kPartAlignment);

// CDRM blocks as stored. writeCdrm(readCdrmBlocks(x)) == x: header {"CDRM", 0, count, 0}, block table, zero padding
// to 16 after the table and after every block but the last.
struct CdrmBlock {
    uint8_t type = 2;               // 0 empty, 1 stored, 2 zlib
    uint32_t uncompressedSize = 0;  // 24 bits
    std::vector<uint8_t> payload;   // as stored (zlib stream for type 2)
};
std::vector<CdrmBlock> readCdrmBlocks(std::span<const uint8_t> cdrm); // throws FormatError like decompressCdrm
std::vector<uint8_t> writeCdrm(std::span<const CdrmBlock> blocks);
// Every non-final block holds 0x40000 bytes; every block is a zlib stream at level 9 (header 78 DA) [V-data].
inline constexpr size_t kCdrmBlockBytes = 0x40000;
inline constexpr int kCdrmZlibLevel = 9;
// zlib stream of `raw`; compressCdrm's default is the linked zlib's compress2(kCdrmZlibLevel).
using Deflate = std::vector<uint8_t> (*)(std::span<const uint8_t> raw);
std::vector<uint8_t> deflateLevel9(std::span<const uint8_t> raw);
// Splits `raw` into kCdrmBlockBytes blocks, deflates each (type 2) and writes the container. The output equals the
// install's bytes only with the deflate implementation that made them (classic zlib; zlib-ng emits other streams).
std::vector<uint8_t> compressCdrm(std::span<const uint8_t> raw, Deflate deflate = deflateLevel9);

// Relocation table of one section, decoded field by field (§4.5).
struct Relocations {
    struct Internal { uint32_t offset, target; };             // same-section pointer
    struct External { uint32_t section, offset, target; };    // offset: patch byte offset (multiple of 4, < 2^26)
    struct Typed { uint32_t offset; uint8_t sectionType; };   // offset: byte offset (multiple of 4, < 2^27)
    std::vector<Internal> internal;
    std::vector<External> external;
    std::vector<Typed> kind2, resource32, resource16;
};
// Throws FormatError when the table is shorter than 20 bytes or its size differs from what the counts imply.
Relocations decodeRelocations(std::span<const uint8_t> table);
// Throws FormatError for fields that do not fit their bit widths.
std::vector<uint8_t> encodeRelocations(const Relocations& r);

// Everything a DRM v19 file stores, decoded. serializeDrm(toDrmImage(parseDrm(x))) == x (decompressed form) for the
// whole install (tests/test_cdc.cpp RoundTrip*).
struct DrmImage {
    struct Sec {
        SectionType type{};
        uint8_t flags = 0;
        uint16_t versionId = 0;
        uint8_t packedLow = 0; // packed bits 0-7 (debug info, resourceType); bits 8-31 come from the table size
        uint32_t id = 0, specMask = 0;
        std::optional<Relocations> relocations; // nullopt = no table (relocBytes 0)
        std::vector<uint8_t> data;
    };
    uint32_t version = kDrmVersion;
    std::vector<std::string> names;  // hdr[1] block: each name NUL-terminated
    std::vector<uint8_t> block2;     // hdr[2] block, raw (empty in every file; meaning open, §6)
    uint32_t header3 = 0, header4 = 0; // hdr[3], hdr[4] (0 in every file)
    std::vector<Sec> sections;
};
// Throws FormatError when the name block is not a list of non-empty NUL-terminated names or a table is malformed.
DrmImage toDrmImage(const Drm& drm);
std::vector<uint8_t> serializeDrm(const DrmImage& image);

} // namespace ou::cdc
