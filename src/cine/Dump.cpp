// Per-frame capture dump of a playing cinstream. Format: docs/formats/CINEMATICS.md "Frame dump".
#include "cine/Dump.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace ou::cine {

namespace {

nlohmann::json vec3Json(glm::vec3 v) { return nlohmann::json::array({v.x, v.y, v.z}); }

// A camera's flags channel (channel base + 10) and its bits (CameraPose).
constexpr uint32_t kCameraFlagsChannel = 10;
constexpr int kCameraFlagCut = 1, kCameraFlagDepthOfField = 64;

} // namespace

glm::vec3 eulerXyzOfRotation(const glm::mat4& matrix) {
    const glm::vec3 xAxis = glm::normalize(glm::vec3(matrix[0])), yAxis = glm::normalize(glm::vec3(matrix[1])),
                    zAxis = glm::normalize(glm::vec3(matrix[2]));
    // R = Rz(c) Ry(b) Rx(a): R(2,0) = -sin b, R(2,1) = sin a cos b, R(2,2) = cos a cos b, R(1,0) = cos b sin c, R(0,0) = cos b cos c
    // (glm columns: R(row, col) = axis[col][row]).
    const float sinB = std::clamp(-xAxis.z, -1.0f, 1.0f);
    const float cosB = std::sqrt(std::max(0.0f, 1.0f - sinB * sinB));
    if (cosB < 1e-6f) return {0.0f, std::asin(sinB), std::atan2(-yAxis.x, yAxis.y)}; // gimbal lock: x folded into z
    return {std::atan2(yAxis.z, zAxis.z), std::asin(sinB), std::atan2(xAxis.y, xAxis.x)};
}

FrameDump::FrameDump(std::string cutsceneId, int language) : cutsceneId_(std::move(cutsceneId)), language_(language) {
    json_ = {{"format", "ou-cine-dump"}, {"version", 1}, {"cutscene_id", cutsceneId_}, {"subtitle_language", language_},
             {"frames", nlohmann::json::array()}};
}

void FrameDump::record(const Player& player, std::span<const DumpActor> actors, float aspect, std::span<const uint32_t> eventsSent,
                       const nlohmann::json& world) {
    unrecordedEvents_.insert(unrecordedEvents_.end(), eventsSent.begin(), eventsSent.end());
    for (const auto& subtitle : player.newSubtitles())
        if (subtitle.language == language_) unrecordedSubtitles_.push_back(subtitle);
    const int frame = player.frame();
    if (frame == lastRecordedFrame_) return;
    lastRecordedFrame_ = frame;

    const auto& header = player.header();
    nlohmann::json actorRows = nlohmann::json::array();
    scene::Skeleton singleBoneSkeleton; // bone 0 needs no skeleton: no parent, the scene origin times its channels
    singleBoneSkeleton.bones.resize(1);
    for (const auto& instance : header.instances) {
        const auto drawn = std::find_if(actors.begin(), actors.end(), [&](const DumpActor& a) { return a.instance == &instance; });
        const glm::mat4 root = player.bones(instance, singleBoneSkeleton)[0];
        actorRows.push_back({
            {"instance_id", instance.intro},
            {"object", drawn != actors.end() && !drawn->object.empty() ? nlohmann::json(drawn->object) : nlohmann::json(nullptr)},
            {"root_position", vec3Json(glm::vec3(root[3]))},
            {"root_rotation_euler", vec3Json(eulerXyzOfRotation(root))},
            {"bone_count", instance.bones},
            {"model", drawn != actors.end() && drawn->renderModelId ? nlohmann::json(*drawn->renderModelId) : nlohmann::json(nullptr)},
        });
    }

    nlohmann::json camera = nullptr;
    if (!header.cameras.empty()) {
        const size_t cameraIndex = player.activeCameraIndex();
        const uint32_t cameraChannel = header.cameras[cameraIndex];
        const auto pose = player.camera();
        const int flags = int(std::lround(player.raw(cameraChannel + kCameraFlagsChannel)));
        camera = {
            {"index", cameraIndex},
            {"position", vec3Json(pose.position)},
            {"rotation_euler", vec3Json(eulerXyzOfRotation(player.origin * player.transform(cameraChannel)))},
            {"forward", vec3Json(pose.forward)},
            {"up", vec3Json(pose.up)},
            {"fov_h", pose.horizontalFov},
            {"fov_v", pose.verticalFov(aspect)},
            {"aspect", aspect},
            {"flags", flags},
            {"cut", (flags & kCameraFlagCut) != 0},
            {"depth_of_field", (flags & kCameraFlagDepthOfField) != 0
                                   ? nlohmann::json{{"focus", pose.focus}, {"f_stop", pose.fStop}, {"focal_length", pose.focalLength}}
                                   : nlohmann::json(nullptr)},
        };
    }

    nlohmann::json subtitles = nlohmann::json::array();
    std::erase_if(unrecordedSubtitles_, [&](const locale::CineSubtitle& subtitle) {
        if (subtitle.frame > frame) return false;
        subtitles.push_back({{"frame", subtitle.frame}, {"language", subtitle.language}, {"text", subtitle.text}});
        return true;
    });
    json_["frames"].push_back({
        {"cutscene_id", cutsceneId_},
        {"frame", frame},
        {"time", player.position() / kFps},
        {"position", player.position()},
        {"actors", std::move(actorRows)},
        {"camera", std::move(camera)},
        {"events", unrecordedEvents_},
        {"subtitles", std::move(subtitles)},
        {"world", world},
    });
    unrecordedEvents_.clear();
}

void FrameDump::write(const std::string& path) const {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("cannot write " + path);
    out << json_.dump(1) << '\n';
    if (!out) throw std::runtime_error("write failed: " + path);
}

} // namespace ou::cine
