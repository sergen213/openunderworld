// CINE stream parsing and playback. Evidence: docs/formats/CINEMATICS.md.
#include "cine/Cine.hpp"
#include "formats/Formats.hpp"

#include "script/Script.hpp"
#include "physics/Physics.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>

namespace ou::cine {

using cdc::FormatError;

namespace {

uint32_t rd32(std::span<const uint8_t> b, size_t o) {
    uint32_t v;
    std::memcpy(&v, b.data() + o, 4);
    return v;
}

struct Reader {
    std::span<const uint8_t> b;
    size_t p = 0;
    void need(uint64_t n) const {
        if (n > b.size() - p) throw FormatError("cine: truncated at " + std::to_string(p));
    }
    uint32_t u32() { need(4); const uint32_t v = rd32(b, p); p += 4; return v; }
    float f32() { const uint32_t v = u32(); float f; std::memcpy(&f, &v, 4); return f; }
    void skip(uint64_t n) { need(n); p += n; }
};

glm::vec3 lerp3(const std::vector<float>& a, const std::vector<float>& b, uint32_t c, float t) {
    return glm::mix(glm::vec3(a[c], a[c + 1], a[c + 2]), glm::vec3(b[c], b[c + 1], b[c + 2]), t);
}

// R = Rz * Ry * Rx (0x49C6F0 Quaternion_FromEuler), in the exe's arithmetic: tru.exe's x87 runs at 24-bit precision (Direct3D 9's default FPU control word),
// so every product and sum rounds to float, in this order. Bit-close quaternions matter for the snap in slerp() below [O runtime: CINEMATICS.md §8].
glm::quat euler(const std::vector<float>& v, uint32_t c) {
    const float hx = v[c] * 0.5f, hy = v[c + 1] * 0.5f, hz = v[c + 2] * 0.5f;
    const float cx = float(std::cos(double(hx))), cy = float(std::cos(double(hy))), cz = float(std::cos(double(hz)));
    const float sx = float(std::sin(double(hx))), sy = float(std::sin(double(hy))), sz = float(std::sin(double(hz)));
    const float cycz = cy * cz, sysz = sy * sz;
    return glm::quat(cx * cycz + sx * sysz, sx * cycz - cx * sysz, cx * sy * cz + sx * cy * sz, cx * cy * sz - sx * sy * cz);
}

// 0x453F80 CinePlayer_SlerpRotation -> 0x49D860 (cdc quaternion slerp), in float: both flipped to w >= 0, the dot product summed as SSE does
// (x + (y + (z + w))); a dot of exactly 1.0f returns `b` unchanged, so a rotation that moves less than ~0.03 degrees a frame snaps to the next frame
// [O runtime: 001_pro_corridor's camera]; from 0.99999 a normalised linear blend, below that a true slerp; 0x49D130 normalises.
glm::quat slerp(glm::quat a, glm::quat b, float t) {
    if (a.w < 0) a = -a;
    if (b.w < 0) b = -b;
    float dot = a.x * b.x + (a.y * b.y + (a.z * b.z + a.w * b.w));
    if (dot < 0) b = -b, dot = -dot;
    if (dot == 1.0f) return b;
    float wa = 1.0f - t, wb = t;
    if (dot < 0.99999f) {
        const float angle = std::acos(dot), s = std::sin(angle);
        wa = std::sin(wa * angle) / s, wb = std::sin(t * angle) / s;
    }
    return glm::normalize(glm::quat(wa * a.w + wb * b.w, wa * a.x + wb * b.x, wa * a.y + wb * b.y, wa * a.z + wb * b.z));
}

} // namespace

std::vector<uint8_t> demux(std::span<const uint8_t> mul) {
    // MultiplexStream: 2048-byte header, then packets {u32 type, u32 size, u32, u32, size bytes}; 1 = cinematic.
    if (mul.size() < 2048) throw FormatError("mul: truncated header");
    std::vector<uint8_t> out;
    for (size_t o = 2048; o + 16 <= mul.size();) {
        const uint32_t type = rd32(mul, o), size = rd32(mul, o + 4);
        if (size > mul.size() - o - 16) throw FormatError("mul: truncated packet");
        if (type == 1) out.insert(out.end(), mul.begin() + long(o) + 16, mul.begin() + long(o + 16 + size));
        o += 16 + size;
    }
    return out;
}

Header parseHeader(std::span<const uint8_t> cine) {
    Reader r{cine};
    r.need(12);
    if (std::memcmp(cine.data(), "ENIC", 4) != 0) throw FormatError("cine: bad magic");
    r.p = 4;
    Header h;
    h.version = r.u32();
    const uint32_t headerSize = r.u32(); // bytes after the magic + version
    r.need(64);
    h.unitName.assign(reinterpret_cast<const char*>(cine.data() + r.p), strnlen(reinterpret_cast<const char*>(cine.data() + r.p), 64));
    r.p += 64;
    h.unitId = r.u32();
    uint64_t ch = 0;
    auto count = [&](uint64_t perItem) { // sanity bound before allocating
        const uint32_t n = r.u32();
        r.need(n * perItem);
        return n;
    };
    for (uint32_t i = 0, n = count(12); i < n; ++i, ch += 9) {
        Marker m;
        m.unit = r.u32(), m.intro = int32_t(r.u32()), m.channel = r.u32();
        h.markers.push_back(m);
    }
    for (uint32_t i = 0, n = count(32); i < n; ++i) {
        Instance in;
        in.intro = int32_t(r.u32()), in.alt = int32_t(r.u32());
        in.bones = r.u32();
        in.channel = r.u32();
        r.need(64ull * in.bones);
        for (uint32_t b = 0; b < in.bones; ++b) { // 4x4 floats (0x453630 CineReader_ReadBoneMatrix), translation dropped by the exe
            float m[16];
            for (float& f : m) f = r.f32();
            glm::mat4 fix = glm::transpose(glm::make_mat4(m)); // D3D rows = the images of the basis vectors: the file lists R^T for column vectors
            fix[0][3] = fix[1][3] = fix[2][3] = 0, fix[3] = glm::vec4(0, 0, 0, 1);
            in.boneFix.push_back(fix);
        }
        ch += 14ull * in.bones + 3;
        const uint32_t nLights = count(24);
        in.lightChannel = r.u32();
        for (uint32_t k = 0; k < nLights; ++k) {
            Light l;
            l.bone = r.u32(), l.type = r.u32(), l.flag = r.u32(), l.unk3 = r.u32(), l.unk4 = r.u32(), l.table = r.u32();
            in.lights.push_back(l);
        }
        ch += 10ull * nLights;
        in.vars = r.u32();
        in.varChannel = r.u32();
        ch += in.vars;
        h.instances.push_back(std::move(in));
    }
    for (uint32_t i = 0, n = count(4); i < n; ++i, ch += 16) h.cameras.push_back(r.u32());
    h.eventTarget = r.u32();
    for (uint32_t i = 0, n = count(8); i < n; ++i, ++ch) {
        Event e;
        e.id = r.u32(), e.channel = r.u32();
        h.events.push_back(e);
    }
    r.skip(4);
    if (r.p < uint64_t(headerSize) + 8)
        for (auto& in : h.instances) { // 7 dwords per instance
            glm::vec3 p, e;
            for (int k = 0; k < 3; ++k) p[k] = r.f32();
            for (int k = 0; k < 3; ++k) e[k] = r.f32();
            in.endPos = p, in.endRot = e, in.endUnit = r.u32();
        }
    if (r.p != uint64_t(headerSize) + 8) throw FormatError("cine: header size mismatch");
    if (ch > (1u << 20)) throw FormatError("cine: implausible channel count");
    h.channels = uint32_t(ch);
    h.framesOffset = r.p;
    return h;
}

Decoder::Decoder(std::span<const uint8_t> cine, const Header& h)
    : b_(cine), p_(h.framesOffset), runs_(h.channels), values_(h.channels, 0.0f) {}

bool Decoder::next() {
    if (done_ || p_ >= b_.size()) return done_ = true, false;
    Reader r{b_, p_};
    const size_t start = r.p;
    const uint32_t size = r.u32();
    const int32_t frame = int32_t(r.u32());
    if (frame == -1) {
        p_ = r.p;
        return terminated_ = done_ = true, false;
    }
    if (frame != frame_ + 1) throw FormatError("cine: frame " + std::to_string(frame) + " out of sequence");
    for (size_t c = 0; c < runs_.size(); ++c) {
        Run& run = runs_[c];
        if (run.left == 0) {
            const uint32_t v = r.u32();
            run.left = v & 0x0FFFFFFF;
            run.animated = (v & 0xF0000000) != 0;
            values_[c] = r.f32(); // first value of the run
        } else if (run.animated) {
            values_[c] = r.f32();
        }
        --run.left; // wraps for an (unobserved) zero-length run, as the exe's counter
    }
    const uint32_t subLen = r.u32();
    r.need(subLen);
    // Blobs >= 4095 bytes: the exe prints "bad subtitle data" instead (none in the retail data).
    subtitle_ = subLen < 0xFFF ? std::string_view(reinterpret_cast<const char*>(b_.data() + r.p), subLen) : std::string_view();
    r.p += subLen;
    r.skip((16 - r.p % 16) % 16);
    if (r.p - start != uint64_t(size) + 4) throw FormatError("cine: frame size mismatch at frame " + std::to_string(frame));
    p_ = r.p;
    frame_ = frame;
    return true;
}

Summary scan(std::span<const uint8_t> cine) {
    Summary s;
    s.header = parseHeader(cine);
    Decoder d(cine, s.header);
    while (d.next()) {
        locale::appendCineSubtitles(d.subtitleBlob(), d.frame(), s.subtitles);
        ++s.frames;
    }
    s.cleanEnd = !d.terminated() && d.offset() == cine.size();
    if (d.terminated()) {
        size_t p = d.offset() - 8; // the -1 frame's size field
        s.cleanEnd = true;
        for (; p + 16 <= cine.size() && s.cleanEnd; p += 16)
            s.cleanEnd = rd32(cine, p) == 12 && rd32(cine, p + 4) == 0xFFFFFFFF && rd32(cine, p + 8) == 0 && rd32(cine, p + 12) == 0;
        s.cleanEnd = s.cleanEnd && p == cine.size();
    }
    return s;
}

// ---- playback ---------------------------------------------------------------------------------------------

float CameraPose::verticalFov(float aspect) const { return 2.0f * std::atan(std::tan(horizontalFov * 0.5f) / aspect); }

Player::Player(std::vector<uint8_t> cine)
    : bytes_(std::move(cine)), header_(parseHeader(bytes_)), dec_(bytes_, header_) {
    restart();
}

void Player::restart() {
    dec_ = Decoder(bytes_, header_);
    pos_ = 0, frac_ = 0, finished_ = false, fresh_ = true, hold_ = false, clothResetFrame_ = -1;
    subs_.clear();
    if (!dec_.next()) throw FormatError("cine: no frames");
    cur_.assign(dec_.values().begin(), dec_.values().end());
    prev_ = cur_; // 0x453C00 Cine_ResetToFirstFrame: both halves start at the first values
    locale::appendCineSubtitles(dec_.subtitleBlob(), 0, subs_);
}

bool Player::seek(double pos) {
    // 0x457100 CinematicHandlerImpl::DecodeFrames sets the hold (+0xDC, 0x453CE0 CinePlayer_IsCutAhead) from the camera UpdateCamera picked on the previous
    // update (+0x6C), before this update picks again; the constructor (0x4542F0) zeroes +0x6C, so the first decode tests channel 0 + 10 [O runtime: 001_pro_corridor
    // holds frame 0 until frame 2 is decoded: its channel 10 is 1].
    const uint32_t holdCamera = fresh_ ? 0 : activeCamera();
    if (!fresh_) subs_.clear(); // frame 0's entries (decoded by the constructor) go out with the first seek
    fresh_ = false;
    pos_ = std::max(pos, pos_);
    const double whole = std::floor(pos_ + 1e-6); // n / 30 s * 30 may land just below n
    // Decode until the current frame is floor(pos) + 1 (0x457100 CinematicHandlerImpl::DecodeFrames), so values lerp from floor(pos).
    bool decoded = false;
    while (!finished_ && dec_.frame() <= int(whole)) {
        if (!dec_.next()) {
            finished_ = true;
            break;
        }
        decoded = true;
        prev_.swap(cur_);
        cur_.assign(dec_.values().begin(), dec_.values().end());
        locale::appendCineSubtitles(dec_.subtitleBlob(), dec_.frame(), subs_);
        // 0x457100: a cut ahead (the hold test below) also arms every track's cloth reset (+0x3C) for the frame after this one.
        if (!header_.cameras.empty() && (int(cur_[holdCamera + 10]) & 1) != 0) clothResetFrame_ = dec_.frame() + 1;
    }
    // Flag bit 0 of the camera's channel 10, truncated as the exe's fistp does; set only when frames were decoded.
    if (decoded) hold_ = !header_.cameras.empty() && (int(cur_[holdCamera + 10]) & 1) != 0;
    if (finished_) pos_ = std::min(pos_, double(dec_.frame()));
    frac_ = finished_ ? 1.0f : float(std::max(0.0, pos_ - whole));
    if (hold_ && !finished_) frac_ = 0; // the next frame starts a new shot: hold the old one until then
    return !finished_;
}

uint32_t Player::activeCamera() const { return header_.cameras.empty() ? 0 : header_.cameras[activeCameraIndex()]; }

float Player::value(uint32_t c) const { return prev_[c] + (cur_[c] - prev_[c]) * frac_; }

glm::quat Player::rotation(uint32_t c) const {
    // 0x454A90 CinePlayer_BuildTransform: while held, the previous frame's Euler angles as they are (0x49DD70), no slerp and so no snap [O runtime:
    // 030_med_yacht's held frames]; else 0x454970 with 0x453F80's slerp.
    if (hold_ && !finished_) return euler(prev_, c);
    return slerp(euler(prev_, c), euler(cur_, c), frac_);
}

glm::mat4 Player::transform(uint32_t c) const { // 0x454970 CinePlayer_BuildTransformLerp: scale columns of R(q), translation in row 3
    glm::mat4 m = glm::mat4_cast(rotation(c + 3));
    const glm::vec3 s = lerp3(prev_, cur_, c, frac_);
    m[0] *= s.x, m[1] *= s.y, m[2] *= s.z;
    m[3] = glm::vec4(lerp3(prev_, cur_, c + 6, frac_), 1.0f);
    return m;
}

size_t Player::activeCameraIndex() const {
    for (size_t k = 0; k < header_.cameras.size(); ++k) // 0x455910 CinematicHandlerImpl::UpdateCamera: the first camera whose flags have bit 2
        if (int(std::lround(cur_[header_.cameras[k] + 10])) & 4) return k;
    return 0;
}

CameraPose Player::camera() const {
    CameraPose p;
    if (header_.cameras.empty()) return p;
    const uint32_t c = activeCamera();
    const glm::mat4 m = origin * transform(c);
    // World = origin * M * Rx(-90 deg): the exe camera looks along its +Y, i.e. along M's -Z, up = M's +Y.
    p.position = glm::vec3(m[3]);
    p.forward = glm::normalize(-glm::vec3(m[2]));
    p.up = glm::normalize(glm::vec3(m[1]));
    p.horizontalFov = value(c + 9);
    p.cut = (int(std::lround(cur_[c + 10])) & 1) != 0;
    p.dof = (int(std::lround(cur_[c + 10])) & 64) != 0;
    p.focus = value(c + 11), p.fStop = value(c + 12), p.focalLength = value(c + 13);
    return p;
}

std::vector<glm::mat4> Player::bones(const Instance& in, const scene::Skeleton& sk) const {
    const size_t n = sk.bones.size(), animated = std::min<size_t>(in.bones, n);
    std::vector<glm::mat4> world(n), out(n);
    for (size_t b = 0; b < animated; ++b) {
        const uint32_t c = in.boneChannel(uint32_t(b));
        glm::mat4 local = transform(c);
        const int32_t parent = sk.bones[b].parent;
        const int flags = int(prev_[c + kBoneFlags]); // the exe reads the frame value, not the interpolated one
        glm::mat4 parentWorld = origin;
        if (parent >= 0 && size_t(parent) < b) {
            if (flags & 2) parentWorld = world[0];
            else {
                parentWorld = world[size_t(parent)];
                if (flags & 1) { // parent-scale compensation: columns scaled by 1 / parent scale, translation kept
                    const uint32_t pc = in.boneChannel(uint32_t(parent));
                    const glm::vec3 s = lerp3(prev_, cur_, pc, frac_);
                    local[0] /= s.x, local[1] /= s.y, local[2] /= s.z;
                }
            }
        }
        world[b] = parentWorld * local;
        out[b] = world[b] * (b < in.boneFix.size() ? in.boneFix[b] : glm::mat4(1.0f));
        out[b][3] = world[b][3];
    }
    for (size_t b = animated; b < n; ++b) { // bones the stream does not animate ride on their parent (0x454BD0 CinematicHandlerImpl::PoseInstance)
        const int32_t parent = sk.bones[b].parent;
        const glm::mat4 base = parent >= 0 && size_t(parent) < b ? out[size_t(parent)] : origin;
        out[b] = base * glm::translate(glm::mat4(1.0f), glm::vec3(sk.bones[b].pivot[0], sk.bones[b].pivot[1], sk.bones[b].pivot[2]));
    }
    return out;
}

std::vector<LightPose> Player::lights(const Instance& in, std::span<const glm::mat4> bones) const {
    std::vector<LightPose> out;
    const glm::mat4 flip = glm::mat4_cast(glm::quat(0, 1, 0, 0)); // (x, y, z, w) = (1, 0, 0, 0): Rx(180 deg)
    for (size_t i = 0; i < in.lights.size(); ++i) {
        const Light& l = in.lights[i];
        const uint32_t c = in.lightChannel + 10 * uint32_t(i);
        LightPose p;
        const int flags = int(std::lround(prev_[c + 5]));
        p.on = (flags & 1) != 0, p.bit2 = (flags & 4) != 0;
        p.type = l.type == 0 ? 2 : l.type == 1 ? 0 : 1;
        p.matrix = (l.bone < bones.size() ? bones[l.bone] : origin) * flip;
        p.colour = glm::vec3(value(c), value(c + 1), value(c + 2));
        p.intensity = value(c + 8);
        p.coneInner = value(c + 3), p.coneOuter = p.coneInner + value(c + 9);
        const uint32_t m7 = uint32_t(std::lround(prev_[c + 7]));
        p.mask = uint32_t(std::lround(prev_[c + 6])) | 0x83000000u, p.shadowMask = m7 | 0x83000000u;
        p.shadowMaskOn = m7 != 0;
        out.push_back(p);
    }
    return out;
}

void poseLight(scene::Light& l, bool templateShadow, const LightPose& p) {
    l.type = p.type == 1 ? 1 : 0;
    for (int i = 0; i < 3; ++i) {
        l.position[i] = p.on ? p.matrix[3][i] : 1e9f;
        l.color[i] = p.on ? p.colour[i] * p.intensity : 0.0f;
    }
    // Rows 0-2 of the light's matrix: light-space X, Y and the direction (the shadow map's view, 0x50B910 PCRenderLight_BuildRegisters).
    const glm::vec3 dir = glm::normalize(glm::vec3(p.matrix[2]));
    const glm::vec3 ax = glm::normalize(glm::vec3(p.matrix[0])), ay = glm::normalize(glm::vec3(p.matrix[1]));
    for (int i = 0; i < 3; ++i) l.direction[i] = dir[i], l.axes[0][i] = ax[i], l.axes[1][i] = ay[i];
    l.coneInner = p.coneInner, l.coneOuter = p.coneOuter;
    l.mask = p.mask; // reaches the receivers (MeshData::lightMask) it shares a bit with
    l.shadow = templateShadow && p.shadowMaskOn;
}

glm::vec3 Player::probeColour() const {
    glm::vec3 c(1.0f); // [U] the exe keeps the last stream's value where no instance writes a var (091, 242, 310 have none)
    for (const auto& in : header_.instances)
        for (uint32_t k = 0; k < std::min(in.vars, 3u); ++k) c[int(k)] = value(in.varChannel + k);
    return c;
}

std::vector<glm::vec4> Player::boneRows(const Instance& in) const {
    std::vector<glm::vec4> out(in.bones);
    for (uint32_t b = 0; b < in.bones; ++b) {
        const uint32_t c = in.boneChannel(b) + 10;
        out[b] = glm::vec4(value(c), value(c + 1), value(c + 2), value(c + 3));
    }
    return out;
}

DepthOfField depthOfField(float focus, float fStop, float focalLength) {
    // 0x4545C0 Cine_ComputeDepthOfField, arguments (table, c+11, c+12, c+13); FPU stack traced from the disassembly.
    const double a = focus, b = fStop, c = focalLength;
    DepthOfField d;
    const double q = 4.0 / b; // blur = 4 / f-stop clamped to [0, 4] (+inf -> 4 as the exe's compare)
    d.blur = q >= 4.0 || std::isnan(q) ? 4.0f : q < 0 ? 0.0f : float(q);
    const float k = d.blur * 0.1f;
    const float f = float(b * k * (a - c) / (c * c));
    const double p1 = std::clamp(f, -0.99f, 0.99f), p2 = std::clamp(f, -0.8f, 0.8f);
    const float nr = float(a / (p1 + 1)), fr = float(a / (1 - p2));
    d.near = nr * 3.1605f, d.far = fr * 3.1605f;
    for (int i = 0; i < 256; ++i) {
        const float depth = float(((256 - i) * double(nr) + i * double(fr)) * (1.0 / 256)); // lerp(nr, fr, i / 256)
        const float t = std::fabs(depth - float(a));
        const float x = float(t * c * c / (depth * b * (a - c)));
        const double v = double(x) / k * 255.0; // _ftol truncates; NaN / negative -> 0
        d.curve[size_t(i)] = v >= 255.0 ? 255 : v > 0 ? uint8_t(v) : 0;
    }
    return d;
}

double Clock::update(double dt, std::optional<double> audioSeconds) {
    if (!audioSeconds) return t_ += dt;
    if (*audioSeconds != audio_) audio_ = *audioSeconds, since_ = 0;
    else since_ += dt;
    // The mixer's position moves in whole chunks (~21 ms), so following it directly gives steps of 5, 21, 21, 17 ms at 60 Hz.
    // Run on wall time and pull the clock towards the estimate (time constant kPull); a larger gap snaps (a hitch) or holds (a stalled track).
    const double est = audio_ + std::min(since_, kSlack), err = est - t_;
    if (err > kSnap) return t_ = est;
    if (err < -kSnap) return t_ = std::max(t_, est - kSnap);
    return t_ = std::max(t_, std::min(t_ + dt + (1 - std::exp(-dt / kPull)) * err, audio_ + kSlack)); // never past the slack
}

glm::mat4 Player::originFromMarker(const Marker& m, const glm::mat4& markerIntroWorld) const {
    return markerIntroWorld * glm::inverse(transform(m.channel));
}

// ---- binding ----------------------------------------------------------------------------------------------

std::vector<std::string> unitCinematics(const cdc::Drm& unit) {
    std::vector<std::string> out;
    if (unit.sections.empty()) return out;
    const auto lv = cdc::sectionPointers(unit, 0);
    const auto data = lv.find(0x70);
    if (data == lv.end()) return out;
    const auto& d = unit.sections.at(data->second.section);
    const uint32_t base = data->second.offset;
    if (d.data.size() < base + 0x28C) return out;
    const uint32_t n = rd32(d.data, base + 0x1DC);
    const auto ptrs = cdc::sectionPointers(unit, data->second.section);
    const auto table = ptrs.find(base + 0x288);
    if (table == ptrs.end()) return out;
    const auto tp = cdc::sectionPointers(unit, table->second.section);
    for (uint32_t i = 0; i < n; ++i) {
        const auto s = tp.find(table->second.offset + 4 * i);
        if (s == tp.end()) throw FormatError("cinematic table entry " + std::to_string(i) + " not relocated");
        const auto& sd = unit.sections.at(s->second.section).data;
        if (s->second.offset >= sd.size()) throw FormatError("cinematic name out of range");
        const char* c = reinterpret_cast<const char*>(sd.data() + s->second.offset);
        out.emplace_back(c, strnlen(c, sd.size() - s->second.offset));
    }
    return out;
}

std::string introCinematic(const cdc::Drm& unit, uint32_t scriptId) {
    for (uint32_t i = 0; i < unit.sections.size(); ++i) {
        const auto& s = unit.sections[i];
        if (s.type != cdc::SectionType::Script || s.id != scriptId) continue;
        const auto t = script::parseScriptType(unit, i);
        for (const auto& m : t.members)
            if (m.typeId == kCinematicType && m.init) {
                const auto names = unitCinematics(unit);
                return *m.init < names.size() ? names[*m.init] : std::string();
            }
        return {};
    }
    return {};
}

scene::SceneData actorScene(const cdc::BigfileSet& bigfile, const std::string& object, uint32_t bones) {
    const std::string path = "pc-w\\" + object + ".drm";
    auto s = formats::loadDrmScene(bigfile, path);
    uint32_t model = 0;
    if (auto bytes = bigfile.read(path)) {
        const auto drm = cdc::parseDrm(std::move(*bytes));
        // Effect proxies (co_fx_*, fx_cine_lightning: oflags 0x40000000) draw nothing (0x5B5CA0 cdc::InstanceDrawable::GetDrawFlags); their skeleton carries
        // their effects.
        if (formats::objectFlags(drm) & formats::kObjectNoInstanceDraw) {
            s.meshes.clear();
            return s;
        }
        for (const uint32_t id : formats::objectRenderModels(drm))
            if ((model = id)) break;
    }
    // The instance wears another of its models when model 0's skeleton is short of the stream's bones (0x454BD0 CinematicHandlerImpl::PoseInstance would
    // skip it) and another has exactly them: ms_ani_sunsphere_plat's model 1 (33 bones) in 049_med_kraken_death [I].
    auto skeletonOf = [&](uint32_t id) -> const scene::Skeleton* {
        for (const auto& m : s.meshes)
            if (m.skeleton >= 0 && s.skeletons[size_t(m.skeleton)].renderModelId == id) return &s.skeletons[size_t(m.skeleton)];
        return nullptr;
    };
    if (const auto* k = skeletonOf(model); k && k->bones.size() < bones)
        for (const auto& o : s.skeletons)
            if (o.bones.size() == bones && skeletonOf(o.renderModelId)) {
                model = o.renderModelId;
                break;
            }
    const bool skinned = skeletonOf(model) != nullptr;
    std::erase_if(s.meshes, [&](const auto& m) {
        return skinned ? m.skeleton < 0 || s.skeletons[size_t(m.skeleton)].renderModelId != model : m.skeleton >= 0;
    });
    return s;
}

anim::HairSim actorCloth(const cdc::Drm& object, const scene::Skeleton& skeleton) {
    const auto base = formats::objectBaseSection(object);
    if (!base) return {};
    std::map<uint32_t, std::unordered_map<uint32_t, cdc::Pointer>> pointers; // per section
    auto follow = [&](cdc::Pointer at) -> std::optional<cdc::Pointer> {
        const auto& m = pointers.try_emplace(at.section, cdc::sectionPointers(object, at.section)).first->second;
        const auto p = m.find(at.offset);
        return p == m.end() ? std::nullopt : std::optional(p->second);
    };
    auto bytesAt = [&](cdc::Pointer at, uint32_t size) {
        const auto& d = object.sections.at(at.section).data;
        if (size_t(at.offset) + size > d.size()) throw FormatError("cloth data out of range");
        return d.data() + at.offset;
    };
    auto u32 = [&](cdc::Pointer at) { uint32_t v; std::memcpy(&v, bytesAt(at, 4), 4); return v; };
    auto f32 = [&](cdc::Pointer at) { float v; std::memcpy(&v, bytesAt(at, 4), 4); return v; };
    auto plus = [](cdc::Pointer p, uint32_t o) { return cdc::Pointer{p.section, p.offset + o}; };
    const auto cloth = follow({*base, 0x94});
    if (!cloth) return {};
    const auto modes = follow(plus(*cloth, 0xC)), sets = follow(plus(*cloth, 0x14)), shapeLists = follow(plus(*cloth, 0x1C));
    const uint32_t mode = u32(*cloth);
    if (!modes || !sets || mode >= u32(plus(*cloth, 0x10))) return {};
    const uint32_t setCount = u32(plus(*modes, 8 * mode));
    const auto setList = follow(plus(*modes, 8 * mode + 4));

    anim::HairParams params;
    params.iterations = 16; // as Lara's hair (game::laraHair)
    params.clampBody = false; // 0x459730 ChainClothGroup_BuildCollisionShapes copies each shape's radius verbatim (shape +0x68)
    std::vector<bool> active;
    std::set<uint32_t> usedShapeLists;
    for (uint32_t i = 0; setList && i < setCount; ++i) {
        const uint32_t index = u32(plus(*setList, 4 * i));
        if (index >= u32(plus(*cloth, 0x18))) continue;
        const auto set = plus(*sets, 0x34 * index);
        // 0x45CAE0: group gravity -g * 100 * 3.1605 / 30^2 per frame^2 (units/s^2: g * 100 * 3.1605), [5] substeps per update (group +0x3C; 0x4601C0
        // Cloth_SimulateSubsteps runs [5] x (1, 2 after a long step) substeps). 0x45FAB0 Cloth_SolveSubstep, per substep of s = h / [5] frames:
        // velocity *= (1 - damping)^s, then velocity += (target - position) * drive * (1 - 0.9^s) / s (0.9: 1 - group +0x2C, 0.1 from 0x4591C0
        // ChainCloth_SubmitGroupJob), so per update of h frames the drive adds [5]^2 * drive * (1 - 0.9^s) * (target - position) / h. On our 60 Hz
        // Verlet tick (h = 0.5, velocity per tick = velocity * h): damping 1 - (1 - d)^0.5, and a pull of [5]^2 * drive * (1 - 0.9^s) per tick
        // (HairGroupParams::stiffness moves the position, which carries into the velocity).
        constexpr float kTick = 0.5f;
        const float substeps = float(std::max(1u, u32(plus(set, 0x14))));
        const float drive = substeps * substeps * f32(plus(set, 0x1C)) * (1 - std::pow(0.9f, kTick / substeps));
        const anim::HairGroupParams g{f32(set) * 100.0f * 3.1605f, 1 - std::pow(1 - f32(plus(set, 4)), kTick), drive};
        const auto groups = follow(plus(set, 0x28));
        for (uint32_t k = 0; groups && k < u32(plus(set, 0x24)); ++k) {
            const uint8_t group = *bytesAt(plus(*groups, k), 1);
            if (group >= params.groups.size()) params.groups.resize(group + 1u), active.resize(group + 1u);
            params.groups[group] = g, active[group] = true;
        }
        const auto lists = follow(plus(set, 0x30));
        for (uint32_t k = 0; lists && k < u32(plus(set, 0x2C)); ++k) usedShapeLists.insert(u32(plus(*lists, 4 * k)));
    }
    // A shape end: reference kind 1 bone (its origin), 2 HInfo marker by its +6 id (0x458DB0 ChainCloth_UpdateCollisionShapes -> 0x46D7D0
    // Model_FindHInfoMarkerById) in its segment's frame. shortcut: markers of model 0 only (every cloth object's actor model in the survey).
    const auto markers = physics::loadObjectPhysics(object).hmarkers;
    auto shapeEnd = [&](uint8_t kind, const uint8_t* at) -> std::optional<std::pair<uint32_t, glm::vec3>> {
        uint16_t index;
        std::memcpy(&index, at, 2);
        if (kind == 1 && index < skeleton.bones.size()) return std::pair{uint32_t(index), glm::vec3(0)};
        if (kind == 2)
            for (const auto& m : markers)
                if (m.birthId == index && m.segment >= 0 && size_t(m.segment) < skeleton.bones.size()) return std::pair{uint32_t(m.segment), m.pos};
        return std::nullopt;
    };
    for (const uint32_t l : usedShapeLists) {
        if (!shapeLists || l >= u32(plus(*cloth, 0x20))) continue;
        const auto shapes = follow(plus(*shapeLists, 8 * l + 4));
        for (uint32_t k = 0; shapes && k < u32(plus(*shapeLists, 8 * l)); ++k) {
            const auto s = plus(*shapes, 0x14 * k);
            const uint8_t* b = bytesAt(s, 0x14);
            const auto a = shapeEnd(b[8], b + 0xA);
            const auto c = b[0] == 0 ? a : shapeEnd(b[0xC], b + 0xE); // kind 0 sphere: one point
            if (!a || !c) continue;
            const anim::HairCapsule cap{a->first, c->first, c->second, f32(plus(s, 0x10)), a->second};
            if (std::ranges::none_of(params.body, [&](const auto& o) {
                    return o.boneA == cap.boneA && o.boneB == cap.boneB && o.offsetA == cap.offsetA && o.offsetB == cap.offsetB && o.radius == cap.radius;
                }))
                params.body.push_back(cap);
        }
    }

    // Groups outside the mode's sets keep their animated (rigid) bones: drop their particles.
    const anim::HairRig all = anim::decodeHair(object, skeleton);
    anim::HairRig rig;
    std::vector<int32_t> kept(all.particles.size(), -1);
    for (size_t i = 0; i < all.particles.size(); ++i)
        if (all.particles[i].group < active.size() && active[all.particles[i].group])
            kept[i] = int32_t(rig.particles.size()), rig.particles.push_back(all.particles[i]);
    for (auto& p : rig.particles) p.pred = p.pred >= 0 ? kept[size_t(p.pred)] : -1;
    for (const auto& l : all.links)
        if (kept[l.a] >= 0 && kept[l.b] >= 0) rig.links.push_back({uint32_t(kept[l.a]), uint32_t(kept[l.b]), l.rest});
    if (rig.particles.empty()) return {};
    return anim::HairSim(rig, skeleton, std::move(params));
}

constexpr int kClothSettleTicks = 30; // 15 frames of 30 Hz on the 60 Hz tick

void ActorCloth::pose(std::span<glm::mat4> bones, double step, const Player& player) {
    if (sim.empty() || bones.empty()) return;
    // 0x454BD0 after posing: an instance with a chain cloth (attribute 0xE) resets it (0x45CC70, 0x45CA90) while the decoded frame (handler +0x2C) is 1,
    // and once its track's armed cut frame (+0x3C > 0) is reached; the track is then disarmed (-1).
    const int frame = player.decodedFrame(), cut = player.clothResetFrame();
    const bool cutReached = cut > 0 && cut <= frame && cut != consumedReset;
    if (fresh || frame == 1 || cutReached) {
        // 0x45BAA0 ChainCloth_ResetGroupToAnimPose puts the particles on the animated bones at rest, then 0x45CA90 ChainCloth_SimulateImmediate runs
        // 0x45D680 ChainCloth_Update once with a 15-frame step (+0x3E: substep factor 15) on this pose: the cloth starts the shot settled.
        sim.reset(bones, glm::mat4(1.0f)), time = 0;
        for (int tick = 0; tick < kClothSettleTicks; ++tick) sim.step(bones, glm::mat4(1.0f), 1.0f / 60);
        consumedReset = cut;
    }
    for (time += step; time >= 1.0 / 60; time -= 1.0 / 60) sim.step(bones, glm::mat4(1.0f), 1.0f / 60);
    sim.apply(bones, glm::mat4(1.0f));
    fresh = false;
}

} // namespace ou::cine
