// ou-game cutscene inspection. Docs: docs/formats/CINEMATICS.md "Inspecting a cutscene".
#include "app/game/CineInspect.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>

#include <SDL3/SDL.h>
#include <glm/gtc/constants.hpp>

namespace ou::app {

namespace {

// Debug line colours (RGBA8, little-endian: 0xAABBGGRR).
constexpr uint32_t kActorBoneColour = 0xFFFFFF00, kLaraBoneColour = 0xFFFF00FF;
constexpr uint32_t kRootAxisXColour = 0xFF0000FF, kRootAxisYColour = 0xFF00FF00, kRootAxisZColour = 0xFFFF0000;
constexpr uint32_t kLightColour = 0xFF00C0FF, kCameraPathColour = 0xFF00FFFF;
constexpr float kLightOffPosition = 1e8f; // posed lights that are off sit at 1e9 (Cinematic.cpp poseLight)
// A camera's flags channel (channel base + 10) and its bits (cine::CameraPose; CINEMATICS.md "Cameras").
constexpr uint32_t kCameraFlagsChannel = 10;
constexpr int kCameraFlagCut = 1, kCameraFlagActive = 4, kCameraFlagLightProbe = 8;

void addDebugLine(std::vector<render::DebugLine>& out, glm::vec3 from, glm::vec3 to, uint32_t colour) {
    out.push_back({{from.x, from.y, from.z}, {to.x, to.y, to.z}, colour});
}

// Any unit vector at right angles to `direction`.
glm::vec3 perpendicularTo(glm::vec3 direction) {
    return glm::normalize(glm::cross(direction, std::abs(direction.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0)));
}

template <typename... Args> void addPanelLine(std::vector<std::string>& out, const char* format, Args... args) {
    char text[256];
    std::snprintf(text, sizeof text, format, args...);
    out.emplace_back(text);
}

} // namespace

CineInspect::CineInspect(std::string name, std::span<const uint8_t> mul, std::vector<InspectActor> actors, std::function<void(cine::Player&)> placePlayer,
                         int language, bool shown, int startFrame)
    : name_(std::move(name)), mulBytes_(mul), actors_(std::move(actors)), placePlayer_(std::move(placePlayer)), language_(language), shown_(shown || startFrame >= 0) {
    if (startFrame >= 0) pendingSeekFrame_ = startFrame;
}

void CineInspect::scanStream() {
    if (streamScanned_) return;
    streamScanned_ = true;
    try { // a second player through the whole stream, frame by frame (frac 0: value() is that frame's)
        cine::Player scanPlayer(cine::demux(mulBytes_));
        const auto& cameraChannels = scanPlayer.header().cameras;
        for (int frame = 0;; ++frame) {
            const bool more = scanPlayer.seek(frame);
            if (placePlayer_) placePlayer_(scanPlayer);
            ScannedFrame scannedFrame;
            if (!cameraChannels.empty()) {
                size_t cameraIndex = 0;
                while (cameraIndex < cameraChannels.size() &&
                       !(int(std::lround(scanPlayer.value(cameraChannels[cameraIndex] + kCameraFlagsChannel))) & kCameraFlagActive))
                    ++cameraIndex;
                const uint32_t cameraChannel = cameraChannels[cameraIndex < cameraChannels.size() ? cameraIndex : 0];
                scannedFrame.cameraPosition = glm::vec3((scanPlayer.origin * scanPlayer.transform(cameraChannel))[3]);
                scannedFrame.startsShot = (int(std::lround(scanPlayer.value(cameraChannel + kCameraFlagsChannel))) & kCameraFlagCut) != 0;
            }
            scannedFrames_.push_back(scannedFrame);
            for (const auto& subtitle : scanPlayer.newSubtitles())
                if (subtitle.language == language_) languageSubtitles_.push_back(subtitle);
            if (!more) break;
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ou-game: cinematic %s inspect: %s\n", name_.c_str(), e.what());
    }
}

bool CineInspect::handleEvent(const SDL_Event& e) {
    if (e.type != SDL_EVENT_KEY_DOWN) return false;
    const bool repeat = e.key.repeat;
    const SDL_Keycode key = e.key.key;
    if (key == SDLK_F9) {
        if (!repeat) shown_ = !shown_;
        return true;
    }
    if (!shown_) return false;
    if (key >= SDLK_0 && key <= SDLK_9) return typedSeekDigits_ += char('0' + (key - SDLK_0)), true;
    switch (key) {
    case SDLK_SPACE:
    case SDLK_P: if (!repeat) pauseToggleRequested_ = !pauseToggleRequested_; return true;
    case SDLK_RIGHT:
    case SDLK_PERIOD: ++pendingStepFrames_; return true;
    case SDLK_LEFT:
    case SDLK_COMMA: --pendingStepFrames_; return true;
    case SDLK_PAGEDOWN: pendingStepFrames_ += 30; return true;
    case SDLK_PAGEUP: pendingStepFrames_ -= 30; return true;
    case SDLK_HOME: pendingSeekFrame_ = 0; return true;
    case SDLK_END: pendingSeekFrame_ = 1e9; return true; // clamped to the last frame
    case SDLK_R: if (!repeat) restartRequested_ = true; return true;
    case SDLK_BACKSPACE: if (!typedSeekDigits_.empty()) typedSeekDigits_.pop_back(); return true;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        if (!typedSeekDigits_.empty()) pendingSeekFrame_ = std::atof(typedSeekDigits_.c_str()), typedSeekDigits_.clear();
        return true;
    default: return false;
    }
}

std::optional<CineInspect::Timing> CineInspect::streamTimeOverride(cine::Player& player, double dt) {
    if (restartRequested_) { // back to synced playback from frame 0
        restartRequested_ = pauseToggleRequested_ = drivesStreamTime_ = paused_ = false, pendingStepFrames_ = 0, pendingSeekFrame_.reset();
        player.restart();
        return Timing{0, 0, true};
    }
    if (!drivesStreamTime_ && !pauseToggleRequested_ && !pendingStepFrames_ && !pendingSeekFrame_) return std::nullopt;
    scanStream();
    if (!drivesStreamTime_) drivesStreamTime_ = true, manualPosition_ = player.position(), paused_ = false;
    const double positionBefore = manualPosition_;
    if (pauseToggleRequested_) paused_ = !paused_;
    if (pendingSeekFrame_) manualPosition_ = *pendingSeekFrame_, paused_ = true;
    if (pendingStepFrames_) manualPosition_ = std::floor(manualPosition_ + 1e-6) + pendingStepFrames_, paused_ = true;
    if (!paused_) manualPosition_ += dt * cine::kFps;
    pauseToggleRequested_ = false, pendingStepFrames_ = 0, pendingSeekFrame_.reset();
    const double lastFrame = scannedFrames_.empty() ? 1e9 : double(scannedFrames_.size() - 1);
    manualPosition_ = std::clamp(manualPosition_, 0.0, lastFrame);
    if (manualPosition_ >= lastFrame) paused_ = true; // held on the last frame instead of ending (Esc leaves)
    if (manualPosition_ < player.position() - 1e-9) player.restart();
    return Timing{manualPosition_ / cine::kFps, std::max(0.0, manualPosition_ - positionBefore) / cine::kFps, false};
}

void CineInspect::draw(const cine::Player& player, std::span<const scene::Light> lights, const locale::SubtitleTicker& ticker,
                       std::span<const std::pair<int, uint32_t>> pendingEvents, std::vector<std::string>& overlay,
                       std::vector<render::DebugLine>& lines) {
    if (!shown_) return;
    scanStream();
    const auto& header = player.header();
    const int frame = player.frame(), totalFrames = int(scannedFrames_.size());
    addPanelLine(overlay, "!CINE INSPECT %s  [%s%s]", name_.c_str(), !drivesStreamTime_ ? "playing, clock on the sound track" : paused_ ? "paused" : "playing",
        drivesStreamTime_ ? ", inspector time, no sound" : "");
    addPanelLine(overlay, "frame %d / %d  pos %.2f  %.2f s / %.2f s", frame, totalFrames, player.position(), player.position() / cine::kFps,
        std::max(0, totalFrames - 1) / cine::kFps);

    // Camera and shot.
    if (!header.cameras.empty()) {
        const size_t cameraIndex = player.activeCameraIndex();
        const uint32_t cameraChannel = header.cameras[cameraIndex];
        const int cameraFlags = int(std::lround(player.raw(cameraChannel + kCameraFlagsChannel)));
        const auto pose = player.camera();
        addPanelLine(overlay, "camera %zu/%zu (channel %u)  flags 0x%02X%s%s  hfov %.1f deg", cameraIndex, header.cameras.size(), cameraChannel,
            cameraFlags, cameraFlags & kCameraFlagCut ? " CUT" : "", cameraFlags & kCameraFlagLightProbe ? " probe" : "", glm::degrees(pose.horizontalFov));
        addPanelLine(overlay, "  pos (%.0f, %.0f, %.0f)  yaw %.1f pitch %.1f deg  up (%.2f, %.2f, %.2f)", pose.position.x, pose.position.y,
            pose.position.z, glm::degrees(std::atan2(pose.forward.y, pose.forward.x)), glm::degrees(std::asin(std::clamp(pose.forward.z, -1.0f, 1.0f))),
            pose.up.x, pose.up.y, pose.up.z);
        if (pose.dof) addPanelLine(overlay, "  DOF focus %.0f  f-stop %.1f  focal %.0f", pose.focus, pose.fStop, pose.focalLength);
    } else addPanelLine(overlay, "no cameras (voice-line stream)");
    int shotStart = 0, shotNumber = 0, nextCut = totalFrames;
    for (int f = 1; f < totalFrames; ++f)
        if (scannedFrames_[size_t(f)].startsShot) {
            if (f <= frame) shotStart = f, ++shotNumber;
            else {
                nextCut = f;
                break;
            }
        }
    if (totalFrames > 0)
        addPanelLine(overlay, "shot %d: frames %d-%d  next cut %s", shotNumber, shotStart, nextCut - 1,
            nextCut < totalFrames ? std::to_string(nextCut).c_str() : "none");

    // Subtitles and events.
    const auto nextSubtitle =
        std::find_if(languageSubtitles_.begin(), languageSubtitles_.end(), [&](const auto& subtitle) { return subtitle.frame > frame; });
    addPanelLine(overlay, "subtitles \"%.60s\" / \"%.60s\"  next %s", ticker.top().c_str(), ticker.bottom().c_str(),
        nextSubtitle != languageSubtitles_.end() ? ("at frame " + std::to_string(nextSubtitle->frame)).c_str() : "none");
    std::string eventText;
    for (const auto& streamEvent : header.events)
        eventText += " id " + std::to_string(streamEvent.id) + " ch " + std::to_string(streamEvent.channel) + "=" +
                     std::to_string(player.raw(streamEvent.channel));
    for (const auto& [eventFrame, eventId] : pendingEvents)
        eventText += " | pending id " + std::to_string(eventId) + " at frame " + std::to_string(eventFrame);
    addPanelLine(overlay, "events%s", eventText.empty() ? " none" : eventText.c_str());

    // Actors: rows, skeletons, origins, lights.
    scene::Skeleton singleBoneSkeleton;
    singleBoneSkeleton.bones.resize(1);
    for (size_t actorIndex = 0; actorIndex < actors_.size(); ++actorIndex) {
        const auto& actor = actors_[actorIndex];
        const auto& skeleton = actor.skeleton ? *actor.skeleton : singleBoneSkeleton;
        const auto bones = player.bones(*actor.instance, skeleton);
        const glm::vec3 root(bones[0][3]);
        size_t lightsOn = 0;
        for (size_t lightIndex = 0; lightIndex < actor.instance->lights.size(); ++lightIndex) {
            if (actor.firstLight + lightIndex >= lights.size()) break;
            const auto& light = lights[actor.firstLight + lightIndex];
            const glm::vec3 lightPosition(light.position[0], light.position[1], light.position[2]);
            if (lightPosition.x > kLightOffPosition) continue;
            ++lightsOn;
            const glm::vec3 lightDirection = glm::normalize(glm::vec3(light.direction[0], light.direction[1], light.direction[2]));
            if (light.type == 1) { // spot: its outer cone, as far as its radius (at most 1500)
                const float coneLength = std::min(light.radius > 0 ? light.radius : 1500.0f, 1500.0f);
                const float coneRadius = coneLength * std::tan(std::min(light.coneOuter * 0.5f, 1.4f));
                const glm::vec3 sideAxis = perpendicularTo(lightDirection), upAxis = glm::cross(lightDirection, sideAxis);
                glm::vec3 previousRimPoint{};
                for (int segment = 0; segment <= 16; ++segment) {
                    const float angle = float(segment) * glm::two_pi<float>() / 16;
                    const glm::vec3 rimPoint =
                        lightPosition + lightDirection * coneLength + (sideAxis * std::cos(angle) + upAxis * std::sin(angle)) * coneRadius;
                    if (segment % 4 == 0) addDebugLine(lines, lightPosition, rimPoint, kLightColour);
                    if (segment) addDebugLine(lines, previousRimPoint, rimPoint, kLightColour);
                    previousRimPoint = rimPoint;
                }
            } else // point (and directional, which playback poses as point): a cross
                for (const glm::vec3 halfArm : {glm::vec3(30, 0, 0), glm::vec3(0, 30, 0), glm::vec3(0, 0, 30)})
                    addDebugLine(lines, lightPosition - halfArm, lightPosition + halfArm, kLightColour);
        }
        addPanelLine(overlay, "%zu intro %d %s  bones %u/%zu  meshes %zu  root (%.0f, %.0f, %.0f)  lights %zu (%zu on)", actorIndex, actor.instance->intro,
            actor.object.empty() ? "Lara" : actor.object.c_str(), actor.instance->bones, skeleton.bones.size(), actor.meshes, root.x, root.y, root.z,
            actor.instance->lights.size(), lightsOn);
        for (size_t bone = 1; bone < bones.size() && bone < skeleton.bones.size(); ++bone)
            if (const int32_t parent = skeleton.bones[bone].parent; parent >= 0 && size_t(parent) < bones.size())
                addDebugLine(lines, glm::vec3(bones[size_t(parent)][3]), glm::vec3(bones[bone][3]),
                             actor.instance->intro == -1 ? kLaraBoneColour : kActorBoneColour);
        const uint32_t axisColours[3] = {kRootAxisXColour, kRootAxisYColour, kRootAxisZColour};
        for (int axis = 0; axis < 3; ++axis) addDebugLine(lines, root, root + glm::normalize(glm::vec3(bones[0][axis])) * 40.0f, axisColours[axis]);
    }

    // The current shot's camera path.
    for (int f = shotStart + 1; f < nextCut && f < totalFrames; ++f)
        addDebugLine(lines, scannedFrames_[size_t(f - 1)].cameraPosition, scannedFrames_[size_t(f)].cameraPosition, kCameraPathColour);

    addPanelLine(overlay, "F9 hide  Space pause  Right/Left step  PgDn/PgUp 30  Home/End  digits+Enter seek%s%s  R restart  Esc skip",
        typedSeekDigits_.empty() ? "" : " > ", typedSeekDigits_.c_str());
}

} // namespace ou::app
