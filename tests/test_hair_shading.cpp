// Marschner-class hair shading (render/vk/shaders/hair_shading.glsl compiled as C++): energy, reciprocity, robustness,
// pigment / wetness response, backlighting and Lara's brown calibration. OU_HAIR_PREVIEW=<dir> also writes a lit
// tress preview (sun / backlight / indoor) as <dir>/hair_shading_preview.ppm. docs/hair/MARSCHNER_SHADING.md.
#include "hair/Groom.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <gtest/gtest.h>
#include <glm/glm.hpp>

namespace shade {
using namespace glm;
#include "render/vk/shaders/hair_shading.glsl"
} // namespace shade

using namespace shade;

namespace {
const glm::vec3 kT(0, 0, 1); // fiber along Z; fiber frame: L = (cos t cos p, cos t sin p, sin t)

glm::vec3 dir(float theta, float phi) { return {std::cos(theta) * std::cos(phi), std::cos(theta) * std::sin(phi), std::sin(theta)}; }

HairShadingParams lossless(float rough, float shift, float wet)
{
    HairShadingParams p = ouHairParamsFromMaterial(glm::vec3(0.5f), 0.0f, 0.0f, 0, 0, rough, shift, 0, 0.5f, wet, 0.5f);
    return p; // melanin 0: sigmaA 0
}

HairShadingParams lara(float v = 0.5f, float wet = 0.0f, float rnd = 0.5f, float melanin = -2.0f)
{
    ou::hair::Material m;
    return ouHairParamsFromMaterial(m.baseColorSrgb, melanin < -1.0f ? m.melanin : melanin, m.redness, m.rootDarken,
                                    m.tipLighten, m.roughnessR, m.shift, m.wetDarken, v, wet, rnd);
}

// Integral of ouHairShade over all light directions (unit radiance): the fraction of uniform light sent toward V.
glm::vec3 furnace(const HairShadingParams& p, glm::vec3 V, float tau, int nt = 1200, int np = 360)
{
    glm::vec3 sum(0);
    float dt = 3.14159265f / nt, dp = 6.2831853f / np;
    for (int i = 0; i < nt; ++i) {
        float t = -1.5707963f + (i + 0.5f) * dt;
        for (int j = 0; j < np; ++j) sum += ouHairShade(kT, V, dir(t, (j + 0.5f) * dp), glm::vec3(1), p, tau) * std::cos(t);
    }
    return sum * dt * dp;
}

bool finite(glm::vec3 c) { return std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z); }
float lum(glm::vec3 c) { return glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f)); }
} // namespace

TEST(HairShading, WhiteFurnaceConservesEnergy)
{
    float lo = 1e9f, hi = 0;
    for (float rough : {0.1f, 0.25f, 0.5f})
        for (float wet : {0.0f, 1.0f})
            for (float tau : {1.0f, 0.3f, 0.0f}) {
                HairShadingParams p = lossless(rough, -0.06f, wet);
                for (float thO : {0.0f, 1.0f, 1.55f}) {
                    glm::vec3 e = furnace(p, dir(thO, 0.3f), tau, 600, 180);
                    hi = std::max(hi, e.x);
                    if (tau == 1.0f && thO <= 1.0f && rough <= 0.25f) lo = std::min(lo, e.x);
                    EXPECT_LE(e.x, 1.0f + 2e-3f) << rough << " " << wet << " " << tau << " " << thO;
                    // Wide lobes lose the part of their Gaussian past the poles; Lara's roughness and below keep most.
                    if (tau == 1.0f && thO <= 1.0f && rough <= 0.25f) {
                        EXPECT_GE(e.x, 0.9f) << "lossless fiber loses energy " << rough << " " << thO;
                    }
                }
            }
    std::printf("lossless furnace: max %.4f, min (tau 1, theta_o <= 1, roughness <= 0.25) %.4f\n", hi, lo);
    // Uniform ambient light on lossless hair is returned but for the occluded part of the white sheen, never more.
    for (float thO : {0.0f, 0.8f, 1.5f}) {
        const HairShadingParams p = lossless(0.25f, -0.06f, 0);
        const float a = ouHairAmbient(kT, dir(thO, 0), glm::vec3(1), p, 1).x;
        EXPECT_LE(a, 1.0f + 1e-3f);
        const float sheen = std::min(p.rWhite.x * ouHairMeanFresnel(std::cos(thO), p.eta) / ouHairMeanFresnel(1.0f, p.eta), 1.0f);
        EXPECT_NEAR(a, 1.0f - (1.0f - kOuHairAmbientSheen) * sheen, 1e-3f);
    }
    // Absorbing hair stays below the lossless bound in every channel.
    glm::vec3 e = furnace(lara(), dir(0.2f, 0.0f), 0.5f, 600, 180);
    EXPECT_LT(glm::max(e.x, glm::max(e.y, e.z)), 1.0f);
}

TEST(HairShading, SingleScatteringIsReciprocal)
{
    HairShadingParams p = lara();
    for (int k = 0; k < 64; ++k) {
        float a = k * 0.7f, b = k * 1.3f + 0.4f;
        glm::vec3 L = dir(std::sin(a) * 1.4f, a * 2.1f), V = dir(std::cos(b) * 1.4f, b);
        float cosI = std::sqrt(1 - L.z * L.z), cosO = std::sqrt(1 - V.z * V.z);
        glm::vec3 f1 = ouHairShade(kT, V, L, glm::vec3(1), p, 1.0f) / cosI;
        glm::vec3 f2 = ouHairShade(kT, L, V, glm::vec3(1), p, 1.0f) / cosO;
        for (int c = 0; c < 3; ++c) EXPECT_NEAR(f1[c], f2[c], 1e-4f + 1e-4f * std::fabs(f1[c])) << k;
    }
}

TEST(HairShading, DegenerateInputsStayFinite)
{
    HairShadingParams p = lara();
    glm::vec3 side = dir(0.0f, 1.0f);
    const glm::vec3 cases[][2] = {{kT, side}, {side, kT}, {kT, kT}, {kT, -kT}, {-kT, kT}, {side, side}, {side, -side}};
    for (auto& c : cases)
        for (float tau : {0.0f, 1e-7f, 0.3f, 1.0f}) {
            EXPECT_TRUE(finite(ouHairShade(kT, c[0], c[1], glm::vec3(5), p, tau)));
            EXPECT_EQ(ouHairShade(kT, c[0], c[1], glm::vec3(0), p, tau), glm::vec3(0));
        }
    EXPECT_TRUE(finite(ouHairAmbient(kT, kT, glm::vec3(1), p, 0.0f)));
    for (float m : {0.0f, 1.0f})
        EXPECT_TRUE(finite(ouHairAlbedo(ouHairParamsFromMaterial(glm::vec3(0), m, 1, 1, 1, 0, 0, 1, 0, 1, 0.999f))));
    EXPECT_TRUE(finite(ouHairAlbedo(ouHairParamsFromMaterial(glm::vec3(0), -1, 0, 0, 0, 0.25f, 0, 0, 0, 0, 0)))); // colour path
}

TEST(HairShading, MelaninAndWetnessDarken)
{
    glm::vec3 V = dir(0.1f, 0.0f), L = dir(0.3f, 2.5f);
    float prevA = 1e9f, prevS = 1e9f;
    for (float m = 0.0f; m <= 1.0f; m += 0.1f) {
        HairShadingParams p = lara(0.5f, 0.0f, 0.5f, m);
        float a = lum(ouHairAlbedo(p)), s = lum(ouHairShade(kT, V, L, glm::vec3(1), p, 0.5f));
        EXPECT_LT(a, prevA) << m;
        EXPECT_LE(s, prevS) << m;
        prevA = a, prevS = s;
    }
    prevA = 1e9f;
    for (float w = 0.0f; w <= 1.0f; w += 0.25f) {
        float a = lum(ouHairAlbedo(lara(0.5f, w)));
        EXPECT_LT(a, prevA) << w;
        prevA = a;
    }
    // Root darker than tip.
    EXPECT_LT(lum(ouHairAlbedo(lara(0.0f))), lum(ouHairAlbedo(lara(1.0f))));
    // Wet hair: a sharper R peak (narrower lobe at the same energy) at the mirror direction.
    glm::vec3 Lm = dir(-0.1f - 2 * 0.06f, 0.0f);
    EXPECT_GT(ouHairSingle(kT, V, Lm, lara(0.5f, 1.0f)).z, ouHairSingle(kT, V, Lm, lara(0.5f, 0.0f)).z);
}

// The key light's white highlight (ouHairSingleR) is exactly ouHairSingle's R lobe: an opaque fibre (TT / TRT / residual
// absorbed) reflects the same, and a coloured one never less than its blue channel's share.
TEST(HairShading, ReflectionLobeIsTheRPartOfSingleScattering)
{
    HairShadingParams opaque = ouHairParamsFromMaterial(glm::vec3(0.2f), -1, 0, 0, 0, 0.35f, -0.06f, 0, 0.5f, 0, 0.5f);
    opaque.sigmaA = glm::vec3(1e3f);
    opaque = ouHairFinishParams(opaque);
    for (int k = 0; k < 32; ++k) {
        const glm::vec3 V = dir(-1.2f + 0.08f * k, 0.3f * k), L = dir(1.0f - 0.07f * k, 2.1f + 0.4f * k);
        const float r = ouHairSingleR(kT, V, L, opaque);
        EXPECT_NEAR(r, ouHairSingle(kT, V, L, opaque).x, 1e-3f * r + 1e-6f) << k;
        EXPECT_LE(r, ouHairSingle(kT, V, L, lara()).z + 1e-6f) << k;
        EXPECT_GE(r, 0.0f);
    }
}

// tru.exe's IrradianceState layout (PS lib 56): Red0/Green0/Blue0 . (xy, xz, yz, zz) + Red1/Green1/Blue1 . (x, y, z, x² - y²)
// + Base, saturated to maxE.
TEST(HairShading, IrradianceStateMatchesTheGameFormula)
{
    const glm::vec4 r0(0.1f, -0.2f, 0.3f, 0.05f), r1(0.2f, 0.1f, -0.1f, 0.07f), z(0), base(0.3f, 0.2f, 0.1f, 0);
    for (glm::vec3 n : {glm::vec3(0, 0, 1), glm::normalize(glm::vec3(1, -2, 0.5f)), glm::vec3(-1, 0, 0)}) {
        const float want = r0.x * n.x * n.y + r0.y * n.x * n.z + r0.z * n.y * n.z + r0.w * n.z * n.z +
                           r1.x * n.x + r1.y * n.y + r1.z * n.z + r1.w * (n.x * n.x - n.y * n.y) + 0.3f;
        const glm::vec3 e = ouHairIrradianceSH(n, r0, r1, z, z, z, z, base, 1.0f);
        EXPECT_NEAR(e.x, std::clamp(want, 0.0f, 1.0f), 1e-5f);
        EXPECT_NEAR(e.y, 0.2f, 1e-6f);
        EXPECT_NEAR(e.z, 0.1f, 1e-6f);
    }
    EXPECT_NEAR(ouHairIrradianceSH(glm::vec3(0, 0, 1), z, z, z, z, z, z, glm::vec4(3.0f), 2.5f).x, 2.5f, 1e-6f); // maxE
}

TEST(HairShading, BacklitTransmissionIsVisibleAndColoured)
{
    HairShadingParams p = lara();
    glm::vec3 V = dir(0.0f, 0.0f);
    glm::vec3 back = ouHairSingle(kT, V, dir(0.0f, 3.14159265f), p);   // light straight behind the fiber
    glm::vec3 side = ouHairSingle(kT, V, dir(0.0f, 1.5707963f), p);
    EXPECT_GT(back.x, 3.0f * side.x);
    EXPECT_GT(back.x, back.z * 1.5f); // red passes melanin, blue is absorbed
    // Light blonde transmits far more.
    HairShadingParams blonde = lara(0.5f, 0.0f, 0.5f, 0.3f);
    EXPECT_GT(ouHairSingle(kT, V, dir(0.0f, 3.14159265f), blonde).x, 2.0f * back.x);
}

TEST(HairShading, LaraBrownMatchesTexture)
{
    const glm::vec3 target = glm::vec3(49, 34, 23) / 255.0f; // #312217, mean of the original hair texture 306
    glm::vec3 lin = ouHairDisplayToLinear(target);
    auto report = [&](const char* what, const HairShadingParams& p) {
        glm::vec3 alb = ouHairAlbedo(p), s = ouHairLinearToDisplay(alb) * 255.0f;
        float dE = ouHairDeltaE(alb, lin);
        std::printf("%s: albedo sRGB (%.1f, %.1f, %.1f), dE76 %.2f\n", what, s.x, s.y, s.z, dE);
        // Brown, not grey: red > green > blue, and still red-dominant under uniform light with the white sheen.
        glm::vec3 amb = ouHairAmbient(kT, dir(0.0f, 0.0f), glm::vec3(1), p, 1.0f);
        EXPECT_GT(amb.x, amb.y) << what;
        EXPECT_GT(amb.y, amb.z) << what;
        return dE;
    };
    // Texture colour mode (melanin < 0), Material defaults otherwise: the original colour.
    EXPECT_LT(report("Material colour mode", lara(0.5f, 0.0f, 0.5f, -1.0f)), 1.5f);
    // Material defaults (melanin 0.82, redness 0.35): melanin's closest brown to the texture (kOuHairMelaninScale).
    EXPECT_LT(report("Material melanin defaults", lara()), 7.5f);
    ou::hair::Material m;
    glm::vec2 fit = ouHairFitMelanin(target, m.roughnessR, m.shift);
    std::printf("fit melanin %.3f redness %.3f\n", fit.x, fit.y);
    EXPECT_LT(report("melanin fit", ouHairParamsFromMaterial(target, fit.x, fit.y, 0, 0, m.roughnessR, m.shift, 0, 0.5f, 0, 0.5f)), 7.0f);
    // The colour inversion round-trips blonde, red, dark brown and black.
    for (glm::vec3 c : {glm::vec3(190, 150, 100), glm::vec3(130, 55, 25), target * 255.0f, glm::vec3(18, 14, 12)}) {
        glm::vec3 a = ouHairAlbedo(ouHairParamsFromMaterial(c / 255.0f, -1, 0, 0, 0, 0.25f, 0, 0, 0.5f, 0, 0.5f));
        EXPECT_LT(ouHairDeltaE(a, ouHairDisplayToLinear(c / 255.0f)), 1.0f) << c.x << " " << c.y << " " << c.z;
    }
}

// A ponytail-like tress: a horizontal cylinder of strands along X, seen from +Y (camera), the strands arcing in the XZ
// plane so the R / TRT highlight bands form; three rigs (sun + sky, backlight, indoor lamp) side by side, top row the
// texture colour mode (melanin < 0), bottom row the Material melanin defaults. Transmittance toward a light =
// (1 - opacity)^(layers crossed along the chord to the light).
TEST(HairShading, Preview)
{
    const char* dir0 = std::getenv("OU_HAIR_PREVIEW");
    if (!dir0) GTEST_SKIP() << "set OU_HAIR_PREVIEW=<dir> to write the preview";
    const int W = 256, H = 256, panels = 3, rows = 2;
    std::vector<unsigned char> img(size_t(W) * panels * H * rows * 3);
    struct Light { glm::vec3 d, c; };
    struct Rig { Light l[2]; glm::vec3 ambient; };
    const float pi = 3.14159265f;
    const Rig rigs[3] = {
        {{{glm::normalize(glm::vec3(-0.3f, 0.6f, 0.75f)), glm::vec3(1.0f, 0.95f, 0.85f) * 3.0f}, {glm::vec3(0, 1, 0), glm::vec3(0)}},
         glm::vec3(0.25f, 0.3f, 0.4f)},                                                                  // sun + sky
        {{{glm::normalize(glm::vec3(0.2f, -0.9f, 0.4f)), glm::vec3(1.0f, 0.95f, 0.85f) * 4.0f}, {glm::vec3(0, 1, 0), glm::vec3(0)}},
         glm::vec3(0.05f, 0.06f, 0.08f)},                                                                // backlight
        {{{glm::normalize(glm::vec3(0.7f, 0.5f, 0.5f)), glm::vec3(1.0f, 0.7f, 0.4f) * 1.2f}, {glm::vec3(0, 1, 0), glm::vec3(0)}},
         glm::vec3(0.12f, 0.1f, 0.08f)},                                                                 // indoor lamp
    };
    ou::hair::Material m;
    const float R = 0.8f, layers = 10.0f;
    for (int row = 0; row < rows; ++row)
    for (int r = 0; r < panels; ++r)
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                float sx = (x + 0.5f) / W * 2 - 1, sz = 1 - (y + 0.5f) / H * 2; // view plane: X along strands, Z up
                glm::vec3 c(0.02f, 0.02f, 0.025f); // backdrop
                if (std::fabs(sz) < R) {
                    float ny = std::sqrt(R * R - sz * sz) / R;
                    glm::vec3 n(0, ny, sz / R), P(sx, ny * R, sz);
                    // Strand id from the angle around the tress; small waviness tilts the tangent.
                    float ang = std::atan2(n.z, n.y);
                    int strand = int((ang + pi) * 400.0f);
                    float rnd = std::fmod(std::sin(strand * 12.9898f) * 43758.5453f, 1.0f);
                    rnd = rnd < 0 ? rnd + 1 : rnd;
                    float arc = 0.9f * sx;
                    glm::vec3 T = glm::normalize(glm::vec3(std::cos(arc), 0, std::sin(arc)) +
                                                 0.08f * n * std::sin(sx * 9.0f + rnd * 6.0f));
                    HairShadingParams p = ouHairParamsFromMaterial(m.baseColorSrgb, row == 0 ? -1.0f : m.melanin, m.redness, m.rootDarken,
                                                                   m.tipLighten, m.roughnessR, m.shift, m.wetDarken,
                                                                   0.5f * (sx + 1), 0.0f, rnd);
                    glm::vec3 V(0, 1, 0);
                    glm::vec3 lin = ouHairAmbient(T, V, ouHairDisplayToLinear(rigs[r].ambient), p, 0.6f + 0.4f * ny);
                    for (const Light& l : rigs[r].l) {
                        // Chord from P toward the light through the cylinder (YZ cross-section).
                        glm::vec2 d2(l.d.y, l.d.z), p2(P.y, P.z);
                        float dd = glm::dot(d2, d2), chord = 0;
                        if (dd > 1e-6f) {
                            float b = glm::dot(p2, d2), cc = glm::dot(p2, p2) - R * R;
                            float disc = b * b - dd * cc;
                            if (disc > 0) chord = std::max((-b + std::sqrt(disc)) / dd, 0.0f) * std::sqrt(dd);
                        }
                        float tau = std::pow(1 - kOuHairStrandOpacity, layers * chord / (2 * R));
                        lin += ouHairShade(T, V, l.d, l.c * pi, p, tau);
                    }
                    c = lin;
                }
                c = c / (glm::vec3(1) + c); // Reinhard
                glm::vec3 s = ouHairLinearToDisplay(c);
                unsigned char* o = &img[(size_t(y + row * H) * W * panels + r * W + x) * 3];
                for (int k = 0; k < 3; ++k) o[k] = (unsigned char)(glm::clamp(s[k], 0.0f, 1.0f) * 255 + 0.5f);
            }
    std::string path = std::string(dir0) + "/hair_shading_preview.ppm";
    FILE* f = std::fopen(path.c_str(), "wb");
    ASSERT_TRUE(f);
    std::fprintf(f, "P6 %d %d 255\n", W * panels, H * rows);
    std::fwrite(img.data(), 1, img.size(), f);
    std::fclose(f);
}
