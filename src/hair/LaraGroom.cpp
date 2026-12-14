// hair::LaraGroom — runtime generator of Lara's strand groom (docs/hair/LARA_GROOM.md "Generated groom").
//
// Inputs: the outfit's own hair mesh (cap = scalp shell, cards = alpha-blended strand cards, tie = band) and skeleton,
// read with formats::loadDrmScene, plus authored parameters (assets/hair/lara_groom.json). Steps:
//   1. Scalp shell: sphere fit of the cap, then an outer-radius height field (rays from the sphere centre against the cap)
//      and a volume height field (against the scalp cards): strands lie between the two, so the original volume and
//      silhouette carry over without copying geometry.
//   2. Card direction field: the hair texture's V runs root -> tip along every card (LARA_GROOM.md "Materials"), so the
//      3D gradient of V on each card triangle is the authored strand direction there.
//   3. Groups: scalp (a continuous hairline under swept locks, converging into the tie ring), ponytail
//      (roots on a disc inside the tie, cross-section per slab measured from the ponytail cards), two front locks (the
//      original chain bones' rest polylines, widened by the cards weighted to each lock), hairline fly-aways.
//   4. Follow-strand offsets, deterministic LOD shuffle, bone binding (head bone; every root is rigid on it), colliders
//      from the outfit's bone pivots, presets.
// Everything uses hair::Rng seeded from the parameters and iterates in mesh order: same input -> same bytes.
#include "hair/LaraGroom.hpp"
#include "hair/RefSolver.hpp"

#include "anim/Anim.hpp"
#include "cdc/Cdc.hpp"
#include "formats/Formats.hpp"

#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>

namespace ou::hair {

namespace {

using nlohmann::json;
constexpr float kPi = std::numbers::pi_v<float>;

[[noreturn]] void fail(const std::string& what) { throw std::runtime_error("lara groom: " + what); }

const unsigned char kParams[] = {
#include "hair/lara_groom_params.inc"
};

bool hairBone(uint32_t b) { return b >= 113 && b <= 152; }

// Coverage (texture alpha 0..1) of the cards at a UV; 1 without a texture. Strand tips fade out in the alpha.
float cardAlpha(const LaraHairSource& s, glm::vec2 uv) {
    if (s.cardTexture.empty() || !s.cardTexWidth || !s.cardTexHeight) return 1;
    const float fu = uv.x - std::floor(uv.x), fv = uv.y - std::floor(uv.y);
    const size_t i = (size_t(fv * float(s.cardTexHeight - 1)) * s.cardTexWidth + size_t(fu * float(s.cardTexWidth - 1))) * 4 + 3;
    return i < s.cardTexture.size() ? float(s.cardTexture[i]) / 255.0f : 1.0f;
}
float triAlpha(const LaraHairSource& s, const glm::uvec3& t) { return cardAlpha(s, (s.cards.uv[t.x] + s.cards.uv[t.y] + s.cards.uv[t.z]) / 3.0f); }

// ---- geometry helpers ---------------------------------------------------------------------------------------------
float rayTriangle(const glm::vec3& o, const glm::vec3& d, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    const glm::vec3 e1 = b - a, e2 = c - a, p = glm::cross(d, e2);
    const float det = glm::dot(e1, p);
    if (std::abs(det) < 1e-9f) return -1;
    const float inv = 1 / det;
    const glm::vec3 s = o - a;
    const float u = glm::dot(s, p) * inv;
    if (u < 0 || u > 1) return -1;
    const glm::vec3 q = glm::cross(s, e1);
    const float v = glm::dot(d, q) * inv;
    if (v < 0 || u + v > 1) return -1;
    return glm::dot(e2, q) * inv;
}

glm::vec3 tangentPart(const glm::vec3& v, const glm::vec3& n) { return v - n * glm::dot(v, n); }
glm::vec3 safeNormalize(const glm::vec3& v, const glm::vec3& fallback) { const float l = glm::length(v); return l > 1e-6f ? v / l : fallback; }

// Rotate unit vector u towards unit direction `dir` (tangent at u) by angle a.
glm::vec3 stepOnSphere(const glm::vec3& u, const glm::vec3& dir, float a) { return glm::normalize(u * std::cos(a) + dir * std::sin(a)); }

glm::vec3 slerp(const glm::vec3& a, const glm::vec3& b, float t) {
    const float d = std::clamp(glm::dot(a, b), -1.0f, 1.0f), th = std::acos(d);
    if (th < 1e-5f) return a;
    return glm::normalize((std::sin((1 - t) * th) * a + std::sin(t * th) * b) / std::sin(th));
}

void basis(const glm::vec3& t, glm::vec3& a, glm::vec3& b) {
    a = safeNormalize(glm::cross(t, std::abs(t.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0)), {1, 0, 0});
    b = glm::cross(t, a);
}

float percentile(std::vector<float> v, float p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, size_t(p * float(v.size() - 1) + 0.5f))];
}

glm::vec3 sphereFit(const std::vector<glm::vec3>& p) {
    // |x|^2 = 2 x.c + k: linear least squares in (c, k).
    glm::dmat4 A(0);
    glm::dvec4 b(0);
    for (const auto& q : p) {
        const glm::dvec4 r(2.0 * q.x, 2.0 * q.y, 2.0 * q.z, 1.0);
        const double y = glm::dot(glm::dvec3(q), glm::dvec3(q));
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 4; ++j) A[j][i] += r[i] * r[j];
            b[i] += r[i] * y;
        }
    }
    const glm::dvec4 x = glm::inverse(A) * b;
    return glm::vec3(x);
}

// Radial height field around the scalp centre: outer radius of a mesh per direction (lat-long grid), holes filled by
// dilation so lookups are always defined; `covered` tells whether a ray actually hit.
struct Shell {
    glm::vec3 c{0};
    static constexpr int kT = 64, kP = 128;
    std::vector<float> r;
    std::vector<uint8_t> hit;

    static glm::vec3 dirOf(float th, float ph) { return {std::sin(th) * std::cos(ph), std::sin(th) * std::sin(ph), std::cos(th)}; }
    void build(const glm::vec3& centre, const std::vector<glm::vec3>& pos, const std::vector<glm::uvec3>& tris,
               const std::vector<uint8_t>* triMask = nullptr) {
        c = centre;
        r.assign(kT * kP, -1), hit.assign(kT * kP, 0);
        // Cone per triangle (centroid direction, cos of the widest corner angle) to skip rays that cannot hit it.
        std::vector<glm::vec4> cone(tris.size(), glm::vec4(0, 0, 0, 2));
        for (size_t t = 0; t < tris.size(); ++t) {
            if (triMask && !(*triMask)[t]) continue;
            const glm::vec3 a = pos[tris[t].x] - c, b = pos[tris[t].y] - c, e = pos[tris[t].z] - c;
            const glm::vec3 m = safeNormalize(a + b + e, {0, 0, 1});
            float cmin = 1;
            for (const glm::vec3& q : {a, b, e}) cmin = std::min(cmin, glm::dot(m, safeNormalize(q, m)));
            cone[t] = glm::vec4(m, cmin - 1e-3f);
        }
        for (int i = 0; i < kT; ++i)
            for (int j = 0; j < kP; ++j) {
                const glm::vec3 d = dirOf((float(i) + 0.5f) / kT * kPi, (float(j) + 0.5f) / kP * 2 * kPi);
                float best = -1;
                for (size_t t = 0; t < tris.size(); ++t) {
                    if (cone[t].w > 1.5f || glm::dot(glm::vec3(cone[t]), d) < cone[t].w) continue;
                    const float h = rayTriangle(c, d, pos[tris[t].x], pos[tris[t].y], pos[tris[t].z]);
                    best = std::max(best, h);
                }
                if (best > 0) r[i * kP + j] = best, hit[i * kP + j] = 1;
            }
        for (int pass = 0; pass < kT + kP; ++pass) { // dilation fill
            bool any = false;
            auto next = r;
            for (int i = 0; i < kT; ++i)
                for (int j = 0; j < kP; ++j) {
                    if (r[i * kP + j] > 0) continue;
                    float s = 0;
                    int n = 0;
                    for (int di = -1; di <= 1; ++di)
                        for (int dj = -1; dj <= 1; ++dj) {
                            const int ii = i + di, jj = (j + dj + kP) % kP;
                            if (ii < 0 || ii >= kT || r[ii * kP + jj] <= 0) continue;
                            s += r[ii * kP + jj], ++n;
                        }
                    if (n) next[i * kP + j] = s / float(n), any = true;
                }
            r.swap(next);
            if (!any) break;
        }
    }
    void cell(const glm::vec3& d, float& fi, float& fj) const {
        const float th = std::acos(std::clamp(d.z, -1.0f, 1.0f));
        float ph = std::atan2(d.y, d.x);
        if (ph < 0) ph += 2 * kPi;
        fi = std::clamp(th / kPi * kT - 0.5f, 0.0f, float(kT - 1)), fj = ph / (2 * kPi) * kP - 0.5f;
    }
    float at(const glm::vec3& d) const {
        float fi, fj;
        cell(d, fi, fj);
        const int i0 = int(fi), i1 = std::min(i0 + 1, kT - 1);
        const int j0 = int(std::floor(fj)), j1 = j0 + 1;
        const float ti = fi - float(i0), tj = fj - std::floor(fj);
        auto R = [&](int i, int j) { return r[i * kP + (j % kP + kP) % kP]; };
        return glm::mix(glm::mix(R(i0, j0), R(i0, j1), tj), glm::mix(R(i1, j0), R(i1, j1), tj), ti);
    }
    bool covered(const glm::vec3& d) const {
        float fi, fj;
        cell(d, fi, fj);
        return hit[int(fi + 0.5f) * kP + (int(std::floor(fj + 0.5f)) % kP + kP) % kP] != 0;
    }
};

// Card direction field: per card triangle the direction in which texture V grows (root -> tip), area weighted.
struct DirField {
    struct Sample { glm::vec3 p, d; float w; };
    std::vector<Sample> s;
    static constexpr float kCell = 4;
    glm::ivec3 lo{0}, dim{0};                  // dense cell grid over the samples' bounds
    std::vector<std::vector<uint32_t>> grid;
    void add(const glm::vec3& p, const glm::vec3& d, float w) { s.push_back({p, d, w}); }
    void finish() { // build the grid once all samples are in
        glm::vec3 a(1e9f), b(-1e9f);
        for (const auto& q : s) a = glm::min(a, q.p), b = glm::max(b, q.p);
        lo = glm::ivec3(glm::floor(a / kCell)), dim = glm::ivec3(glm::floor(b / kCell)) - lo + 1;
        if (s.empty()) dim = glm::ivec3(0);
        grid.assign(size_t(dim.x) * dim.y * dim.z, {});
        for (uint32_t i = 0; i < s.size(); ++i) {
            const glm::ivec3 k = glm::ivec3(glm::floor(s[i].p / kCell)) - lo;
            grid[(size_t(k.z) * dim.y + k.y) * dim.x + k.x].push_back(i);
        }
    }
    // xyz = weighted direction sum, w = weight sum (0 = no card within `radius`).
    glm::vec4 at(const glm::vec3& p, float radius = 7) const {
        glm::vec4 acc(0);
        const int r = int(std::ceil(radius / kCell));
        const glm::ivec3 k = glm::ivec3(glm::floor(p / kCell)) - lo;
        for (int x = std::max(0, k.x - r); x <= std::min(dim.x - 1, k.x + r); ++x)
            for (int y = std::max(0, k.y - r); y <= std::min(dim.y - 1, k.y + r); ++y)
                for (int z = std::max(0, k.z - r); z <= std::min(dim.z - 1, k.z + r); ++z) {
                    for (uint32_t i : grid[(size_t(z) * dim.y + y) * dim.x + x]) {
                        const float d2 = glm::dot(s[i].p - p, s[i].p - p);
                        if (d2 > radius * radius) continue;
                        const float w = s[i].w / (d2 + 4);
                        acc += glm::vec4(s[i].d * w, w);
                    }
                }
        return acc;
    }
};

// ---- parameter access ---------------------------------------------------------------------------------------------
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

Group makeGroup(const json& p, const std::string& name) {
    Group g;
    g.name = name;
    g.pointsPerStrand = count(p, "pointsPerStrand", 4, kMaxPointsPerStrand);
    g.minQuality = uint8_t(count(p, "minQuality", 1, 5));
    g.followPerGuide = count(p, "followPerGuide", 0, 255);
    g.followTipSpread = num(p, "followTipSpread");
    g.followCurl = num(p, "followCurl");
    if (p.contains("sim")) g.sim = parseSimParams(p["sim"].dump());
    if (p.contains("material")) g.material = parseMaterial(p["material"].dump());
    return g;
}

void addStrand(Group& g, const std::vector<glm::vec3>& path, uint16_t bone) {
    const auto pts = resample(path, g.pointsPerStrand);
    for (uint32_t k = 0; k < pts.size(); ++k) g.restPositions.push_back({pts[k], k == 0 ? 0.0f : 1.0f});
    g.influenceCount.push_back(1);
    for (uint32_t j = 0; j < kMaxInfluences; ++j) g.influenceBone.push_back(j ? 0 : bone), g.influenceWeight.push_back(j ? 0.0f : 1.0f);
}

// Follow offsets: a disc around the first segment (bundles), or with `shell` (the scalp centre) a band across the strand on
// the scalp: the strand's lateral axis (scalp normal x root-to-tip) is constant along a strand sweeping over the head, so
// those followers stay on the shell (disc offsets turned radial along the arc and stood off the head: the puffy crown,
// ~1.5 units a side over the original silhouette); inward depth up to `depth` x radius only, never outward: the band
// also fills the layer under its guide toward the scalp, so the gaps between bands show hair, not the cap.
void makeFollow(Group& g, float radius, Rng& rng, const glm::vec3* shell = nullptr, float depth = 0.0f) {
    g.followRootOffsets.clear();
    for (uint32_t s = 0; s < g.guideCount(); ++s) {
        const auto st = g.strand(s);
        glm::vec3 a, b;
        basis(safeNormalize(glm::vec3(st[1]) - glm::vec3(st[0]), {0, 0, 1}), a, b);
        if (shell) {
            const glm::vec3 up = safeNormalize(glm::vec3(st[0]) - *shell, {0, 0, 1});
            a = safeNormalize(glm::cross(up, glm::vec3(st[g.pointsPerStrand - 1]) - glm::vec3(st[0])), a);
            for (uint32_t f = 0; f < g.followPerGuide; ++f) {
                const float r = radius * std::sqrt(rng.uniform()), t = 2 * kPi * rng.uniform();
                g.followRootOffsets.push_back({a * (r * std::cos(t)) - up * (depth * r * std::abs(std::sin(t))), rng.uniform()});
            }
            continue;
        }
        for (uint32_t f = 0; f < g.followPerGuide; ++f) {
            const float r = radius * std::sqrt(rng.uniform()), t = 2 * kPi * rng.uniform();
            g.followRootOffsets.push_back({a * (r * std::cos(t)) + b * (r * std::sin(t)), rng.uniform()});
        }
    }
}

struct Context {
    explicit Context(const LaraHairSource& s) : src(s) {}
    const LaraHairSource& src;
    json P;
    uint16_t head = 17;
    glm::vec3 centre{0};
    Shell cap, volume;
    std::vector<glm::vec4> hairline; // direction on the cap and cumulative chord length
    DirField field;
    glm::vec3 tieCentre{0};
    float tieRadius = 8, tieFrontY = 31, tieBackY = 38;
    std::vector<uint8_t> capOuter;    // cap triangles on the outer layer
};

void prepare(Context& cx) {
    const auto& s = cx.src;
    cx.centre = sphereFit(s.cap.pos);
    cx.cap.build(cx.centre, s.cap.pos, s.cap.tris);
    // Many cap triangles are doubled with opposite winding: counting open edges loses the
    // hairline. Trace the lowest actual hit on each meridian, including the step behind each ear.
    cx.hairline.reserve(Shell::kP + 1);
    for (int j = 0; j < Shell::kP; ++j) {
        for (int i = Shell::kT - 1; i >= 0; --i) {
            if (!cx.cap.hit[i * Shell::kP + j]) continue;
            const glm::vec3 u = Shell::dirOf((float(i) + 1) / Shell::kT * kPi, (float(j) + 0.5f) / Shell::kP * 2 * kPi);
            cx.hairline.emplace_back(u, 0.0f);
            break;
        }
    }
    if (cx.hairline.size() < 2) fail("cap has no hairline");
    cx.hairline.push_back(cx.hairline.front());
    for (size_t i = 1; i < cx.hairline.size(); ++i)
        cx.hairline[i].w = cx.hairline[i - 1].w + glm::length(glm::vec3(cx.hairline[i] - cx.hairline[i - 1]));
    // Scalp cards: everything but the ponytail sheets (>= 50 % weight on 116..122).
    std::vector<uint8_t> ponyV(s.cards.pos.size(), 0), scalpTri(s.cards.tris.size(), 0);
    for (size_t v = 0; v < s.cards.pos.size(); ++v) {
        int w = 0;
        for (int j = 0; j < 4; ++j)
            if (s.cards.bone[v][j] >= 116 && s.cards.bone[v][j] <= 122) w += s.cards.weight[v][j];
        ponyV[v] = w >= 128;
    }
    std::vector<float> alpha(s.cards.tris.size());
    std::vector<uint8_t> visible(s.cards.tris.size());
    for (size_t t = 0; t < s.cards.tris.size(); ++t) {
        const auto& tr = s.cards.tris[t];
        scalpTri[t] = !(ponyV[tr.x] || ponyV[tr.y] || ponyV[tr.z]);
        alpha[t] = triAlpha(s, tr);
        visible[t] = scalpTri[t] && alpha[t] >= 0.5f; // the silhouette = what the original's alpha test keeps
    }
    cx.volume.build(cx.centre, s.cards.pos, s.cards.tris, &visible);
    for (size_t t = 0; t < s.cards.tris.size(); ++t) {
        if (!scalpTri[t] || alpha[t] < 0.12f) continue;
        const auto& tr = s.cards.tris[t];
        const glm::vec3 p0 = s.cards.pos[tr.x], p1 = s.cards.pos[tr.y], p2 = s.cards.pos[tr.z];
        const float v0 = s.cards.uv[tr.x].y, v1 = s.cards.uv[tr.y].y, v2 = s.cards.uv[tr.z].y;
        const glm::vec3 e1 = p1 - p0, e2 = p2 - p0, n = glm::cross(e1, e2);
        const float n2 = glm::dot(n, n);
        if (n2 < 1e-8f) continue;
        const glm::vec3 grad = ((v1 - v0) * glm::cross(e2, n) + (v2 - v0) * glm::cross(n, e1)) / n2; // grad . e1 = v1 - v0, grad . e2 = v2 - v0
        const float gl = glm::length(grad);
        if (gl < 1e-6f) continue;
        cx.field.add((p0 + p1 + p2) / 3.0f, grad / gl, std::sqrt(n2) * 0.5f * alpha[t]);
    }
    cx.field.finish();
    // Tie ring: centre and outer radius in the x/z plane, front / back faces along y.
    glm::vec3 sum(0);
    for (const auto& p : s.tie.pos) sum += p;
    cx.tieCentre = sum / float(s.tie.pos.size());
    std::vector<float> rad, ys;
    for (const auto& p : s.tie.pos) rad.push_back(glm::length(glm::vec2(p.x - cx.tieCentre.x, p.z - cx.tieCentre.z))), ys.push_back(p.y);
    cx.tieRadius = percentile(rad, 0.9f);
    cx.tieFrontY = percentile(ys, 0.0f), cx.tieBackY = percentile(ys, 1.0f);
    // Outer-layer cap triangles (the inner shell would double the root density).
    cx.capOuter.assign(s.cap.tris.size(), 0);
    for (size_t t = 0; t < s.cap.tris.size(); ++t) {
        const auto& tr = s.cap.tris[t];
        const glm::vec3 m = (s.cap.pos[tr.x] + s.cap.pos[tr.y] + s.cap.pos[tr.z]) / 3.0f;
        const glm::vec3 d = glm::normalize(m - cx.centre);
        cx.capOuter[t] = glm::length(m - cx.centre) >= cx.cap.at(d) - 1.5f;
    }
}

// Stratify by length, not longitude, so the nearly vertical sections at the ears get full density.
glm::vec3 hairlineDir(const Context& cx, float t) {
    const auto& line = cx.hairline;
    const float d = t * line.back().w;
    const auto b = std::lower_bound(line.begin() + 1, line.end(), d, [](const glm::vec4& p, float s) { return p.w < s; });
    const auto a = b - 1;
    return glm::normalize(glm::mix(glm::vec3(*a), glm::vec3(*b), (d - a->w) / (b->w - a->w)));
}

// Poisson-disc roots on the outer cap layer (dart throwing on a hash grid).
std::vector<glm::vec3> scalpRoots(const Context& cx, uint32_t n, float tieExclude, Rng& rng) {
    const auto& cap = cx.src.cap;
    std::vector<float> cdf;
    float area = 0;
    for (size_t t = 0; t < cap.tris.size(); ++t) {
        const auto& tr = cap.tris[t];
        if (cx.capOuter[t]) area += 0.5f * glm::length(glm::cross(cap.pos[tr.y] - cap.pos[tr.x], cap.pos[tr.z] - cap.pos[tr.x]));
        cdf.push_back(area);
    }
    float r = 0.8f * std::sqrt(area / float(n));
    std::map<std::tuple<int, int, int>, std::vector<uint32_t>> grid;
    std::vector<glm::vec3> out;
    auto key = [&](const glm::vec3& p) { return std::tuple{int(std::floor(p.x / r)), int(std::floor(p.y / r)), int(std::floor(p.z / r))}; };
    for (int round = 0; round < 8 && out.size() < n; ++round, r *= 0.9f) {
        grid.clear();
        for (uint32_t i = 0; i < out.size(); ++i) grid[key(out[i])].push_back(i);
        for (uint32_t attempt = 0; attempt < 40 * n && out.size() < n; ++attempt) {
            const float x = rng.uniform() * area;
            const size_t t = size_t(std::lower_bound(cdf.begin(), cdf.end(), x) - cdf.begin());
            if (t >= cap.tris.size() || !cx.capOuter[t]) continue;
            float a = rng.uniform(), b = rng.uniform();
            if (a + b > 1) a = 1 - a, b = 1 - b;
            const auto& tr = cap.tris[t];
            const glm::vec3 p = cap.pos[tr.x] + a * (cap.pos[tr.y] - cap.pos[tr.x]) + b * (cap.pos[tr.z] - cap.pos[tr.x]);
            if (glm::length(glm::vec2(p.x - cx.tieCentre.x, p.z - cx.tieCentre.z)) < cx.tieRadius + tieExclude && p.y > cx.tieFrontY - 6) continue;
            const auto [kx, ky, kz] = key(p);
            bool ok = true;
            for (int i = kx - 1; ok && i <= kx + 1; ++i)
                for (int j = ky - 1; ok && j <= ky + 1; ++j)
                    for (int k = kz - 1; ok && k <= kz + 1; ++k) {
                        const auto it = grid.find({i, j, k});
                        if (it == grid.end()) continue;
                        for (uint32_t q : it->second)
                            if (glm::length(out[q] - p) < r) { ok = false; break; }
                    }
            if (!ok) continue;
            grid[key(p)].push_back(uint32_t(out.size()));
            out.push_back(p);
        }
    }
    return out;
}

// Hanging strands (fringe over the forehead, hair over the ears): seeds on the visible card area that hangs off the cap,
// traced up the card field to a root on the scalp and down it to where the cards end. Reproduces every hanging card strip.
void addHanging(const Context& cx, Group& scalp, Group& fringe, const json& p, Rng& rng) {
    const json& h = p.at("hanging");
    const uint32_t n = count(h, "guides", 0, 1 << 16);
    const float step = num(h, "step"), minField = num(h, "minField"), smooth = num(h, "smooth"), maxUp = num(h, "maxUp"), maxDown = num(h, "maxDown");
    const float endRadius = num(h, "endRadius"), endRadiusDown = num(h, "endRadiusDown"), minFieldDown = num(h, "minFieldDown");
    const float rootDepth = num(p, "rootDepth"), noise = num(p, "noise");
    // Ear clearance (head space, mirrored in x): hanging strands stop where they would enter it. The cards over the ear
    // are thin alpha-textured wisps there, the strands made of them a dense sheet hiding the ear (face close-up); the
    // original's hair passes over the ear top (z ~480, the ear spans z 458-478, |x| up to 22.8, y -3..10).
    const json& ear = h.at("earClear");
    const float earX = num(ear, "absXMin"), earY0 = num(ear, "yMin"), earY1 = num(ear, "yMax"), earZ = num(ear, "zMax");
    auto inEar = [&](glm::vec3 q) { return std::abs(q.x) > earX && q.y > earY0 && q.y < earY1 && q.z < earZ; };
    const auto& s = cx.src;
    const glm::vec3 c = cx.centre;
    // Candidate triangles: visible, not ponytail, off the cap (direction not covered by the cap, or well outside it).
    std::vector<float> cdf;
    std::vector<uint32_t> tri;
    float area = 0;
    for (size_t t = 0; t < s.cards.tris.size(); ++t) {
        const auto& tr = s.cards.tris[t];
        int pony = 0;
        for (uint32_t v : {tr.x, tr.y, tr.z})
            for (int j = 0; j < 4; ++j) pony += s.cards.bone[v][j] >= 116 && s.cards.bone[v][j] <= 122 ? s.cards.weight[v][j] : 0;
        if (pony >= 3 * 128 || triAlpha(s, tr) < 0.5f) continue;
        const glm::vec3 m = (s.cards.pos[tr.x] + s.cards.pos[tr.y] + s.cards.pos[tr.z]) / 3.0f, u = glm::normalize(m - c);
        if (cx.cap.covered(u) && glm::length(m - c) < cx.cap.at(u) + 4) continue;
        area += 0.5f * glm::length(glm::cross(s.cards.pos[tr.y] - s.cards.pos[tr.x], s.cards.pos[tr.z] - s.cards.pos[tr.x]));
        cdf.push_back(area), tri.push_back(uint32_t(t));
    }
    if (tri.empty() || !n) return;
    // Up to the scalp the trace tolerates gaps between cards (endRadius, minField); down it stops where the cards stop
    // (endRadiusDown, minFieldDown): the looser test carried the fringe past the card ends down over the eye.
    auto trace = [&](glm::vec3 pos, float sign, float maxLen, std::vector<glm::vec3>& out, bool toScalp) {
        glm::vec3 dir(0);
        const float er = toScalp ? endRadius : endRadiusDown, mf = toScalp ? minField : minFieldDown;
        for (float len = 0; len < maxLen; len += step) {
            if (cx.field.at(pos, er).w < mf) return !toScalp; // past the end of the cards
            if (!toScalp && inEar(pos)) return true;
            const glm::vec4 f = cx.field.at(pos, 4);
            const glm::vec3 fd = safeNormalize(glm::vec3(f) * sign, dir);
            dir = dir == glm::vec3(0) ? fd : safeNormalize(glm::mix(fd, dir, smooth), fd);
            pos += dir * step;
            const glm::vec3 u = glm::normalize(pos - c);
            if (cx.cap.covered(u) && glm::length(pos - c) < cx.cap.at(u) + 0.6f) {
                if (toScalp) { out.push_back(c + u * (cx.cap.at(u) - rootDepth)); return true; }
                pos = c + u * (cx.cap.at(u) + 0.6f);
            }
            out.push_back(pos);
        }
        return !toScalp;
    };
    uint32_t made = 0;
    for (uint32_t attempt = 0; attempt < 8 * n && made < n; ++attempt) {
        const size_t k = std::min(tri.size() - 1, size_t(std::lower_bound(cdf.begin(), cdf.end(), rng.uniform() * area) - cdf.begin()));
        const auto& tr = s.cards.tris[tri[k]];
        float a = rng.uniform(), b = rng.uniform();
        if (a + b > 1) a = 1 - a, b = 1 - b;
        const glm::vec3 seed = s.cards.pos[tr.x] + a * (s.cards.pos[tr.y] - s.cards.pos[tr.x]) + b * (s.cards.pos[tr.z] - s.cards.pos[tr.x]);
        if (inEar(seed)) continue;
        std::vector<glm::vec3> up, down;
        if (!trace(seed, -1, maxUp, up, true)) continue;
        trace(seed, 1, maxDown, down, false);
        std::vector<glm::vec3> path(up.rbegin(), up.rend());
        path.push_back(seed);
        path.insert(path.end(), down.begin(), down.end());
        if (path.size() < 4 || polylineLength(path) < 6) continue;
        const float ph = rng.uniform() * 2 * kPi, amp = noise * 0.3f * rng.uniform();
        for (size_t i = 1; i < path.size(); ++i) // slight per-strand wave so strands of one card do not stack
            path[i] += glm::vec3(std::sin(ph + float(i) * 0.4f), std::cos(ph + float(i) * 0.3f), 0) * (amp * float(i) / float(path.size()));
        // The loose ends over the forehead should move with the two front
        // locks. Keep the short hairs behind the ears in the swept scalp.
        addStrand(path.back().y < earY0 ? fringe : scalp, path, cx.head);
        ++made;
    }
}

Group buildScalp(const Context& cx, Rng& rng) {
    const json& p = cx.P.at("scalp");
    Group g = makeGroup(p, "scalp");
    const uint32_t n = count(p, "guides", 1, 1 << 16);
    const float rootDepth = num(p, "rootDepth"), layerMin = num(p, "layerMin"), volumeMax = num(p, "volumeMax"), volumeInset = num(p, "volumeInset");
    const float cardFollow = num(p, "cardFollow"), c0 = num(p, "convergeStart"), c1 = num(p, "convergeEnd");
    const float tieFrac = num(p, "tieRadiusFraction"), noise = num(p, "noise");
    const json& part = p.at("parting");
    const float partX = num(part, "x"), partMaxY = num(part, "maxY"), partW = num(part, "width"), partS = num(part, "strength");
    const glm::vec3 c = cx.centre;
    constexpr int M = 64;
    // Reserve part of the existing budget for a close, continuous underlayer. Its paths
    // bypass the card field: neighbouring sheets can diverge, exposing bare cap or sky.
    const uint32_t lining = n * 2 / 5;
    const auto roots = scalpRoots(cx, n - lining, num(p, "tieExclude"), rng);
    const glm::vec3 axis = glm::normalize(cx.tieCentre - c);
    const glm::vec3 across = safeNormalize(glm::cross(axis, glm::vec3(0, 0, 1)), {1, 0, 0});
    const glm::vec3 up = glm::cross(across, axis);
    std::vector<glm::vec3> path;
    path.reserve(M + 2);
    for (size_t index = 0; index < roots.size() + lining; ++index) {
        const bool inner = index < lining;
        const glm::vec3 u0 = inner ? hairlineDir(cx, (float(index) + rng.uniform()) / float(lining)) : glm::normalize(roots[index - lining] - c);
        const glm::vec3 root0 = c + u0 * cx.cap.at(u0);
        const float layer = layerMin + (1 - layerMin) * rng.uniform();
        const float phase = rng.uniform() * 2 * kPi, amp = noise * (0.5f + rng.uniform());
        // End inside the tie band, on the side the strand comes from.
        const glm::vec2 side(glm::dot(u0, across), glm::dot(u0, up));
        const float ang = glm::length(side) > 1e-3f ? std::atan2(side.y, side.x) : rng.uniform() * 2 * kPi;
        const float er = cx.tieRadius * tieFrac * (0.55f + 0.45f * std::sqrt(rng.uniform()));
        const glm::vec3 E(cx.tieCentre.x + er * std::cos(ang), 0.5f * (cx.tieFrontY + cx.tieBackY), cx.tieCentre.z + er * std::sin(ang));
        const glm::vec3 u1 = glm::normalize(E - c);
        const float partWeight = (root0.y < partMaxY && std::abs(root0.x - partX) < partW) ? partS * (1 - std::abs(root0.x - partX) / partW) : 0.0f;
        // Blend across a few root widths. A hard left/right split cuts a
        // straight slot through the crown when seen from above the fringe.
        const float partSign = 2 * glm::smoothstep(partX - 2.5f, partX + 2.5f, root0.x) - 1;

        path.clear();
        path.push_back(root0 - u0 * (inner ? 0.4f : 1.0f) * rootDepth);
        glm::vec3 u = u0;
        for (int i = 0; i < M; ++i) {
            const float t = float(i) / M;
            const float remaining = std::acos(std::clamp(glm::dot(u, u1), -1.0f, 1.0f));
            if (remaining < 1e-5f) break;
            const glm::vec3 gdir = safeNormalize(tangentPart(u1, u), {0, 1, 0});
            glm::vec3 d = gdir;
            float lift = 0.15f * layer;
            if (!inner) {
                const float w = glm::smoothstep(c0, c1, t);
                const glm::vec3 lateral = safeNormalize(glm::cross(u, gdir), across);
                // A shared, slightly winding comb around the tie axis. Adjacent fibres sweep
                // toward the same crest, even when their roots start at different latitudes.
                const float a = std::atan2(glm::dot(u, up), glm::dot(u, across));
                const float y = glm::dot(u, axis);
                const float comb = 26 * a + 1.6f * std::sin(5 * a + y) + 1.2f * std::sin(3 * a - 4 * y);
                const float ridge = 0.5f + 0.5f * std::cos(comb);
                lift = layer * (0.15f + ridge * (0.85f + 0.3f * std::sin(7 * a)) + 0.15f * std::cos(2 * comb + a));
                if (w < 1) {
                    const glm::vec3 surf = c + u * cx.cap.at(u);
                    glm::vec3 f = tangentPart(glm::vec3(cx.field.at(surf)), u);
                    f = glm::dot(f, gdir) < -0.2f ? gdir : safeNormalize(f, gdir);
                    d = glm::mix(gdir, f, cardFollow);
                    d += tangentPart(glm::vec3(partSign, 0, 0), u) * (partWeight * std::max(0.0f, 1 - t / 0.45f));
                    d += lateral * (amp * 0.15f * std::sin(phase + t * 2.5f * kPi) - 0.09f * std::sin(comb));
                    d = safeNormalize(glm::mix(d, gdir, w), gdir);
                }
            }
            u = stepOnSphere(u, d, remaining / float(M - i));
            const float tt = float(i + 1) / M;
            const float base = cx.cap.at(u);
            if (!inner && cx.volume.covered(u))
                lift += layer * std::max(0.0f, cx.volume.at(u) - volumeInset - base);
            float h = base + 0.3f + std::min(lift, volumeMax) * glm::smoothstep(0.0f, 0.12f, tt);
            h = glm::mix(h, glm::length(E - c), glm::smoothstep(0.75f, 1.0f, tt));
            path.push_back(c + u * h);
        }
        path.push_back(E);
        addStrand(g, path, cx.head);
    }
    return g;
}

Group buildPonytail(const Context& cx, Rng& rng, std::vector<glm::vec3>& centre) {
    const json& p = cx.P.at("ponytail");
    Group g = makeGroup(p, "ponytail");
    const uint32_t n = count(p, "guides", 1, 1 << 16);
    const float rootR = num(p, "rootRadius"), inset = num(p, "rootInset"), slab = num(p, "slab"), pct = num(p, "extentPercentile");
    const float spread = num(p, "lengthSpread"), twist = num(p, "twist"), wave = num(p, "wave"), noise = num(p, "noise");
    if (slab <= 0 || pct <= 0 || pct > 1) fail("ponytail slab / extentPercentile");
    // Ponytail card vertices (>= 50 % weight on the chain 116..122) -> cross-section per slab along y.
    const auto& cards = cx.src.cards;
    // Only vertices of visible triangles (alpha >= 50 %, the original's alpha test): the transparent card tips do not count.
    std::vector<uint8_t> vis(cards.pos.size(), 0);
    for (const auto& t : cards.tris)
        if (triAlpha(cx.src, t) >= 0.5f) vis[t.x] = vis[t.y] = vis[t.z] = 1;
    std::vector<glm::vec3> pts;
    for (size_t v = 0; v < cards.pos.size(); ++v) {
        int w = 0;
        for (int j = 0; j < 4; ++j)
            if (cards.bone[v][j] >= 116 && cards.bone[v][j] <= 122) w += cards.weight[v][j];
        if (w >= 128 && vis[v]) pts.push_back(cards.pos[v]);
    }
    if (pts.size() < 16) fail("no ponytail card vertices");
    // Visible end (alpha-tested silhouette) and geometric end (the transparent tips): most strands end near the visible
    // end, a thinning few reach the geometric tip, which reproduces the original's alpha fade with real strand ends.
    float yVis = -1e9f, yTip = -1e9f;
    for (const auto& q : pts) yVis = std::max(yVis, q.y);
    for (size_t v = 0; v < cards.pos.size(); ++v) {
        int w = 0;
        for (int j = 0; j < 4; ++j)
            if (cards.bone[v][j] >= 116 && cards.bone[v][j] <= 122) w += cards.weight[v][j];
        if (w >= 128) yTip = std::max(yTip, cards.pos[v].y);
    }
    const float y0 = cx.tieBackY;
    // Chain 116..122 bind positions (per outfit): centre line of the ponytail, by y.
    std::vector<glm::vec3> chain;
    for (uint32_t b = 116; b <= 122; ++b) chain.push_back(cx.src.boneBind[b]);
    auto chainAt = [&](float y) {
        if (y <= chain.front().y) return chain.front();
        for (size_t i = 1; i < chain.size(); ++i)
            if (y <= chain[i].y) return glm::mix(chain[i - 1], chain[i], (y - chain[i - 1].y) / std::max(1e-3f, chain[i].y - chain[i - 1].y));
        return chain.back();
    };
    const int bins = std::max(2, int(std::ceil((yTip - y0) / slab)));
    struct Slab { bool ok = false; float cx = 0, cz = 0, ax = 0, az = 0; };
    std::vector<Slab> sl(size_t(bins) + 1);
    for (int b = 0; b <= bins; ++b) {
        std::vector<float> xs, zs;
        const float lo = y0 + (float(b) - 0.5f) * slab, hi = lo + slab;
        for (const auto& q : pts)
            if (q.y >= lo && q.y < hi) xs.push_back(q.x), zs.push_back(q.z);
        if (xs.size() < 8) continue;
        Slab& s = sl[size_t(b)];
        const glm::vec3 axis = chainAt(y0 + float(b) * slab); // the ponytail's own chain is the centre line
        s.ok = true, s.cx = axis.x, s.cz = axis.z;
        std::vector<float> dx, dz;
        for (size_t i = 0; i < xs.size(); ++i) dx.push_back(std::abs(xs[i] - s.cx)), dz.push_back(std::abs(zs[i] - s.cz));
        s.ax = std::max(0.6f, percentile(dx, pct)), s.az = std::max(0.6f, percentile(dz, pct));
    }
    sl[0] = {true, cx.tieCentre.x, cx.tieCentre.z, cx.tieRadius * 0.65f, cx.tieRadius * 0.65f}; // leaves the band inside its ring
    {   // Smooth the measured extents (card tips fan out in spikes), then taper monotonically after the thickest slab.
        for (int pass = 0; pass < 2; ++pass) {
            auto old = sl;
            for (int b = 1; b < bins; ++b)
                if (old[size_t(b)].ok && old[size_t(b - 1)].ok && old[size_t(b + 1)].ok) {
                    sl[size_t(b)].ax = (old[size_t(b - 1)].ax + 2 * old[size_t(b)].ax + old[size_t(b + 1)].ax) / 4;
                    sl[size_t(b)].az = (old[size_t(b - 1)].az + 2 * old[size_t(b)].az + old[size_t(b + 1)].az) / 4;
                    sl[size_t(b)].cx = (old[size_t(b - 1)].cx + 2 * old[size_t(b)].cx + old[size_t(b + 1)].cx) / 4;
                    sl[size_t(b)].cz = (old[size_t(b - 1)].cz + 2 * old[size_t(b)].cz + old[size_t(b + 1)].cz) / 4;
                }
        }
        int peak = 0;
        for (int b = 0; b <= bins; ++b)
            if (sl[size_t(b)].ok && sl[size_t(b)].ax * sl[size_t(b)].az > sl[size_t(peak)].ax * sl[size_t(peak)].az) peak = b;
        for (int b = peak + 1; b <= bins; ++b)
            if (sl[size_t(b)].ok) {
                int prev = b - 1;
                while (prev > peak && !sl[size_t(prev)].ok) --prev;
                sl[size_t(b)].ax = std::min(sl[size_t(b)].ax, sl[size_t(prev)].ax), sl[size_t(b)].az = std::min(sl[size_t(b)].az, sl[size_t(prev)].az);
            }
    }
    for (int b = 1; b <= bins; ++b) { // interpolate missing slabs
        if (sl[size_t(b)].ok) continue;
        int nb = b + 1;
        while (nb <= bins && !sl[size_t(nb)].ok) ++nb;
        const Slab a = sl[size_t(b - 1)], z = nb <= bins ? sl[size_t(nb)] : Slab{true, a.cx, a.cz, 0.6f, 0.6f};
        const float t = 1.0f / float(nb - b + 1);
        sl[size_t(b)] = {true, glm::mix(a.cx, z.cx, t), glm::mix(a.cz, z.cz, t), glm::mix(a.ax, z.ax, t), glm::mix(a.az, z.az, t)};
    }
    auto section = [&](float y) {
        const float fb = std::clamp((y - y0) / slab, 0.0f, float(bins));
        const int b = std::min(int(fb), bins - 1);
        const float t = fb - float(b);
        const Slab &a = sl[size_t(b)], &z = sl[size_t(b + 1)];
        return Slab{true, glm::mix(a.cx, z.cx, t), glm::mix(a.cz, z.cz, t), glm::mix(a.ax, z.ax, t), glm::mix(a.az, z.az, t)};
    };
    const float yRoot = cx.tieFrontY + inset;
    centre.clear(); // the bundle's centre line, root to the longest tip (settle)
    for (int k = 0; k <= 64; ++k) {
        const float y = glm::mix(yRoot, yTip, float(k) / 64.0f);
        if (y < y0) centre.emplace_back(cx.tieCentre.x, y, cx.tieCentre.z);
        else { const Slab q = section(y); centre.emplace_back(q.cx, y, q.cz); }
    }
    for (uint32_t i = 0; i < n; ++i) {
        const float rho = std::sqrt((float(i) + 0.5f) / float(n)) * (0.97f + 0.03f * rng.uniform());
        const float alpha = float(i) * 2.39996323f + 0.2f * (rng.uniform() - 0.5f);
        const float e = 1 - rng.uniform();
        const float tip = std::min(yTip, yVis - 0.5f * spread + (yTip - yVis + 0.5f * spread) * e * e * e) - 0.35f * spread * rho * rho;
        const float tw = twist * (rng.uniform() - 0.3f), ph1 = rng.uniform() * 2 * kPi, ph2 = rng.uniform() * 2 * kPi;
        const float amp = wave * (0.5f + rng.uniform());
        const float jr = 1 + noise * 0.1f * (rng.uniform() - 0.5f);
        std::vector<glm::vec3> path;
        constexpr int K = 72;
        for (int k = 0; k <= K; ++k) {
            const float s = float(k) / K, y = glm::mix(yRoot, tip, s);
            const float a = alpha + tw * s;
            float ex, ez, ccx, ccz;
            if (y < y0) { // inside the band: the root disc
                ccx = cx.tieCentre.x, ccz = cx.tieCentre.z, ex = ez = glm::mix(rootR, cx.tieRadius * 0.65f, (y - yRoot) / std::max(1e-3f, y0 - yRoot));
            } else {
                const Slab q = section(y);
                ccx = q.cx, ccz = q.cz, ex = q.ax, ez = q.az;
            }
            const float r = rho * jr;
            const float wv = amp * s * s;
            path.push_back({ccx + r * std::cos(a) * ex + wv * std::sin(ph1 + s * 3 * kPi), y, ccz + r * std::sin(a) * ez + wv * std::sin(ph2 + s * 2.5f * kPi)});
        }
        addStrand(g, path, cx.head);
    }
    return g;
}

Group buildFrontLocks(const Context& cx, Rng& rng) {
    const json& p = cx.P.at("frontLocks");
    Group g = makeGroup(p, "front_locks");
    const uint32_t per = count(p, "guidesPerLock", 1, 4096);
    const float rootBack = num(p, "rootBack"), rootDepth = num(p, "rootDepth"), tipClump = num(p, "tipClump"), noise = num(p, "noise");
    const float wMin = num(p, "widthMin"), wMax = num(p, "widthMax"), dMin = num(p, "depthMin"), dMax = num(p, "depthMax");
    const auto& cards = cx.src.cards;
    const auto& bind = cx.src.boneBind;
    const glm::vec3 c = cx.centre;
    for (const auto& lock : p.at("locks")) {
        const auto bones = lock.at("bones").get<std::vector<uint32_t>>();
        if (bones.size() < 2) fail("front lock needs >= 2 bones");
        std::vector<glm::vec3> P;
        for (uint32_t b : bones) {
            if (b >= bind.size()) fail("front lock bone " + std::to_string(b) + " outside the skeleton");
            P.push_back(bind[b]);
        }
        std::vector<float> cum(P.size(), 0);
        for (size_t i = 1; i < P.size(); ++i) cum[i] = cum[i - 1] + glm::length(P[i] - P[i - 1]);
        const float L = cum.back();
        const glm::vec3 T = safeNormalize(P.back() - P.front(), {0, 0, -1});
        auto chainAt = [&](float d) {
            size_t seg = 1;
            while (seg + 1 < P.size() && cum[seg] < d) ++seg;
            const float t = std::clamp((d - cum[seg - 1]) / std::max(1e-6f, cum[seg] - cum[seg - 1]), 0.0f, 1.0f);
            return glm::mix(P[seg - 1], P[seg], t);
        };
        // Cards weighted to this lock: offsets from the chain polyline.
        struct Off { float s; glm::vec3 o; };
        std::vector<Off> offs;
        for (size_t v = 0; v < cards.pos.size(); ++v) {
            int w = 0;
            for (int j = 0; j < 4; ++j)
                if (std::find(bones.begin(), bones.end(), cards.bone[v][j]) != bones.end()) w += cards.weight[v][j];
            if (w < 26) continue;
            float best = 1e9f, bs = 0;
            glm::vec3 bo(0);
            for (size_t i = 1; i < P.size(); ++i) {
                const glm::vec3 ab = P[i] - P[i - 1];
                const float t = std::clamp(glm::dot(cards.pos[v] - P[i - 1], ab) / std::max(1e-6f, glm::dot(ab, ab)), 0.0f, 1.0f);
                const glm::vec3 q = P[i - 1] + t * ab, o = cards.pos[v] - q;
                if (glm::length(o) < best) best = glm::length(o), bs = (cum[i - 1] + t * (cum[i] - cum[i - 1])) / L, bo = o;
            }
            offs.push_back({bs, bo});
        }
        // The lock follows its cards, not the bare chain: the chain bones hang straight down in front of the face, the
        // cards weighted to them sweep aside and stop at the brow (left fringe: cards to 480, chain to 464 over the
        // eye). Per slab along the chain, the cards' mean offset shifts the centre line; the lock ends after the last
        // slab with cards.
        constexpr int kSlabs = 5;
        glm::vec3 slabOff[kSlabs];
        int slabN[kSlabs] = {};
        for (auto& v : slabOff) v = glm::vec3(0);
        for (const auto& o : offs) {
            const int b = std::min(int(o.s * kSlabs), kSlabs - 1);
            slabOff[b] += o.o, ++slabN[b];
        }
        int lastSlab = -1;
        constexpr int kSlabCards = 8; // fewer card vertices in a slab: stray vertices, not a lock (left fringe: 4, 1, 0)
        for (int b = 0; b < kSlabs; ++b)
            if (slabN[b] >= kSlabCards) slabOff[b] /= float(slabN[b]), lastSlab = b;
        const float sEnd = lastSlab < 0 ? 1.0f : std::max(0.4f, float(lastSlab + 1) / kSlabs);
        for (int b = 0; b < kSlabs; ++b) // slabs without cards take the nearest slab's shift
            if (slabN[b] < kSlabCards) {
                int best = -1;
                for (int q = 0; q < kSlabs; ++q)
                    if (slabN[q] >= kSlabCards && (best < 0 || std::abs(q - b) < std::abs(best - b))) best = q;
                slabOff[b] = best < 0 ? glm::vec3(0) : slabOff[best];
            }
        auto shiftAt = [&](float s) {
            const float f = std::clamp(s * kSlabs - 0.5f, 0.0f, float(kSlabs - 1));
            const int i = std::min(int(f), kSlabs - 2);
            return glm::mix(slabOff[i], slabOff[i + 1], f - float(i));
        };
        for (auto& o : offs) o.o = tangentPart(o.o - shiftAt(o.s), T);
        // Width axis A: principal direction of the offsets (power iteration on their covariance), B = T x A.
        glm::mat3 C(0);
        for (const auto& o : offs) C += glm::outerProduct(o.o, o.o);
        glm::vec3 A = safeNormalize(glm::cross(T, safeNormalize(P.front() - c, {0, -1, 0})), {1, 0, 0});
        for (int it = 0; it < 32 && !offs.empty(); ++it) A = safeNormalize(tangentPart(C * A, T), A);
        const glm::vec3 B = glm::cross(T, A);
        constexpr int kBins = 4;
        float ea[kBins], eb[kBins];
        std::vector<float> all_a, all_b;
        for (const auto& o : offs) all_a.push_back(std::abs(glm::dot(o.o, A))), all_b.push_back(std::abs(glm::dot(o.o, B)));
        const float ga = std::clamp(percentile(all_a, 0.9f), wMin, wMax), gb = std::clamp(percentile(all_b, 0.9f), dMin, dMax);
        for (int b = 0; b < kBins; ++b) {
            std::vector<float> va, vb;
            for (const auto& o : offs)
                if (int(std::min(o.s, 0.999f) * kBins) == b) va.push_back(std::abs(glm::dot(o.o, A))), vb.push_back(std::abs(glm::dot(o.o, B)));
            ea[b] = va.size() >= 4 ? std::clamp(percentile(va, 0.9f), wMin, wMax) : ga;
            eb[b] = vb.size() >= 4 ? std::clamp(percentile(vb, 0.9f), dMin, dMax) : gb;
        }
        auto ext = [&](float s, const float* e) {
            const float f = std::clamp(s * kBins - 0.5f, 0.0f, float(kBins - 1));
            const int i = std::min(int(f), kBins - 2);
            return glm::mix(e[i], e[i + 1], f - float(i));
        };
        // Root on the scalp, `rootBack` up from the chain root towards the crown.
        glm::vec3 shift(0);
        if (lock.contains("rootShift")) {
            const auto v = lock["rootShift"].get<std::vector<float>>();
            if (v.size() != 3) fail("front lock rootShift needs 3 numbers");
            shift = {v[0], v[1], v[2]};
        }
        // Optional authored sweep of the lock's end (units, head space; growing with the square of the length): the
        // right fringe's chain and cards end in front of the eye, a dense strand lock there hid it (the cards' thin
        // tapered tips did not); swept out to the temple and up it clears the eye as the original's sweep reads.
        glm::vec3 tipShift(0);
        if (lock.contains("tipShift")) {
            const auto v = lock["tipShift"].get<std::vector<float>>();
            if (v.size() != 3) fail("front lock tipShift needs 3 numbers");
            tipShift = {v[0], v[1], v[2]};
        }
        const glm::vec3 d0 = glm::normalize(P.front() + shift - c), up(0, 0, 1);
        const float th = std::acos(std::clamp(glm::dot(d0, up), -1.0f, 1.0f));
        const glm::vec3 ur = slerp(d0, up, th > 1e-3f ? std::min(1.0f, rootBack / (cx.cap.at(d0) * th)) : 0.0f);
        const glm::vec3 rootC = c + ur * (cx.cap.at(ur) - rootDepth);
        for (uint32_t i = 0; i < per; ++i) {
            const float rho = std::sqrt((float(i) + 0.5f) / float(per)), a = float(i) * 2.39996323f + 0.3f * (rng.uniform() - 0.5f);
            const float al = rho * std::cos(a), be = rho * std::sin(a);
            const float ph = rng.uniform() * 2 * kPi, amp = noise * (0.5f + rng.uniform());
            const float lenScale = 1 - 0.26f * rng.uniform() * rho; // feather the edge of each fringe lock
            std::vector<glm::vec3> path;
            const glm::vec3 rootOff = tangentPart(A, ur) * (al * ext(0, ea) * 0.7f) + tangentPart(B, ur) * (be * ext(0, eb) * 0.5f);
            path.push_back(rootC + rootOff);
            constexpr int K = 24;
            for (int k = 0; k <= K; ++k) {
                const float s = float(k) / K * lenScale * sEnd;
                const glm::vec3 q = chainAt(s * L) + shiftAt(s) + tipShift * (s * s / (sEnd * sEnd));
                const float clump = 1 - tipClump * s / sEnd;
                const glm::vec3 o = (A * (al * ext(s, ea)) + B * (be * ext(s, eb))) * clump + A * (amp * 0.3f * std::sin(ph + s * 2 * kPi) * s);
                path.push_back(q + o);
            }
            addStrand(g, path, cx.head);
        }
    }
    return g;
}

Group buildFlyaways(const Context& cx, Rng& rng) {
    const json& p = cx.P.at("flyaways");
    Group g = makeGroup(p, "flyaways");
    const uint32_t n = count(p, "guides", 0, 1 << 16);
    const float lMin = num(p, "lengthMin"), lMax = num(p, "lengthMax"), lift = num(p, "lift"), curl = num(p, "curl");
    const glm::vec3 c = cx.centre;
    const glm::vec3 axis = glm::normalize(cx.tieCentre - c);
    std::vector<glm::vec3> path;
    constexpr int K = 16;
    path.reserve(K + 1);
    for (uint32_t i = 0; i < n; ++i) {
        glm::vec3 u = hairlineDir(cx, (float(i) + rng.uniform()) / float(n));
        // A few broken hairs catch light across the crown, not only along its edge.
        if (i % 3 == 0) u = slerp(u, axis, rng.range(0.15f, 0.65f));
        const float radius = cx.cap.at(u);
        const glm::vec3 root = c + u * (radius - 0.3f);
        glm::vec3 f = tangentPart(glm::vec3(cx.field.at(root)), u);
        const glm::vec3 toTie = safeNormalize(tangentPart(cx.tieCentre - root, u), {0, 1, 0});
        f = glm::length(f) > 1e-6f && glm::dot(f, toTie) > -0.2f ? glm::normalize(f) : toTie;
        const glm::vec3 dir = safeNormalize(glm::mix(toTie, f, 0.4f), toTie);
        const glm::vec3 lateral = glm::cross(u, dir);
        const float L = rng.range(lMin, lMax), ph = rng.uniform() * 2 * kPi, cr = curl * rng.uniform();
        path.clear();
        for (int k = 0; k <= K; ++k) {
            const float s = float(k) / K;
            const glm::vec3 v = stepOnSphere(u, dir, s * L / radius);
            const float wave = ph + s * 2 * kPi;
            const float h = cx.cap.at(v) - 0.3f + lift * L * s * (2 - s) + cr * s * std::sin(wave);
            path.push_back(c + v * h + lateral * (cr * s * std::cos(wave)));
        }
        addStrand(g, path, cx.head);
    }
    return g;
}

} // namespace

const std::vector<std::string>& laraOutfits() {
    static const std::vector<std::string> names = {"lara", "lara_bikini", "lara_casual", "lara_jungle_a", "lara_jungle_b",
                                                   "lara_jungle_heavy", "lara_snow_heavy", "lara_snow_light", "lara_wetsuit_cold", "lara_wetsuit_warm"};
    return names;
}

std::string_view defaultLaraGroomParams() { return {reinterpret_cast<const char*>(kParams), sizeof(kParams)}; }

LaraHairSource loadLaraHairSource(const cdc::BigfileSet& bf, const std::string& outfit) {
    const std::string drm = "pc-w\\" + outfit + ".drm";
    if (!bf.read(drm)) fail(drm + " not found in the game files");
    const scene::SceneData sc = formats::loadDrmScene(bf, drm);
    int si = -1;
    for (size_t i = 0; i < sc.skeletons.size(); ++i)
        if (sc.skeletons[i].bones.size() > 152) { si = int(i); break; }
    if (si < 0) fail(outfit + ": no skeleton with the hair chain bones (>= 153 bones)");
    LaraHairSource src;
    src.outfit = outfit;
    const auto& sk = sc.skeletons[size_t(si)];
    for (const auto& p : anim::bindPositions(sk)) src.boneBind.push_back(p);
    for (const auto& b : sk.bones) src.boneParent.push_back(b.parent);
    // Hair materials: those of any submesh with a vertex weighted to a chain bone (113..152).
    std::set<uint32_t> hairMats;
    for (const auto& m : sc.meshes) {
        if (m.skin.empty() || m.skeleton != si) continue;
        for (const auto& s : m.submeshes)
            for (uint32_t i = s.firstIndex; i < s.firstIndex + s.indexCount; ++i) {
                const auto& k = m.skin[m.indices[i]];
                bool touch = false;
                for (int j = 0; j < 4; ++j) touch |= k.weight[j] && hairBone(k.bone[j]);
                if (touch) { hairMats.insert(s.materialId); break; }
            }
    }
    for (const auto& m : sc.meshes) {
        if (m.skin.empty() || m.skeleton != si) continue;
        for (const auto& s : m.submeshes) {
            LaraHairMesh* dst = nullptr;
            if (hairMats.count(s.materialId)) dst = s.blend != scene::Blend::Opaque ? &src.cards : s.doubleSided ? &src.cap : &src.tie;
            else {
                size_t headV = 0, all = 0;
                for (uint32_t i = s.firstIndex; i < s.firstIndex + s.indexCount; ++i) {
                    const auto& k = m.skin[m.indices[i]];
                    const int best = int(std::max_element(k.weight, k.weight + 4) - k.weight);
                    headV += k.bone[best] >= 16 && k.bone[best] <= 51, ++all;
                }
                if (all && headV * 2 >= all && s.blend == scene::Blend::Opaque) dst = &src.head;
            }
            if (!dst) continue;
            if (dst == &src.cards && src.cardTexture.empty()) {
                for (const auto& t : sc.textures)
                    if (t.id == s.textureId && !t.mips.empty() && !t.cube) {
                        src.cardTexWidth = t.mips[0].width, src.cardTexHeight = t.mips[0].height;
                        src.cardTexture = formats::toRgba8(t.format, t.mips[0].width, t.mips[0].height, t.mips[0].data);
                        break;
                    }
            }
            std::map<uint32_t, uint32_t> remap;
            auto vert = [&](uint32_t v) {
                const auto [it, fresh] = remap.try_emplace(v, uint32_t(dst->pos.size()));
                if (fresh) {
                    const auto& x = m.vertices[v];
                    const auto& k = m.skin[v];
                    dst->pos.push_back({x.position[0], x.position[1], x.position[2]});
                    dst->uv.push_back({x.uv[0], x.uv[1]});
                    dst->bone.push_back({k.bone[0], k.bone[1], k.bone[2], k.bone[3]});
                    dst->weight.push_back({k.weight[0], k.weight[1], k.weight[2], k.weight[3]});
                }
                return it->second;
            };
            for (uint32_t i = s.firstIndex; i + 2 < s.firstIndex + s.indexCount; i += 3)
                dst->tris.push_back({vert(m.indices[i]), vert(m.indices[i + 1]), vert(m.indices[i + 2])});
        }
    }
    if (src.cap.tris.empty() || src.cards.tris.empty() || src.tie.tris.empty())
        fail(outfit + ": hair cap / cards / tie submeshes not found (" + std::to_string(src.cap.tris.size()) + " / " +
             std::to_string(src.cards.tris.size()) + " / " + std::to_string(src.tie.tris.size()) + " triangles)");
    return src;
}

namespace {
// Moves every movable rest point of groups[group] out of the group's colliders (bind pose) to radius + collisionMargin +
// 0.05: a point the solver finds inside is pushed out on its first step, which stretched the pinned root segment (scalp
// +36 %, fly-aways +117 %) and made the root contact chaotic (HairTest2, RefSolver on the bind pose).
void clearColliders(Groom& g, uint32_t group) {
    Group& gr = g.groups[group];
    const float margin = gr.sim.collisionMargin + 0.05f;
    for (const Collider& c : g.colliders) {
        if (!(c.groupMask >> group & 1u)) continue;
        const float r = c.radius + margin;
        const glm::vec3 ab = c.p1 - c.p0;
        const float ab2 = glm::dot(ab, ab);
        for (size_t i = 0; i < gr.restPositions.size(); ++i) {
            glm::vec4& p = gr.restPositions[i];
            if (p.w == 0.0f) continue; // pinned root
            const glm::vec3 x(p);
            const glm::vec3 q = ab2 > 1e-8f ? c.p0 + ab * std::clamp(glm::dot(x - c.p0, ab) / ab2, 0.0f, 1.0f) : c.p0;
            const glm::vec3 d = x - q;
            const float l = glm::length(d);
            if (l < r) p = glm::vec4(q + (l > 1e-5f ? d / l : glm::vec3(0, 0, 1)) * r, p.w);
        }
    }
}

// Gravity settle of a bundle's centre line (bind pose: every bone at its bind, no wind or water): one strand of `pps`
// points with the group's solver parameters but no global shape constraint, its collision margin the bundle's half thickness so the whole bundle rests on
// the colliders, run `rounds` times for `seconds`, each run's end shape the next run's rest shape (the shape constraints
// then hold the hanging shape, no further drop). Deterministic: fixed steps, fixed inputs.
std::vector<glm::vec3> settleCurve(const Groom& g, uint32_t group, std::span<const glm::vec3> curve, uint32_t pps,
                                   float margin, int rounds, float seconds) {
    Groom one; // the solver reads groups[group] and the colliders' group bits only
    one.skeletonBones = g.skeletonBones;
    one.colliders = g.colliders;
    one.groups.resize(group + 1);
    Group& s = one.groups[group];
    s.name = g.groups[group].name;
    s.pointsPerStrand = pps;
    s.sim = g.groups[group].sim;
    s.sim.collisionMargin = margin;
    s.sim.globalStiffness = 0; // drape: the runtime global constraint then holds the bundle at this shape
    addStrand(s, std::vector<glm::vec3>(curve.begin(), curve.end()), uint16_t(g.groups[group].influenceBone.empty() ? 0 : g.groups[group].influenceBone[0]));
    const std::vector<glm::mat4> bones(g.skeletonBones, glm::mat4(1.0f));
    RefSolver::Options o;
    o.simRate = 60;
    const int frames = int(std::lround(seconds * 60.0f));
    for (int r = 0; r < rounds; ++r) {
        RefSolver solver;
        if (!solver.init(one, group, o)) fail("settle: group " + s.name + " unusable");
        for (int f = 0; f < frames; ++f) solver.step(1.0f / 60.0f, bones, {});
        const auto pos = solver.positions();
        for (size_t i = 0; i < s.restPositions.size(); ++i) s.restPositions[i] = glm::vec4(glm::vec3(pos[i]), s.restPositions[i].w);
    }
    std::vector<glm::vec3> out;
    for (const auto& p : s.restPositions) out.emplace_back(p);
    return out;
}

// Rotation (unit quaternion) turning unit a onto unit b along the shortest arc.
glm::quat arc(const glm::vec3& a, const glm::vec3& b) {
    const float d = glm::dot(a, b);
    if (d < -0.9999f) { glm::vec3 x, y; basis(a, x, y); return glm::angleAxis(kPi, x); }
    const glm::vec3 c = glm::cross(a, b);
    return glm::normalize(glm::quat(1.0f + d, c.x, c.y, c.z));
}

// Moves the guides [first, first + count) of a group with their bundle: each point keeps its offset from the nearest point of
// the centre line `from`, turned with the centre line's tangent onto the settled line `to` (same point count). Points past
// either end follow the end segment. Roots (pinned) stay.
void sweepBundle(Group& g, uint32_t first, uint32_t count, std::span<const glm::vec3> from, std::span<const glm::vec3> to) {
    const size_t n = from.size();
    std::vector<glm::vec3> tf(n), tt(n);
    for (size_t i = 0; i < n; ++i) {
        const size_t a = i ? i - 1 : 0, b = std::min(i + 1, n - 1);
        tf[i] = safeNormalize(from[b] - from[a], {0, 1, 0}), tt[i] = safeNormalize(to[b] - to[a], tf[i]);
    }
    std::vector<glm::quat> rot(n);
    for (size_t i = 0; i < n; ++i) rot[i] = arc(tf[i], tt[i]);
    for (uint32_t s = first; s < first + count; ++s)
        for (auto& p : g.strand(s)) {
            if (p.w == 0.0f) continue;
            const glm::vec3 x(p);
            size_t seg = 0;
            float bestD = 1e30f, f = 0;
            for (size_t i = 0; i + 1 < n; ++i) {
                const glm::vec3 e = from[i + 1] - from[i];
                float t = glm::dot(x - from[i], e) / std::max(glm::dot(e, e), 1e-8f);
                const float tc = std::clamp(t, i == 0 ? -1e9f : 0.0f, i + 2 == n ? 1e9f : 1.0f);
                const float d = glm::length(x - (from[i] + e * std::clamp(t, 0.0f, 1.0f)));
                if (d < bestD) bestD = d, seg = i, f = tc;
            }
            const glm::vec3 c0 = from[seg] + (from[seg + 1] - from[seg]) * f;
            const glm::vec3 c1 = to[seg] + (to[seg + 1] - to[seg]) * f;
            const glm::quat q = glm::slerp(rot[seg], rot[seg + 1], std::clamp(f, 0.0f, 1.0f));
            p = glm::vec4(c1 + q * (x - c0), p.w);
        }
}
} // namespace

Groom generateLaraGroom(const LaraHairSource& src, std::string_view paramsJson) {
    Context cx(src);
    try { cx.P = json::parse(paramsJson); } catch (const std::exception& e) { fail(std::string("parameters: ") + e.what()); }
    if (cx.P.value("format", "") != "ou-lara-groom-params" || cx.P.value("version", 0) != 1) fail("parameters: not ou-lara-groom-params version 1");
    if (src.boneBind.size() <= 152) fail("source skeleton lacks the hair bones");
    Groom g;
    try {
        cx.head = uint16_t(count(cx.P, "headBone", 0, uint32_t(src.boneBind.size() - 1)));
        prepare(cx);
        const uint64_t seed = cx.P.at("seed").get<uint64_t>();
        Rng rScalp(seed ^ 0x5CA1ull), rPony(seed ^ 0x9071ull), rFront(seed ^ 0xF407ull), rFly(seed ^ 0xF1A7ull), rFollow(seed ^ 0xF011ull);
        g.groups.push_back(buildScalp(cx, rScalp));
        std::vector<glm::vec3> ponyCentre;
        g.groups.push_back(buildPonytail(cx, rPony, ponyCentre));
        g.groups.push_back(buildFrontLocks(cx, rFront));
        addHanging(cx, g.groups[0], g.groups[2], cx.P.at("scalp"), rScalp);
        if (cx.P.contains("flyaways") && count(cx.P["flyaways"], "guides", 0, 1 << 16)) g.groups.push_back(buildFlyaways(cx, rFly));
        g.skeletonBones = uint32_t(src.boneBind.size());
        for (const auto& jc : cx.P.at("colliders")) {
            Collider c;
            c.name = jc.value("name", "");
            const std::string kind = jc.at("kind").get<std::string>();
            if (kind != "sphere" && kind != "capsule") fail("collider kind " + kind);
            c.kind = kind == "sphere" ? Collider::Kind::Sphere : Collider::Kind::Capsule;
            c.bone = jc.at("bone").get<int32_t>();
            c.bone1 = c.kind == Collider::Kind::Capsule ? jc.at("bone1").get<int32_t>() : -1;
            const int32_t nb = int32_t(src.boneBind.size());
            if (c.bone < 0 || c.bone >= nb || (c.kind == Collider::Kind::Capsule && (c.bone1 < 0 || c.bone1 >= nb)))
                fail("collider " + c.name + " bone out of range");
            auto offset = [&](const char* k) {
                if (!jc.contains(k)) return glm::vec3(0);
                const auto v = jc[k].get<std::vector<float>>();
                if (v.size() != 3) fail("collider " + c.name + " " + k + " needs 3 numbers");
                return glm::vec3(v[0], v[1], v[2]);
            };
            c.p0 = src.boneBind[size_t(c.bone)] + offset("offset");
            c.p1 = c.kind == Collider::Kind::Capsule ? src.boneBind[size_t(c.bone1)] + offset("offset1") : c.p0;
            c.radius = num(jc, "radius");
            c.groupMask = 0;
            for (const auto& name : jc.value("groups", std::vector<std::string>{"all"})) {
                if (name == "all") { c.groupMask = ~0u; continue; }
                const auto it = std::find_if(g.groups.begin(), g.groups.end(), [&](const Group& gr) { return gr.name == name; });
                if (it == g.groups.end()) fail("collider " + c.name + " names unknown group " + name);
                c.groupMask |= 1u << (it - g.groups.begin());
            }
            g.colliders.push_back(std::move(c));
        }
        const char* keys[] = {"scalp", "ponytail", "frontLocks", "flyaways"};
        for (size_t i = 0; i < g.groups.size(); ++i) {
            const json& jg = cx.P.at(keys[i]);
            Group& gr = g.groups[i];
            clearColliders(g, uint32_t(i));
            if (jg.contains("settle") && (i == 1 || i == 2)) { // ponytail / front locks: each bundle hangs as one
                const json& js = jg["settle"];
                const int rounds = int(count(js, "rounds", 1, 16));
                const float secs = num(js, "seconds"), margin = num(js, "margin");
                const uint32_t bundles = i == 1 ? 1u : uint32_t(jg.at("locks").size());
                // Only the authored locks form bundles. The traced fringe follows
                // them in storage, but each of those guides has its own rest path.
                const uint32_t per = i == 1 ? gr.guideCount() : jg.at("guidesPerLock").get<uint32_t>();
                for (uint32_t b = 0; b < bundles; ++b) {
                    std::vector<glm::vec3> from;
                    if (i == 1) from = resample(ponyCentre, gr.pointsPerStrand);
                    else
                        for (uint32_t k = 0; k < gr.pointsPerStrand; ++k) {
                            glm::vec3 m(0);
                            for (uint32_t s = b * per; s < (b + 1) * per; ++s) m += glm::vec3(gr.strand(s)[k]);
                            from.push_back(m / float(per));
                        }
                    const auto to = settleCurve(g, uint32_t(i), from, gr.pointsPerStrand, margin, rounds, secs);
                    sweepBundle(gr, b * per, per, from, to);
                }
                clearColliders(g, uint32_t(i));
            }
            makeFollow(g.groups[i], num(jg, "followRootRadius"), rFollow, i == 0 ? &cx.centre : nullptr, i == 0 ? num(jg, "followDepth") : 0.0f);
            shuffleForLod(g.groups[i], seed + i * 0x1000193ull);
        }
        for (const auto& jp : cx.P.at("presets"))
            g.presets.push_back({jp.at("name").get<std::string>(), uint8_t(count(jp, "quality", 1, 5)), num(jp, "guideFraction"), count(jp, "followCount", 0, 255)});
    } catch (const nlohmann::json::exception& e) { fail(std::string("parameters: ") + e.what()); }
    g.name = "lara:" + src.outfit;
    g.boneBind = src.boneBind;
    if (const auto e = validate(g); !e.empty()) fail("generated groom invalid: " + e.front());
    return g;
}

} // namespace ou::hair
