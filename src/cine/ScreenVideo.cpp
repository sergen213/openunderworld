#include "cine/ScreenVideo.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace ou::cine {

std::span<const std::string_view> videoSources(std::string_view screenObject) {
    static constexpr std::array<std::string_view, 2> kYachtCall = {"zip", "co_alister"};
    return screenObject == "co_zip_laptop" ? std::span<const std::string_view>(kYachtCall) : std::span<const std::string_view>();
}

void SoftView::clear(uint32_t rgba) {
    for (size_t i = 0; i < size_t(w_) * h_; ++i) std::memcpy(&rgba_[i * 4], &rgba, 4);
    std::fill(depth_.begin(), depth_.end(), 1e30f);
}

namespace {
struct Clip {
    glm::vec4 p;
    glm::vec2 uv;
    float lit;
};

// Bilinear sample, repeat wrap.
glm::vec4 sample(const SoftView::Texture& t, float u, float v) {
    const float x = u * float(t.width) - 0.5f, y = v * float(t.height) - 0.5f;
    const float fx = std::floor(x), fy = std::floor(y);
    const float ax = x - fx, ay = y - fy;
    auto at = [&](int px, int py) {
        px = ((px % t.width) + t.width) % t.width, py = ((py % t.height) + t.height) % t.height;
        const uint8_t* p = &t.rgba[(size_t(py) * t.width + px) * 4];
        return glm::vec4(p[0], p[1], p[2], p[3]);
    };
    const int ix = int(fx), iy = int(fy);
    return glm::mix(glm::mix(at(ix, iy), at(ix + 1, iy), ax), glm::mix(at(ix, iy + 1), at(ix + 1, iy + 1), ax), ay);
}
} // namespace

void SoftView::draw(const glm::mat4& viewProj, const glm::vec3& toLight, const Draw& d) {
    if (d.vertices.empty()) return;
    std::vector<Clip> v(d.vertices.size());
    for (size_t i = 0; i < v.size(); ++i) {
        const auto& s = d.vertices[i];
        v[i].p = viewProj * glm::vec4(s.position[0], s.position[1], s.position[2], 1.0f);
        v[i].uv = {s.uv[0], s.uv[1]};
        const glm::vec3 n(s.normal[0], s.normal[1], s.normal[2]);
        v[i].lit = 0.45f + 0.55f * std::max(0.0f, glm::dot(glm::normalize(n), toLight));
    }
    for (size_t t = 0; t + 2 < d.indices.size(); t += 3) {
        const Clip* c[3] = {&v[d.indices[t]], &v[d.indices[t + 1]], &v[d.indices[t + 2]]};
        if (c[0]->p.w <= 0.01f || c[1]->p.w <= 0.01f || c[2]->p.w <= 0.01f) continue; // no near-plane clipping: the call's subjects sit well inside it
        glm::vec2 s[3];
        float iw[3];
        for (int k = 0; k < 3; ++k) {
            iw[k] = 1.0f / c[k]->p.w;
            s[k] = {(c[k]->p.x * iw[k] * 0.5f + 0.5f) * float(w_), (0.5f - c[k]->p.y * iw[k] * 0.5f) * float(h_)};
        }
        const float area = (s[1].x - s[0].x) * (s[2].y - s[0].y) - (s[2].x - s[0].x) * (s[1].y - s[0].y);
        if (area == 0.0f) continue;
        if (!d.doubleSided && area > 0.0f) continue; // y flipped to the screen: CCW front faces have negative area
        const int x0 = std::max(0, int(std::floor(std::min({s[0].x, s[1].x, s[2].x})))), x1 = std::min(w_ - 1, int(std::ceil(std::max({s[0].x, s[1].x, s[2].x}))));
        const int y0 = std::max(0, int(std::floor(std::min({s[0].y, s[1].y, s[2].y})))), y1 = std::min(h_ - 1, int(std::ceil(std::max({s[0].y, s[1].y, s[2].y}))));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const glm::vec2 p(float(x) + 0.5f, float(y) + 0.5f);
                float b[3];
                b[0] = ((s[1].x - p.x) * (s[2].y - p.y) - (s[2].x - p.x) * (s[1].y - p.y)) / area;
                b[1] = ((s[2].x - p.x) * (s[0].y - p.y) - (s[0].x - p.x) * (s[2].y - p.y)) / area;
                b[2] = 1.0f - b[0] - b[1];
                if (b[0] < 0 || b[1] < 0 || b[2] < 0) continue;
                const float z = b[0] * c[0]->p.z * iw[0] + b[1] * c[1]->p.z * iw[1] + b[2] * c[2]->p.z * iw[2];
                float& zb = depth_[size_t(y) * w_ + x];
                if (z >= zb) continue;
                const float pw = b[0] * iw[0] + b[1] * iw[1] + b[2] * iw[2]; // perspective-correct weights
                glm::vec2 uv(0);
                float lit = 0;
                for (int k = 0; k < 3; ++k) uv += c[k]->uv * (b[k] * iw[k] / pw), lit += c[k]->lit * (b[k] * iw[k] / pw);
                glm::vec4 col(160, 160, 160, 255);
                if (d.texture && d.texture->width > 0) col = sample(*d.texture, uv.x, uv.y);
                if (d.alphaRef && col.a < float(d.alphaRef)) continue;
                zb = z;
                uint8_t* o = &rgba_[(size_t(y) * w_ + x) * 4];
                for (int k = 0; k < 3; ++k) o[k] = uint8_t(std::clamp(col[k] * lit, 0.0f, 255.0f));
                o[3] = 255;
            }
    }
}

glm::mat4 videoViewProj(const glm::vec3& lo, const glm::vec3& hi) {
    constexpr float kFov = glm::radians(30.0f), kMargin = 25.0f;
    const float aspect = float(kVideoWidth) / float(kVideoHeight);
    const glm::vec3 half = (hi - lo) * 0.5f + glm::vec3(kMargin);
    const glm::vec3 focus = (lo + hi) * 0.5f + glm::vec3(0, 0, 0.05f * (hi.z - lo.z)); // looking up a little: bones sit inside the body, the heads reach above the top bone
    const float tanV = std::tan(kFov * 0.5f);
    const float dist = std::max(half.z / tanV, half.x / (tanV * aspect)) + half.y; // the box's near face is half.y closer than its middle
    const glm::mat4 view = glm::lookAt(focus + glm::vec3(0, dist, 0), focus, glm::vec3(0, 0, 1)); // cdc worlds are z-up
    return glm::perspective(kFov, aspect, 10.0f, 20000.0f) * view;
}

} // namespace ou::cine
