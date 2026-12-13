// In-engine cutscenes: the CINE stream inside pc-w\cinstream\<name>.mul (cdc::CinematicHandlerImpl,
// tru.exe 0x456580 CinematicHandlerImpl::ParseHeader header, 0x457100 CinematicHandlerImpl::DecodeFrames frames), its camera / actor channels and their playback.
// Format notes, evidence labels and the verification: docs/formats/CINEMATICS.md.
#pragma once

#include "cdc/Cdc.hpp"
#include "locale/Locale.hpp"
#include "scene/Assets.hpp"
#include "anim/Anim.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ou::cine {

inline constexpr double kFps = 30.0; // frames per second (the debug overlay prints frame / 30 as mm:ss)

// Concatenated payloads of the cinematic (type 1) packets of a MultiplexStream .mul.
std::vector<uint8_t> demux(std::span<const uint8_t> mul);

// ---- header (0x456580 CinematicHandlerImpl::ParseHeader) ---------------------------------------------------------------------------------
// Channels are numbered in header order; every channel holds one float per frame.
struct Marker {                    // area marker: 9 transform channels (scale xyz, rotation xyz, translation xyz)
    uint32_t unit = 0;             // stream unit id
    int32_t intro = 0;             // its intro unique id (object co_cinetest_marker)
    uint32_t channel = 0;
};
struct Light {                    // instance light entry, 6 u32 (0x454BD0 CinematicHandlerImpl::PoseInstance light loop at 0x4551B0)
    uint32_t bone = 0;            // instance bone it rides on: light matrix = bone matrix * Rx(180 deg)
    uint32_t type = 0;            // 0 directional, 1 point, 2 spot (-> render light types 2, 0, 1); survey: all spots
    uint32_t flag = 0, unk3 = 0, unk4 = 0; // [U] (0/1, 1/2, 512/1024/2048)
    uint32_t table = 0;           // light DTP template: globalaniminfo ObjectBase +0xC8 data -> +0x14 lightTemplates + 4 table (20 ids)
};
struct Instance {
    int32_t intro = -1;            // unit intro unique id; -1 = the player (Lara)
    int32_t alt = -1;              // header +4: when not -1 the exe binds another instance (0x4D12D0 UberObject_GetInstanceByIndex) [U]; -1 in all 53
    uint32_t bones = 0;
    uint32_t channel = 0;          // 3 instance channels, then 14 per bone (boneChannel)
    std::vector<glm::mat4> boneFix; // per bone, applied after the animated matrix (translation zeroed by the exe)
    std::vector<Light> lights;    // 10 channels each from lightChannel (LightPose)
    uint32_t lightChannel = 0;
    uint32_t vars = 0, varChannel = 0;     // script-visible float channels (0x9CDFA4 g_CineVarChannelCallback callback)
    // Optional tail: where the instance stands after the cinematic (0x455D90 CinematicHandler_PlaceInstancesAtTails restores it).
    std::optional<glm::vec3> endPos, endRot;
    uint32_t endUnit = 0;
    uint32_t boneChannel(uint32_t bone) const { return channel + 3 + 14 * bone; }
};
// Per-bone channels relative to boneChannel(): 0-8 transform, 9 flags (bit 0 parent-scale compensation,
// bit 1 parent = bone 0, bit 2 on bone 0: move the instance to the handler's unit, 0x5B3A20 INSTANCE_SetUnitRecursive), 10-13 the bone's
// skin-palette 4th row (Player::boneRows).
inline constexpr uint32_t kBoneFlags = 9;
struct Event {                     // rising edge of the channel sends `id` to the header's event target
    uint32_t id = 0, channel = 0;
};
struct Header {
    uint32_t version = 0;          // 9
    std::string unitName;          // as stored ("L3_main_bedroom")
    uint32_t unitId = 0;
    std::vector<Marker> markers;
    std::vector<Instance> instances;
    std::vector<uint32_t> cameras; // 16 channels each, see Camera
    uint32_t eventTarget = 0;
    std::vector<Event> events;
    uint32_t channels = 0;         // running total, as +0xCC
    size_t framesOffset = 0;       // first frame
};
// Throws cdc::FormatError on truncation, a bad magic or a header size mismatch.
Header parseHeader(std::span<const uint8_t> cine);

// ---- frames (0x457100 CinematicHandlerImpl::DecodeFrames) ---------------------------------------------------------------------------------
// Sequential decoder: {u32 size, i32 frame (-1 ends)}, per channel a run-length coded float, u32 subtitle
// length + bytes, padding to 16. Voice-line streams (0 channels) end at a frame boundary without -1.
class Decoder {
public:
    Decoder(std::span<const uint8_t> cine, const Header& h);
    // Decodes the next frame; false at the end. Throws cdc::FormatError on truncation / inconsistency.
    bool next();
    int frame() const { return frame_; }                       // last decoded frame, -1 before the first
    std::span<const float> values() const { return values_; }  // its channel values
    std::string_view subtitleBlob() const { return subtitle_; }
    size_t offset() const { return p_; }                       // bytes consumed
    bool terminated() const { return terminated_; }            // stopped at a -1 frame

private:
    struct Run { uint32_t left = 0; bool animated = false; };
    std::span<const uint8_t> b_;
    size_t p_ = 0;
    int frame_ = -1;
    bool terminated_ = false, done_ = false;
    std::vector<Run> runs_;
    std::vector<float> values_;
    std::string_view subtitle_;
};

// Whole-stream scan: frame count and every subtitle entry (all languages).
struct Summary {
    Header header;
    int frames = 0;
    std::vector<locale::CineSubtitle> subtitles;
    // After the -1 frame the muxer pads with more {12, -1, 0, 0} frames: true when that is all that follows.
    bool cleanEnd = false;
};
Summary scan(std::span<const uint8_t> cine);

// ---- playback ------------------------------------------------------------------------------------------
// Camera of the active camera (channel base c): c+0..8 transform, c+9 horizontal FOV (radians), c+10 flags
// (bit 0 cut, bit 2 active camera, bit 3 light-region probe, bit 6 depth of field), c+11..13 depth of field,
// c+14 time scale.
struct CameraPose {
    glm::vec3 position{0}, forward{0, 1, 0}, up{0, 0, 1};
    float horizontalFov = 1.0f; // radians
    bool cut = false;           // the current frame starts a new shot
    // c+10 bit 6: 0x4547D0 Cinematic_ApplyDofFilter hands globalaniminfo's cinematic filter (ObjectBase +0xC8 data -> +0x68 cinematicFilter) with depthOfField(c+11,
    // c+12, c+13) applied to the render device. Only 045_med_kraken, 110_tha_yachtexit and 150_man_pinned set it.
    bool dof = false;
    float focus = 0, fStop = 0, focalLength = 0; // c+11..13 (focus 60..4827, f-stop 1..14.8, focal 25..600)
    // tru.exe 0x455910 CinematicHandlerImpl::UpdateCamera: vertical FOV = 2 atan(tan(h / 2) / aspect).
    float verticalFov(float aspect) const;
};

// A light of an instance (10 channels from Instance::lightChannel + 10 i; 0x454BD0 CinematicHandlerImpl::PoseInstance at 0x4551B0). Flags and masks
// come from the frame floor(pos) value, the rest is interpolated.
struct LightPose {
    bool on = false;            // round(ch5) bit 0: the exe creates the scene light, else destroys it
    uint8_t type = 1;           // render light type (Light::type 0 -> 2 directional, 1 -> 0 point, 2 -> 1 spot)
    glm::mat4 matrix{1.0f};     // bone matrix * Rx(180 deg) (quaternion (1, 0, 0, 0)): position [3], spot axis [2]
    glm::vec3 colour{1.0f};     // ch0-2 (PCRenderLight 0x24)
    float intensity = 1;        // ch8 (PCRenderLight 0x20)
    float coneInner = 0, coneOuter = 0; // ch3, ch3 + ch9: SceneLight 0x54 -> PCRenderLight 0x34, full angles (radians)
    uint32_t mask = 0, shadowMask = 0;  // round(ch6) | 0x83000000 (SceneLight +0x14 receiverMask_14), round(ch7) | 0x83000000 (+0x18 shadowMask_18)
    bool shadowMaskOn = false;  // ch7 != 0: SceneLight 0x58 -> PCRenderLight +0xC5 lightFlags bit 2
    bool bit2 = false;          // round(ch5) bit 2: PCRenderLight 0x58 -> +0xC5 bit 0 [U]
};

// The scene light of a posed cinematic light, in place: `l` keeps the template's radius, falloff and flicker and takes the pose's type, colour x
// intensity, cone and mask; off = dark and far away (the slot stays reserved). Shadow light (the light-set slots 0-2, original::lightSet): 0x50A080
// PCRenderLight::CastsShadows = +0xC5 bit 2 AND the DTP's +0x144C (resource +0x1878, the DTP at +0x42C); the bit is set by the constructor
// (0x50B120) and by 0x50A3A0 SetCastsShadows, which the rig's SceneLight 0x58 calls with ch7 != 0. So a rig light is a shadow light only
// with ch7 set (220_mex_exit: 2 of 6), `templateShadow` being the template DTP's +0x144C.
void poseLight(scene::Light& l, bool templateShadow, const LightPose& p);

// tru.exe 0x4545C0 Cine_ComputeDepthOfField: the depth of field the cinematic camera writes into its filter resource (EFFECTS.md "Screen
// filters": ColorDOF blur +0x1300, range +0x1310 rangeNear / +0x1314 rangeFar, overlay alpha curve +0x1200 overlayAlphaCurve over that range).
struct DepthOfField {
    float blur = 0, near = 0, far = 0;
    std::array<uint8_t, 256> curve{};
};
DepthOfField depthOfField(float focus, float fStop, float focalLength);

// The frame clock: tru.exe runs the frame position off the stream's playback clock. `audioSeconds` = how far the
// mixer has played the cinematic's sound track (nullopt: no track, or it ended); between the mixer's updates the clock
// runs on by wall time, at most kSlack past the last audio position, and is pulled smoothly towards it (steady steps,
// not the mixer's chunks). Never runs backwards.
class Clock {
public:
    static constexpr double kSlack = 0.1;
    static constexpr double kSnap = 0.1, kPull = 0.25; // seconds: the gap that jumps / holds the clock, the pull time constant
    double update(double dt, std::optional<double> audioSeconds);
    double seconds() const { return t_; }

private:
    double t_ = 0, audio_ = -1, since_ = 0;
};

// Playback in the exe's way: the frame position runs at 30 per second; channel values are interpolated
// between frame floor(pos) and floor(pos) + 1 (rotations by quaternion slerp), except across a camera cut.
class Player {
public:
    explicit Player(std::vector<uint8_t> cine); // throws cdc::FormatError
    const Header& header() const { return header_; }
    // Advances to frame position `pos` (>= the last one). Returns false once the stream has ended.
    bool seek(double pos);
    // Back to frame 0 as constructed (the decoder is sequential: going backwards decodes again from the start).
    void restart();
    double position() const { return pos_; }
    int frame() const { return int(pos_ + 1e-6); }
    // The last decoded frame (handler +0x2C: the frame values interpolate towards), -1 before the first.
    int decodedFrame() const { return dec_.frame(); }
    // The cloth reset frame every track holds (+0x3C): armed by the last decoded frame with a cut ahead (0x457100), -1 before any.
    int clothResetFrame() const { return clothResetFrame_; }
    bool finished() const { return finished_; }
    // Scene origin: world = origin * cinematic space; the caller sets it from the area marker (originFromMarker).
    glm::mat4 origin{1.0f};
    // Interpolated values.
    float value(uint32_t channel) const;
    float raw(uint32_t channel) const { return cur_[channel]; } // current frame, not interpolated
    glm::quat rotation(uint32_t channel) const;   // 3 Euler channels, R = Rz * Ry * Rx
    glm::mat4 transform(uint32_t channel) const;  // 9 channels: T * R * S
    CameraPose camera() const;                    // in the world (origin applied)
    // Index into header().cameras of the camera camera() uses (0x455910 CinematicHandlerImpl::UpdateCamera: the first whose flags have bit 2,
    // read from the frame ahead, else camera 0); 0 without cameras.
    size_t activeCameraIndex() const;
    // World matrices of instance `inst`'s skeleton: animated bones as 0x454BD0 CinematicHandlerImpl::PoseInstance, the skeleton's remaining bones
    // rigidly on their parents. Use with anim::skinPalette.
    std::vector<glm::mat4> bones(const Instance& inst, const scene::Skeleton& skeleton) const;
    // Lights of `inst` posed on `bones` (as returned by bones()).
    std::vector<LightPose> lights(const Instance& inst, std::span<const glm::mat4> bones) const;
    // The cutscene light-probe colour: var channels 0-2 (interpolated) of the instances that have them, the light rig's in 50 of 53 streams, in
    // instance order (the last writer wins); 1 where no instance has the var. tru.exe 0x454BD0 PoseInstance hands each var to g_CineVarChannelCallback
    // 0x773190, which stores vars 0-2 at 0xFAE690; 0x773BF0 ColourRamp_Update copies that to 0xAD7CB0 while a cinematic plays and 0x52ABF0
    // Irradiance_ApplyRegionTintScaleOffset multiplies every sampled light probe by it (Wine 080_tha_yacht frame 450: 0.2730 0.2740 0.2721).
    glm::vec3 probeColour() const;
    // Per stream bone the 4th skin-palette row (channels 10-13, interpolated): 0x454BD0 CinematicHandlerImpl::PoseInstance passes them to 0x5B60F0 ModelInstance_SetBoneParamRows
    // (x wetness, y dirt as GAMEPLAY.md "Wetness"; Lara's face bones 22-30 animate z / w).
    std::vector<glm::vec4> boneRows(const Instance& inst) const;
    // Subtitle entries of the frames decoded by the last seek().
    const std::vector<locale::CineSubtitle>& newSubtitles() const { return subs_; }
    // origin = markerIntro * inverse(marker channel transform) (0x457100 CinematicHandlerImpl::DecodeFrames).
    glm::mat4 originFromMarker(const Marker& m, const glm::mat4& markerIntroWorld) const;

private:
    uint32_t activeCamera() const; // channel base of the camera camera() shows
    std::vector<uint8_t> bytes_;
    Header header_;
    Decoder dec_;
    std::vector<float> prev_, cur_;
    double pos_ = 0;
    float frac_ = 0;
    bool finished_ = false, fresh_ = true;
    bool hold_ = false; // +0xDC: hold the current frame (frac 0) until the next decode
    int clothResetFrame_ = -1;
    std::vector<locale::CineSubtitle> subs_;
};

// ---- binding --------------------------------------------------------------------------------------------
// Cinematic stream names of a unit: Level+0x70 renderSettings -> level data, +0x1DC cinematicCount count, +0x288 cinematicNames char* table (0x4A4D10 Cinematic_CreateUnitStream).
std::vector<std::string> unitCinematics(const cdc::Drm& unit);
// Script section id of native type "cinematic" (cinematic_object.drm, game/script/game/cinematic) [O]. A
// cinematic_object intro script holds one such member {u32 index into unitCinematics, u32 stream unit} [O].
inline constexpr uint32_t kCinematicType = 3521;
// Stream name played by the intro whose script section is `scriptId`, or empty.
std::string introCinematic(const cdc::Drm& unit, uint32_t scriptId);
// What an actor of object `object` (objectlist name) animating `bones` stream bones shows (0x454BD0 CinematicHandlerImpl::PoseInstance poses the
// instance's render model): the skinned meshes of its render model 0, or of the render model whose skeleton has exactly
// `bones` bones when model 0's has not, else every rigid mesh; an object without meshes keeps its skeletons (light
// rigs), as does an effect proxy (oflags formats::kObjectNoInstanceDraw: co_fx_*, no meshes). Throws when the object
// DRM is missing or broken. `panes` (not in tru.exe; the game passes it unless the Original water is chosen, as the Original preset does): co_yacht gets
// the window glass of its gameplay twin ms_uo_yacht.
scene::SceneData actorScene(const cdc::BigfileSet& bigfile, const std::string& object, uint32_t bones, bool panes = false);

// ---- actor chain cloth (docs/formats/CINEMATICS.md "Characters: every bone against tru.exe (Wine)") --------------------------------------------
// 0x5BA810 INSTANCE_InitFromObject gives an instance a chain cloth (0x45D0D0 ChainCloth_Construct) when its object base +0x94 is set; 0x45C820
// ChainCloth_UpdateAllInstances steps it every frame, cutscene actors included [O-runtime: amanda's tail bones leave parent * pivot by up to 79 units
// in 270_shp_escape]. The +0x94 data [O: 0x45CAE0 ChainCloth_SetMode, 0x459730 ChainClothGroup_BuildCollisionShapes]:
//   +0x00 u32 default mode; +0x04, +0x08 f32 near / far distance of the scheduler 0x45C850 (5000 / 20000); +0x0C modes, +0x10 count: {u32 count,
//         u32* parameter sets};
//   +0x14 parameter sets, +0x18 count, 0x34 bytes: f32 gravity (m/s^2), damping, u32 [2] velocity / [3] position iterations, [4] [U] (unread),
//         [5] substeps, f32 [6] wind scale (no wind here), [7] drive (pull to the animated pose), u32 [8] bone mode (0x45AB00), u32 group count,
//         u8* chain groups, u32 shape-list count, u32* shape lists;
//   +0x1C shape lists, +0x20 count: {u32 count, 0x14-byte shapes: u8 kind (0 sphere, 1 capsule, 2 / 3 planes), u8 +4 impulse (0 per particle,
//         1 per link), u8 +8 / u16 +0xA end A, u8 +0xC / u16 +0xE end B (reference kind 2 marker, else bone), f32 +0x10 radius}.
// The rest of the chain cloth is tru.exe's own solver, ported for the cutscene actors (src/cine/ChainCloth.cpp, docs/formats/CINEMATICS.md
// "Characters: tru.exe's chain cloth solver"). Per 60 Hz game frame (h = 0.5 frames of 30 Hz) [O: GAMELOOP_Process 0x5DFBE0]: the stream poses
// every bone rigidly (0x454BD0), 0x45D680 ChainCloth_Update builds targets and collision shapes and runs the substeps (0x4601C0 -> 0x45FAB0),
// 0x45AB00 ChainCloth_ApplyToBones writes the chain bones. Every frame: 0x4561C0 Cinematic_IntroduceActors sets instance +0x14 bit 0x200000 on
// the stream's actors, which 0x45D680 lets past the distance scheduler 0x45C850's +0x3C [O; Wine 270: Natla's +0x3C clear in 1 300 updates that ran].
class ChainCloth {
public:
    struct Influence { glm::vec3 offset{0}; float weight = 0; uint32_t bone = 0; }; // offset as stored: the pinned target is bone * -offset (0x458AF0)
    struct Particle {
        glm::vec3 pos{0}, vel{0}, target{0}; // world space; target: the drive's pull point (+0x20)
        float invMass = 0;                   // 0 pinned, else 1 / (1 - depth / (2 L)) (0x45D0D0)
        bool pinned = false;                 // segment flags == 1
        uint32_t bone = 0;
        uint16_t depth = 0;
        int32_t pred = -1;                   // the first linked particle one level up (0x45D0D0), -1 pinned
        glm::vec3 bind{0};                   // bind position (bone mode 0)
        std::vector<Influence> influences;   // pinned particles
        std::vector<glm::vec4> neighbours;   // bone mode 1: bind directions (xyz) of its links (w: link index), then their cross products
    };
    struct Link {
        uint32_t a = 0, b = 0;
        float rest = 0;
        // 0x45FAB0 constraint state, kept across substeps and frames (0x459660 clears it once): normal, bias, impulse bounds, 1 / (wa + wb), accumulated impulse
        glm::vec3 normal{0};
        float bias = 0, lower = 0, upper = 0, mass = 1, impulse = 0;
    };
    struct ShapeEnd { uint32_t bone = 0; glm::vec3 offset{0}; }; // a bone's origin, or an HInfo marker in its segment's frame
    struct Shape {
        uint8_t kind = 0;    // 0 sphere (end A), 1 capsule
        uint8_t impulse = 0; // 0 per particle (0x45ED20), 1 per link (0x45F600)
        ShapeEnd a, b;
        float radius = 0;
        glm::vec3 posA{0}, posB{0}, velA{0}, velB{0}; // this frame (0x458DB0)
    };
    struct Group {
        uint32_t attach = 0;  // segment the group's frame follows (bone modes 0 / 1, the frozen path)
        uint16_t strand = 0;  // L: depths 0 .. L - 1
        bool active = false;  // listed by the default mode's parameter sets
        int velocityIterations = 1, positionIterations = 1, substeps = 1, boneMode = 0; // set [2], [3], [5], [8]
        float gravity = 0, damping = 0, drive = 0; // per 30 Hz frame^2 (z), set [1], set [7]
        std::vector<Particle> particles;
        std::vector<uint16_t> order; // particles by depth, then index (0x457BA0)
        std::vector<Link> links;
        std::vector<Shape> shapes;
    };

    ChainCloth() = default;
    // `rigid`: per skeleton bone its parent and pivot (the drive's target and the reset pose: parent * pivot).
    ChainCloth(std::vector<Group> groups, std::vector<std::pair<int32_t, glm::vec3>> rigid);
    bool empty() const { return groups_.empty(); }
    const std::vector<Group>& groups() const { return groups_; }
    // One 60 Hz game frame on `bones` (the instance's world-space matrices as the stream posed them, rigid), `reset` as 0x454BD0 at a cut (the last
    // frame's matrices replaced by these, the groups back on the pose and settled 15 frames). Writes the chain bones.
    void frame(std::span<glm::mat4> bones, bool reset);
    // 0x45AB00 ChainCloth_ApplyToBones alone: the chain bones of `bones` from the particles as they are.
    void apply(std::span<glm::mat4> bones) const;

private:
    void update(std::span<const glm::mat4> cur, float h, int multiplier);
    std::vector<Group> groups_;
    std::vector<std::pair<int32_t, glm::vec3>> rigid_;
    std::vector<glm::mat4> prev_; // the instance's last-frame matrices (+0x94)
};
// The chain cloth of `object` on `skeleton` (its render model's, actorScene) in its default mode: its render model's chain groups, the mode's
// parameter sets per group (the others stay rigid), each group's shapes from its set's shape lists (0x459730: radii verbatim, ends on bones or
// HInfo markers); empty when +0x94 is null or no group is active.
ChainCloth actorCloth(const cdc::Drm& object, const scene::Skeleton& skeleton);
// One actor's tru.exe chain cloth on its world-space stream pose (Lara's hair too: her outfit's, ponytail mode 2 and front strands mode 1, as the
// exe runs it in cutscenes; play keeps game::laraHair). Reset as 0x454BD0 CinematicHandlerImpl::PoseInstance does: while the decoded frame is 1 and once per cut (Player::clothResetFrame), and when
// fresh (a restarted track).
struct ActorCloth {
    ChainCloth chain;
    double time = 0;
    bool fresh = true;
    int consumedReset = -1; // the cut frame this track's reset already ran for (the exe disarms +0x3C)
    // Replaces the chain bones of `bones` (world space, as the stream posed them) after `step` seconds of stream time: one game frame per 1/60 s
    // on this pose (none: the cloth as it is); no-op without cloth.
    void pose(std::span<glm::mat4> bones, double step, const Player& player);
};

} // namespace ou::cine
