// CPU reference of the GPU strand hair solver (hair_skin.comp, hair_sim.comp, hair_follow.comp, hair_sdf.comp).
// The math is the GPU's own text: RefSolver.cpp includes render/vk/shaders/hair_common.glsl. Unit tests and the hair
// self-test compare against it; the game never runs it. docs/hair/GPU_SIMULATION.md describes the step.
#pragma once
#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>
#include <glm/glm.hpp>

namespace ou::hair {
struct Groom;

namespace gpu {
using namespace glm;
using uint = unsigned;
#define OU_HAIR_TYPES_ONLY
#include "render/vk/shaders/hair_common.glsl"
#undef OU_HAIR_TYPES_ONLY
} // namespace gpu

// HairBraid hook: hair_common.glsl hairBraidOffset (the follow pass's plait offset from the guide; docs/hair/BRAID.md).
glm::vec3 braidOffset(glm::vec3 tangent, glm::vec3 side, glm::vec4 offset, float t01, glm::vec4 braid);

struct SimEnv {                       // world units, units/s
    glm::vec3 wind{0}, waterFlow{0};
    float wetness = 0, submersion = 0;
    float waterSurfaceZ = -1e30f;     // <= -1e29: unknown (submersion alone decides)
};

// The solver's fixed-step clock (RefSolver::plan; VkHair runs the same): each frame adds its seconds to an accumulator and
// takes floor(acc * rate) substeps of 1 / rate s, capped at rate / 30 + 1 (a longer spike drops the excess time); substep
// k gets the bone blend alpha of its end within the frame. A pending reset re-poses (alpha 1) and settles settleSteps
// substeps without consuming time. fraction() = accumulator / h, the render interpolation of hair_follow.comp.
struct SubstepClock {
    struct Substep { float alpha; bool reset; };
    int rate = 120, settleSteps = 30;
    float acc = 0;
    bool pendingReset = true;
    void plan(float frameDt, std::vector<Substep>& out);
    float fraction() const { return std::clamp(acc * float(rate), 0.0f, 1.0f); }
};

class RefSolver {
public:
    struct Options {
        int simRate = 120;            // Hz (60, 120, 240)
        float waterDrag = 6.0f;       // 1/s toward the water flow when submerged (air drag is per group: SimParams::drag)
        float maxSpeed = 4740.0f;     // units/s (15 m/s) velocity clamp
        float teleportDistance = 600.0f;
        float maxStretch = 0.02f;     // strain limit (fraction of rest length); >= 1e3 disables it
        int settleSteps = 30;         // substeps after a reset with the root held at the frame-end pose
        uint32_t follow = ~0u;        // active follow strands per guide (clamped to the groom's)
        bool sdf = false;             // collision=sdf: after each frame's substeps, the SDF of sdfProxy(groom) (VkHair)
        int sdfCells = 32;            // cells per axis (VkHair)
    };
    using Substep = SubstepClock::Substep;

    // Simulates groom.groups[group]. False when the group is unusable (pointsPerStrand not a power of two in 2..64,
    // sizes inconsistent).
    bool init(const Groom& groom, uint32_t group, const Options& options);
    void reset() { clock_.pendingReset = true; }   // next frame re-poses to the skinned bind shape and settles

    // One render frame: frameDt seconds since the last frame, `bones` = this frame's world-space skin palette
    // (toWorld * anim::skinPalette). Runs the substeps planned by plan() and the render-frame update.
    void step(float frameDt, std::span<const glm::mat4> bones, const SimEnv& env);

    // The pieces of step(), for the GPU parity harness (same order): setFrame, plan, substep per entry, finishFrame.
    void setFrame(std::span<const glm::mat4> bones, const SimEnv& env);
    std::span<const Substep> plan(float frameDt);
    void substep(const Substep& s);
    void collideSdf(); // Options::sdf, after a frame's last substep (hair_skin.comp mode 2 + hair_sdf.comp modes 1, 3)
    void finishFrame();

    std::span<const glm::vec4> positions() const { return pos_; }      // simulated guides, last substep (w inv mass)
    std::span<const glm::vec4> prevPositions() const { return prev_; } // Verlet history
    std::span<const glm::vec4> lastPositions() const { return last_; } // positions at the start of the last substep
    std::vector<glm::vec4> renderPositions(std::vector<glm::vec4>* tangents = nullptr) const; // hair_follow layout
    float renderFraction() const { return frac_; }
    float restLength(uint32_t strand, uint32_t i) const;                // bind length of segment (i, i+1)

    // GPU-facing data (uploaded as-is by VkHair and the parity harness).
    const gpu::HairSimUniforms& uniforms() const { return u_; }
    std::span<const glm::vec4> rest() const { return rest_; }
    std::span<const gpu::HairInfluence> influences() const { return infl_; }
    std::span<const gpu::HairStrandState> states() const { return state_; }
    std::span<const gpu::HairCollider> colliders() const { return colliders_; }
    std::span<const gpu::HairCapsule> capsules() const { return capsules_; }
    std::span<const glm::vec4> followOffsets() const { return follow_; }
    std::span<const glm::mat4> bones() const { return bones_; }         // previous frame then this frame
    std::span<const gpu::HairCollVertex> sdfMeshVertices() const { return proxyVerts_; } // Options::sdf: bind space
    std::span<const uint32_t> sdfMeshIndices() const { return proxyIdx_; }
    uint32_t guides() const { return guides_; }
    uint32_t pointsPerStrand() const { return pps_; }

private:
    void skinSubstep(float alpha, bool reset);
    void boneAt(uint32_t b, float alpha, glm::vec4& q, glm::vec3& t) const;
    void rootFrame(uint32_t s, float alpha, glm::vec4& q, glm::vec3& t) const;

    Options opt_{};
    uint32_t guides_ = 0, pps_ = 0, boneCount_ = 0;
    gpu::HairSimUniforms u_{};
    std::vector<glm::vec4> rest_, pos_, prev_, last_, follow_;
    std::vector<gpu::HairInfluence> infl_;
    std::vector<gpu::HairStrandState> state_;
    std::vector<gpu::HairCollider> colliders_;
    std::vector<gpu::HairCapsule> capsules_;
    std::vector<glm::mat4> bones_;
    std::vector<gpu::HairCollVertex> proxyVerts_;
    std::vector<uint32_t> proxyIdx_;
    std::vector<Substep> plan_;
    SubstepClock clock_;
    float frac_ = 0;
    bool haveFrame_ = false;
};

// CPU reference of hair_skin.comp mode 2 + hair_sdf.comp: SDF of a closed triangle mesh (already skinned, world space)
// inside its own padded bounds, and the hair collision against it.
struct RefSdf {
    glm::ivec3 dims{48, 48, 48};
    float padding = 4, margin = 1, friction = 0.3f;
    int band = 2;                         // cells beyond one around each triangle (TressFX: 1); deeper is "no data"
    glm::vec3 origin{0};
    float cellSize = 1;
    std::vector<float> cells;

    // parts: per vertex closed sub-mesh id (HairCollVertex::pos.w; each part's triangles contiguous), empty = one part.
    void build(std::span<const glm::vec3> vertices, std::span<const uint32_t> indices, std::span<const float> parts = {});
    float distance(glm::vec3 p) const;    // trilinear; kHairSdfInitial outside the grid
    // Pushes x out to the margin, friction on its previous position xp (hair_sdf.comp sdfPush); false when not in
    // contact or outside the grid.
    bool push(glm::vec3& x, glm::vec3& xp) const;
    // push, and xp moved along with x (a position fix: no velocity).
    bool collide(glm::vec3& x, glm::vec3& xp) const;
};

// The SDF's collision mesh (docs/hair/SDF_COLLISIONS.md "Lara's collision mesh in the game"): a closed low-poly capsule
// (sphere when p0 = p1) per groom collider that every group collides with, bind space, each end skinned rigidly to its
// bone. VkHair uploads it; RefSolver (Options::sdf) mirrors it.
void sdfProxy(const Groom& g, std::vector<gpu::HairCollVertex>& verts, std::vector<uint32_t>& idx);
} // namespace ou::hair
