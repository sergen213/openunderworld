// Skeletons, animation clips (DRM section type 2), pose sampling and CPU skinning for TRU PC.
// Format notes and evidence: docs/formats/ANIMATION.md. Renderer-neutral.
#pragma once

#include "cdc/Cdc.hpp"
#include "scene/Assets.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace ou::anim {

// Anim time unit: 100 per 30 Hz frame (tru.exe feeds the anim graph timeMult * 100).
inline constexpr double kTimeUnitsPerSecond = 3000.0;

// One skeleton per dtp Model section (a DTPData section whose resource relocation at +0x64 names a
// render model). Bones = the model's segments followed by the render model's hair/cloth chain
// segments (attached rigidly; no simulation). Problems become warnings.
std::vector<scene::Skeleton> decodeSkeletons(const cdc::Drm& drm, std::vector<std::string>& warnings);

// Channel order inside a segment, as in tru.exe's per-segment component mask.
enum Channel : uint8_t { RotX, RotY, RotZ, ScaleX, ScaleY, ScaleZ, TransX, TransY, TransZ, kChannels };

struct Clip {
    uint32_t id = 0;            // animID = the type-2 section id
    uint16_t keyCount = 0;
    uint16_t timePerKey = 0;    // kTimeUnitsPerSecond units
    // tracks[segment][channel]: keyCount values, or empty = default (rot 0, scale 1, trans = bind pivot).
    // Rotations are axis-angle vectors (direction = axis, length = angle in radians).
    std::vector<std::array<std::vector<float>, kChannels>> tracks;
    // Header +0x18..+0x20 / +0x24..+0x2C: the clip's alignment translation and rotation, read by tru.exe 0x435D70 AnimClip_GetAlignPos /
    // 0x435E10 AnimClip_GetAlignRot for an attach's alignment target (0x741130 AnimTarget_SetAlignmentTarget -> 0x702D20 AnimTarget_AlignToPointLessClipOffset: target = markup point - R(rot) x pos) [O].
    std::array<float, 3> alignPos{}, alignRot{};
    double durationSeconds() const { return double(keyCount) * timePerKey / kTimeUnitsPerSecond; }
};

// Decodes a type-2 section payload. Throws cdc::FormatError on malformed or unsupported data.
Clip decodeClip(std::span<const uint8_t> sectionData);

// The object's animation list (Object DTP +0x54 animCount count, +0x58 animList entries {i16 animID, i16, u32, char* name}).
struct AnimEntry {
    uint32_t animId = 0;
    std::string name;
};
std::vector<AnimEntry> animList(const cdc::Drm& drm);
// The object's animation patterns (Object DTP +0x5C data count, +0x60 animPatterns records of 0x24 bytes; an anim reference of kind 1,
// tru.exe 0x444BA0 AnimComponent_PlayAnimRequest -> 0x4428A0 AnimLayer_PlayPattern): +0xC -> {u16 animation-list index, u8 weight} x +0x10, +0x14 u16 playback rate in
// 1/4096 (0x438C40 AnimComponent_SetLayerRate: channel +0x50 rate), +0x16 mode (1 once, 2 loop), +0x19 blend frames, +0x1A start frame, +0x1B nextBlend the
// next request's blend frames instead of its own (0xFF none; docs/formats/ANIMATION.md; Wine: after a fire_* pattern
// (+0x1B 5) the empty request 121 (blend 4) fades anim section 1 out at 1/5 per 30 Hz frame). `anims` holds the indices.
struct AnimPattern {
    std::vector<uint16_t> anims;
    float rate = 1;
    uint8_t mode = 1;
    uint8_t blend = 0, start = 0, nextBlend = 0xFF;
    bool mirror = false; // +0x20 bit 0x80: the clip plays reflected (0x4428A0 AnimLayer_PlayPattern -> controller +0xF4 0x200)
    uint8_t blendType = 0; // +0x17: the layer's blend type (0x4428A0 AnimLayer_PlayPattern -> layer +0xF9; layerBlendWeights)
    // +0x18: the crossfade window's motion mode, copied to every sub-layer channel's +0x64 windowMode (0x4428A0 AnimLayer_PlayPattern) and from there to
    // +0x60 incomingRootSpeed by 0x441FB0 AnimLayer_StartClip [O]; 0x43B870 AnimCrossfade_StepWindowMotion moves her through the window by it (Chart.hpp Request::window).
    uint8_t window = 1;
};
std::vector<AnimPattern> animPatterns(const cdc::Drm& drm);

struct LocalTransform {
    glm::vec3 rot{0.0f};        // axis-angle vector
    glm::vec3 scale{1.0f};
    glm::vec3 trans{0.0f};
};

// Bind pose: no rotation, translation = pivot.
std::vector<LocalTransform> bindPose(const scene::Skeleton& skeleton);
// Samples `clip` at `seconds` the way tru.exe does: value = lerp(key[k-1], key[k], frac) with
// k = floor(t / timePerKey); k-1 wraps to the last key when looping, else clamps to key 0.
std::vector<LocalTransform> sample(const Clip& clip, const scene::Skeleton& skeleton, double seconds, bool loop);

glm::mat3 rotationFromVector(glm::vec3 axisAngle);
// Model-space bone matrices: world[i] = world[parent] * T(trans) * R(rot) * S(scale).
std::vector<glm::mat4> worldMatrices(const scene::Skeleton& skeleton, std::span<const LocalTransform> local);
// Bind position of every bone (sum of pivots).
std::vector<glm::vec3> bindPositions(const scene::Skeleton& skeleton);
// Skin matrices: world[i] * T(-bindPosition[i]).
std::vector<glm::mat4> skinPalette(const scene::Skeleton& skeleton, std::span<const glm::mat4> world);
// Linear blend skinning of mesh.vertices (bind pose) into `out` (resized to match), then `world`; meshes without
// skin (or vertices without usable weights) only get `world`. Normals, tangents and binormals follow (normalised).
void skinVertices(const scene::MeshData& mesh, std::span<const glm::mat4> palette, std::vector<scene::Vertex>& out,
                  const glm::mat4& world = glm::mat4(1.0f));

// ---- blending (docs/formats/ANIMATION.md "Transitions") ------------------------------------------
// Rotation: quaternion slerp of the axis-angle vectors (shortest arc); scale and translation: lerp.
// w = 0 gives `a`, w = 1 gives `b`.
LocalTransform blend(const LocalTransform& a, const LocalTransform& b, float w);
void blendPoses(std::span<const LocalTransform> a, std::span<const LocalTransform> b, float w, std::span<LocalTransform> out);
// Phase sync for looping locomotion: the time in `to` at the same cycle fraction as `fromTime` in `from`.
double syncedStartTime(const Clip& from, double fromTime, const Clip& to);
// The anim layer's blend (tru.exe 0x4428A0 AnimLayer_PlayPattern copies the pattern's +0x17 to layer +0xF9; every tick 0x4385A0 AnimLayer_UpdateBlend -> 0x438520 AnimLayer_ComputeBlendWeights_438520
// -> 0x437BA0 AnimLayer_ComputeBlendWeights turns the layer's parameters +0x8C blendX (x) / +0x90 blendY (y) into one weight per sub-layer, +0x84[i], sub-layer i
// playing the pattern's i-th anim). Types >= 0x14 call the layer's weight callback +0xDC blendCallback: Lara's 0x7162C0 maps 21 / 22
// to 0x437BA0 AnimLayer_ComputeBlendWeights's 6 / 5, 23 to a 3 x 3 grid (0x6EAAA0 PlayerAnim_BlendWeights_Grid3x3: x, y in [-1, 1], the beam walk R192 / ng_walk R738) and 30 to a
// 3 x 2 x 2 box (0x7055F0 AnimBlend_Box3x2x2Weights, z = +0x94 blendZ); 24..29 and 31..35 are not ported (weights {1, 0..}) [U].
// Exact port of 0x437BA0 AnimLayer_ComputeBlendWeights [O]: 0 / 1 / other: {1, 0..}; 2, 8: {1-x, x}; 3: {(1-x)(1-y), x(1-y), y}; 4: bilinear
// {(1-x)(1-y), x(1-y), (1-x)y, xy}; 5: a 3 x 2 grid, x in [-1, 1] over the columns {-1, 0, +1}, y in [0, 1] over the
// rows; 6: {-x, 1+x, 0} for x < 0 else {0, 1-x, x}; 7: {1+x, -x, 0} for x < 0 else {1-x, 0, x}; 9: a diamond, |x|+|y|
// clamped to 1: {1-|x|-|y|, max(-x,0), max(x,0), max(-y,0), max(y,0)}; 10: a 3 x 3 grid (y doubled), 11: a 3 + 1
// strip. `count` = the sub-layers (the pattern's anims); slots beyond it are dropped, missing ones are 0.
std::vector<float> layerBlendWeights(uint8_t type, float x, float y, size_t count, float z = 0);
// Types whose sub-layer rates follow the weights (0x433360 AnimLayer_SyncSubLayerRates after 0x437BA0 AnimLayer_ComputeBlendWeights: types 2, 3, 4, 9): rate_i = keys_i /
// sum_j w_j keys_j, so every sub-layer runs one cycle in the weighted mean length. Others keep the rates 0x4428A0 AnimLayer_PlayPattern
// gave them (keys_i / keys_0, sub-layer 0 at 1) [O].
bool layerBlendSyncsRates(uint8_t type);
// Weighted pose of several poses: the incremental normalised blend (pose_k mixed in at w_k / (w_0 + .. + w_k));
// zero weights skipped; all zero gives poses[0] [I: tru.exe's accumulation 0x4361C0 Anim_AccumulateBlendedPose is not decoded beyond its weight
// argument +0xA4 crossfadeA4 x +0x84[i]; the weights of every type sum to 1].
std::vector<LocalTransform> blendPosesWeighted(std::span<const std::vector<LocalTransform>> poses, std::span<const float> weights);
// Sub-layer i's time when sub-layer 0 (clip `first`) stands at `t` seconds: the same cycle fraction (0x4428A0 AnimLayer_PlayPattern starts
// sub-layer i at t_0 / len_0 x len_i with rate keys_i / keys_0; equal per-key times keep them in phase) [O].
inline double partnerTime(const Clip& first, const Clip& partner, double t) {
    const double d0 = first.durationSeconds();
    return d0 > 0 ? t / d0 * partner.durationSeconds() : t;
}
// Left/right twin of every bone: the bone whose bind position is this one's reflected in X (within 1 unit), else
// itself [I: tru.exe's cdc::AnimMirrorNode (Mirror.dtp) table is not decoded; Lara's legs / arms mirror in X].
std::vector<uint32_t> mirrorBones(const scene::Skeleton& skeleton);
// The pose reflected in the model's X = 0 plane: bone i takes its twin's transform with X translation and the
// Y / Z rotation axes negated (as tru.exe mirrors a mirrored request's root motion, 0x441FB0 AnimLayer_StartClip: -x, -qy, -qz).
void mirrorPose(std::span<LocalTransform> pose, std::span<const uint32_t> twins);

// Crossfading player. Each play() fades the new clip in over `blendSeconds` (linear weight, as tru.exe's
// anim request: weight += 1/interpFrames per 30 Hz frame) on top of whatever was showing; older layers keep
// playing until a newer one reaches full weight. An additive layer (overlay clips, e.g. hit_light_*) adds its
// keyed segments' change from its own last key to the pose under it and never hides that pose.
class AnimController {
public:
    explicit AnimController(const scene::Skeleton& skeleton);
    // `clip` may be null (bind pose). `startTime` in seconds; looping clips may pass unbounded times.
    // `mixClip` / `mix`: the second clip of a blend-space request, weighted `mix` and phase-synced to `clip`.
    // `mirror`: the clip reflected left / right (anim request +0x20 flags bit 0x80, tru.exe 0x4428A0 AnimLayer_PlayPattern -> controller +0xF4 flags 0x200).
    void play(const Clip* clip, float blendSeconds, bool loop, float rate = 1, double startTime = 0, bool additive = false,
              const Clip* mixClip = nullptr, float mix = 0, bool mirror = false, std::vector<const Clip*> partners = {},
              std::vector<float> weights = {});
    void update(double dt);                // advances every layer and the fades
    void setTime(double seconds);          // newest layer's time (when the caller owns the clock)
    // The newest layer's blend weights (layerBlendWeights) without restarting it: the chart writes them every tick.
    void setWeights(std::vector<float> weights);
    std::vector<LocalTransform> pose() const;
    float weight() const;                  // newest layer's fade-in weight, 1 = no blend in progress
    size_t layers() const { return layers_.size(); }

    struct Layer {
        const Clip* clip;
        double time;
        float rate, fade, elapsed;
        bool loop, additive;
        const Clip* mixClip;
        float mix;
        bool mirror = false;
        // The anim layer blend (layerBlendWeights): `clip` is sub-layer 0, `partners` the pattern's further anims
        // (phase-synced, partnerTime), `weights` one per sub-layer. Empty: `clip` (with mixClip / mix) alone.
        std::vector<const Clip*> partners{};
        std::vector<float> weights{};
        float weight() const { return fade <= 0 ? 1.0f : std::min(1.0f, elapsed / fade); }
    };
    // Saves: the crossfade in progress (oldest first); setLayers replaces it.
    const std::vector<Layer>& layerStates() const { return layers_; }
    void setLayers(std::vector<Layer> layers) { layers_ = std::move(layers); }

private:
    std::vector<LocalTransform> sampleLayer(const Layer& l) const;
    const scene::Skeleton* skeleton_;
    std::vector<Layer> layers_; // oldest first
    mutable std::vector<uint32_t> twins_; // mirrorBones, built on first use
};

// ---- inverse kinematics and limb locks (docs/GAMEPLAY.md "Animation layers and IK") ----------------
// All of it works on a local pose and its model-space matrices (`world` = worldMatrices(skeleton, local)); both are
// kept in step. Pure functions of their inputs: the same pose and targets give the same result.
//
// Turns `bone` by `delta` (a rotation in model space about the bone's own origin); its subtree follows.
void rotateBoneModel(const scene::Skeleton& skeleton, std::span<LocalTransform> local, std::span<glm::mat4> world,
                     uint32_t bone, const glm::quat& delta);
// Moves `bone` (and its subtree) by `delta` in model space.
void translateBoneModel(const scene::Skeleton& skeleton, std::span<LocalTransform> local, std::span<glm::mat4> world,
                        uint32_t bone, glm::vec3 delta);
// Two-bone chain `end` <- its parent <- its grandparent (foot / shin / thigh, hand / forearm / upper arm): brings
// `end`'s origin to `target` (model space) by bending the middle joint in the plane it is bent in and swinging the
// upper bone; a target out of reach is met along its direction at full stretch (0.999 of the chain). `weight` moves
// only that fraction of the way. `end` keeps its model-space orientation. False (pose untouched) when `end` has no
// grandparent or the chain is degenerate.
bool solveTwoBone(const scene::Skeleton& skeleton, std::span<LocalTransform> local, std::span<glm::mat4> world,
                  uint32_t end, glm::vec3 target, float weight = 1.0f);

// ---- hair (render-model cloth chains, docs/formats/ANIMATION.md "Hair") ----------------------------
struct HairRig {
    struct Particle {
        uint32_t bone = 0;  // skeleton bone (116.. for Lara)
        int32_t pred = -1;  // strand predecessor particle (orientation reference), -1 for roots
        bool pinned = false; // segment flags bit 0: follows the animation rigidly
        uint8_t group = 0;   // chain group of the render model
    };
    struct Link { uint32_t a = 0, b = 0; float rest = 0; }; // particle indices, rest length (units)
    std::vector<Particle> particles;
    std::vector<Link> links;
};
// Particles and distance constraints of every chain group of the skeleton's render model.
HairRig decodeHair(const cdc::Drm& drm, const scene::Skeleton& skeleton);

struct HairCapsule { uint32_t boneA = 0, boneB = 0; glm::vec3 offsetB{0}; float radius = 0; glm::vec3 offsetA{0}; }; // offsetA / offsetB: in boneA's / boneB's frame
struct HairGroupParams {
    float gravity = 5.72443f * 900.0f; // units/s^2 (default: Lara's gravity, tru.exe 5.72443 per 30 Hz frame^2)
    float damping = 0.08f;             // velocity fraction lost per tick
    float stiffness = 0.04f;           // pull toward the animated (rigid) position per tick
};
struct HairParams {
    HairGroupParams defaults;
    std::vector<HairGroupParams> groups; // per chain group, overriding `defaults` where present
    float follow = 0.0f;               // fraction of the animated motion carried over without inertia
    int iterations = 4;
    std::vector<HairCapsule> body;     // radii are clamped so no bind-pose particle starts inside, unless !clampBody
    bool clampBody = true;             // false: radii as given (data-decoded shapes: tru.exe copies them verbatim, 0x459730)
    const HairGroupParams& group(size_t g) const { return g < groups.size() ? groups[g] : defaults; }
};

// Verlet chains in world space on the caller's fixed tick; deterministic for identical inputs.
class HairSim {
public:
    HairSim() = default;
    HairSim(const HairRig& rig, const scene::Skeleton& skeleton, HairParams params);
    bool empty() const { return rig_.particles.empty(); }
    // `bones`: animated model-space matrices (worldMatrices); `toWorld`: model -> world.
    void reset(std::span<const glm::mat4> bones, const glm::mat4& toWorld);
    void step(std::span<const glm::mat4> bones, const glm::mat4& toWorld, float dt);
    // Replaces the hair bones of `bones` (model space) with the simulated ones.
    void apply(std::span<glm::mat4> bones, const glm::mat4& toWorld) const;
    const std::vector<glm::vec3>& positions() const { return pos_; } // world space, per particle
    const HairParams& params() const { return p_; }
    // Saves: the particles' current, previous and animated positions; setState ignores a state of another size.
    std::vector<glm::vec3> state() const;
    void setState(const std::vector<glm::vec3>& s);

private:
    glm::vec3 capsulePoint(const HairCapsule& c, std::span<const glm::mat4> bones, const glm::mat4& toWorld, bool end) const;
    HairRig rig_;
    HairParams p_;
    std::vector<glm::vec3> bind_; // bind position per skeleton bone
    std::vector<glm::vec3> pos_, prev_, target_; // target_: last animated position per particle
    std::vector<int32_t> child_;  // per particle: first particle whose pred it is, -1 at strand tips
};

} // namespace ou::anim
