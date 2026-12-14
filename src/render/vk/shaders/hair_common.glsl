//---------------------------------------------------------------------------------------
// Strand hair simulation: shared GPU data layout and math (GLSL + C++).
//---------------------------------------------------------------------------------------
//
// Copyright (c) 2019 Advanced Micro Devices, Inc. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.
//
// Provenance: GLSL port of helper functions from AMD TressFX 4.1 (third_party/tressfx, commit ba0bdacd)
// src/Shaders/TressFXSimulation.hlsl (MakeQuaternion, MultQuaternionAndVector, MultQuaternionAndQuaternion,
// NormalizeQuaternion, QuatFromTwoUnitVectors, ApplyDistanceConstraint, Integrate, CapsuleCollision) and
// src/Shaders/TressFXSDFCollision.hlsl (DistancePointToEdge as a closest point, SignedDistancePointToTriangle,
// LinearInterpolate, BilinearInterpolate, TrilinearInterpolate).
// Modified for OpenUnderworld: one source for GLSL and the C++ reference solver (src/hair/RefSolver.cpp includes this
// file: every formula the GPU uses is the same text on the CPU); world space Z up, units of 1/316.056 m; inverse-mass
// weighted distance constraint; frame-rate independent stiffness; capsule response with margin and friction; NaN guard
// and the corrected velocity clamp.
// OpenUnderworld implementation of the two-threshold Velocity Shock Propagation, GPU SDF bounds, water drag / buoyancy
// and wetness response (described in AMD TressFX 5.0 docs / project spec §14-§19); no AMD/UE 5.0 code.
// See docs/hair/GPU_SIMULATION.md, SDF_COLLISIONS.md, UNDERWATER_SIMULATION.md.
//
// Descriptor set 0 (every hair compute shader; each declares only the bindings it uses):
//   0  UBO   HairSimUniforms            per group, per frame (std140, vec4-only: identical in std430 and C++)
//   1  SSBO  mat4 bones[2 * boneCount]   world-space skin palette: [0, n) previous frame, [n, 2n) this frame
//   2  SSBO  vec4 rest[]                 guide bind positions (model space), w = inverse mass (0 = pinned)
//   3  SSBO  HairInfluence infl[]        per guide strand: 16 bone indices + weights
//   4  SSBO  vec4 pos[]                  simulated guide positions (world), last substep
//   5  SSBO  vec4 prevPos[]              simulated guide positions, the substep before
//   6  SSBO  HairStrandState state[]     per guide: root frames (previous substep, this substep, render), VSP data
//   7  SSBO  HairCollider colliders[]    capsules / spheres in bind model space (already filtered by groupMask)
//   8  SSBO  HairCapsule capsules[]      the colliders skinned to the current substep
//   9  SSBO  vec4 followOffsets[]        guide g follow f at [g * followPerGuide + f]; xyz root offset (root frame)
//  10  SSBO  vec4 renderPos[]            guides + follows for drawing: strand (j * guides + g) * pps + i, j 0 = guide (follow-major)
//  11  SSBO  vec4 renderTangent[]        same layout
//  12  SSBO  uint sdf[]                  SDF cells (float bits)
//  13  SSBO  uint sdfBounds[8]           ordered-uint AABB of the skinned collision mesh: min xyz, -, max xyz, -
//  14  SSBO  HairCollVertex collRest[]   collision mesh bind vertices (+4 influences)
//  15  SSBO  vec4 collSkinned[]          collision mesh skinned (world)
//  16  SSBO  uint collIndices[]          collision mesh triangles
//  17  SSBO  vec4 lastPos[]              guide positions at the start of the last substep (true history for drawing;
//                                        prevPos is the Verlet history, rewritten by VSP, contacts and the clamp)
// Push constants: HairPush (16 bytes).
//---------------------------------------------------------------------------------------
// Two guarded parts: types + constants (C++: may be included from headers, OU_HAIR_TYPES_ONLY) and functions (C++:
// included once, by src/hair/RefSolver.cpp).
#ifndef OU_HAIR_COMMON_TYPES
#define OU_HAIR_COMMON_TYPES

#ifdef __cplusplus
#define HAIR_IN(T) const T&
#define HAIR_INOUT(T) T&
#define HAIR_OUT(T) T&
#else
#define HAIR_IN(T) in T
#define HAIR_INOUT(T) inout T
#define HAIR_OUT(T) out T
#endif

// ---- layout (C++ glm and GLSL std140/std430 agree: vec4/ivec4/uvec4/mat4 members only) ----
struct HairSimUniforms {
    vec4 shape0;  // damping, localStiffness, globalStiffness, globalRange      (stiffness/damping per 1/60 s)
    vec4 shape1;  // lengthStiffness, gravity (units/s^2, along -Z), vspCoeff (per 1/60 s), vspAccelThreshold (units/s^2)
    vec4 shape2;  // friction, water drag (1/s), buoyancy (fraction of gravity cancelled), h (substep, s)
    vec4 shape3;  // windScale, wetScale, collisionMargin (units), maxSpeed (units/s)
    ivec4 counts0; // localIterations, lengthIterations, pointsPerStrand, guideCount
    ivec4 counts1; // boneCount, colliderCount, followPerGuide (active), collVertexCount
    vec4 wind;    // xyz wind (world units/s), w wetness 0..1
    vec4 water;   // xyz water flow (world units/s), w submersion 0..1 (head under water)
    vec4 env;     // waterSurfaceZ (<= -1e29: unknown), followTipSpread, airDrag (1/s), teleportDistance (units)
    ivec4 sdfDims; // cells x, y, z, collision triangle count
    vec4 sdfParams; // bounds padding (units), collision margin vs SDF (units), narrow band (cells beyond 1), -
    ivec4 counts2; // followStride (the groom's followPerGuide; followOffsets stride), front locks, -, -
    vec4 limits;  // maxStretch, plait cycles (0 for loose fibres), curl amplitude or plait width, tie fraction
};

struct HairInfluence {
    uvec4 bone[4];   // 16 bone indices
    vec4 weight[4];  // 16 weights (unused slots 0; first ones sum to 1)
};

struct HairStrandState {
    vec4 qPrev;   // root frame (rotation quaternion, translation) at the previous substep
    vec4 tPrev;
    vec4 qCur;    // root frame at the current substep
    vec4 tCur;    // w: rigid-frame acceleration (units/s^2), max at vertex 1 and the bind tip
    vec4 qRender; // root frame at render time (frame end, alpha 1)
    vec4 tRender;
    vec4 rootVel; // xyz vertex-1 velocity (units/s), w: 1 = reset at this substep, 2 = never simulated
    vec4 pinLag; // xyz inertial displacement from the pin's change of velocity this step
};

struct HairCollider {
    vec4 p0;     // xyz bind model space, w radius
    vec4 p1;     // xyz bind model space (sphere: unused)
    ivec4 info;  // kind (0 sphere, 1 capsule), bone, bone1 (-1 = bone), -
};

struct HairCapsule {
    vec4 a;      // xyz world, w radius
    vec4 b;      // xyz world (sphere: = a)
};

struct HairCollVertex {
    vec4 pos;    // bind model space
    uvec4 bone;
    vec4 weight;
};

struct HairPush {
    uint mode;   // shader specific (see each .comp)
    uint flags;  // bit 0: reset (re-pose to the skinned bind shape)
    float alpha; // fraction of the frame at this substep's end (bones: previous -> this frame)
    float frac;  // render interpolation fraction (accumulator / h)
};

// ---- constants (mirrored by RefSolver through this file) ----
const float kHairWaterBand = 6.0f;          // units: half width of the air/water transition at the surface
const float kHairAxialDrag = 0.25f;         // drag along the strand relative to across it
const float kHairWetDamping = 0.12f;        // extra damping (per 1/60 s) at full wetness
const float kHairWetVolume = 0.35f;         // follow strands pulled toward the guide at full wetness
const float kHairWetClump = 0.45f;          // extra tip clumping at full wetness
const float kHairLocalMax = 0.95f;          // local stiffness clamp (TressFX: 1.0 is unstable)
const float kHairLocalCorrMax = 0.5f;       // local shape correction clamp, fraction of the segment
const float kHairVspRamp = 2.0f;            // VSP second threshold = kHairVspRamp * vspAccelThreshold
const float kHairSdfInitial = 1e10f;        // TressFX INITIAL_DISTANCE
const uint kHairGroupSize = 64u;            // workgroup: 64 / pointsPerStrand strands, strand-contiguous threads
#endif

#if !defined(OU_HAIR_TYPES_ONLY) && !defined(OU_HAIR_COMMON_FUNCS)
#define OU_HAIR_COMMON_FUNCS

// ---- quaternions (vec4: xyz vector part, w scalar) ----
vec4 hairQuatMul(vec4 qA, vec4 qB)
{
    vec4 q;
    q.w = qA.w * qB.w - qA.x * qB.x - qA.y * qB.y - qA.z * qB.z;
    q.x = qA.w * qB.x + qA.x * qB.w + qA.y * qB.z - qA.z * qB.y;
    q.y = qA.w * qB.y + qA.y * qB.w + qA.z * qB.x - qA.x * qB.z;
    q.z = qA.w * qB.z + qA.z * qB.w + qA.x * qB.y - qA.y * qB.x;
    return q;
}

vec3 hairQuatRotate(vec4 q, vec3 v)
{
    vec3 qvec = vec3(q.x, q.y, q.z);
    vec3 uv = cross(qvec, v);
    vec3 uuv = cross(qvec, uv);
    uv *= (2.0f * q.w);
    uuv *= 2.0f;
    return v + uv + uuv;
}

vec4 hairQuatConj(vec4 q) { return vec4(-q.x, -q.y, -q.z, q.w); } // inverse of a unit quaternion

vec4 hairQuatNormalize(vec4 q)
{
    float n = dot(q, q);
    if (n < 1e-10f) return vec4(0.0f, 0.0f, 0.0f, 1.0f);
    return q * (1.0f / sqrt(n));
}

// Rotation part of a rigid column-major matrix (TressFX MakeQuaternion; GLSL/glm m[column][row]).
vec4 hairQuatFromMat(mat4 m)
{
    vec4 q;
    float trace = m[0][0] + m[1][1] + m[2][2];
    if (trace > 0.0f) {
        float r = sqrt(trace + 1.0f);
        q.w = 0.5f * r;
        r = 0.5f / r;
        q.x = (m[1][2] - m[2][1]) * r;
        q.y = (m[2][0] - m[0][2]) * r;
        q.z = (m[0][1] - m[1][0]) * r;
    } else {
        int i = 0, j = 1, k = 2;
        if (m[1][1] > m[0][0]) { i = 1; j = 2; k = 0; }
        if (m[2][2] > m[i][i]) { i = 2; j = 0; k = 1; }
        float r = sqrt(m[i][i] - m[j][j] - m[k][k] + 1.0f);
        float qq[3];
        qq[i] = 0.5f * r;
        r = 0.5f / r;
        q.w = (m[j][k] - m[k][j]) * r;
        qq[j] = (m[j][i] + m[i][j]) * r;
        qq[k] = (m[k][i] + m[i][k]) * r;
        q.x = qq[0]; q.y = qq[1]; q.z = qq[2];
    }
    return hairQuatNormalize(q);
}

// Quaternion rotating unit vector u onto unit vector v (TressFX QuatFromTwoUnitVectors).
vec4 hairQuatFromTwoUnitVectors(vec3 u, vec3 v)
{
    float r = 1.0f + dot(u, v);
    vec3 n;
    if (r < 1e-7f) {
        r = 0.0f;
        n = abs(u.x) > abs(u.z) ? vec3(-u.y, u.x, 0.0f) : vec3(0.0f, -u.z, u.y);
    } else {
        n = cross(u, v);
    }
    return hairQuatNormalize(vec4(n.x, n.y, n.z, r));
}

vec3 hairSafeNormalize(vec3 v, vec3 fallback)
{
    float l = length(v);
    return l > 1e-6f ? v / l : fallback;
}

bool hairFinite(vec3 v) { return abs(v.x) < 3e38f && abs(v.y) < 3e38f && abs(v.z) < 3e38f; } // false for NaN / inf

// ---- skinning: bone frame at a fraction of the frame, blended into one rigid root frame ----
// Normalized dual-quaternion blend. A skin matrix's translation includes the rotated inverse bind offset:
// lerping it independently swings even a stationary head about the model origin between poses. Blend relative
// to t0 to keep the large world offset out of the dual part, and use the original transforms at the endpoints.
void hairBoneAt(mat4 mPrev, mat4 mCur, float alpha, HAIR_OUT(vec4) q, HAIR_OUT(vec3) t)
{
    vec3 t0 = vec3(mPrev[3]), t1 = vec3(mCur[3]);
    if (alpha == 1.0f) { q = hairQuatFromMat(mCur); t = t1; return; }
    vec4 q0 = hairQuatFromMat(mPrev);
    if (alpha == 0.0f) { q = q0; t = t0; return; }
    vec4 q1 = hairQuatFromMat(mCur);
    if (dot(q0, q1) < 0.0f) q1 = -q1;
    vec4 real = mix(q0, q1, alpha);
    float norm2 = dot(real, real); // >= 0.5 on the shortest arc
    q = real / sqrt(norm2);
    vec4 dual2 = hairQuatMul(vec4(t1 - t0, 0.0f), q1);
    t = t0 + (alpha / norm2) * vec3(hairQuatMul(dual2, hairQuatConj(real)));
}

// The field and the capsule pass must see the same pose, even with time left in the substep accumulator.
vec3 hairProxyPoint(mat4 mPrev, mat4 mCur, vec3 p, float alpha)
{
    if (alpha == 1.0f) return vec3(mCur * vec4(p, 1.0f));
    vec4 q;
    vec3 t;
    hairBoneAt(mPrev, mCur, alpha, q, t);
    return hairQuatRotate(q, p) + t;
}

// Accumulates one influence: rotation sum (sign-aligned to the first) and the influence's image of the root point.
void hairAccumInfluence(HAIR_INOUT(vec4) qSum, HAIR_INOUT(vec3) pSum, vec4 q, vec3 t, float w, vec3 root)
{
    if (dot(qSum, q) < 0.0f) q = -q;
    qSum += w * q;
    pSum += w * (hairQuatRotate(q, root) + t);
}

// Rigid root frame from the accumulated influences: exact at the root point, blended rotation elsewhere.
void hairFinishInfluence(vec4 qSum, vec3 pSum, vec3 root, HAIR_OUT(vec4) q, HAIR_OUT(vec3) t)
{
    q = hairQuatNormalize(qSum);
    t = pSum - hairQuatRotate(q, root);
}

// ---- simulation ----
// Per-substep fraction from a per-1/60 s fraction: the same response per second at 60, 120 or 240 Hz.
float hairStepFraction(float per60, float h)
{
    return 1.0f - pow(1.0f - clamp(per60, 0.0f, 1.0f), h * 60.0f);
}

// 0 above the water, 1 fully under (blended across +-kHairWaterBand units around the surface), times submersion.
float hairSubmersion(float z, HAIR_IN(HairSimUniforms) u)
{
    if (u.env.x <= -1e29f) return u.water.w;
    return u.water.w * clamp((u.env.x + kHairWaterBand - z) / (2.0f * kHairWaterBand), 0.0f, 1.0f);
}

// Verlet step (TressFX Integrate, gravity along -Z) plus drag toward the medium's velocity (wind in air, the water
// flow under water) and buoyancy, blended by submersion. Wetness adds damping.
vec3 hairIntegrate(vec3 x, vec3 xp, vec3 tangent, float sub, HAIR_IN(HairSimUniforms) u)
{
    float h = u.shape2.w;
    float damping = u.shape0.x + kHairWetDamping * u.wind.w * u.shape3.y;
    float decay = 1.0f - hairStepFraction(damping, h); // TressFX: velocity x (1 - damping) per 1/60 s step
    float g = u.shape1.y * (1.0f - u.shape2.z * sub);
    vec3 vel = (x - xp) / h;
    vec3 flow = mix(vec3(u.wind) * u.shape3.x, vec3(u.water), sub);
    float k = mix(u.env.z, u.shape2.y, sub);
    vec3 rel = flow - vel;
    rel -= (1.0f - kHairAxialDrag) * dot(rel, tangent) * tangent;
    vec3 dv = (1.0f - exp(-k * h)) * rel; // exact exponential decay toward the medium: stable for any k * h
    return x + decay * (x - xp) + vec3(0.0f, 0.0f, -g) * (h * h) + dv * h;
}

// A fast turn can pivot on the pin itself. Measure the same frame's acceleration at the end of the bind
// strand too, using only the rotated lever arm (no second differencing of large world-space tip positions).
float hairFrameAcceleration(HAIR_IN(HairStrandState) s, vec4 q, vec3 velocity, vec3 arm, float h)
{
    vec3 dv = velocity - vec3(s.rootVel);
    vec3 cur = hairQuatRotate(s.qCur, arm);
    vec3 dvTip = dv + ((hairQuatRotate(q, arm) - cur) - (cur - hairQuatRotate(s.qPrev, arm))) / h;
    float accel = sqrt(max(dot(dv, dv), dot(dvTip, dvTip))) / h;
    // The authored threshold measures a 1/60 s shock. At higher sim rates, a low-rate palette
    // concentrates its entire velocity change at one substep boundary. Filter over that same time
    // scale so a smooth turn doesn't repeatedly switch into rigid carry at low render rates.
    return mix(s.tCur.w, accel, 1.0f - exp(-60.0f * h));
}

// Two-threshold Velocity Shock Propagation coefficient: the authored fraction below the threshold, ramping to 1 (the
// strand moves rigidly with its root) between threshold and kHairVspRamp * threshold. Not converted per substep: each
// substep carries the strand by c of that substep's root motion, i.e. c of the root's motion per second at any rate.
float hairVspCoeff(float accel, HAIR_IN(HairSimUniforms) u)
{
    float c = clamp(u.shape1.z, 0.0f, 1.0f);
    float t0 = u.shape1.w;
    if (t0 <= 0.0f) return accel > 0.0f ? 1.0f : c;
    return mix(c, 1.0f, smoothstep(t0, kHairVspRamp * t0, accel));
}

bool hairUsesPinLag(HAIR_IN(HairSimUniforms) u) { return u.limits.y > 0.0f || u.counts2.y != 0; }

// In the translating frame of the pin, the loose end experiences -a_pin. Bound the
// acceleration (about 4 g) so a single animation discontinuity cannot launch the tip.
vec4 hairPinLag(vec3 previousVelocity, vec3 velocity, float h)
{
    vec3 dv = previousVelocity - velocity;
    float limit = 12000.0f * h;
    return vec4(dv * (0.75f * h * limit / max(limit, length(dv))), 0.0f);
}

// Carry both Verlet samples into the new root frame BEFORE pulling toward the current bind pose.
// Pulling first applied the root displacement twice to stiff locks and left the excess as velocity.
vec3 hairAdvance(vec3 x, HAIR_INOUT(vec3) xp, HAIR_OUT(vec3) carried, vec3 tangent, vec3 target, uint vi,
                 HAIR_IN(HairStrandState) s, HAIR_IN(HairSimUniforms) u)
{
    vec3 xn = hairIntegrate(x, xp, tangent, hairSubmersion(x.z, u), u);
    vec4 qD = hairQuatMul(s.qCur, hairQuatConj(s.qPrev));
    float c = hairVspCoeff(s.tCur.w, u);
    carried = hairQuatRotate(qD, x - vec3(s.tPrev)) + vec3(s.tCur);
    vec3 shift = vec3(0.0f);
    if (hairUsesPinLag(u)) {
        // Transport both samples with the pin, but let the loose ends lag a turn.
        // Only the new sample gets the acceleration impulse; uniform travel adds none.
        float loose = smoothstep(0.10f, 0.80f, float(vi) / float(u.counts0.z - 1));
        shift = vec3(s.rootVel) * u.shape2.w;
        c *= 1.0f - 0.65f * loose;
        xn += loose * vec3(s.pinLag);
    }
    xn = mix(xn + shift, hairQuatRotate(qD, xn - vec3(s.tPrev)) + vec3(s.tCur), c);
    xp = mix(x + shift, carried, c);
    float range = u.shape0.w * float(u.counts0.z);
    if (float(vi) < range) xn += hairStepFraction(u.shape0.z, u.shape2.w) * (target - xn);
    else if (u.counts2.y != 0) {
        // A soft return keeps loose fringe out of the eyes without fixing its
        // tips to the head. Ease from the root stiffness into the free section.
        float weight = smoothstep(range, float(u.counts0.z - 1), float(vi));
        xn += hairStepFraction(u.shape0.z * (1.0f - 0.75f * weight), u.shape2.w) * (target - xn);
    }
    return xn;
}

// Per-iteration local shape stiffness: the iterations of one substep together remove the per-substep fraction of
// localStiffness (per 1/60 s, clamped to kHairLocalMax); halved because each correction moves both points.
float hairLocalStiffness(float per60, int iterations, float h)
{
    float total = hairStepFraction(min(per60, kHairLocalMax), h);
    return 0.5f * (1.0f - pow(1.0f - total, 1.0f / float(max(iterations, 1))));
}

// Strain limit, root to tip (follow-the-leader: Mueller, Kim, Chentanez 2012, "Fast Simulation of Inextensible Hair
// and Fur"): a segment longer than (1 + maxStretch) * rest moves its tip-side point back along the segment. The
// even/odd length iterations converge slowly on long strands under gravity; this bounds what they leave.
void hairStrainLimit(vec4 parent, HAIR_INOUT(vec4) child, float restLen, float maxStretch)
{
    if (child.w <= 0.0f) return;
    vec3 d = vec3(child) - vec3(parent);
    float l = length(d);
    float lmax = restLen * (1.0f + maxStretch);
    if (l > lmax) child = vec4(vec3(parent) + d * (lmax / l), child.w);
}

// TressFX ApplyDistanceConstraint, weighted by inverse mass (w) instead of movable flags.
void hairDistanceConstraint(HAIR_INOUT(vec4) pos0, HAIR_INOUT(vec4) pos1, float targetDistance, float stiffness)
{
    float wsum = pos0.w + pos1.w;
    if (wsum <= 0.0f) return;
    vec3 delta = vec3(pos1) - vec3(pos0);
    float distance = max(length(delta), 1e-7f);
    float stretching = 1.0f - targetDistance / distance;
    delta = (stretching * stiffness / wsum) * delta;
    pos0 += vec4(pos0.w * delta, 0.0f);
    pos1 -= vec4(pos1.w * delta, 0.0f);
}

// TressFX LocalShapeConstraints inner step: the bind direction of segment (i, i+1), turned by the rotation that maps
// the bind segment (i-1, i) onto the current one, is where i+1 should be. Returns the correction split between i
// (subtract) and i+1 (add); clamped so one iteration never moves a point more than kHairLocalCorrMax of a segment.
vec3 hairLocalShapeDelta(vec3 pm1, vec3 p, vec3 pp1, vec3 bindPrev, vec3 bindNext, float stiffness)
{
    vec4 rotGlobal = hairQuatFromTwoUnitVectors(hairSafeNormalize(bindPrev, vec3(0.0f, 0.0f, -1.0f)),
                                                hairSafeNormalize(p - pm1, vec3(0.0f, 0.0f, -1.0f)));
    vec3 target = hairQuatRotate(rotGlobal, bindNext) + p;
    vec3 del = stiffness * (target - pp1);
    float maxLen = kHairLocalCorrMax * length(bindNext);
    float l = length(del);
    return l > maxLen ? del * (maxLen / l) : del;
}

// Contact response shared by capsules and the SDF: push x out to the margin, then apply Coulomb friction
// to the history: the tangential motion of this substep shrinks by at most friction * depth. Continuous in
// depth (no velocity jump when a contact starts), so GPU and CPU stay together through grazing contacts.
void hairContact(HAIR_INOUT(vec3) x, HAIR_INOUT(vec3) xp, vec3 n, float depth, float friction)
{
    x += n * depth;
    vec3 v = x - xp;
    vec3 vt = v - dot(v, n) * n;
    float lt = length(vt);
    if (lt > 1e-9f) xp += vt * (min(friction * depth, lt) / lt);
}

// Capsule (sphere when a == b) with radius a.w plus margin. TressFX CapsuleCollision, rewritten for one radius,
// a margin and the shared friction response. Returns true on contact.
bool hairCollideCapsule(HAIR_INOUT(vec3) x, HAIR_INOUT(vec3) xp, HAIR_IN(HairCapsule) c, float margin, float friction)
{
    vec3 a = vec3(c.a), b = vec3(c.b);
    vec3 seg = b - a;
    float len2 = dot(seg, seg);
    float s = len2 > 1e-8f ? clamp(dot(x - a, seg) / len2, 0.0f, 1.0f) : 0.0f;
    vec3 closest = a + s * seg;
    vec3 d = x - closest;
    float r = c.a.w + margin;
    float dist2 = dot(d, d);
    if (dist2 >= r * r) return false;
    float dist = sqrt(dist2);
    vec3 n = dist > 1e-6f ? d / dist : hairSafeNormalize(x - xp, vec3(0.0f, 0.0f, 1.0f));
    // Absorb inward motion, but don't turn a moving collider's remaining depenetration into a launch.
    float depth = r - dist;
    float inward = max(0.0f, dot(xp - x, n));
    hairContact(x, xp, n, depth, friction);
    xp += n * max(0.0f, depth - inward);
    return true;
}

// The last capsule push must not undo the strain limit. Where the contact plane cuts the reach sphere,
// slide the child to their intersection. A pin buried deeper than one segment cannot reach the surface;
// advance toward it by at most one segment. Move history too: the reach correction is not an impulse.
void hairBoundedContact(vec3 parent, HAIR_INOUT(vec3) x, HAIR_INOUT(vec3) xp, HAIR_IN(HairCapsule) c,
                        float margin, float friction, float reach)
{
    vec3 start = x;
    if (!hairCollideCapsule(x, xp, c, margin, friction)) return;
    vec3 d = x - parent;
    float d2 = dot(d, d);
    if (d2 <= reach * reach) return;
    vec3 n = hairSafeNormalize(x - start, d / sqrt(d2));
    float height = dot(d, n);
    vec3 limited;
    if (height <= 0.0f) {
        limited = parent + d * (reach / sqrt(d2));
    } else {
        vec3 tangent = d - height * n;
        float radius2 = max(0.0f, reach * reach - height * height);
        limited = parent + min(height, reach) * n + tangent * sqrt(radius2 / max(dot(tangent, tangent), 1e-12f));
    }
    xp += limited - x;
    x = limited;
}

// Last step of a substep: non-finite points re-pose to their skinned bind position at rest; motion faster than
// maxSpeed is clamped by rewriting history. (TressFX scaled by clamp^2 / |d|^2, i.e. to clamp^2 / |d|; fixed.)
void hairFinalize(HAIR_INOUT(vec3) x, HAIR_INOUT(vec3) xp, vec3 target, float maxStep)
{
    if (!hairFinite(x) || !hairFinite(xp)) { x = target; xp = target; return; }
    vec3 d = x - xp;
    float l2 = dot(d, d);
    if (l2 > maxStep * maxStep) xp = x - d * (maxStep / sqrt(l2));
}

// Follow strand point: the guide's render point plus the root offset (already in the root frame's world orientation)
// widened toward the tip, narrowed and clumped by wetness.
vec3 hairFollowOffset(vec3 tangent, vec3 offset, float phase, float t01, HAIR_IN(HairSimUniforms) u, HAIR_OUT(vec3) slope)
{
    // Match Groom::followStrand's three turns. Use the same curl for the
    // lighting tangent so highlights follow the individual fibre, not its guide.
    vec3 delta = offset * (1.0f + u.env.y * t01);
    slope = offset * u.env.y;
    if (u.limits.z != 0.0f) {
        vec3 a = hairSafeNormalize(offset, vec3(1.0f, 0.0f, 0.0f));
        vec3 b = hairSafeNormalize(cross(tangent, a), vec3(0.0f));
        float angle = 6.2831853f * phase + 18.849556f * t01;
        float cs = cos(angle), sn = sin(angle);
        vec3 curl = u.limits.z * (a * cs + b * sn);
        delta += t01 * curl;
        slope += curl + (18.849556f * t01 * u.limits.z) * (b * cs - a * sn);
    }
    float wet = u.wind.w * u.shape3.y;
    float volume = 1.0f - kHairWetVolume * wet;
    float clump = kHairWetClump * wet;
    float scale = volume * (1.0f - clump * t01);
    slope = slope * scale - delta * (volume * clump);
    return delta * scale;
}

// HairBraid hook (docs/hair/BRAID.md): a follow strand of a 3-strand plait around its guide (the braid's centre line).
// Bundle centres trace the figure-of-eight (W sin th, D sin 2th), th = 2 pi (cycles t + offset.w); the three bundles sit a
// third of a cycle apart and gather at either end. offset.xy = the strand's place in its bundle, both in
// the plait frame: a = the root frame's lateral axis `side` made normal to the guide tangent T, b = T x a. braid = (cycles,
// half-width W at the root, tie fraction, taper per unit t01). Toward the tie the plait gathers into the band, then the
// strands fan into a tuft. Returns the offset from the guide point; dPdt = its derivative along t01 (strand tangent).
const float kHairBraidDepth = 0.56f;    // D / W: Doppelgaenger braid thickness 8.0 / width 11.4 at its top (BRAID.md)
const float kHairBraidGather = 0.06f;   // t01 span over which the plait gathers into the tie
const float kHairBraidTieRadius = 2.0f;  // the gathered tail in the tie: the three bundles as one, x a bundle's radius
const float kHairBraidTuftSpread = 2.6f; // the tuft's radius at the tip, x a bundle's radius
vec3 hairBraidOffset(vec3 T, vec3 side, vec4 offset, float t01, vec4 braid, HAIR_OUT(vec3) dPdt)
{
    vec3 a = side - T * dot(side, T);
    a = dot(a, a) > 1e-6f ? normalize(a) : hairSafeNormalize(cross(T, vec3(0.0f, 0.0f, 1.0f)), vec3(1.0f, 0.0f, 0.0f));
    vec3 b = cross(T, a);
    float taper = 1.0f + braid.w * min(t01, braid.z);
    vec3 disc = a * offset.x + b * offset.y;
    if (t01 > braid.z) {
        // Below the lower tie the bundles are loose. Curve back toward the body,
        // with staggered ends instead of a uniformly cut cylinder.
        float u = (t01 - braid.z) / (1.0f - braid.z);
        vec3 lock = taper * disc;
        float trim = 0.5f + 0.5f * sin(6.2831853f * offset.w + offset.x + offset.y);
        vec3 bend = braid.y * ((1.45f * b - 0.55f * a) - T * (0.25f + 1.8f * trim));
        vec3 spread = lock * (kHairBraidTuftSpread - kHairBraidTieRadius);
        dPdt = (spread * (6.0f * u * (1.0f - u)) + bend * (2.0f * u)) / (1.0f - braid.z);
        return lock * kHairBraidTieRadius + spread * smoothstep(0.0f, 1.0f, u) + bend * (u * u);
    }
    // Negative z pulls the crossing inward without shrinking the bundle's disc.
    float w = braid.y * (1.0f + min(offset.z, 0.0f));
    float d = w * kHairBraidDepth;
    float th = 6.2831853f * (braid.x * t01 + offset.w);
    vec3 crossing = disc + a * (w * sin(th)) + b * (d * sin(2.0f * th));
    vec3 slope = (6.2831853f * braid.x) * (a * (w * cos(th)) + b * (2.0f * d * cos(2.0f * th)));
    if (offset.z > 0.0f) {
        // Positive z locates one soft loop; both ends rejoin with matching tangents.
        float x = (t01 / braid.z - offset.z) * 10.0f;
        float arc = max(0.0f, 1.0f - x * x);
        crossing += disc * (0.8f * arc * arc);
        slope -= disc * (32.0f * arc * x / braid.z);
    }
    float v = clamp(1.0f + (t01 - braid.z) / kHairBraidGather, 0.0f, 1.0f);
    float gather = smoothstep(0.0f, 1.0f, v);
    vec3 tied = disc * kHairBraidTieRadius;
    vec3 shape = mix(crossing, tied, gather);
    vec3 plait = taper * shape;
    dPdt = braid.w * shape + taper * ((1.0f - gather) * slope + (tied - crossing) * (6.0f * v * (1.0f - v) / kHairBraidGather));
    if (t01 < kHairBraidGather) {
        // Fill the band all the way to its rear rim before dividing the lock.
        vec3 neck = a * (3.35f * offset.x) + b * (2.75f * offset.y);
        const float rim = 0.024f;
        float u = max(0.0f, t01 - rim) / (kHairBraidGather - rim);
        float weave = smoothstep(0.0f, 1.0f, u);
        dPdt = weave * dPdt + (plait - neck) * (6.0f * u * (1.0f - u) / (kHairBraidGather - rim));
        return mix(neck, plait, weave);
    }
    return plait;
}

// Render point: the strand shape in its root frame, interpolated between the last two substeps, carried by the
// render-time root frame (attached to this frame's body pose; at most one substep of shape latency).
vec3 hairRenderPos(vec3 x, vec3 xLast, HAIR_IN(HairStrandState) s, float frac)
{
    vec3 lp = hairQuatRotate(hairQuatConj(s.qPrev), xLast - vec3(s.tPrev));
    vec3 lc = hairQuatRotate(hairQuatConj(s.qCur), x - vec3(s.tCur));
    return hairQuatRotate(s.qRender, mix(lp, lc, frac)) + vec3(s.tRender);
}

// ---- SDF (TressFX SDF collision helpers) ----
// Order-preserving float <-> uint for atomicMin / atomicMax bounds.
uint hairOrderedUint(float f) { uint b = floatBitsToUint(f); return (b & 0x80000000u) != 0u ? ~b : (b | 0x80000000u); }
float hairOrderedFloat(uint u) { return uintBitsToFloat((u & 0x80000000u) != 0u ? (u & 0x7fffffffu) : ~u); }

vec3 hairClosestPointOnEdge(vec3 p, vec3 x0, vec3 x1)
{
    vec3 x10 = x1 - x0;
    float l2 = dot(x10, x10);
    float t = l2 > 0.0f ? dot(x1 - p, x10) / l2 : 1.0f;
    t = max(0.0f, min(t, 1.0f));
    return t * x0 + (1.0f - t) * x1;
}

// Distance from p to the triangle, signed by the side of its normal ((x1 - x0) x (x2 - x0)) (TressFX
// SignedDistancePointToTriangle), and how squarely p faces it: |cos| between the normal and p - (closest point); 1 over
// the face, less past an edge or a vertex, 0 for a degenerate triangle. OpenUnderworld change: the facing value.
vec2 hairSdfTriangle(vec3 p, vec3 x0, vec3 x1, vec3 x2)
{
    vec3 x02 = x0 - x2;
    float l0 = length(x02) + 1e-30f;
    x02 = x02 / l0;
    vec3 x12 = x1 - x2;
    float l1 = dot(x12, x02);
    x12 = x12 - l1 * x02;
    float l2 = length(x12) + 1e-30f;
    x12 = x12 / l2;
    vec3 px2 = p - x2;
    float b = dot(x12, px2) / l2;
    float a = (dot(x02, px2) - l1 * b) / l0;
    float c = 1.0f - a - b;
    float tol = 1e-8f;
    vec3 q;
    if (a >= -tol && b >= -tol && c >= -tol) {
        q = a * x0 + b * x1 + c * x2;
    } else {
        q = hairClosestPointOnEdge(p, x0, x1);
        vec3 q12 = hairClosestPointOnEdge(p, x1, x2), q02 = hairClosestPointOnEdge(p, x0, x2);
        if (length(p - q12) < length(p - q)) q = q12;
        if (length(p - q02) < length(p - q)) q = q02;
    }
    vec3 nTri = cross((x1 - x0), (x2 - x0));
    float d = length(p - q), ln = length(nTri);
    float facing = ln <= 0.0f ? 0.0f : d > 0.0f ? abs(dot(p - q, nTri)) / (ln * d) : 1.0f;
    return vec2((dot(p - x0, nTri) < 0.0f) ? -d : d, facing);
}

// One SDF cell's running choice (xy as hairSdfTriangle): the nearest triangle, and among triangles equally near (the
// nearest edge or vertex is shared, |difference| <= tol) the one p faces most squarely, so a tie cannot take the sign
// of a face p only grazes. TressFX took min(FloatFlip3(d)): ties went to rounding, and a negative cell outside the body
// threw the hair across the grid (25x strand tears). OpenUnderworld change.
void hairSdfKeep(HAIR_INOUT(vec2) best, vec2 cand, float tol)
{
    float db = abs(best.x), dc = abs(cand.x);
    if (dc < db - tol || (dc <= db + tol && cand.y > best.y)) best = cand;
}

float hairTrilinear(float d000, float d100, float d010, float d110, float d001, float d101, float d011, float d111,
                    float p, float q, float r)
{
    float a = mix(mix(d000, d100, p), mix(d010, d110, p), q);
    float b = mix(mix(d001, d101, p), mix(d011, d111, p), q);
    return mix(a, b, r);
}

// SDF grid frame from the GPU-computed bounds: cubic cells, origin at min - padding, sized so the padded box fits in
// cells [0, n - 3] on every axis (TressFX samples only cells < n - 2).
void hairSdfFrame(vec3 bmin, vec3 bmax, HAIR_IN(HairSimUniforms) u, HAIR_OUT(vec3) origin, HAIR_OUT(float) cellSize)
{
    float pad = u.sdfParams.x;
    vec3 ext = (bmax - bmin) + vec3(2.0f * pad);
    vec3 n = vec3(float(u.sdfDims.x - 3), float(u.sdfDims.y - 3), float(u.sdfDims.z - 3));
    cellSize = max(max(ext.x / n.x, ext.y / n.y), max(ext.z / n.z, 1e-3f));
    origin = bmin - vec3(pad);
}

#endif
