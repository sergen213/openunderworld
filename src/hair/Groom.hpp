// hair::Groom — the strand-hair asset (docs/hair/ENGINE_ARCHITECTURE.md §2.2, docs/hair/ASSET_PIPELINE.md).
// Pure CPU data: groups of guide strands in bind-pose model space (game units, +Z up, the character faces -Y), their
// bone binding (<= 16 influences per root), follow-strand parameters, per-group simulation and material parameters and
// collision proxies. Loaded from / saved to a versioned binary cache (.ouhair) or a JSON description, imported from
// TressFX 4.x .tfx/.tfxbone. Consumers: the GPU hair backend (vkhair) and hair::RefSolver.
#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ou::hair {

inline constexpr uint32_t kMaxInfluences = 16;     // per root (TressFX 5.0 advanced skinning); most roots use 1
inline constexpr uint32_t kMaxPointsPerStrand = 64; // TressFX: one strand per <= 64-thread slice, power of two
inline constexpr uint32_t kGroomVersion = 1;        // binary + JSON format version (bump with an upgrade path)

// Per-group solver parameters (TressFX 4.1 TressFXSimulationSettings meaning). Units: gravity m/s² (x 316.056 = game
// units/s²), damping / drag / stiffnesses are fractions per 1/60 s step (drag: of the velocity relative to the air),
// buoyancy the fraction of gravity cancelled under water, vspAccelThreshold TressFX's per-step pseudo-acceleration in
// game units, ranges 0..1 of the strand (docs/hair/GPU_SIMULATION.md §2 converts them).
struct SimParams {
    float damping = 0.35f;            // velocity damping per sim step
    float localStiffness = 0.8f;      // local shape constraint (bend relative to parent segment)
    float globalStiffness = 0.2f;     // global shape constraint (towards the skinned rest shape)
    float globalRange = 0.5f;         // fraction of the strand (from the root) the global constraint covers
    float lengthStiffness = 1.0f;     // edge-length constraint
    float gravity = 12.0f;            // m/s² (tru.exe cloth default for Lara's hair, LARA_GROOM.md)
    float vspCoeff = 0.758f;          // velocity shock propagation (TressFX default)
    float vspAccelThreshold = 1.208f; // VSP activation threshold (TressFX default)
    float friction = 0.1f;            // collision friction 0..1
    float drag = 0.05f;               // air drag
    float buoyancy = 0.3f;            // under water: fraction of gravity cancelled
    int localIterations = 2;          // local shape iterations
    int lengthIterations = 2;         // length constraint iterations
    float windScale = 1.0f;           // wind response multiplier
    float wetScale = 1.0f;            // wetness response multiplier (clumping / darkening / weight)
    float collisionMargin = 0.3f;     // strand radius used against colliders (game units)
};

// Marschner-style strand material. baseColorSrgb 0..1 sRGB; melanin / redness 0..1 (pigment model); rootDarken /
// tipLighten fractions; roughnessR longitudinal roughness 0..1; shift cuticle tilt (radians, negative = towards the
// root); thickness in game units at root / tip (before the hair_thickness setting); wetDarken fraction when wet.
struct Material {
    glm::vec3 baseColorSrgb{49.f / 255.f, 34.f / 255.f, 23.f / 255.f};
    float melanin = 0.82f, redness = 0.35f, rootDarken = 0.3f, tipLighten = 0.08f;
    float roughnessR = 0.25f, shift = -0.06f, thicknessRoot = 0.12f, thicknessTip = 0.03f, wetDarken = 0.35f;
};

// Collision proxy. p0 / p1 in bind-pose model space; p0 rides `bone`, p1 rides `bone1` (-1 = `bone`). A sphere uses p0.
struct Collider {
    enum class Kind : uint8_t { Sphere, Capsule };
    Kind kind = Kind::Sphere;
    int32_t bone = 0;
    int32_t bone1 = -1;
    glm::vec3 p0{0}, p1{0};
    float radius = 1;
    uint32_t groupMask = ~0u;         // bit i = collides with Groom::groups[i]
    std::string name;
};

// One group = one TressFX asset: a fixed vertex count per strand. Guides are stored in LOD order (a deterministic
// shuffle): a LOD keeps the first N guides of each group, and the first k follow strands of each guide.
struct Group {
    std::string name;
    uint32_t pointsPerStrand = 16;                 // power of two, 4..64
    uint8_t minQuality = 1;                        // lowest hair::Quality (1 low .. 5 cinematic) drawing this group
    std::vector<glm::vec4> restPositions;          // guideCount * pointsPerStrand; xyz bind model space, w = inverse mass (0 = pinned)
    std::vector<uint8_t> influenceCount;           // per guide, 1..kMaxInfluences
    std::vector<uint16_t> influenceBone;           // guideCount * kMaxInfluences (fixed stride; unused slots 0 / 0)
    std::vector<float> influenceWeight;            // same layout; the first influenceCount weights sum to 1
    std::vector<int32_t> rootTriangle;             // optional (empty = none): scalp triangle per guide, -1 = none
    std::vector<glm::vec2> rootBarycentric;        // optional, per guide (b1, b2; b0 = 1 - b1 - b2)
    std::vector<glm::vec2> strandUV;               // optional (empty = none): per guide root UV on the scalp
    uint32_t followPerGuide = 0;                   // follow strands per guide (max; presets take a prefix)
    std::vector<glm::vec4> followRootOffsets;      // guideCount * followPerGuide: [g * followPerGuide + f]; xyz root offset
                                                   // (model space at bind, carried in the guide's root frame), w = random 0..1
    float followTipSpread = 0.3f;                  // follow offset grows by (1 + tipSpread * s), s = 0 root .. 1 tip
    float followCurl = 0.0f;                       // curl amplitude (game units) around the guide, phase from w
    SimParams sim;
    Material material;
    // HairBraid hook (docs/hair/BRAID.md): x > 0 = follow strands plait around the guide as a 3-strand braid with x plait
    // cycles over the strand (followCurl = plait half-width at the root, followTipSpread = taper, followRootOffsets xy = place
    // in the bundle, w = plait phase); y = fraction of the strand where the tie gathers the plait (a tuft after it).
    glm::vec2 followBraid{0, 1};

    uint32_t guideCount() const { return pointsPerStrand ? uint32_t(restPositions.size() / pointsPerStrand) : 0; }
    std::span<const glm::vec4> strand(uint32_t g) const { return {restPositions.data() + size_t(g) * pointsPerStrand, pointsPerStrand}; }
    std::span<glm::vec4> strand(uint32_t g) { return {restPositions.data() + size_t(g) * pointsPerStrand, pointsPerStrand}; }
};

// LOD preset of the asset (the Controller maps hair::Quality onto these by name).
struct Preset {
    std::string name;             // "low", "medium", "high", "ultra", "cinematic"
    uint8_t quality = 3;          // hair::Quality value (1 low .. 5 cinematic): groups with minQuality > quality are skipped
    float guideFraction = 1;      // of each group's guides (prefix), at least 1 guide per group
    uint32_t followCount = 0;     // follow strands per guide (clamped to the group's followPerGuide)
};

struct Groom {
    uint32_t version = kGroomVersion;
    std::string name;
    uint32_t skeletonBones = 0;   // bone count the influences index into (0 = unchecked)
    std::vector<glm::vec3> boneBind; // optional: bind positions of the authoring skeleton (size skeletonBones), for
                                     // re-binding to another outfit's pivots and nearest-bone binding (hair::Binding)
    std::vector<Group> groups;
    std::vector<Collider> colliders;
    std::vector<Preset> presets;

    // Stable 64-bit hash of everything above (hair::Instance::groomVersion).
    uint64_t contentHash() const;
};

// ---- validation -----------------------------------------------------------------------------------------------
// Errors (empty = valid): counts / array sizes, pointsPerStrand, finite values, roots pinned, normalised weights,
// bone indices < skeletonBones (or < `bones` when nonzero), collider radii and bones, preset sanity.
std::vector<std::string> validate(const Groom& g, uint32_t bones = 0);

// ---- serialisation (throw std::runtime_error on malformed input) -----------------------------------------------
std::vector<uint8_t> saveBinary(const Groom& g);   // deterministic bytes; 16-byte aligned arrays, little-endian
Groom loadBinary(std::span<const uint8_t> bytes);  // validates header, offsets, sizes; then validate()
std::string saveJson(const Groom& g);              // full description (Blender pipeline interchange)
Groom loadJson(std::string_view text);
Groom loadFile(const std::string& path);
// Group parameter blocks from a JSON object (the "sim" / "material" objects of the description); missing keys keep `base`.
SimParams parseSimParams(std::string_view jsonObject, const SimParams& base = {});
Material parseMaterial(std::string_view jsonObject, const Material& base = {});           // by extension: .json, else binary
void saveFile(const Groom& g, const std::string& path);

// ---- TressFX 4.x interop (TressFXFileFormat.h layout, third_party/tressfx) ---------------------------------------
// .tfx: header + float4 positions (+ optional strand UVs). .tfxbone: the layout TressFXAsset::LoadBoneData reads
// (int32 bone count, {int32 index, int32 nameLen, name}, int32 strand count, {int32 index, 4 x {int32 bone, float w}}).
// boneIndexOf maps a .tfxbone name to our skeleton index (-1 = unknown -> error). Positions are converted with
// `scale` (file units -> game units) and, when yUp, from Y-up to our Z-up (x, y, z) -> (x, -z, y).
struct TfxImport { float scale = 1; bool yUp = false; };
Group importTfx(std::span<const uint8_t> tfx, std::span<const uint8_t> tfxbone,
                const std::vector<std::string>& boneNames, const TfxImport& opt = {});
std::vector<uint8_t> exportTfx(const Group& g);
std::vector<uint8_t> exportTfxBone(const Group& g, const std::vector<std::string>& boneNames); // first 4 influences

// ---- strand utilities ------------------------------------------------------------------------------------------
float polylineLength(std::span<const glm::vec3> p);
// Resample to `n` points evenly spaced by arc length (first and last points kept).
std::vector<glm::vec3> resample(std::span<const glm::vec3> p, uint32_t n);
// Bind-pose follow strand `f` of guide `guide` (CPU reference of the follow pass; braid groups: hair::braidOffset): point k = guide point k +
// offset * (1 + followTipSpread * s) + followCurl * s * (a cos(phi + 6 pi s) + b sin(phi + 6 pi s)), s = k / (n - 1),
// a = offset direction, b = tangent x a, phi = 2 pi * offset.w.
void followStrand(const Group& g, uint32_t guide, uint32_t f, std::vector<glm::vec3>& out);
// Deterministic shuffle of a group's guides (with all per-guide arrays): LOD = prefix.
void shuffleForLod(Group& g, uint64_t seed);
// Number of guides a preset keeps in `g`.
uint32_t lodGuides(const Group& g, const Preset& p);

struct Stats { uint32_t guides = 0, strands = 0, vertices = 0; };
Stats stats(const Groom& g, const Preset* p = nullptr);  // nullptr = master (all guides, all follow strands)

// Small deterministic RNG (splitmix64), identical on every platform/library.
struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed) {}
    uint64_t next() { uint64_t z = (s += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
                      z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); }
    float uniform() { return float(next() >> 40) * (1.0f / 16777216.0f); }      // [0, 1)
    float range(float a, float b) { return a + (b - a) * uniform(); }
};

} // namespace ou::hair
