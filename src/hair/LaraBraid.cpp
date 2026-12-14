// hair::LaraBraid — the braid hair style (docs/hair/BRAID.md).
//
// The braid group: guides = the plait's centre line, rooted inside the original tie band (where the ponytail starts),
// leaving it backwards, then turning down under gravity. All guides trace the same rope:
// independent offsets would let contacts split the plait. Follow strands carry their bundle (phase k / 3)
// and their place in the bundle; the follow pass plaits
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
        const float inset = num(p, "rootInset"), exit = num(p, "exit");
        if (!(exit > 0)) fail("exit must be positive");
        if (!(L > 0 && tie > 0 && tie < 1 && W > 0 && rb > 0 && period > 0 && 1 + taper * tie > 0.05f))
            fail("length / tie / halfWidth / bundleRadius / period / taper out of range");
        const float cycles = L / period;
        // The follow pass draws the plait with the guide's vertices: fewer than ~8 per cycle shows as zig-zags.
        if (cycles * 8 > float(g.pointsPerStrand - 1)) fail("period too short for pointsPerStrand (< 8 points per plait cycle)");
        g.followCurl = W, g.followTipSpread = taper, g.followBraid = {cycles, tie};
        if (p.contains("sim")) g.sim = parseSimParams(p["sim"].dump());
        if (p.contains("material")) g.material = parseMaterial(p["material"].dump());

        glm::vec3 centre(0);
        float frontY = src.tie.pos.front().y, backY = frontY;
        for (const auto& q : src.tie.pos) {
            centre += q;
            frontY = std::min(frontY, q.y);
            backY = std::max(backY, q.y);
        }
        centre /= float(src.tie.pos.size());
        const glm::vec3 root(centre.x, frontY + inset, centre.z);

        // Integrate unit tangents so the bend does not consume extra strand length.
        // Leave the band angled down, fall in toward the nape, then ease out over the
        // shoulders. The loose end turns back in as it leaves the pack.
        const float rim = std::max(0.0f, backY - root.y);
        const float depth = W * kDepth + rb;
        const uint32_t n = g.pointsPerStrand;
        const float seg = L / float(n - 1);
        std::vector<glm::vec3> c(n);
        c[0] = root;
        uint32_t pinned = 2;
        for (uint32_t i = 1; i < n; ++i) {
            const float s = (float(i) - 0.5f) * seg;
            const float t = s / L;
            const float pitch = std::min(0.20f + s / (3.0f * depth), 0.5f * kPi + 0.26f)
                              - 0.76f * glm::smoothstep(0.18f, 0.315f, t)
                              + 0.50f * glm::smoothstep(0.39f, 0.54f, t)
                              + 0.28f * glm::smoothstep(0.68f, 0.92f, t);
            // Lara faces -Y: sweep toward her right (-X) after the band, then let
            // the lower plait hang vertically instead of turning back to the spine.
            const float sweep = -0.75f * (glm::smoothstep(0.05f, 0.23f, t) - glm::smoothstep(0.32f, 0.55f, t));
            c[i] = c[i - 1] + seg * glm::vec3(std::sin(sweep), std::cos(sweep) * std::cos(pitch),
                                               -std::cos(sweep) * std::sin(pitch));
            if (i * seg <= rim + exit) pinned = std::max(pinned, i + 1);
        }
        for (uint32_t i = pinned; i < n; ++i) {
            const float half = depth * (1 + taper * std::min(float(i) / float(n - 1), tie));
            const float margin = std::max(half, g.sim.collisionMargin + 0.05f);
            for (const auto& col : colliders)
                if (col.groupMask >> groupIndex & 1u) pushOut(c[i], col, margin);
        }
        c = resample(c, n);

        const auto seed = P.at("seed").get<uint64_t>();
        Rng rng(seed), layers(seed + 1); // keep the disc, phase and loose ends independent of the weave
        g.restPositions.reserve(size_t(guides) * n);
        g.followRootOffsets.reserve(size_t(guides) * g.followPerGuide);
        for (uint32_t j = 0; j < guides; ++j) {
            for (uint32_t k = 0; k < n; ++k) g.restPositions.push_back({c[k], k < pinned ? 0.0f : 1.0f});
            g.influenceCount.push_back(1);
            for (uint32_t m = 0; m < kMaxInfluences; ++m) g.influenceBone.push_back(m ? 0 : kHeadBone), g.influenceWeight.push_back(m ? 0.0f : 1.0f);
            // LOD draws one follow layer across all guides before the next. Interleave bundles
            // in both directions so even a partial first layer shows all three.
            for (uint32_t f = 0; f < g.followPerGuide; ++f) {
                const float fr = rb * std::sqrt(rng.uniform()), fa = 2 * kPi * rng.uniform();
                const float phase = (float((j + f) % 3) + 0.5f) / 3 + jitter * (2 * rng.uniform() - 1);
                // Inner fibres turn on a smaller radius, filling the spaces between crossings.
                // A few loose fibres bow away and rejoin at different points between the ties.
                const float layer = layers.uniform();
                const float z = layer < 0.34f ? -0.9f * (1 - layer / 0.34f)
                              : layer > 0.94f ? 0.2f + 10 * (layer - 0.94f) : 0.0f;
                g.followRootOffsets.push_back({fr * std::cos(fa), fr * std::sin(fa), z, phase});
            }
        }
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
