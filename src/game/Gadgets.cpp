// Gadgets: the utility light (flashlight) and sticky grenades. Evidence and numbers: docs/GAMEPLAY.md "Flashlight",
// "Grenades".
#include "game/Game.hpp"

#include <algorithm>
#include <cmath>

namespace ou::game {

namespace {
constexpr int kChestBone = 15, kRightHand = 80, kSpineBone = 14;
constexpr float kLightForward = 25.0f;     // [I] light origin in front of the chest bone, model -Y = forward
constexpr float kLightCooldown = 4 / 30.0f; // g_personal_light data +0xEA cooldownFrames = 4 frames [O]
constexpr float kGrenadeRadius = 15.0f;    // [I] collision sphere of a flying grenade
constexpr float kMaxFlight = 3.0f;         // [I] a grenade that never sticks goes off this long after the throw
constexpr float kRelease = 0.45f;          // [I] fraction of combat_grenade_Throw1 at which it leaves the hand
constexpr float kLayerFade = 0.1f;         // [I] throw layer fade in / out, seconds
constexpr const char* kThrowClip = "g_grenade_thrower:combat_grenade_Throw1";

// [I] throws from the ground (the original also has crouch / perch / under-water placing clips we do not use)
bool canThrow(State s) {
    switch (s) {
    case State::Idle: case State::Walk: case State::Run: case State::Stop: case State::Turn: case State::Land: case State::Crouch:
        return true;
    default: return false;
    }
}
} // namespace

bool World::flashlightSpot() const { return !units_.empty() && currentUnit().data.flashlightSpot; }

std::pair<vec3, vec3> World::flashlightPose(double alpha) const {
    const auto s = interpolated(alpha);
    const auto bones = pose(alpha);
    const glm::mat4 m = player_.modelMatrix(s.pos, s.yaw, s.pitch, s.roll) * (size_t(kChestBone) < bones.size() ? bones[kChestBone] : glm::mat4(1));
    const vec3 dir = glm::normalize(vec3(m * glm::vec4(0, -1, 0, 0)));
    return {vec3(m * glm::vec4(0, -kLightForward, 0, 1)), dir};
}

void World::tickGadgets(const Actions& a, float dt) {
    const PlayerState& s = player_.state();
    const bool alive = !health_.dead();
    // Flashlight (gadget "Personal Light", use 0x6CBDC0 Gadget_HandleMessage_guess): the press toggles it after the cooldown. Its battery never
    // drains: data +0xF0 drainFrames / +0xF2 rechargeFrames (drain / recharge frames) are -1, which 0x6B1810 Flashlight_UpdateBattery_guess skips [O].
    lightCooldown_ = std::max(0.0f, lightCooldown_ - dt);
    if (a.light && !lightHeld_ && lightCooldown_ <= 0 && alive) flashlight = !flashlight, lightCooldown_ = kLightCooldown;
    lightHeld_ = a.light;

    // Grenades: press = throw at the aim point (if one is carried and Lara can), released part-way through the clip.
    const GrenadeTuning& g = anims_.grenade;
    explosions_.clear();
    grenadeCooldown_ = std::max(0.0f, grenadeCooldown_ - dt);
    if (a.grenade && !grenadeHeld_ && grenadeCooldown_ <= 0 && grenades > 0 && throwT_ < 0 && alive && canThrow(s.state)) {
        vec3 aim;
        if (combat_.target) aim = combat_.target->aimPoint();
        else { // the camera's view ray, as free aim
            const vec3 d = glm::normalize(cam_.target - cam_.position);
            const auto hit = col_.raycast(cam_.position, d, 20000.0f);
            aim = cam_.position + d * (hit ? hit->t : 20000.0f);
        }
        vec2 flat(aim - s.pos);
        const float raw = glm::length(flat), dist = std::clamp(raw, g.minRange, g.maxRange);
        flat = raw > 1 ? flat / raw : vec2(std::cos(cam_.yaw), std::sin(cam_.yaw));
        throwAt_ = vec3(vec2(s.pos) + flat * dist, dist == raw ? aim.z : s.pos.z); // clamped: lands at her height [I]
        player_.face(std::atan2(flat.y, flat.x)); // [I] she turns to the throw
        throwT_ = 0;
        grenadeCooldown_ = g.cooldown;
    }
    grenadeHeld_ = a.grenade;
    if (throwT_ >= 0) {
        const anim::Clip* clip = anims_.find(kThrowClip);
        const float dur = clip ? float(clip->durationSeconds()) : 0.5f, release = kRelease * dur;
        const float before = throwT_;
        throwT_ += dt;
        if (before < release && throwT_ >= release && grenades > 0) {
            // Launch: fixed vertical speed, horizontal speed so the arc lands on throwAt_ [I].
            const glm::mat4 model = player_.modelMatrix(s.pos, s.yaw, s.pitch, s.roll);
            const vec3 from = size_t(kRightHand) < bones_.size() ? vec3(model * bones_[kRightHand][3]) : s.pos + vec3(0, 0, 400);
            const float dz = throwAt_.z - from.z, disc = g.launchVz * g.launchVz - 2 * g.gravity * dz;
            const float t = disc > 0 ? (g.launchVz + std::sqrt(disc)) / g.gravity : g.launchVz / g.gravity;
            Grenade n;
            n.pos = from;
            n.vel = vec3((vec2(throwAt_) - vec2(from)) / t, g.launchVz);
            grenades_.push_back(n);
            --grenades;
        }
        if (throwT_ >= dur) throwT_ = -1;
    }

    // Flight: gravity, then stick to the first target or surface hit; the fuse runs once stuck.
    for (auto& n : grenades_) {
        n.age += dt;
        if (n.stuck) {
            if (n.target) {
                if (std::find(targets.begin(), targets.end(), n.target) == targets.end()) n.target = nullptr; // gone: stays put
                else n.pos = n.target->position() + n.offset;
            }
            n.fuse -= dt;
            continue;
        }
        n.vel.z -= g.gravity * dt;
        const vec3 step = n.vel * dt;
        const float len = glm::length(step);
        float best = 1;
        Damageable* hitTarget = nullptr;
        if (len > 1e-4f)
            for (Damageable* t : targets)
                if (t->alive())
                    if (const auto d = rayCapsule(n.pos, step / len, t->position(), t->radius(), t->height(), len); d && *d / len < best)
                        best = *d / len, hitTarget = t;
        const auto hit = col_.sweepSphere(n.pos, kGrenadeRadius, step);
        if (hit && hit->t <= best) {
            n.pos += step * hit->t, n.stuck = true, n.fuse = g.fuse;
        } else if (hitTarget) {
            n.pos += step * best, n.stuck = true, n.fuse = g.fuse;
            n.target = hitTarget, n.offset = n.pos - hitTarget->position();
        } else {
            n.pos += step;
            if (n.age >= kMaxFlight) n.stuck = true, n.fuse = 0;
        }
    }
    for (size_t i = 0; i < grenades_.size();)
        if (grenades_[i].stuck && grenades_[i].fuse <= 0) {
            const vec3 at = grenades_[i].pos;
            grenades_.erase(grenades_.begin() + std::ptrdiff_t(i));
            explode(at);
        } else ++i;
}

// Area damage after 0x69F1E0 Combat_AreaHit: every target and Lara inside the radius, linear from the centre damage to the edge damage,
// no occlusion test [O]; the knock speed (centre -> edge) pushes physics bodies away [I as velocity].
void World::explode(vec3 at) {
    const GrenadeTuning& g = anims_.grenade;
    explosions_.push_back(at);
    const auto falloff = [&](float d) { return std::clamp(d / g.radius, 0.0f, 1.0f); };
    for (Damageable* t : std::vector<Damageable*>(targets)) { // onHit may unregister a target
        if (!t->alive()) continue;
        const vec3 p = t->aimPoint();
        const float d = glm::distance(at, p);
        if (d >= g.radius) continue;
        const vec3 dir = d > 1e-3f ? (p - at) / d : vec3(0, 0, 1);
        Hit hit{glm::mix(g.damage, g.edgeDamage, falloff(d)), p, dir, Team::Player};
        hit.damageClass = 10; // [I] explosion: the class viking / mayan thralls get up from (ai::Regenerate::kills)
        t->onHit(hit);
    }
    const vec3 chest = player_.state().pos + vec3(0, 0, targeting.eyeHeight);
    if (const float d = glm::distance(at, chest); d < g.radius) {
        damageLara(glm::mix(g.damage, g.edgeDamage, falloff(d)), at, kDamageHeavy);
        // the blast's knock (message 0x91) throws her off her feet (World::throwLara, Melee.cpp)
        if (d > 1e-3f) throwLara((chest - at) / d * glm::mix(g.impulse, g.edgeImpulse, falloff(d)));
    }
    physics_.blast(at, g.radius, g.impulse, g.edgeImpulse);
}

// `clip` at `t` over the upper body of `local` (the spine subtree, as the weapon layer) at weight `w`.
static void upperLayer(std::vector<anim::LocalTransform>& local, const scene::Skeleton& sk, const anim::Clip& clip, double t, float w) {
    if (local.size() != sk.bones.size() || sk.bones.size() <= size_t(kSpineBone)) return;
    const auto p = anim::sample(clip, sk, t, false);
    std::vector<char> upper(sk.bones.size(), 0);
    upper[size_t(kSpineBone)] = 1;
    for (size_t i = size_t(kSpineBone) + 1; i < sk.bones.size(); ++i)
        upper[i] = sk.bones[i].parent >= 0 && upper[size_t(sk.bones[i].parent)];
    for (size_t i = 0; i < local.size(); ++i)
        if (upper[i]) local[i] = anim::blend(local[i], p[i], w);
}

void World::throwLayer(std::vector<anim::LocalTransform>& local) const {
    if (throwT_ < 0) return;
    const anim::Clip* clip = anims_.find(kThrowClip);
    if (!clip) return;
    const double dur = clip->durationSeconds();
    upperLayer(local, anims_.skeleton, *clip, throwT_, std::clamp(float(std::min(double(throwT_), dur - throwT_)) / kLayerFade, 0.0f, 1.0f));
}

void World::grappleLayer(std::vector<anim::LocalTransform>& local) const {
    const auto u = player_.grappleUpper();
    if (!u.clip) return;
    if (u.additive) { // as AnimController::pose's overlay layers: the keyed segments' change from the clip's last key
        const auto& sk = anims_.skeleton;
        if (local.size() != sk.bones.size()) return;
        const auto now = anim::sample(*u.clip, sk, u.time, false), ref = anim::sample(*u.clip, sk, u.clip->durationSeconds(), false);
        const auto q = [](const glm::vec3& r) { return glm::quat_cast(anim::rotationFromVector(r)); };
        for (size_t s = 0; s < local.size() && s < u.clip->tracks.size(); ++s) {
            const auto& tr = u.clip->tracks[s];
            if (!tr[0].empty() || !tr[1].empty() || !tr[2].empty()) {
                const glm::quat d = glm::slerp(glm::quat(1, 0, 0, 0), glm::inverse(q(ref[s].rot)) * q(now[s].rot), u.weight);
                const glm::quat r = q(local[s].rot) * d;
                local[s].rot = glm::angle(r) * glm::axis(r);
            }
            local[s].trans += u.weight * (now[s].trans - ref[s].trans);
        }
        return;
    }
    if (!u.grid) return upperLayer(local, anims_.skeleton, *u.clip, u.time, u.weight);
    // bilinear over the aim grid: along the columns in the level row and the row toward the target, then between the rows
    const auto& sk = anims_.skeleton;
    const auto pose = [&](int r, int c) { return anim::sample(u.cell[r][c] ? *u.cell[r][c] : *u.clip, sk, u.time, false); };
    const auto level = pose(1, 1), side = pose(1, u.colB), vert = pose(u.rowB, 1), diag = pose(u.rowB, u.colB);
    std::vector<anim::LocalTransform> a(level.size()), b(level.size()), p(level.size());
    anim::blendPoses(level, side, u.u, a);
    anim::blendPoses(vert, diag, u.u, b);
    anim::blendPoses(a, b, u.v, p);
    if (local.size() != sk.bones.size() || sk.bones.size() <= size_t(kSpineBone)) return;
    std::vector<char> upper(sk.bones.size(), 0);
    upper[size_t(kSpineBone)] = 1;
    for (size_t i = size_t(kSpineBone) + 1; i < sk.bones.size(); ++i)
        upper[i] = sk.bones[i].parent >= 0 && upper[size_t(sk.bones[i].parent)];
    for (size_t i = 0; i < local.size(); ++i)
        if (upper[i]) local[i] = anim::blend(local[i], p[i], u.weight);
}

} // namespace ou::game
