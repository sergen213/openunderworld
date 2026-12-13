// hair::Groom: validation, binary cache, JSON description, TressFX 4.x .tfx/.tfxbone interop, strand utilities.
// The .tfx / .tfxbone layouts follow AMD TressFX 4.1 (MIT): third_party/tressfx/TressFXFileFormat.h and
// TressFXAsset::LoadHairData / LoadBoneData (TressFX commit ba0bdacd, src/TressFX/TressFXAsset.cpp:94-170, :401-470).
// The parsing code below is our own; no TressFX source is copied.
#include "hair/Groom.hpp"
#include "hair/RefSolver.hpp" // HairBraid hook: braidOffset

#include <TressFXFileFormat.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

static_assert(std::endian::native == std::endian::little, "groom binary format is little-endian");

namespace ou::hair {

namespace {

constexpr char kMagic[8] = {'O', 'U', 'H', 'A', 'I', 'R', 'G', 'R'};

[[noreturn]] void fail(const std::string& what) { throw std::runtime_error("groom: " + what); }

bool finite(const glm::vec4& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w); }
bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// ---- binary writer / reader --------------------------------------------------------------------------------------
struct Writer {
    std::vector<uint8_t> b;
    template <class T> void pod(const T& v) { const auto* p = reinterpret_cast<const uint8_t*>(&v); b.insert(b.end(), p, p + sizeof(T)); }
    void align() { b.resize((b.size() + 15) & ~size_t(15), 0); }
    template <class T> void array(const std::vector<T>& v) { // u32 count, u32 element size, data at the next 16-byte boundary
        pod(uint32_t(v.size())), pod(uint32_t(sizeof(T)));
        align();
        const auto* p = reinterpret_cast<const uint8_t*>(v.data());
        b.insert(b.end(), p, p + v.size() * sizeof(T));
        align();
    }
    void str(const std::string& s) { array(std::vector<char>(s.begin(), s.end())); }
};

struct Reader {
    std::span<const uint8_t> b;
    size_t at = 0;
    void need(size_t n) const { if (n > b.size() || at > b.size() - n) fail("truncated binary at byte " + std::to_string(at)); }
    template <class T> T pod() { need(sizeof(T)); T v; std::memcpy(&v, b.data() + at, sizeof(T)); at += sizeof(T); return v; }
    void align() { at = (at + 15) & ~size_t(15); if (at > b.size()) fail("truncated binary (alignment)"); }
    template <class T> std::vector<T> array(size_t maxCount = size_t(1) << 28) {
        const uint32_t n = pod<uint32_t>(), size = pod<uint32_t>();
        if (size != sizeof(T)) fail("element size " + std::to_string(size) + " != " + std::to_string(sizeof(T)) + " at byte " + std::to_string(at));
        if (n > maxCount) fail("array count " + std::to_string(n) + " out of range");
        align();
        need(size_t(n) * sizeof(T));
        std::vector<T> v(n);
        if (n) std::memcpy(v.data(), b.data() + at, size_t(n) * sizeof(T));
        at += size_t(n) * sizeof(T);
        align();
        return v;
    }
    std::string str() { const auto v = array<char>(1 << 16); return {v.begin(), v.end()}; }
};

void writeSim(Writer& w, const SimParams& s) {
    for (float f : {s.damping, s.localStiffness, s.globalStiffness, s.globalRange, s.lengthStiffness, s.gravity, s.vspCoeff,
                    s.vspAccelThreshold, s.friction, s.drag, s.buoyancy, s.windScale, s.wetScale, s.collisionMargin})
        w.pod(f);
    w.pod(int32_t(s.localIterations)), w.pod(int32_t(s.lengthIterations));
}
SimParams readSim(Reader& r) {
    SimParams s;
    for (float* f : {&s.damping, &s.localStiffness, &s.globalStiffness, &s.globalRange, &s.lengthStiffness, &s.gravity, &s.vspCoeff,
                     &s.vspAccelThreshold, &s.friction, &s.drag, &s.buoyancy, &s.windScale, &s.wetScale, &s.collisionMargin})
        *f = r.pod<float>();
    s.localIterations = r.pod<int32_t>(), s.lengthIterations = r.pod<int32_t>();
    return s;
}
void writeMat(Writer& w, const Material& m) {
    for (float f : {m.baseColorSrgb.x, m.baseColorSrgb.y, m.baseColorSrgb.z, m.melanin, m.redness, m.rootDarken, m.tipLighten,
                    m.roughnessR, m.shift, m.thicknessRoot, m.thicknessTip, m.wetDarken})
        w.pod(f);
}
Material readMat(Reader& r) {
    Material m;
    for (float* f : {&m.baseColorSrgb.x, &m.baseColorSrgb.y, &m.baseColorSrgb.z, &m.melanin, &m.redness, &m.rootDarken, &m.tipLighten,
                     &m.roughnessR, &m.shift, &m.thicknessRoot, &m.thicknessTip, &m.wetDarken})
        *f = r.pod<float>();
    return m;
}

// HairBraid hook: header flag bit 0 = every group record ends with followBraid (vec2). Unset for grooms without a braid,
// so their bytes and contentHash stay what version 1 always wrote.
constexpr uint32_t kFlagBraid = 1;
bool hasBraid(const Groom& g) { return std::any_of(g.groups.begin(), g.groups.end(), [](const Group& gr) { return gr.followBraid.x > 0; }); }

// Everything but the magic/version header and the trailing hash.
void writeBody(Writer& w, const Groom& g) {
    const bool braid = hasBraid(g);
    w.str(g.name);
    w.array(g.boneBind);
    w.pod(g.skeletonBones), w.pod(uint32_t(g.groups.size())), w.pod(uint32_t(g.colliders.size())), w.pod(uint32_t(g.presets.size()));
    for (const auto& gr : g.groups) {
        w.str(gr.name);
        w.pod(gr.pointsPerStrand), w.pod(uint32_t(gr.minQuality)), w.pod(gr.followPerGuide), w.pod(gr.followTipSpread), w.pod(gr.followCurl);
        writeSim(w, gr.sim);
        writeMat(w, gr.material);
        w.array(gr.restPositions), w.array(gr.influenceCount), w.array(gr.influenceBone), w.array(gr.influenceWeight);
        w.array(gr.rootTriangle), w.array(gr.rootBarycentric), w.array(gr.strandUV), w.array(gr.followRootOffsets);
        if (braid) w.pod(gr.followBraid); // HairBraid hook
    }
    for (const auto& c : g.colliders) {
        w.str(c.name);
        w.pod(uint32_t(c.kind)), w.pod(c.bone), w.pod(c.bone1), w.pod(c.p0), w.pod(c.p1), w.pod(c.radius), w.pod(c.groupMask);
    }
    for (const auto& p : g.presets) w.str(p.name), w.pod(uint32_t(p.quality)), w.pod(p.guideFraction), w.pod(p.followCount);
}

uint64_t fnv1a(std::span<const uint8_t> b) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (uint8_t c : b) h = (h ^ c) * 0x100000001B3ull;
    return h;
}

} // namespace

uint64_t Groom::contentHash() const {
    Writer w;
    w.pod(version);
    writeBody(w, *this);
    return fnv1a(w.b);
}

// ---- validation ----------------------------------------------------------------------------------------------------
std::vector<std::string> validate(const Groom& g, uint32_t bones) {
    std::vector<std::string> e;
    auto err = [&](const std::string& where, const std::string& what) { if (e.size() < 64) e.push_back(where + ": " + what); };
    if (g.version != kGroomVersion) err("groom", "version " + std::to_string(g.version) + " (expected " + std::to_string(kGroomVersion) + ")");
    if (!bones) bones = g.skeletonBones;
    if (g.groups.empty()) err("groom", "no groups");
    if (!g.boneBind.empty() && g.boneBind.size() != g.skeletonBones) err("groom", "boneBind size != skeletonBones");
    for (const auto& b : g.boneBind)
        if (!finite(b)) { err("groom", "non-finite boneBind"); break; }
    if (g.groups.size() > 32) err("groom", "more than 32 groups (collider group masks)");
    for (size_t gi = 0; gi < g.groups.size(); ++gi) {
        const Group& gr = g.groups[gi];
        const std::string at = "group " + std::to_string(gi) + " (" + gr.name + ")";
        const uint32_t pps = gr.pointsPerStrand;
        if (pps < 4 || pps > kMaxPointsPerStrand || !std::has_single_bit(pps)) { err(at, "pointsPerStrand " + std::to_string(pps) + " not a power of two in 4..64"); continue; }
        if (gr.restPositions.empty() || gr.restPositions.size() % pps) { err(at, "restPositions size " + std::to_string(gr.restPositions.size()) + " not a multiple of pointsPerStrand"); continue; }
        const uint32_t n = gr.guideCount();
        if (gr.influenceCount.size() != n) err(at, "influenceCount size != guide count");
        if (gr.influenceBone.size() != size_t(n) * kMaxInfluences) err(at, "influenceBone size != guides * 16");
        if (gr.influenceWeight.size() != size_t(n) * kMaxInfluences) err(at, "influenceWeight size != guides * 16");
        if (!gr.rootTriangle.empty() && gr.rootTriangle.size() != n) err(at, "rootTriangle size != guide count");
        if (gr.rootTriangle.size() != gr.rootBarycentric.size()) err(at, "rootBarycentric size != rootTriangle size");
        if (!gr.strandUV.empty() && gr.strandUV.size() != n) err(at, "strandUV size != guide count");
        if (gr.followRootOffsets.size() != size_t(n) * gr.followPerGuide) err(at, "followRootOffsets size != guides * followPerGuide");
        if (gr.minQuality < 1 || gr.minQuality > 5) err(at, "minQuality out of 1..5");
        if (!std::isfinite(gr.followTipSpread) || !std::isfinite(gr.followCurl)) err(at, "non-finite follow parameter");
        if (!(gr.followBraid.x >= 0 && gr.followBraid.x <= 64) || !(gr.followBraid.y > 0 && gr.followBraid.y <= 1))
            err(at, "followBraid cycles outside 0..64 or tie outside (0, 1]"); // HairBraid hook
        const auto& s = gr.sim;
        for (float f : {s.damping, s.localStiffness, s.globalStiffness, s.globalRange, s.lengthStiffness, s.friction})
            if (!(f >= 0 && f <= 1)) { err(at, "sim stiffness/damping/range/friction outside 0..1"); break; }
        if (s.localIterations < 0 || s.localIterations > 32 || s.lengthIterations < 0 || s.lengthIterations > 32) err(at, "sim iterations outside 0..32");
        for (float f : {s.gravity, s.vspCoeff, s.vspAccelThreshold, s.drag, s.buoyancy, s.windScale, s.wetScale, s.collisionMargin})
            if (!std::isfinite(f)) { err(at, "non-finite sim parameter"); break; }
        const auto& m = gr.material;
        if (!finite(m.baseColorSrgb) || !(m.thicknessRoot > 0) || !(m.thicknessTip >= 0) || !std::isfinite(m.shift) || !(m.roughnessR > 0 && m.roughnessR <= 1))
            err(at, "material: non-finite colour / shift, roughness outside (0, 1] or non-positive thickness");
        for (uint32_t i = 0; i < n && e.size() < 64; ++i) {
            const auto st = gr.strand(i);
            for (uint32_t k = 0; k < pps; ++k)
                if (!finite(st[k])) { err(at, "strand " + std::to_string(i) + " point " + std::to_string(k) + " not finite"); break; }
            if (st[0].w != 0) err(at, "strand " + std::to_string(i) + " root not pinned (w != 0)");
            for (uint32_t k = 1; k < pps; ++k)
                if (glm::length(glm::vec3(st[k]) - glm::vec3(st[k - 1])) < 1e-4f) { err(at, "strand " + std::to_string(i) + " has a zero-length segment"); break; }
            if (i < gr.influenceCount.size() && gr.influenceBone.size() == size_t(n) * kMaxInfluences && gr.influenceWeight.size() == gr.influenceBone.size()) {
                const uint32_t c = gr.influenceCount[i];
                if (c < 1 || c > kMaxInfluences) { err(at, "strand " + std::to_string(i) + " influenceCount " + std::to_string(c)); continue; }
                float sum = 0;
                for (uint32_t j = 0; j < kMaxInfluences; ++j) {
                    const float w = gr.influenceWeight[size_t(i) * kMaxInfluences + j];
                    const uint16_t b = gr.influenceBone[size_t(i) * kMaxInfluences + j];
                    if (j < c) {
                        if (!(w >= 0) || !std::isfinite(w)) err(at, "strand " + std::to_string(i) + " negative / non-finite weight");
                        if (bones && b >= bones) err(at, "strand " + std::to_string(i) + " bone " + std::to_string(b) + " >= skeleton bones " + std::to_string(bones));
                        sum += w;
                    } else if (w != 0 || b != 0) err(at, "strand " + std::to_string(i) + " unused influence slot not zero");
                }
                if (std::abs(sum - 1) > 1e-3f) err(at, "strand " + std::to_string(i) + " weights sum " + std::to_string(sum));
            }
            if (!gr.rootBarycentric.empty() && i < gr.rootBarycentric.size()) {
                const glm::vec2 b = gr.rootBarycentric[i];
                if (gr.rootTriangle[i] >= 0 && !(b.x >= -1e-4f && b.y >= -1e-4f && b.x + b.y <= 1 + 1e-4f)) err(at, "strand " + std::to_string(i) + " barycentric outside the triangle");
            }
        }
        for (const auto& o : gr.followRootOffsets)
            if (!finite(o)) { err(at, "non-finite follow offset"); break; }
    }
    for (size_t ci = 0; ci < g.colliders.size(); ++ci) {
        const Collider& c = g.colliders[ci];
        const std::string at = "collider " + std::to_string(ci) + " (" + c.name + ")";
        if (c.kind != Collider::Kind::Sphere && c.kind != Collider::Kind::Capsule) err(at, "unknown kind");
        if (!(c.radius > 0) || !std::isfinite(c.radius)) err(at, "radius not positive");
        if (!finite(c.p0) || !finite(c.p1)) err(at, "non-finite end point");
        if (c.bone < 0 || c.bone1 < -1 || (bones && (uint32_t(c.bone) >= bones || (c.bone1 >= 0 && uint32_t(c.bone1) >= bones)))) err(at, "bone index out of range");
    }
    for (const auto& p : g.presets)
        if (!(p.guideFraction > 0 && p.guideFraction <= 1) || p.quality < 1 || p.quality > 5) err("preset " + p.name, "guideFraction outside (0, 1] or quality outside 1..5");
    return e;
}

// ---- binary ----------------------------------------------------------------------------------------------------------
std::vector<uint8_t> saveBinary(const Groom& g) {
    Writer w;
    w.b.insert(w.b.end(), kMagic, kMagic + 8);
    w.pod(g.version), w.pod(hasBraid(g) ? kFlagBraid : 0u); // version, flags
    w.align();
    writeBody(w, g);
    w.pod(fnv1a(w.b)); // integrity check over everything before it
    return std::move(w.b);
}

Groom loadBinary(std::span<const uint8_t> bytes) {
    Reader r{bytes};
    r.need(8);
    if (std::memcmp(bytes.data(), kMagic, 8)) fail("not a groom binary (bad magic)");
    r.at = 8;
    Groom g;
    g.version = r.pod<uint32_t>();
    if (g.version != kGroomVersion) fail("unsupported version " + std::to_string(g.version)); // upgrade paths go here
    const uint32_t flags = r.pod<uint32_t>();
    if (flags & ~kFlagBraid) fail("unknown flags");
    r.align();
    if (bytes.size() < 8 || fnv1a(bytes.first(bytes.size() - 8)) != [&] { uint64_t h; std::memcpy(&h, bytes.data() + bytes.size() - 8, 8); return h; }())
        fail("checksum mismatch (corrupt file)");
    g.name = r.str();
    g.boneBind = r.array<glm::vec3>(4096);
    g.skeletonBones = r.pod<uint32_t>();
    const uint32_t ng = r.pod<uint32_t>(), nc = r.pod<uint32_t>(), np = r.pod<uint32_t>();
    if (ng > 32 || nc > 1024 || np > 64) fail("group / collider / preset count out of range");
    for (uint32_t i = 0; i < ng; ++i) {
        Group gr;
        gr.name = r.str();
        gr.pointsPerStrand = r.pod<uint32_t>(), gr.minQuality = uint8_t(r.pod<uint32_t>()), gr.followPerGuide = r.pod<uint32_t>();
        gr.followTipSpread = r.pod<float>(), gr.followCurl = r.pod<float>();
        gr.sim = readSim(r);
        gr.material = readMat(r);
        gr.restPositions = r.array<glm::vec4>(), gr.influenceCount = r.array<uint8_t>(), gr.influenceBone = r.array<uint16_t>();
        gr.influenceWeight = r.array<float>(), gr.rootTriangle = r.array<int32_t>(), gr.rootBarycentric = r.array<glm::vec2>();
        gr.strandUV = r.array<glm::vec2>(), gr.followRootOffsets = r.array<glm::vec4>();
        if (flags & kFlagBraid) gr.followBraid = r.pod<glm::vec2>(); // HairBraid hook
        g.groups.push_back(std::move(gr));
    }
    for (uint32_t i = 0; i < nc; ++i) {
        Collider c;
        c.name = r.str();
        const uint32_t kind = r.pod<uint32_t>();
        if (kind > 1) fail("unknown collider kind " + std::to_string(kind));
        c.kind = Collider::Kind(kind);
        c.bone = r.pod<int32_t>(), c.bone1 = r.pod<int32_t>(), c.p0 = r.pod<glm::vec3>(), c.p1 = r.pod<glm::vec3>();
        c.radius = r.pod<float>(), c.groupMask = r.pod<uint32_t>();
        g.colliders.push_back(std::move(c));
    }
    for (uint32_t i = 0; i < np; ++i) {
        Preset p;
        p.name = r.str(), p.quality = uint8_t(r.pod<uint32_t>()), p.guideFraction = r.pod<float>(), p.followCount = r.pod<uint32_t>();
        g.presets.push_back(std::move(p));
    }
    if (r.at + 8 != bytes.size()) fail("trailing bytes after the groom");
    if (const auto e = validate(g); !e.empty()) fail("invalid: " + e.front());
    return g;
}

// ---- JSON ------------------------------------------------------------------------------------------------------------
namespace {
using nlohmann::json;
template <int N> json flat(const std::vector<glm::vec<N, float>>& v) {
    json a = json::array();
    for (const auto& x : v)
        for (int i = 0; i < N; ++i) a.push_back(x[i]);
    return a;
}
template <int N> std::vector<glm::vec<N, float>> unflat(const json& a) {
    if (!a.is_array() || a.size() % N) fail("flat vec" + std::to_string(N) + " array size " + std::to_string(a.size()));
    std::vector<glm::vec<N, float>> v(a.size() / N);
    for (size_t i = 0; i < v.size(); ++i)
        for (int k = 0; k < N; ++k) v[i][k] = a[i * N + k].get<float>();
    return v;
}
json vec3j(const glm::vec3& v) { return json::array({v.x, v.y, v.z}); }
glm::vec3 vec3of(const json& j) { return {j.at(0).get<float>(), j.at(1).get<float>(), j.at(2).get<float>()}; }
SimParams simOf(const json& s, SimParams d) {
    d.damping = s.value("damping", d.damping), d.localStiffness = s.value("localStiffness", d.localStiffness);
    d.globalStiffness = s.value("globalStiffness", d.globalStiffness), d.globalRange = s.value("globalRange", d.globalRange);
    d.lengthStiffness = s.value("lengthStiffness", d.lengthStiffness), d.gravity = s.value("gravity", d.gravity);
    d.vspCoeff = s.value("vspCoeff", d.vspCoeff), d.vspAccelThreshold = s.value("vspAccelThreshold", d.vspAccelThreshold);
    d.friction = s.value("friction", d.friction), d.drag = s.value("drag", d.drag), d.buoyancy = s.value("buoyancy", d.buoyancy);
    d.localIterations = s.value("localIterations", d.localIterations), d.lengthIterations = s.value("lengthIterations", d.lengthIterations);
    d.windScale = s.value("windScale", d.windScale), d.wetScale = s.value("wetScale", d.wetScale);
    d.collisionMargin = s.value("collisionMargin", d.collisionMargin);
    return d;
}
Material materialOf(const json& m, Material d) {
    if (m.contains("baseColorSrgb")) d.baseColorSrgb = vec3of(m["baseColorSrgb"]);
    d.melanin = m.value("melanin", d.melanin), d.redness = m.value("redness", d.redness), d.rootDarken = m.value("rootDarken", d.rootDarken);
    d.tipLighten = m.value("tipLighten", d.tipLighten), d.roughnessR = m.value("roughnessR", d.roughnessR), d.shift = m.value("shift", d.shift);
    d.thicknessRoot = m.value("thicknessRoot", d.thicknessRoot), d.thicknessTip = m.value("thicknessTip", d.thicknessTip);
    d.wetDarken = m.value("wetDarken", d.wetDarken);
    return d;
}
} // namespace

SimParams parseSimParams(std::string_view text, const SimParams& base) {
    try { return simOf(json::parse(text), base); } catch (const nlohmann::json::exception& e) { fail(std::string("sim JSON: ") + e.what()); }
}
Material parseMaterial(std::string_view text, const Material& base) {
    try { return materialOf(json::parse(text), base); } catch (const nlohmann::json::exception& e) { fail(std::string("material JSON: ") + e.what()); }
}

std::string saveJson(const Groom& g) {
    json j{{"format", "ou-hair-groom"}, {"version", g.version}, {"name", g.name}, {"skeletonBones", g.skeletonBones}, {"boneBind", flat(g.boneBind)},
           {"units", "game units (316.056 per m), +Z up, character faces -Y, bind-pose model space"}};
    for (const auto& gr : g.groups) {
        const auto& s = gr.sim;
        const auto& m = gr.material;
        j["groups"].push_back(json{
            {"name", gr.name}, {"pointsPerStrand", gr.pointsPerStrand}, {"minQuality", gr.minQuality}, {"followPerGuide", gr.followPerGuide},
            {"followTipSpread", gr.followTipSpread}, {"followCurl", gr.followCurl},
            {"sim", {{"damping", s.damping}, {"localStiffness", s.localStiffness}, {"globalStiffness", s.globalStiffness},
                     {"globalRange", s.globalRange}, {"lengthStiffness", s.lengthStiffness}, {"gravity", s.gravity}, {"vspCoeff", s.vspCoeff},
                     {"vspAccelThreshold", s.vspAccelThreshold}, {"friction", s.friction}, {"drag", s.drag}, {"buoyancy", s.buoyancy},
                     {"localIterations", s.localIterations}, {"lengthIterations", s.lengthIterations}, {"windScale", s.windScale},
                     {"wetScale", s.wetScale}, {"collisionMargin", s.collisionMargin}}},
            {"material", {{"baseColorSrgb", vec3j(m.baseColorSrgb)}, {"melanin", m.melanin}, {"redness", m.redness}, {"rootDarken", m.rootDarken},
                          {"tipLighten", m.tipLighten}, {"roughnessR", m.roughnessR}, {"shift", m.shift}, {"thicknessRoot", m.thicknessRoot},
                          {"thicknessTip", m.thicknessTip}, {"wetDarken", m.wetDarken}}},
            {"restPositions", flat(gr.restPositions)}, {"influenceCount", gr.influenceCount}, {"influenceBone", gr.influenceBone},
            {"influenceWeight", gr.influenceWeight}, {"rootTriangle", gr.rootTriangle}, {"rootBarycentric", flat(gr.rootBarycentric)},
            {"strandUV", flat(gr.strandUV)}, {"followRootOffsets", flat(gr.followRootOffsets)}});
        if (gr.followBraid.x > 0) j["groups"].back()["followBraid"] = {gr.followBraid.x, gr.followBraid.y}; // HairBraid hook
    }
    j["colliders"] = json::array();
    for (const auto& c : g.colliders)
        j["colliders"].push_back({{"name", c.name}, {"kind", c.kind == Collider::Kind::Sphere ? "sphere" : "capsule"}, {"bone", c.bone},
                                  {"bone1", c.bone1}, {"p0", vec3j(c.p0)}, {"p1", vec3j(c.p1)}, {"radius", c.radius}, {"groupMask", c.groupMask}});
    j["presets"] = json::array();
    for (const auto& p : g.presets) j["presets"].push_back({{"name", p.name}, {"quality", p.quality}, {"guideFraction", p.guideFraction}, {"followCount", p.followCount}});
    return j.dump(1);
}

Groom loadJson(std::string_view text) {
    json j;
    try { j = json::parse(text); } catch (const std::exception& e) { fail(std::string("JSON parse: ") + e.what()); }
    if (j.value("format", "") != "ou-hair-groom") fail("JSON is not an ou-hair-groom description");
    Groom g;
    try {
        g.version = j.at("version").get<uint32_t>();
        if (g.version != kGroomVersion) fail("unsupported version " + std::to_string(g.version));
        g.name = j.value("name", "");
        g.skeletonBones = j.value("skeletonBones", 0u);
        g.boneBind = unflat<3>(j.value("boneBind", json::array()));
        for (const auto& jg : j.at("groups")) {
            Group gr;
            gr.name = jg.value("name", "");
            gr.pointsPerStrand = jg.at("pointsPerStrand").get<uint32_t>();
            gr.minQuality = jg.value("minQuality", uint8_t(1));
            gr.followPerGuide = jg.value("followPerGuide", 0u);
            gr.followTipSpread = jg.value("followTipSpread", gr.followTipSpread);
            gr.followCurl = jg.value("followCurl", gr.followCurl);
            if (jg.contains("sim")) gr.sim = simOf(jg["sim"], gr.sim);
            if (jg.contains("material")) gr.material = materialOf(jg["material"], gr.material);
            gr.restPositions = unflat<4>(jg.at("restPositions"));
            gr.influenceCount = jg.at("influenceCount").get<std::vector<uint8_t>>();
            gr.influenceBone = jg.at("influenceBone").get<std::vector<uint16_t>>();
            gr.influenceWeight = jg.at("influenceWeight").get<std::vector<float>>();
            gr.rootTriangle = jg.value("rootTriangle", std::vector<int32_t>{});
            gr.rootBarycentric = unflat<2>(jg.value("rootBarycentric", json::array()));
            gr.strandUV = unflat<2>(jg.value("strandUV", json::array()));
            gr.followRootOffsets = unflat<4>(jg.value("followRootOffsets", json::array()));
            if (jg.contains("followBraid")) { // HairBraid hook
                const auto b = jg["followBraid"].get<std::vector<float>>();
                if (b.size() != 2) fail("followBraid needs 2 numbers");
                gr.followBraid = {b[0], b[1]};
            }
            g.groups.push_back(std::move(gr));
        }
        for (const auto& jc : j.value("colliders", json::array())) {
            Collider c;
            c.name = jc.value("name", "");
            const std::string kind = jc.at("kind").get<std::string>();
            if (kind != "sphere" && kind != "capsule") fail("unknown collider kind " + kind);
            c.kind = kind == "sphere" ? Collider::Kind::Sphere : Collider::Kind::Capsule;
            c.bone = jc.at("bone").get<int32_t>(), c.bone1 = jc.value("bone1", -1);
            c.p0 = vec3of(jc.at("p0")), c.p1 = jc.contains("p1") ? vec3of(jc["p1"]) : c.p0;
            c.radius = jc.at("radius").get<float>(), c.groupMask = jc.value("groupMask", ~0u);
            g.colliders.push_back(std::move(c));
        }
        for (const auto& jp : j.value("presets", json::array()))
            g.presets.push_back({jp.at("name").get<std::string>(), jp.value("quality", uint8_t(3)), jp.value("guideFraction", 1.0f), jp.value("followCount", 0u)});
    } catch (const nlohmann::json::exception& e) { fail(std::string("JSON field: ") + e.what()); }
    if (const auto e = validate(g); !e.empty()) fail("invalid: " + e.front());
    return g;
}

Groom loadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) fail("cannot open " + path);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (path.size() >= 5 && path.compare(path.size() - 5, 5, ".json") == 0) return loadJson({reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    return loadBinary(bytes);
}

void saveFile(const Groom& g, const std::string& path) {
    // Write a temporary file, then rename: a crash never leaves a half-written groom.
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (path.size() >= 5 && path.compare(path.size() - 5, 5, ".json") == 0) f << saveJson(g);
        else { const auto b = saveBinary(g); f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size())); }
        if (!f) fail("cannot write " + tmp);
    }
    if (std::rename(tmp.c_str(), path.c_str())) fail("cannot rename " + tmp + " -> " + path);
}

// ---- TressFX -------------------------------------------------------------------------------------------------------
namespace {
// TressFXTFXFileHeader (third_party/tressfx/TressFXFileFormat.h): float version, u32 numHairStrands, u32 numVerticesPerStrand,
// u32 offsets (positions, strand UV, vertex UV, strand thickness, vertex colour), u32 reserved[32] = 160 bytes.
constexpr size_t kTfxHeader = 4 * 8 + 4 * 32;
static_assert(sizeof(TressFXTFXFileHeader) == kTfxHeader && offsetof(TressFXTFXFileHeader, offsetVertexPosition) == 12 &&
              offsetof(TressFXTFXFileHeader, offsetStrandUV) == 16);
template <class T> T rd(std::span<const uint8_t> b, size_t at) {
    if (at > b.size() || b.size() - at < sizeof(T)) fail("TressFX file truncated at byte " + std::to_string(at));
    T v; std::memcpy(&v, b.data() + at, sizeof(T)); return v;
}
} // namespace

Group importTfx(std::span<const uint8_t> tfx, std::span<const uint8_t> tfxbone, const std::vector<std::string>& boneNames, const TfxImport& opt) {
    const float version = rd<float>(tfx, 0);
    const uint32_t strands = rd<uint32_t>(tfx, 4), verts = rd<uint32_t>(tfx, 8);
    const uint32_t offPos = rd<uint32_t>(tfx, 12), offUV = rd<uint32_t>(tfx, 16);
    if (!(version >= 1 && version < 100)) fail(".tfx version " + std::to_string(version));
    if (verts < 4 || verts > kMaxPointsPerStrand || !std::has_single_bit(verts)) fail(".tfx numVerticesPerStrand " + std::to_string(verts));
    if (!strands || strands > (1u << 22)) fail(".tfx numHairStrands " + std::to_string(strands));
    if (offPos < kTfxHeader || offPos % 4) fail(".tfx position offset " + std::to_string(offPos));
    const size_t nv = size_t(strands) * verts;
    if (offPos > tfx.size() || (tfx.size() - offPos) / 16 < nv) fail(".tfx positions run past the end of the file");
    Group g;
    g.name = "tfx";
    g.pointsPerStrand = verts;
    g.restPositions.resize(nv);
    for (size_t i = 0; i < nv; ++i) {
        glm::vec4 p = rd<glm::vec4>(tfx, offPos + i * 16);
        glm::vec3 q = glm::vec3(p) * opt.scale;
        if (opt.yUp) q = {q.x, -q.z, q.y};
        // TressFX stores inverse mass in w with 0 for the immovable root vertices; keep it, force the root pinned.
        g.restPositions[i] = {q, i % verts == 0 ? 0.0f : (std::isfinite(p.w) && p.w >= 0 ? p.w : 1.0f)};
    }
    // Exporters emit duplicate points (zero-length segments, e.g. Ratboy_mohawk.tfx strand 185): respace such strands
    // evenly along their length; strands with no length at all (Ratboy_mohawk.tfx strand 435) are dropped.
    std::vector<uint8_t> drop(strands, 0);
    for (uint32_t s = 0; s < strands; ++s) {
        auto st = g.strand(s);
        std::vector<glm::vec3> pts;
        for (const auto& q : st) pts.emplace_back(q);
        const float L = polylineLength(pts);
        const float minSeg = std::max(L * 1e-3f, 2e-4f); // validate() rejects segments under 1e-4
        if (!(L / float(verts - 1) >= minSeg)) { drop[s] = 1; continue; } // no usable length: dropped below
        bool degenerate = false;
        for (size_t k = 1; k < pts.size(); ++k) degenerate |= glm::length(pts[k] - pts[k - 1]) < minSeg;
        if (!degenerate) continue;
        std::vector<glm::vec3> dedup{pts[0]};
        for (size_t k = 1; k < pts.size(); ++k)
            if (glm::length(pts[k] - dedup.back()) >= minSeg) dedup.push_back(pts[k]);
        if (dedup.size() < 2) dedup.push_back(pts.back());
        const auto r = resample(dedup, verts);
        for (uint32_t k = 0; k < verts; ++k) st[k] = {r[k], st[k].w};
    }
    if (offUV) {
        if (offUV > tfx.size() || (tfx.size() - offUV) / 8 < strands) fail(".tfx strand UVs run past the end of the file");
        g.strandUV.resize(strands);
        for (uint32_t i = 0; i < strands; ++i) g.strandUV[i] = rd<glm::vec2>(tfx, offUV + size_t(i) * 8);
    }
    g.influenceCount.assign(strands, 1);
    g.influenceBone.assign(size_t(strands) * kMaxInfluences, 0);
    g.influenceWeight.assign(size_t(strands) * kMaxInfluences, 0);
    for (uint32_t i = 0; i < strands; ++i) g.influenceWeight[size_t(i) * kMaxInfluences] = 1;
    auto compact = [&] {
        uint32_t o = 0;
        for (uint32_t s = 0; s < strands; ++s) {
            if (drop[s]) continue;
            std::copy_n(g.restPositions.begin() + size_t(s) * verts, verts, g.restPositions.begin() + size_t(o) * verts);
            std::copy_n(g.influenceBone.begin() + size_t(s) * kMaxInfluences, kMaxInfluences, g.influenceBone.begin() + size_t(o) * kMaxInfluences);
            std::copy_n(g.influenceWeight.begin() + size_t(s) * kMaxInfluences, kMaxInfluences, g.influenceWeight.begin() + size_t(o) * kMaxInfluences);
            g.influenceCount[o] = g.influenceCount[s];
            if (!g.strandUV.empty()) g.strandUV[o] = g.strandUV[s];
            ++o;
        }
        if (!o) fail(".tfx has no strand with a length");
        g.restPositions.resize(size_t(o) * verts), g.influenceBone.resize(size_t(o) * kMaxInfluences);
        g.influenceWeight.resize(size_t(o) * kMaxInfluences), g.influenceCount.resize(o);
        if (!g.strandUV.empty()) g.strandUV.resize(o);
        return g;
    };
    if (tfxbone.empty()) return compact();

    size_t at = 0;
    const int32_t nb = rd<int32_t>(tfxbone, at); at += 4;
    if (nb <= 0 || nb > 4096) fail(".tfxbone bone count " + std::to_string(nb));
    std::vector<int32_t> map(size_t(nb), -1);
    for (int32_t i = 0; i < nb; ++i) {
        const int32_t idx = rd<int32_t>(tfxbone, at), len = rd<int32_t>(tfxbone, at + 4);
        at += 8;
        if (idx < 0 || idx >= nb || len <= 0 || len > 128 || at + size_t(len) > tfxbone.size()) fail(".tfxbone bone entry " + std::to_string(i));
        std::string name(reinterpret_cast<const char*>(tfxbone.data() + at), size_t(len));
        name.resize(std::strlen(name.c_str())); // length includes the NUL
        at += size_t(len);
        const auto it = std::find(boneNames.begin(), boneNames.end(), name);
        if (it == boneNames.end()) fail(".tfxbone bone '" + name + "' not in the skeleton");
        map[size_t(idx)] = int32_t(it - boneNames.begin());
    }
    const int32_t ns = rd<int32_t>(tfxbone, at); at += 4;
    if (ns < 0 || uint32_t(ns) != strands) fail(".tfxbone strand count " + std::to_string(ns) + " != .tfx " + std::to_string(strands));
    for (int32_t s = 0; s < ns; ++s) {
        at += 4; // strand index (unused by TressFX too)
        uint8_t n = 0;
        float sum = 0;
        for (int j = 0; j < 4; ++j, at += 8) {
            const int32_t b = rd<int32_t>(tfxbone, at);
            const float w = rd<float>(tfxbone, at + 4);
            if (!(w > 0) || b < 0) continue;
            if (b >= nb || map[size_t(b)] < 0) fail(".tfxbone strand " + std::to_string(s) + " bone index " + std::to_string(b));
            g.influenceBone[size_t(s) * kMaxInfluences + n] = uint16_t(map[size_t(b)]);
            g.influenceWeight[size_t(s) * kMaxInfluences + n] = w;
            sum += w, ++n;
        }
        if (!n) fail(".tfxbone strand " + std::to_string(s) + " has no weight");
        for (int j = 0; j < n; ++j) g.influenceWeight[size_t(s) * kMaxInfluences + j] /= sum;
        g.influenceCount[size_t(s)] = n;
    }
    return compact();
}

std::vector<uint8_t> exportTfx(const Group& g) {
    const uint32_t n = g.guideCount();
    std::vector<uint8_t> b(kTfxHeader, 0);
    auto put = [&](size_t at, auto v) { std::memcpy(b.data() + at, &v, sizeof(v)); };
    put(0, 4.0f), put(4, n), put(8, g.pointsPerStrand);
    put(12, uint32_t(kTfxHeader));
    const auto* p = reinterpret_cast<const uint8_t*>(g.restPositions.data());
    b.insert(b.end(), p, p + g.restPositions.size() * sizeof(glm::vec4));
    if (!g.strandUV.empty()) {
        put(16, uint32_t(b.size()));
        const auto* u = reinterpret_cast<const uint8_t*>(g.strandUV.data());
        b.insert(b.end(), u, u + g.strandUV.size() * sizeof(glm::vec2));
    }
    return b;
}

std::vector<uint8_t> exportTfxBone(const Group& g, const std::vector<std::string>& boneNames) {
    std::vector<uint8_t> b;
    auto put = [&](auto v) { const auto* p = reinterpret_cast<const uint8_t*>(&v); b.insert(b.end(), p, p + sizeof(v)); };
    // Bones used (sorted, file index = position in this list).
    std::vector<uint16_t> used;
    for (uint32_t s = 0; s < g.guideCount(); ++s)
        for (uint32_t j = 0; j < std::min<uint32_t>(g.influenceCount[s], 4); ++j) used.push_back(g.influenceBone[size_t(s) * kMaxInfluences + j]);
    std::sort(used.begin(), used.end());
    used.erase(std::unique(used.begin(), used.end()), used.end());
    put(int32_t(used.size()));
    for (size_t i = 0; i < used.size(); ++i) {
        const std::string name = used[i] < boneNames.size() ? boneNames[used[i]] : "bone" + std::to_string(used[i]);
        put(int32_t(i)), put(int32_t(name.size() + 1));
        b.insert(b.end(), name.begin(), name.end());
        b.push_back(0);
    }
    put(int32_t(g.guideCount()));
    for (uint32_t s = 0; s < g.guideCount(); ++s) {
        put(int32_t(s));
        const uint32_t c = std::min<uint32_t>(g.influenceCount[s], 4); // TressFX 4.x: four influences, renormalised
        float sum = 0;
        for (uint32_t j = 0; j < c; ++j) sum += g.influenceWeight[size_t(s) * kMaxInfluences + j];
        for (uint32_t j = 0; j < 4; ++j) {
            const bool on = j < c;
            const auto bone = on ? int32_t(std::lower_bound(used.begin(), used.end(), g.influenceBone[size_t(s) * kMaxInfluences + j]) - used.begin()) : -1;
            put(bone), put(on ? g.influenceWeight[size_t(s) * kMaxInfluences + j] / sum : 0.0f);
        }
    }
    return b;
}

// ---- strand utilities ------------------------------------------------------------------------------------------------
float polylineLength(std::span<const glm::vec3> p) {
    float l = 0;
    for (size_t i = 1; i < p.size(); ++i) l += glm::length(p[i] - p[i - 1]);
    return l;
}

std::vector<glm::vec3> resample(std::span<const glm::vec3> p, uint32_t n) {
    std::vector<glm::vec3> out;
    if (p.empty() || n == 0) return out;
    if (p.size() == 1 || n == 1) return std::vector<glm::vec3>(n, p[0]);
    std::vector<float> cum(p.size(), 0);
    for (size_t i = 1; i < p.size(); ++i) cum[i] = cum[i - 1] + glm::length(p[i] - p[i - 1]);
    const float total = cum.back();
    out.reserve(n);
    size_t seg = 1;
    for (uint32_t k = 0; k < n; ++k) {
        const float d = total * float(k) / float(n - 1);
        while (seg + 1 < p.size() && cum[seg] < d) ++seg;
        const float len = cum[seg] - cum[seg - 1];
        const float t = len > 0 ? std::clamp((d - cum[seg - 1]) / len, 0.0f, 1.0f) : 0.0f;
        out.push_back(glm::mix(p[seg - 1], p[seg], t));
    }
    out.back() = p.back();
    return out;
}

void followStrand(const Group& g, uint32_t guide, uint32_t f, std::vector<glm::vec3>& out) {
    const auto st = g.strand(guide);
    const glm::vec4 o = g.followRootOffsets[size_t(guide) * g.followPerGuide + f];
    if (g.followBraid.x > 0) { // HairBraid hook: the follow pass's plait (bind pose: root frame = identity, side = +X)
        out.resize(st.size());
        for (size_t k = 0; k < st.size(); ++k) {
            const glm::vec3 t = glm::vec3(st[std::min(k + 1, st.size() - 1)]) - glm::vec3(st[k ? k - 1 : 0]);
            const float l = glm::length(t);
            out[k] = glm::vec3(st[k]) + braidOffset(l > 1e-6f ? t / l : glm::vec3(0, 0, -1), {1, 0, 0}, o, float(k) / float(st.size() - 1),
                                                    {g.followBraid.x, g.followCurl, g.followBraid.y, g.followTipSpread});
        }
        return;
    }
    const glm::vec3 off(o);
    const float ol = glm::length(off);
    const glm::vec3 a = ol > 1e-6f ? off / ol : glm::vec3(1, 0, 0);
    const float phi = 6.2831853f * o.w;
    out.resize(st.size());
    for (size_t k = 0; k < st.size(); ++k) {
        const float s = float(k) / float(st.size() - 1);
        const glm::vec3 t = glm::vec3(st[std::min(k + 1, st.size() - 1)]) - glm::vec3(st[k ? k - 1 : 0]);
        glm::vec3 b = glm::cross(t, a);
        const float bl = glm::length(b);
        b = bl > 1e-6f ? b / bl : glm::vec3(0);
        const float c = phi + 18.849556f * s;
        out[k] = glm::vec3(st[k]) + off * (1 + g.followTipSpread * s) + g.followCurl * s * (a * std::cos(c) + b * std::sin(c));
    }
}

void shuffleForLod(Group& g, uint64_t seed) {
    const uint32_t n = g.guideCount();
    std::vector<uint32_t> order(n);
    for (uint32_t i = 0; i < n; ++i) order[i] = i;
    Rng rng(seed);
    for (uint32_t i = n; i > 1; --i) std::swap(order[i - 1], order[uint32_t(rng.next() % i)]); // Fisher-Yates
    auto permute = [&](auto& v, size_t stride) {
        if (v.empty()) return;
        auto old = v;
        for (uint32_t i = 0; i < n; ++i) std::copy_n(old.begin() + size_t(order[i]) * stride, stride, v.begin() + size_t(i) * stride);
    };
    permute(g.restPositions, g.pointsPerStrand);
    permute(g.influenceCount, 1), permute(g.influenceBone, kMaxInfluences), permute(g.influenceWeight, kMaxInfluences);
    permute(g.rootTriangle, 1), permute(g.rootBarycentric, 1), permute(g.strandUV, 1);
    if (g.followPerGuide) permute(g.followRootOffsets, g.followPerGuide);
}

uint32_t lodGuides(const Group& g, const Preset& p) {
    const uint32_t n = g.guideCount();
    return n ? std::clamp(uint32_t(std::ceil(double(n) * p.guideFraction)), 1u, n) : 0;
}

Stats stats(const Groom& g, const Preset* p) {
    Stats s;
    for (const auto& gr : g.groups) {
        if (p && gr.minQuality > p->quality) continue;
        const uint32_t guides = p ? lodGuides(gr, *p) : gr.guideCount();
        const uint32_t follow = p ? std::min(p->followCount, gr.followPerGuide) : gr.followPerGuide;
        s.guides += guides;
        s.strands += guides * (1 + follow);
        s.vertices += guides * (1 + follow) * gr.pointsPerStrand;
    }
    return s;
}

} // namespace ou::hair
