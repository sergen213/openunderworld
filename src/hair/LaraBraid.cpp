// hair::LaraBraid — the braid hair style (docs/hair/BRAID.md).
//
// The braid group: guides = the plait's centre line, rooted inside the original tie band (where the ponytail starts),
// leaving it backwards, then draped down Lara's back under gravity against the groom's colliders (a small follow-the-leader
// rope solve in bind pose, deterministic). Every guide is that rope moved by a small root offset, so the simulation moves
// them as one rope. Follow strands carry their bundle (phase k / 3) and their place in the bundle; the follow pass plaits
// them around the guide (hair_common.glsl hairBraidOffset). Measured reference: the Doppelgaenger's braid, BRAID.md.
#include "hair/LaraBraid.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace ou::hair {

namespace {

using nlohmann::json;
constexpr float kPi = std::numbers::pi_v<float>;
constexpr uint16_t kHeadBone = 17;     // every root is rigid on the head (LARA_GROOM.md)
constexpr float kDepth = 0.56f;        // hair_common.glsl kHairBraidDepth: plait depth / half-width

const unsigned char kParams[] = {
#include "hair/lara_braid_params.inc"
};

[[noreturn]] void fail(const std::string& what) { throw std::runtime_error("lara braid: " + what); }

float num(const json& j, const char* k) {
    if (!j.contains(k) || !j[k].is_number()) fail(std::string("parameter '") + k + "' missing or not a number");
    const float v = j[k].get<float>();
    if (!std::isfinite(v)) fail(std::string("parameter '") + k + "' not finite");
    return v;
}
uint32_t count(const json& j, const char* k, uint32_t lo, uint32_t hi) {
    const float v = num(j, k);
    if (v < float(lo) || v > float(hi) || v != std::floor(v)) fail(std::string("parameter '") + k + "' outside " + std::to_string(lo) + ".." + std::to_string(hi));
    return uint32_t(v);
}

// Moves p out of collider c until it clears it by r.
void pushOut(glm::vec3& p, const Collider& c, float r) {
    glm::vec3 q = c.p0;
    if (c.kind == Collider::Kind::Capsule) {
        const glm::vec3 s = c.p1 - c.p0;
        const float l2 = glm::dot(s, s);
        q += s * (l2 > 1e-8f ? std::clamp(glm::dot(p - c.p0, s) / l2, 0.0f, 1.0f) : 0.0f);
    }
    const glm::vec3 d = p - q;
    const float l = glm::length(d), need = c.radius + r;
    if (l < need) p = q + (l > 1e-5f ? d / l : glm::vec3(0, 1, 0)) * need;
}

} // namespace

std::string_view defaultLaraBraidParams() { return {reinterpret_cast<const char*>(kParams), sizeof(kParams)}; }

Group buildLaraBraid(const LaraHairSource& src, std::span<const Collider> colliders, uint32_t groupIndex, std::string_view braidParams) {
    json P;
    try { P = json::parse(braidParams); } catch (const std::exception& e) { fail(std::string("parameters: ") + e.what()); }
    if (P.value("format", "") != "ou-lara-braid-params" || P.value("version", 0) != 1) fail("parameters: not ou-lara-braid-params version 1");
    if (src.tie.pos.empty()) fail(src.outfit + ": no hair tie");
    Group g;
    try {
        const json& p = P.at("braid");
        g.name = "braid";
        g.pointsPerStrand = count(p, "pointsPerStrand", 8, kMaxPointsPerStrand);
        if (!std::has_single_bit(g.pointsPerStrand)) fail("pointsPerStrand must be a power of two");
        g.minQuality = uint8_t(count(p, "minQuality", 1, 5));
        g.followPerGuide = count(p, "followPerGuide", 3, 255);
        const uint32_t guides = count(p, "guides", 1, 1 << 14);
        const float L = num(p, "length"), tie = num(p, "tie"), W = num(p, "halfWidth"), rb = num(p, "bundleRadius");
        const float taper = num(p, "taper"), period = num(p, "period"), jitter = num(p, "phaseJitter");
        const float rootR = num(p, "guideRootRadius"), inset = num(p, "rootInset"), exit = num(p, "exit");
        const json& dr = p.at("drape");
        const uint32_t iterations = count(dr, "iterations", 1, 10000);
        const float gravity = num(dr, "gravity"), smooth = num(dr, "smooth");
        if (!(L > 0 && tie > 0 && tie < 1 && W > 0 && rb > 0 && period > 0 && 1 + taper * tie > 0.05f))
            fail("length / tie / halfWidth / bundleRadius / period / taper out of range");
        const float cycles = L / period;
        // The follow pass draws the plait with the guide's vertices: fewer than ~8 per cycle shows as zig-zags.
        if (cycles * 8 > float(g.pointsPerStrand - 1)) fail("period too short for pointsPerStrand (< 8 points per plait cycle)");
        g.followCurl = W, g.followTipSpread = taper, g.followBraid = {cycles, tie};
        if (p.contains("sim")) g.sim = parseSimParams(p["sim"].dump());
        if (p.contains("material")) g.material = parseMaterial(p["material"].dump());

        // Tie band (as LaraGroom's Context): centre, front face (towards the head) along +Y.
        glm::vec3 centre(0);
        float frontY = 1e9f;
        for (const auto& q : src.tie.pos) centre += q, frontY = std::min(frontY, q.y);
        centre /= float(src.tie.pos.size());
        const glm::vec3 root(centre.x, frontY + inset, centre.z);

        // Centre line: out of the band backwards (pinned), then a rope draped under gravity, clear of the colliders by the
        // plait's half thickness there.
        const uint32_t n = g.pointsPerStrand;
        const float seg = L / float(n - 1);
        std::vector<glm::vec3> c(n);
        uint32_t pinned = 2;
        for (uint32_t i = 0; i < n; ++i) {
            const float s = float(i) * seg;
            c[i] = root + glm::vec3(0, std::min(s, exit), -std::max(0.0f, s - exit));
            if (s <= exit) pinned = std::max(pinned, i + 1);
        }
        std::vector<const Collider*> cols;
        for (const auto& col : colliders)
            if (col.groupMask >> groupIndex & 1u) cols.push_back(&col);
        auto half = [&](uint32_t i) { const float t = float(i) / float(n - 1); return (W * kDepth + rb) * (1 + taper * std::min(t, tie)); };
        for (uint32_t it = 0; it < iterations; ++it) {
            for (uint32_t i = pinned; i < n; ++i) c[i].z -= gravity;
            for (uint32_t i = pinned; i + 1 < n; ++i) c[i] = glm::mix(c[i], (c[i - 1] + c[i + 1]) * 0.5f, smooth);
            for (uint32_t i = pinned; i < n; ++i) {
                const glm::vec3 d = c[i] - c[i - 1];
                const float l = glm::length(d);
                c[i] = c[i - 1] + (l > 1e-6f ? d / l : glm::vec3(0, 0, -1)) * seg;
                for (const Collider* col : cols) pushOut(c[i], *col, half(i));
            }
        }
        c = resample(c, n);

        Rng rng(P.at("seed").get<uint64_t>());
        for (uint32_t j = 0; j < guides; ++j) {
            const float r = rootR * std::sqrt(rng.uniform()), a = 2 * kPi * rng.uniform();
            const glm::vec3 o(r * std::cos(a), 0, r * std::sin(a));
            for (uint32_t k = 0; k < n; ++k) g.restPositions.push_back({c[k] + o, k == 0 ? 0.0f : 1.0f});
            g.influenceCount.push_back(1);
            for (uint32_t m = 0; m < kMaxInfluences; ++m) g.influenceBone.push_back(m ? 0 : kHeadBone), g.influenceWeight.push_back(m ? 0.0f : 1.0f);
            // Follow f: bundle f % 3 (any LOD prefix keeps all three), a uniform place in the bundle's disc.
            for (uint32_t f = 0; f < g.followPerGuide; ++f) {
                const float fr = rb * std::sqrt(rng.uniform()), fa = 2 * kPi * rng.uniform();
                g.followRootOffsets.push_back({fr * std::cos(fa), fr * std::sin(fa), 0, (float(f % 3) + 0.5f) / 3 + jitter * (2 * rng.uniform() - 1)});
            }
        }
        shuffleForLod(g, P.at("seed").get<uint64_t>() ^ 0xB4A1Dull);
    } catch (const nlohmann::json::exception& e) { fail(std::string("parameters: ") + e.what()); }
    return g;
}

Groom generateLaraBraidGroom(const LaraHairSource& src, std::string_view braidParams, std::string_view groomParams) {
    Groom g = generateLaraGroom(src, groomParams);
    const auto it = std::find_if(g.groups.begin(), g.groups.end(), [](const Group& gr) { return gr.name == "ponytail"; });
    if (it == g.groups.end()) fail("the generated groom has no ponytail group to replace");
    const auto gi = uint32_t(it - g.groups.begin());
    *it = buildLaraBraid(src, g.colliders, gi, braidParams);
    g.name += ":braid";
    if (const auto e = validate(g); !e.empty()) fail("generated groom invalid: " + e.front());
    return g;
}

} // namespace ou::hair
