// Scripted reveal cameras: tru.exe AutoSplineCamera playing a unit camera spline (formats::CameraSpline) through two
// CameraSpline players, the camera track and the look-at target track. docs/GAMEPLAY.md "Cameras".
#include "game/Game.hpp"

#include <algorithm>
#include <cmath>

#include <glm/gtc/quaternion.hpp>

namespace ou::game {

namespace {
// GlobalInfo +0x124, generalbank DTP 12 +0x10. The six overrides contain no type 8 pairs.
constexpr float kSplineBlendSeconds = 0.25f;
constexpr float kCameraHoldSeconds = 10.0f; // [I] safety: a finished spline nobody switches away from ends anyway
constexpr uint32_t kAutoSplineCamera = 8;    // camera type of the AutoSplineCamera (0x7759F0 ScriptNative_autosplinecamera: CameraManager +0xE4(8))
}

struct SplineCamera {
    // CameraSpline (0x60A000 CameraSpline_Resume..0x60AF90 CameraSpline_Update): state 1 active, 2 paused, 3 done (names: 0x60A030 CameraSpline_DebugPrintState).
    struct Track {
        const formats::CameraSplineTrack* data = nullptr;
        vec3 offset{0}; // unit offset + spline offset (0x60A3A0 CameraSpline_AddOffset)
        int state = 1, resume = 1;
        float pause = 0, time = 0, u = 0;
        size_t node = 0;
        std::vector<float> lengths; // constant-speed mode: arc length of each segment (0x60A3F0 CameraSpline_ComputeSegmentLengths, 128 steps)
        float length = 0, duration = 0, scale = 1; // constant-speed seconds; key-time scale (0x60A270 CameraSpline_RescaleDuration)
        vec3 pos{0};
        const std::vector<formats::CameraSplineEvent>* events = nullptr; // pending key events (0x5E3100 AutoSplineCamera_RunCameraKeyEvents / 0x5E25E0 SplineCamera_RunTargetEvents)
        size_t next = 0;
    };
    std::string unit;
    std::vector<formats::CameraSpline> splines; // the unit's
    vec3 unitOffset{0};
    const formats::CameraSpline* spline = nullptr;
    uint32_t value = 0; // the cameraspline script value reported when it finishes
    Track camera, target;
    bool hasTarget = false, selected = false, ended = false, notified = false;
    float held = 0; // seconds since it finished
    int fovMode = 0; // 0 spline FOV, 1 towards fovTo, 2 back from fovFrom (0x5E2950 AutoSplineCamera_UpdateFov)
    float fov = 50, fovTo = 0, fovFrom = 0, fovTime = 0, fovDuration = 0;
};

namespace {

vec3 v3(const float* f) { return {f[0], f[1], f[2]}; }

// 0x5F7340 Spline_HermiteEval: cubic Hermite through p0, p1 with tangents m0, m1.
vec3 hermite(vec3 p0, vec3 m0, vec3 p1, vec3 m1, float u) {
    const float u2 = u * u, u3 = u2 * u;
    return (2 * u3 - 3 * u2 + 1) * p0 + (u3 - 2 * u2 + u) * m0 + (u3 - u2) * m1 + (3 * u2 - 2 * u3) * p1;
}

// 0x60A880 SplineTrack_EvalEaseCurve: the segment's 64-entry u16 ease curve at u.
float ease(const formats::CameraSplineKey& k, float u) {
    const float x = std::clamp(u, 0.0f, 1.0f) * 63;
    const int i = int(x), j = std::min(i + 1, 63);
    return float(int(float(k.ease[j] - k.ease[i]) * (x - float(i)) + float(k.ease[i])) & 0xFFFF) / 65535.0f;
}

// 0x60A100 CameraSpline_GetKeyPosition: a target key may follow Lara.
vec3 nodePos(const SplineCamera::Track& t, size_t i, vec3 lara) {
    const auto& k = t.data->keys[i];
    return k.followPlayer ? lara : v3(k.pos) + t.offset;
}

vec3 segment(const SplineCamera::Track& t, vec3 lara) {
    const auto& k = t.data->keys;
    if (t.node + 1 >= k.size()) return nodePos(t, k.size() - 1, lara);
    return hermite(nodePos(t, t.node, lara), v3(k[t.node].tangent), nodePos(t, t.node + 1, lara),
                   v3(k[t.node + 1].tangent), t.u);
}

float trackLength(const formats::CameraSplineTrack& d) { // 0x60A240 SplineTrack_GetLength, seconds
    return d.mode == 2 ? d.duration : d.keys.empty() ? 0.0f : d.keys.back().time;
}

// 0x60AC00 CameraSpline_SetupCameraTrack / 0x60ADA0 CameraSpline_SetupTargetTrack setup, 0x60A310 SplineTrack_Reset reset to key 0, 0x60A350 SplineTrack_Play play. `duration` > 0: 0x60A270 CameraSpline_RescaleDuration rescales the track
// to that length (a target track fitted to its camera track).
void setup(SplineCamera::Track& t, const formats::CameraSplineTrack& data, vec3 offset, float duration, vec3 lara) {
    t = {};
    t.data = &data;
    t.offset = offset;
    t.duration = data.duration;
    if (data.mode == 2)
        for (size_t i = 0; i + 1 < data.keys.size(); ++i) {
            float len = 0;
            vec3 prev = v3(data.keys[i].pos);
            for (int s = 1; s <= 128; ++s) {
                const vec3 p = hermite(v3(data.keys[i].pos), v3(data.keys[i].tangent), v3(data.keys[i + 1].pos),
                                       v3(data.keys[i + 1].tangent), float(s) / 128);
                len += glm::length(p - prev), prev = p;
            }
            t.lengths.push_back(len);
            t.length += len;
        }
    if (duration > 0 && data.mode == 2) t.duration = duration;
    else if (duration > 0 && trackLength(data) > 0) t.scale = duration / trackLength(data);
    t.pos = nodePos(t, 0, lara);
    t.events = &data.keys[0].events;
}

} // namespace

vec3 World::cameraSubjectPosition() const {
    // 0x60A100 reads the translation at 0x1B30 (segment 108) when the skeleton has it.
    return boneWorld(108).value_or(player_.state().pos);
}

bool World::startSplineCamera(const std::string& unit, uint32_t index, uint32_t value) {
    const LoadedUnit* u = findUnit(unit);
    if (!u || index >= u->data.cameraSplines.size() || u->data.cameraSplines[index].camera.keys.empty()) return false;
    if (!splineCam_ || splineCam_->unit != unit) {
        const bool selected = splineCameraActive();
        splineCam_ = std::make_shared<SplineCamera>();
        splineCam_->selected = selected;
        splineCam_->unit = unit;
        splineCam_->splines = u->data.cameraSplines;
        splineCam_->unitOffset = u->offset;
    }
    SplineCamera& c = *splineCam_;
    // 0x5E26F0 AutoSplineCamera_Start: both tracks get unit offset + spline offset; a fitting target track takes the camera track's length.
    c.spline = &c.splines[index];
    c.value = value;
    c.ended = c.notified = false, c.held = 0;
    const vec3 offset = c.unitOffset + v3(c.spline->offset), lara = cameraSubjectPosition();
    setup(c.camera, c.spline->camera, offset, 0, lara);
    c.hasTarget = bool(c.spline->target);
    if (c.hasTarget)
        setup(c.target, *c.spline->target, offset, c.spline->targetFitsCamera ? trackLength(c.spline->camera) : 0, lara);
    c.fov = c.spline->fovDeg, c.fovMode = 0, c.fovTime = 0;
    return true;
}

bool World::splineCameraActive() const { return splineCam_ && splineCam_->selected && !splineCam_->ended; }

const std::string& World::cameraUnit() const { return splineCameraActive() ? splineCam_->unit : currentUnit().data.name; }

uint32_t World::activeCameraType() const {
    if (blendOut_ > 0) return 3; // 0x60B6B0 TransitionCamera::GetType
    if (splineCameraActive()) return kAutoSplineCamera;
    if (fieldCamera_) return 14;
    if (ridden() || helm()) return 13;
    return 11; // 0x5EDFC0 and 0x5EE190 remap gameplay request 1 to LaraCameraRewrite
}

void World::switchScriptCamera(bool blend) {
    cameraCut_ = !blend;
    blendDuration_ = blendOut_ = blend ? kSplineBlendSeconds : 0;
    if (blend) blendFrom_ = cam_;
}

bool World::cameraNative(script::CameraRequest op, const std::string& unit, uint32_t index, uint32_t value) {
    using script::CameraRequest;
    if (op == CameraRequest::StartSpline) return startSplineCamera(unit, index, value);
    if (op == CameraRequest::IsCurrent) return activeCameraType() == index;
    if (op == CameraRequest::SetPushData) return pushCameraData_ = index, true;
    if (!splineCam_ || splineCam_->ended) return true;
    // 0x7759F0 prepares the track. Only gamebase selects it, and 0x5EDE20
    // ignores repeat selection of the active spline.
    const bool selectSpline = index == kAutoSplineCamera;
    if (selectSpline == splineCam_->selected) return true;
    switchScriptCamera(op == CameraRequest::Blend);
    if (selectSpline) splineCam_->selected = true;
    else splineCam_->ended = true;
    return true;
}

bool World::tickSplineCamera(float dt) {
    if (!splineCam_ || !splineCam_->selected) return false;
    const auto self = splineCam_;
    SplineCamera& c = *self;
    const vec3 lara = cameraSubjectPosition();
    // Both the finished track (0x5E2DB7) and the outgoing camera's vf 8 (0x5E30F0) call
    // AutoSplineCamera_NotifyDone (0x5E2CA0). A dispatcher can start another spline in the callback.
    auto notifyDone = [&] {
        if (!c.notified) {
            c.notified = true;
            script_.cameraSplineDone(c.value);
        }
        return splineCam_ == self && c.notified;
    };
    // Key event lists (camera 0x5E3100 AutoSplineCamera_RunCameraKeyEvents, target 0x5E25E0 SplineCamera_RunTargetEvents) run until one pauses the track. False: the camera spline
    // switched (event 1, 0x5E26F0 AutoSplineCamera_Start with the event's spline) or ended.
    auto runEvents = [&](SplineCamera::Track& t, bool camera) {
        for (int guard = 0; t.events && t.next < t.events->size() && t.state != 2 && guard < 64; ++guard) {
            const auto e = (*t.events)[t.next++];
            if (camera && e.type == 1) {
                if (!startSplineCamera(c.unit, e.arg, (c.value & 0xFFFF0000u) | (e.arg & 0xFFFF))) c.ended = true;
                return false;
            }
            if (camera && e.type == 2) { // 0x5E315A cuts to gameplay; 0x5EDE8E calls the outgoing vf 8 first
                if (!notifyDone()) return false;
                switchScriptCamera(false);
                c.ended = true;
                return false;
            }
            if (!camera && e.type == 1) c.fovMode = 1, c.fovTo = e.value, c.fovDuration = e.value2, c.fovTime = 0;
            if (!camera && e.type == 2) c.fovMode = 2, c.fovFrom = c.fov, c.fovDuration = e.value, c.fovTime = 0;
            if (e.type == 3 && (t.state == 1 || t.state == 3)) t.resume = t.state, t.pause = e.value, t.state = 2; // 0x609FD0 SplineTrack_Pause
            // 0 none, 7 [U] (0x5EE890 Camera_PlayEffectFromField3D4_guess on its argument), 5/6 screen wipes: no shipped spline has them
        }
        return true;
    };
    // 0x60AF90 CameraSpline_Update: paused tracks count down (0x60A000 CameraSpline_Resume resumes and the listener continues the event list); active ones
    // advance by key times (0x60A950 SplineTrack_AdvanceByKeyTimes, modes 1/3) or at constant speed (0x60A540 SplineTrack_AdvanceConstantSpeed, mode 2).
    auto advance = [&](SplineCamera::Track& t, bool camera) {
        if (t.state == 2) {
            if (t.pause < dt) {
                t.pause = 0, t.state = t.resume;
                return runEvents(t, camera);
            }
            t.pause -= dt;
            return true;
        }
        if (t.state != 1) return true;
        const auto& keys = t.data->keys;
        const size_t n = keys.size();
        bool finished = n < 2;
        auto enter = [&](size_t node) { t.node = node, t.events = &keys[node].events, t.next = 0; return runEvents(t, camera); };
        if (!finished && t.data->mode != 2) {
            const float t0 = keys[t.node].time * t.scale, t1 = keys[t.node + 1].time * t.scale;
            t.u = t1 > t0 ? (t.time - t0) / (t1 - t0) : 1;
            if (t.u > 1) {
                if (t.node + 2 < n) {
                    if (!enter(t.node + 1)) return false;
                    t.u -= 1; // as the exe: not recomputed for the new segment
                } else {
                    t.u = 1, finished = true;
                }
            }
            if (t.data->mode == 3) t.u = ease(keys[t.node], t.u);
        } else if (!finished) {
            float d = t.duration > 0 ? t.length * dt / t.duration : t.length + 1;
            while (d > 0) {
                const float len = std::max(t.lengths[t.node], 1e-3f), left = (1 - t.u) * len;
                if (d < left) { t.u += d / len; break; }
                d -= left;
                if (t.node + 2 >= n) { t.u = 1, finished = true; break; }
                if (!enter(t.node + 1)) return false;
                t.u = 0;
            }
        }
        t.pos = segment(t, lara);
        t.time += dt;
        if (finished) {
            t.state = 3;
            if (!enter(n - 1)) return false; // 0x5E3430 AutoSplineCamera::OnTrackEnd: the last key's events (a final hold)
        }
        return true;
    };

    auto end = [&] {
        if (!c.ended) switchScriptCamera(true);
        splineCam_.reset();
        return false;
    };
    if (c.ended) return end(); // a script switched cameras
    // Key 0's events (Play reports key 0) or a resumed list; a switch restarts this camera on another spline.
    for (int i = 0; i < 8 && !runEvents(c.camera, true); ++i) {
        if (splineCam_ != self) return splineCameraActive(); // the callback started another unit's camera
        if (c.ended) return end();
    }
    const bool holding = c.camera.state == 3;
    if (holding) {
        // Hold the last pose until a script switches cameras with gamebase 52 or 53.
        if (!notifyDone()) return splineCameraActive();
        if (c.ended || (c.held += dt) > kCameraHoldSeconds) return end();
    }
    if (!holding && !advance(c.camera, true)) {
        if (splineCam_ != self) return splineCameraActive();
        return c.ended ? end() : true;
    }
    // Orientation: slerp of the keys' quaternions over the segment (0x5E2510 SplineTrack_GetSegmentRotation -> 0x49D860 Quat_Slerp); local x right, y down,
    // z forward. A target track replaces the view direction (look-at, 0x5E2AB0 SplineCamera_LookAtTarget) keeping the roll reference.
    const auto& keys = c.camera.data->keys;
    auto quat = [](const formats::CameraSplineKey& k) { return glm::quat(k.rotation[3], k.rotation[0], k.rotation[1], k.rotation[2]); };
    const glm::quat q = c.camera.node + 1 < keys.size() ? glm::slerp(quat(keys[c.camera.node]), quat(keys[c.camera.node + 1]), c.camera.u)
                                                       : quat(keys.back());
    vec3 forward = q * vec3(0, 0, 1);
    const vec3 up = -(q * vec3(0, 1, 0));
    if (c.hasTarget) {
        if (!holding) advance(c.target, false);
        if (const vec3 d = c.target.pos - c.camera.pos; glm::length(d) > 1e-3f) forward = glm::normalize(d);
    }
    // FOV (0x5E2950 AutoSplineCamera_UpdateFov): the spline's, or blending towards / back from a target-key FOV event.
    if (!holding) {
        const float base = c.spline->fovDeg;
        const float f = c.fovDuration < 1e-6f ? 1.0f : std::min(1.0f, c.fovTime / c.fovDuration);
        if (c.fovMode == 1) c.fov = base + f * (c.fovTo - base);
        else if (c.fovMode == 2) c.fov = (base - c.fovFrom) * f + c.fovFrom, c.fovMode = c.fovDuration < c.fovTime ? 0 : 2;
        else c.fov = base;
        c.fovTime += dt;
    }
    cam_.position = c.camera.pos;
    cam_.target = c.camera.pos + forward * 1000.0f;
    cam_.up = glm::length(glm::cross(forward, up)) > 1e-3f ? up : vec3(0, 0, 1);
    cam_.fovDeg = c.fov;
    return true;
}

void World::updateCamera(const Actions& a, float dt) {
    cameraSwing_ = 0;
    const vec3 carrierMove = std::exchange(carrierMove_, vec3(0)); // this tick's carrier (tickObjects)
    if (tickSplineCamera(dt)) return blendCamera(dt);
    if (fieldCamera_) { // from her eyes along the look angles; zoom narrows the view and slows the look (World::tick)
        const float fov = glm::mix(fovDeg * 0.75f, 6.0f, fieldZoom_), slow = fov / (fovDeg * 0.75f);
        cam_.yaw += a.look.x * dt * slow;
        cam_.pitch = std::clamp(cam_.pitch + a.look.y * dt * slow, -1.2f, 1.2f);
        const vec3 dir(std::cos(cam_.pitch) * std::cos(cam_.yaw), std::cos(cam_.pitch) * std::sin(cam_.yaw), std::sin(cam_.pitch));
        cam_.position = player_.state().pos + vec3(0, 0, targeting.eyeHeight) + dir * 30.0f; // [I] in front of her face
        cam_.target = cam_.position + dir * 1000.0f;
        cam_.up = vec3(0, 0, 1), cam_.fovDeg = fov;
        orbit_.valid = false; // the orbit reseeds behind her when it ends
        return blendCamera(dt);
    }
    if (updateBoatCamera(a, dt)) return blendCamera(dt); // at a yacht's wheel (Boat.cpp)
    updateOrbitCamera(a, dt, carrierMove);
    cam_.up = vec3(0, 0, 1), cam_.fovDeg = 0;
    blendCamera(dt);
}

// 0x60B3C0 updates the target first. Position and FOV are linear. Interpolating the
// two look-at points instead of the rotations would collapse a 180 degree turn.
void World::blendCamera(float dt) {
    if (blendOut_ == 0) return;
    const auto valid = [](const CameraState& c) {
        const float area = glm::length(glm::cross(c.target - c.position, c.up));
        return std::isfinite(area) && area > 1e-5f && std::isfinite(c.fovDeg);
    };
    if (blendOut_ <= 0.01f || !valid(blendFrom_) || !valid(cam_)) {
        blendOut_ = 0;
        return;
    }
    const float t = 1 - blendOut_ / blendDuration_;
    blendOut_ = std::max(0.0f, blendOut_ - dt);
    if (t == 0) {
        cam_.position = blendFrom_.position;
        cam_.target = blendFrom_.target;
        cam_.up = blendFrom_.up;
        cam_.fovDeg = blendFrom_.fovDeg;
        return;
    }
    const auto rotation = [](const CameraState& c) {
        const vec3 forward = glm::normalize(c.target - c.position);
        const vec3 right = glm::normalize(glm::cross(forward, c.up));
        return glm::quat_cast(glm::mat3(right, glm::cross(right, forward), -forward));
    };
    const float distance = glm::mix(glm::distance(blendFrom_.position, blendFrom_.target),
                                    glm::distance(cam_.position, cam_.target), t);
    const auto q = glm::slerp(rotation(blendFrom_), rotation(cam_), t);
    cam_.position = glm::mix(blendFrom_.position, cam_.position, t);
    cam_.target = cam_.position + q * vec3(0, 0, -distance);
    cam_.up = q * vec3(0, 1, 0);
    cam_.fovDeg = glm::mix(blendFrom_.fovDeg > 0 ? blendFrom_.fovDeg : fovDeg, cam_.fovDeg > 0 ? cam_.fovDeg : fovDeg, t);
}

// A playing spline camera is saved as its spline (unit, index) and both tracks' clocks; the rest is rebuilt from the
// unit's spline data as startSplineCamera does. Positions are in the spline unit's frame.
nlohmann::json World::serializeRuntime() const {
    const auto v = [](vec3 p) { return nlohmann::json{p.x, p.y, p.z}; };
    const auto limits = [&](const OrbitState::Limits& l) { return nlohmann::json{v(l.offset), v(l.zones), l.yawRange, l.pitchLo, l.pitchHi}; };
    const auto forces = [](const OrbitState::Forces& f) {
        return nlohmann::json{f.set, f.fromSet, f.fromBase, f.fromSpeed, f.fromSign, f.sign, f.blend};
    };
    const auto inlineSet = [](const OrbitState::InlineSet& s) {
        nlohmann::json f = nlohmann::json::array();
        for (int i = 0; i < s.count; ++i) f.push_back({s.force[i].type, s.force[i].k, s.force[i].curve});
        return nlohmann::json{s.angle, s.speed, s.dir, std::move(f)};
    };
    const auto trackerAdd = [&](const OrbitState::TrackerAdd& t) { return nlohmann::json{v(t.from), v(t.to), t.t, t.time}; };
    const auto override = [](const OrbitState::Override& s) {
        return nlohmann::json{s.cur[0], s.cur[1], s.cur[2], s.tgt[0], s.tgt[1], s.tgt[2], s.clock, s.time};
    };
    const auto& o = orbit_;
    // The markup as (unit, local index): global indices depend on the streamed set; a trigger volume's record as its uid.
    nlohmann::json hint = nullptr;
    if (o.hintMarkup <= -2) hint = -2 - o.hintMarkup;
    else if (const auto owner = o.hintMarkup >= 0 ? markupOwner(o.hintMarkup) : std::nullopt) hint = {owner->first, owner->second};
    nlohmann::json hair = nlohmann::json::array();
    for (const vec3& p : hair_.state()) hair.push_back(v(p));
    // Lara's crossfade in progress (clips by name), the aim poses' clock and the pose itself (the camera focus reads it).
    const auto clipName = [&](const anim::Clip* c) -> nlohmann::json {
        if (const auto name = anims_.nameOf(c); !name.empty()) return name;
        return nullptr;
    };
    nlohmann::json layers = nlohmann::json::array(), bones = nlohmann::json::array();
    for (const auto& l : anim_.layerStates()) {
        layers.push_back({clipName(l.clip), l.time, l.rate, l.fade, l.elapsed, l.loop, l.additive, clipName(l.mixClip), l.mix, l.mirror});
        if (l.partners.empty()) continue;
        // Even the outgoing layer can still move the grapple origin during a fade.
        auto partners = nlohmann::json::array();
        for (const auto* clip : l.partners) partners.push_back(clipName(clip));
        layers.back().push_back(std::move(partners));
        layers.back().push_back(l.weights);
    }
    for (const glm::mat4& m : bones_)
        for (int k = 0; k < 16; ++k) bones.push_back(m[k / 4][k % 4]);
    nlohmann::json spline = nullptr;
    if (const SplineCamera* c = splineCam_.get(); c && c->spline) {
        const auto track = [&](const SplineCamera::Track& t) {
            return nlohmann::json{t.state, t.resume, t.pause, t.time, t.u, t.node, v(t.pos - c->unitOffset), t.next};
        };
        spline = {{"unit", c->unit}, {"index", c->spline - c->splines.data()}, {"value", c->value}, {"camera", track(c->camera)},
                  {"target", c->hasTarget ? track(c->target) : nlohmann::json(nullptr)}, {"ended", c->ended}, {"notified", c->notified},
                  {"held", c->held}, {"fov", {c->fovMode, c->fov, c->fovTo, c->fovFrom, c->fovTime, c->fovDuration}}};
        if (!c->selected) spline["selected"] = false;
    }
    const auto pose = [&](const CameraState& c) { return nlohmann::json{v(c.position), v(c.target), v(c.up), c.fovDeg}; };
    const auto focus = [](const OrbitState& s) { // focus points: {in, out, flagged, blend}
        const auto list = [](const std::vector<OrbitState::FocusEntry>& l) {
            nlohmann::json r = nlohmann::json::array();
            for (const auto& e : l) r.push_back({e.unit, e.id, e.t, e.w});
            return r;
        };
        return nlohmann::json{list(s.focusIn), list(s.focusOut), s.focusFlags, s.focusBlend};
    };
    nlohmann::json out = {{"camera", {{"position", v(cam_.position)}, {"target", v(cam_.target)}, {"yaw", cam_.yaw}, {"pitch", cam_.pitch},
                        {"up", v(cam_.up)}, {"fov", cam_.fovDeg},
                        {"focus", focus_ ? v(*focus_) : nlohmann::json(nullptr)},
                        {"orbit", {v(o.desired), o.dist, o.speed, o.valid, o.yaw, o.pitch, limits(o.from), limits(o.now), o.mode,
                                   o.modeTime, o.idle, std::vector<float>(o.moves, o.moves + 10), v(o.lastPos), v(o.hint), hint,
                                   forces(o.yawForce), forces(o.pitchForce), o.along, inlineSet(o.yawInline), inlineSet(o.pitchInline),
                                   trackerAdd(o.pivotAdd), trackerAdd(o.lookAdd), override(o.yawOverride), override(o.pitchOverride),
                                   o.limitTime, v(o.limitTo), o.triggers, focus(o), o.assist}},
                        {"spline", std::move(spline)}, {"blendOut", blendOut_}, {"blendFrom", pose(blendFrom_)}}},
            {"hair", std::move(hair)}, {"playerUnit", playerUnit_}, {"air", air_}, {"submerged", submerged_},
            {"hingeLimits", {multibodyLo_, multibodyHi_}}, {"limitsOff", multibodyLimitOff_}, {"anim", std::move(layers)}, {"aimTime", aimTime_}, {"bones", std::move(bones)},
            {"water", [&] {
                 nlohmann::json w = nlohmann::json::array();
                 for (const auto& [uid, s] : waterStates_)
                     w.push_back({uid, s.surface, s.target, s.rate, s.source, s.sink, s.strength, v(s.sourceAt), v(s.sinkAt)});
                 return w;
             }()}};
    if (blendOut_ > 0) out["camera"]["blendDuration"] = blendDuration_;
    if (lookPoint_) out["camera"]["look"] = v(*lookPoint_); // the swim camera's look point (only then: other saves keep their bytes)
    if (!terrainStates_.empty()) out["terrain"] = terrainStates_;
    if (!lightStates_.empty()) out["lights"] = lightStates_;
    if (!disabledMarkup_.empty()) out["disabledMarkup"] = disabledMarkup_;
    // Room offsets accumulate across portal crossings. Recomputing them from the new room alone rebases
    // Lara while the camera, physics and animation retain the old frame. Keep collision merge order too.
    if (units_.size() > 1 || !pending_.empty() || (!units_.empty() && currentUnit().offset != vec3(0))) {
        auto& stream = out["stream"];
        for (const auto& u : units_) stream["loaded"].push_back({u.data.name, v(u.offset)});
        for (const auto& p : pending_) stream["pending"].push_back({p.name, p.from, p.due});
    }
    if (!waterDamage_.empty()) { // only where a volume is armed: other saves keep their bytes
        nlohmann::json w = nlohmann::json::array();
        for (const auto& [uid, d] : waterDamage_) w.push_back({uid, d.amount, d.frames});
        out["waterDamage"] = std::move(w);
    }
    if (flinch_.playing || flinch_.weight > 0) { // the script flinch overlay (only while it shows: other saves keep their bytes)
        nlohmann::json section = nlohmann::json::array();
        for (const auto& l : flinchAnim_.layerStates())
            section.push_back({clipName(l.clip), l.time, l.rate, l.fade, l.elapsed, l.loop});
        const FlinchState& f = flinch_;
        out["flinch"] = {f.playing, f.pattern, f.playingPattern, f.weight, f.target, f.step, std::move(section)};
    }
    if (!multibodyFixed_.empty()) out["multibodyFixed"] = multibodyFixed_; // (only once a script fixed one)
    saveRigidJoints(out);
    return out;
}

// Environment switches and mechanisms. A New Game or a save predating runtime state starts with the authored defaults.
void World::restoreWorldRuntime(const nlohmann::json& j) {
    const auto v = [](const nlohmann::json& a) { return vec3(a.at(0).get<float>(), a.at(1).get<float>(), a.at(2).get<float>()); };
    std::map<int32_t, float> lo, hi;
    if (const auto h = j.find("hingeLimits"); h != j.end()) h->at(0).get_to(lo), h->at(1).get_to(hi);
    auto terrain = j.value("terrain", decltype(terrainStates_){});
    auto lights = j.value("lights", decltype(lightStates_){});
    auto disabled = j.value("disabledMarkup", decltype(disabledMarkup_){});
    // The unit was just loaded with the previous session's switches. Reset missing keys to the authored state too.
    const bool rebuild = !waterStates_.empty() || terrain != terrainStates_ || disabled != disabledMarkup_;
    if (lights != lightStates_) lightStates_ = std::move(lights), ++lightsVersion_;
    if (terrain != terrainStates_) terrainStates_ = std::move(terrain), ++terrainVersion_;
    disabledMarkup_ = std::move(disabled);
    waterStates_.clear(); // scripted water levels (older saves: none)
    for (const auto& e : j.value("water", nlohmann::json::array()))
        waterStates_[e.at(0).get<int32_t>()] = {e.at(1).get<float>(), e.at(2).get<float>(), e.at(3).get<float>(), e.at(4).get<int16_t>(),
                                                e.at(5).get<int16_t>(), e.at(6).get<float>(), v(e.at(7)), v(e.at(8))};
    if (rebuild || !waterStates_.empty()) rebuildCollision();
    waterDamage_.clear(); // (the key only where a volume is armed)
    for (const auto& e : j.value("waterDamage", nlohmann::json::array()))
        waterDamage_[e.at(0).get<int32_t>()] = {e.at(1).get<float>(), e.at(2).get<float>()};
    multibodyLo_ = std::move(lo), multibodyHi_ = std::move(hi); // the hinges take them when the next sync builds them
    multibodyLimitOff_ = j.value("limitsOff", std::set<int32_t>{}); // older saves: every limit on
    multibodyFixed_ = j.value("multibodyFixed", std::set<int32_t>{});
    restoreRigidJoints(j);
    flinch_ = {}, flinchAnim_ = anim::AnimController(anims_.skeleton); // the script flinch overlay (the key only while it shows)
    if (const auto& f = j.value("flinch", nlohmann::json(nullptr)); f.is_array()) {
        flinch_ = {f.at(0).get<bool>(), f.at(1).get<uint32_t>(), f.at(2).get<uint32_t>(), f.at(3).get<float>(), f.at(4).get<float>(),
                   f.at(5).get<float>()};
        std::vector<anim::AnimController::Layer> section;
        for (const auto& l : f.at(6))
            section.push_back({l.at(0).is_null() ? nullptr : anims_.find(l.at(0).get<std::string>()), l.at(1).get<double>(),
                               l.at(2).get<float>(), l.at(3).get<float>(), l.at(4).get<float>(), l.at(5).get<bool>(), false, nullptr, 0});
        flinchAnim_.setLayers(std::move(section));
    }
    syncedObjects_ = ~size_t(0);
}

void World::restoreRuntime(const nlohmann::json& j) {
    cameraCut_ = false;
    blendOut_ = blendDuration_ = 0;
    splineCam_.reset();
    if (!j.is_object()) return restoreWorldRuntime(nlohmann::json::object());
    try {
        const auto v = [](const nlohmann::json& a) { return vec3(a.at(0).get<float>(), a.at(1).get<float>(), a.at(2).get<float>()); };
        const auto limits = [&](const nlohmann::json& a) {
            return OrbitState::Limits{v(a.at(0)), v(a.at(1)), a.at(2).get<float>(), a.at(3).get<float>(), a.at(4).get<float>()};
        };
        const auto& cam = j.at("camera");
        const auto& a = cam.at("orbit");
        OrbitState o;
        o.desired = v(a.at(0)), o.dist = a.at(1), o.speed = a.at(2), o.valid = a.at(3), o.yaw = a.at(4), o.pitch = a.at(5);
        o.from = limits(a.at(6)), o.now = limits(a.at(7)), o.mode = a.at(8), o.modeTime = a.at(9), o.idle = a.at(10);
        const auto moves = a.at(11).get<std::vector<float>>();
        if (moves.size() != 10) return;
        std::copy(moves.begin(), moves.end(), o.moves);
        o.lastPos = v(a.at(12)), o.hint = v(a.at(13));
        if (const auto& h = a.at(14); h.is_array()) o.hintMarkup = markupIndex(h.at(0).get<std::string>(), h.at(1).get<int>());
        else if (h.is_number()) o.hintMarkup = -2 - h.get<int>();
        const auto forces = [](const nlohmann::json& f) {
            return OrbitState::Forces{f.at(0).get<int>(),   f.at(1).get<int>(),   f.at(2).get<float>(), f.at(3).get<float>(),
                                      f.at(4).get<float>(), f.at(5).get<float>(), f.at(6).get<float>()};
        };
        if (a.size() > 17) o.yawForce = forces(a.at(15)), o.pitchForce = forces(a.at(16)), o.along = a.at(17);
        else o.mode = -1; // older saves: the next tick picks the mode's force sets afresh
        const auto inlineSet = [](const nlohmann::json& s) {
            OrbitState::InlineSet r{s.at(0).get<float>(), s.at(1).get<float>(), s.at(2).get<uint8_t>(), 0, {}};
            for (const auto& f : s.at(3))
                if (r.count < 2) r.force[r.count++] = {f.at(0).get<uint8_t>(), f.at(1).get<float>(), f.at(2).get<std::array<uint8_t, 64>>()};
            return r;
        };
        const auto trackerAdd = [&](const nlohmann::json& t) {
            return OrbitState::TrackerAdd{v(t.at(0)), v(t.at(1)), t.at(2).get<float>(), t.at(3).get<float>()};
        };
        if (a.size() > 21) // older saves: no trigger sets or offsets in flight
            o.yawInline = inlineSet(a.at(18)), o.pitchInline = inlineSet(a.at(19)), o.pivotAdd = trackerAdd(a.at(20)), o.lookAdd = trackerAdd(a.at(21));
        const auto override = [](const nlohmann::json& s) {
            OrbitState::Override r;
            for (int i = 0; i < 3; ++i) r.cur[i] = s.at(i).get<float>(), r.tgt[i] = s.at(3 + i).get<float>();
            r.clock = s.at(6).get<float>(), r.time = s.at(7).get<float>();
            return r;
        };
        if (a.size() > 26) { // older saves: no overrides; the limits' clock is the mode's; the triggers apply afresh
            o.yawOverride = override(a.at(22)), o.pitchOverride = override(a.at(23));
            o.limitTime = a.at(24), o.limitTo = v(a.at(25)), o.triggers = a.at(26).get<std::vector<int32_t>>();
        } else {
            o.limitTime = o.modeTime;
        }
        if (a.size() > 27) { // older saves: no focus points in flight
            const auto& fp = a.at(27);
            const auto list = [](const nlohmann::json& l) {
                std::vector<OrbitState::FocusEntry> r;
                for (const auto& e : l) r.push_back({e.at(0).get<std::string>(), e.at(1).get<int>(), e.at(2).get<float>(), e.at(3).get<float>()});
                return r;
            };
            o.focusIn = list(fp.at(0)), o.focusOut = list(fp.at(1));
            o.focusFlags = fp.at(2).get<std::vector<std::pair<std::string, int>>>(), o.focusBlend = fp.at(3).get<float>();
        }
        if (a.size() > 28) o.assist = a.at(28); // older saves: no camera assist turn in flight
        const auto& f = cam.at("focus");
        const std::optional<vec3> focus = f.is_null() ? std::nullopt : std::optional<vec3>(v(f));
        const auto l = cam.find("look"); // older saves: none, the look point starts on its goal
        const std::optional<vec3> look = l == cam.end() || l->is_null() ? std::nullopt : std::optional<vec3>(v(*l));
        CameraState c = cam_;
        c.position = v(cam.at("position")), c.target = v(cam.at("target")), c.yaw = cam.at("yaw"), c.pitch = cam.at("pitch");
        std::vector<vec3> hair;
        for (const auto& p : j.at("hair")) hair.push_back(v(p));
        const std::string playerUnit = j.at("playerUnit");
        const float air = j.at("air");
        const bool submerged = j.at("submerged");
        auto lo = j.at("hingeLimits").at(0).get<std::map<int32_t, float>>(), hi = j.at("hingeLimits").at(1).get<std::map<int32_t, float>>();
        std::vector<anim::AnimController::Layer> layers;
        for (const auto& l : j.at("anim")) {
            const auto clip = [&](const nlohmann::json& n) { return n.is_null() ? nullptr : anims_.find(n.get<std::string>()); };
            layers.push_back({clip(l.at(0)), l.at(1).get<double>(), l.at(2).get<float>(), l.at(3).get<float>(), l.at(4).get<float>(),
                              l.at(5).get<bool>(), l.at(6).get<bool>(), clip(l.at(7)), l.at(8).get<float>(),
                              l.size() > 9 && l.at(9).get<bool>()}); // older saves: no mirror
            if (l.size() > 11 && l.at(10).is_array() && l.at(11).is_array() &&
                l.at(10).size() < 256 && l.at(11).size() == l.at(10).size() + 1) {
                auto weights = l.at(11).get<std::vector<float>>();
                if (std::ranges::all_of(weights, [](float w) { return w >= 0 && w <= 1; })) {
                    for (const auto& name : l.at(10)) layers.back().partners.push_back(clip(name));
                    layers.back().weights = std::move(weights);
                }
            }
        }
        const double aimTime = j.at("aimTime");
        const auto bones = j.at("bones").get<std::vector<float>>();
        air_ = air, submerged_ = submerged;
        restoreWorldRuntime(j);
        focus_ = focus, lookPoint_ = look, orbit_ = o, cam_ = prevCam_ = c;
        playerUnit_ = playerUnit; // the scripts heard of this unit already: no level-load vt 13 again (World::tick)
        hair_.setState(hair);
        if (bones.size() == bones_.size() * 16)
            for (size_t i = 0; i < bones_.size(); ++i)
                for (int k = 0; k < 16; ++k) bones_[i][k / 4][k % 4] = bones[i * 16 + size_t(k)];
        prevBones_ = bones_;
        anim_.setLayers(std::move(layers));
        aimTime_ = aimTime;
        // Newer saves: the camera's roll / FOV, the blend out of a spline, a playing spline camera.
        if (cam.contains("up")) cam_.up = prevCam_.up = v(cam.at("up")), cam_.fovDeg = prevCam_.fovDeg = cam.at("fov").get<float>();
        if (const auto& b = cam.value("blendFrom", nlohmann::json(nullptr)); b.is_array()) {
            blendFrom_.position = v(b.at(0)), blendFrom_.target = v(b.at(1)), blendFrom_.up = v(b.at(2)), blendFrom_.fovDeg = b.at(3).get<float>();
            const float remaining = cam.at("blendOut").get<float>();
            const float duration = cam.value("blendDuration", 0.5f); // before 0.79 all returns took 0.5 s
            if (remaining > 0 && remaining <= duration && std::isfinite(duration))
                blendOut_ = remaining, blendDuration_ = duration;
        }
        const auto& sp = cam.value("spline", nlohmann::json(nullptr));
        const LoadedUnit* u = sp.is_object() ? findUnit(sp.at("unit").get<std::string>()) : nullptr;
        const size_t index = u ? sp.at("index").get<size_t>() : 0;
        if (u && index < u->data.cameraSplines.size() && !u->data.cameraSplines[index].camera.keys.empty()) {
            auto s = std::make_shared<SplineCamera>();
            s->unit = u->data.name, s->splines = u->data.cameraSplines, s->unitOffset = u->offset;
            s->spline = &s->splines[index];
            s->value = sp.at("value").get<uint32_t>();
            const vec3 offset = s->unitOffset + v3(s->spline->offset), lara = cameraSubjectPosition();
            const auto track = [&](SplineCamera::Track& t, const formats::CameraSplineTrack& data, float duration, const nlohmann::json& a) {
                setup(t, data, offset, duration, lara);
                t.state = a.at(0), t.resume = a.at(1), t.pause = a.at(2), t.time = a.at(3), t.u = a.at(4);
                t.node = std::min(a.at(5).get<size_t>(), data.keys.size() - 1);
                t.pos = v(a.at(6)) + s->unitOffset;
                t.events = &data.keys[t.node].events, t.next = a.at(7);
            };
            track(s->camera, s->spline->camera, 0, sp.at("camera"));
            s->hasTarget = s->spline->target && sp.at("target").is_array();
            if (s->hasTarget)
                track(s->target, *s->spline->target, s->spline->targetFitsCamera ? trackLength(s->spline->camera) : 0, sp.at("target"));
            s->selected = sp.value("selected", true);
            s->ended = sp.at("ended"), s->notified = sp.at("notified"), s->held = sp.at("held");
            const auto& f = sp.at("fov");
            s->fovMode = f.at(0), s->fov = f.at(1), s->fovTo = f.at(2), s->fovFrom = f.at(3), s->fovTime = f.at(4), s->fovDuration = f.at(5);
            splineCam_ = std::move(s);
        }
    } catch (const nlohmann::json::exception&) { // older / odd saves: as restore() seeded them
    }
}

} // namespace ou::game
