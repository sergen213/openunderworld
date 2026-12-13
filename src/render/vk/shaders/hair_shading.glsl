//---------------------------------------------------------------------------------------
// Strand hair shading: a Marschner-class fiber BSDF (R, TT, TRT + residual) with a dual-scattering-inspired
// multiple-scattering term. One source for GLSL and C++: tests/test_hair_shading.cpp includes this file (with
// `using namespace glm`) and evaluates the exact text the strand fragment shader runs. docs/hair/MARSCHNER_SHADING.md.
//
// OpenUnderworld implementation from the public papers: Marschner et al. 2003 (lobe structure, alpha / beta relations),
// d'Eon et al. 2011 (energy-conserving longitudinal normalisation), Chiang et al. 2016 (melanin absorption
// coefficients, per-h attenuation A_p, residual p >= 3 lobe), Zinke et al. 2008 (forward / backward
// split of multiple scattering). No AMD or Unreal Engine code.
//
// Conventions (sun.glsl / scene.frag): world space Z up; everything here is LINEAR light. The engine's scene shaders work
// on display-encoded colours (texture x (0.45 ambient + 0.55 sun n.l)); a caller linearises light colours with
// ouHairDisplayToLinear and encodes the result with ouHairLinearToDisplay. `lightRadiance` is the light's irradiance on a
// surface facing it: a white Lambert surface would show lightRadiance / pi (so the game's 0.55 * sunColour sun term is
// lightRadiance = pi * ouHairDisplayToLinear(0.55 * sunColour)). Shadowing (ouSunVisibility, ouRtLight) multiplies the
// result; `transmittance` is the hair's own self-shadowing toward the light (deep shadow / hair transmittance rays:
// fraction of the light passing the hair in front of this strand unscattered, 1 = outermost strand).
//---------------------------------------------------------------------------------------
#ifndef OU_HAIR_SHADING
#define OU_HAIR_SHADING

const float kOuHairPi = 3.14159265f;
const float kOuHairEta = 1.55f;          // keratin index of refraction
// Melanin absorption per unit fiber radius at unit concentration (Chiang et al. 2016 eq. 9 constants; linear RGB).
const vec3 kOuHairEumelanin = vec3(0.419f, 0.697f, 1.37f);
const vec3 kOuHairPheomelanin = vec3(0.187f, 0.4f, 1.05f);
// hair::Material::melanin (0..1) -> total melanin concentration kOuHairMelaninScale * m / (kOuHairMelaninPole - m):
// blonde ~0.45 (0.17), brown 0.82 (1.5), black 1.0 (8.1; Chiang et al. 2016 concentrations). The scale is fitted so
// Lara's Material defaults (melanin 0.82, redness 0.35, rootDarken 0.3, tipLighten 0.08 at v 0.5) are the closest
// melanin-model colour to her texture mean sRGB (49,34,23) (dE76 7.2: melanin's spectrum cannot be that desaturated;
// melanin < 0 selects the exact texture colour). Redness = pheomelanin share.
const float kOuHairMelaninScale = 0.407f;
const float kOuHairMelaninPole = 1.05f;
// ouHairAlbedo depends on sigmaA alone (per channel; eta, opacity and quadrature fixed): its inverse fitted as
// sqrt(sigmaA) = cubic in ln(albedo) over albedo 0.0017..0.8 (max 0.4 % albedo error). Refit (tests print the round
// trip) when kOuHairEta, kOuHairStrandOpacity or the quadrature change.
const vec4 kOuHairInvAlbedo = vec4(-0.0086048f, -0.1832963f, 0.0065815f, 0.0006541f);
// Fraction of the light one strand layer intercepts; the deep shadow / transmittance pass must count layers with the same
// value so transmittance = (1 - kOuHairStrandOpacity)^layers.
const float kOuHairStrandOpacity = 0.6f;
// hair::Material::roughnessR -> beta_R (radians): 0.25 -> 7.2 deg, inside Marschner's measured 5-10 deg.
const float kOuHairRoughnessToBeta = 0.5f;
const float kOuHairColorJitter = 0.15f;  // per-strand absorption jitter, +-
// Mean over the fiber offset h in [0, 1] (even integrands) as 3-point Gauss-Legendre in gamma = asin(h), weights times
// cos(gamma), normalised to 1: smooth integrands (Fresnel's grazing rise is steep in h, not in gamma), so the R lobe's
// exact azimuthal integral and the TT / TRT / residual means agree and a lossless fiber sums to 1.
const vec3 kOuHairQuadH = vec3(0.1761081f, 0.7071068f, 0.9843708f);
const vec3 kOuHairQuadW = vec3(0.4295093f, 0.4936497f, 0.0768410f);

struct HairShadingParams {
    vec3 sigmaA;      // absorption per unit fiber radius (linear RGB)
    vec3 alpha;       // longitudinal shifts R, TT, TRT (radians, toward the root for R)
    vec3 beta;        // longitudinal widths R, TT, TRT (radians)
    float azimuthTT;  // azimuthal width of the TT lobe around phi = pi (radians)
    float eta;
    vec3 aF;          // per-fiber hemispherical attenuations at theta_d = 0: forward (TT),
    vec3 aB;          //   backward (R + TRT + residual),
    vec3 rInf;        // reflectance of a semi-infinite hair volume (layer stack of aF / aB, kOuHairStrandOpacity)
    vec3 rWhite;      //   its white part: paths of R reflections and gaps only (the sheen; no fiber crossed)
    float backlit;    // weight of the single-scattered TT lobe (1: an isolated fiber; ouHairStrandParams for a strand of a
                      // dense groom, whose light from behind crossed the hair and head first)
};

// The engine's colours are display-encoded and its programs multiply them there (texture x (ambient + sun n.l), Lara's
// original hair: texture x light sum); a pure power transfer makes such a product exact in linear light, (a E)^2.2 =
// a^2.2 E^2.2, so the hair's Lambert-like part lands on the original's value (the sRGB curve's toe made dark scenes 2x
// too dark: l3_main_bedroom, E 0.3). Kept as the display transfer for every hair colour, light and result.
const float kOuHairGamma = 2.2f;
vec3 ouHairDisplayToLinear(vec3 c) { return pow(max(c, vec3(0.0f)), vec3(kOuHairGamma)); }
vec3 ouHairLinearToDisplay(vec3 c) { return pow(max(c, vec3(0.0f)), vec3(1.0f / kOuHairGamma)); }

// Unpolarised dielectric Fresnel reflectance, incidence cosine cosI, relative index eta.
float ouHairFresnel(float cosI, float eta)
{
    cosI = clamp(cosI, 0.0f, 1.0f);
    float sinT2 = (1.0f - cosI * cosI) / (eta * eta);
    if (sinT2 >= 1.0f) return 1.0f;
    float cosT = sqrt(1.0f - sinT2);
    float rs = (cosI - eta * cosT) / (cosI + eta * cosT);
    float rp = (eta * cosI - cosT) / (eta * cosI + cosT);
    return 0.5f * (rs * rs + rp * rp);
}

float ouHairGauss(float x, float b) { return exp(-0.5f * x * x / (b * b)) / (b * 2.5066283f); }

// Attenuations A_p at offset h of a fiber seen at half-difference angle (sin, cos) theta_d (Chiang et al. 2016): F = R
// (white), tt / trt / res = TT, TRT and the residual p >= 3 paths (absorption through the fiber, Bravais index).
struct HairAtten { float F; vec3 tt, trt, res; };
HairAtten ouHairAttenAt(float h, float sinD, float cosD, HairShadingParams p)
{
    HairAtten a;
    float cosGi = sqrt(max(1.0f - h * h, 0.0f));
    a.F = ouHairFresnel(cosD * cosGi, p.eta);
    float etaP = sqrt(max(p.eta * p.eta - sinD * sinD, 1e-4f)) / max(cosD, 1e-4f); // Bravais index, normal plane
    float sinGt = h / etaP;
    float cosGt = sqrt(max(1.0f - sinGt * sinGt, 0.0f));
    float sinT = sinD / p.eta;
    float cosT = sqrt(max(1.0f - sinT * sinT, 1e-4f));
    vec3 T = exp(-p.sigmaA * (2.0f * cosGt / cosT));
    float k = (1.0f - a.F) * (1.0f - a.F);
    a.tt = k * T;
    a.trt = a.tt * a.F * T;
    a.res = a.trt * a.F * T / max(vec3(1.0f) - a.F * T, vec3(1e-4f));
    return a;
}

// h-averaged attenuations (kOuHairQuadH / W).
HairAtten ouHairAtten(float sinD, float cosD, HairShadingParams p)
{
    HairAtten a0 = ouHairAttenAt(kOuHairQuadH.x, sinD, cosD, p);
    HairAtten a1 = ouHairAttenAt(kOuHairQuadH.y, sinD, cosD, p);
    HairAtten a2 = ouHairAttenAt(kOuHairQuadH.z, sinD, cosD, p);
    vec3 w = kOuHairQuadW;
    HairAtten a;
    a.F = w.x * a0.F + w.y * a1.F + w.z * a2.F;
    a.tt = w.x * a0.tt + w.y * a1.tt + w.z * a2.tt;
    a.trt = w.x * a0.trt + w.y * a1.trt + w.z * a2.trt;
    a.res = w.x * a0.res + w.y * a1.res + w.z * a2.res;
    return a;
}

// Mean R reflectance over the fiber width at incidence-plane cosine cosD.
float ouHairMeanFresnel(float cosD, float eta)
{
    vec3 c = cosD * sqrt(vec3(1.0f) - kOuHairQuadH * kOuHairQuadH);
    return dot(kOuHairQuadW, vec3(ouHairFresnel(c.x, eta), ouHairFresnel(c.y, eta), ouHairFresnel(c.z, eta)));
}

// Reflectance of an infinite stack of layers reflecting r and transmitting t (Stokes); 1 when r + t = 1.
vec3 ouHairStack(vec3 r, vec3 t)
{
    vec3 b = vec3(1.0f) + r * r - t * t;
    return 2.0f * r / max(b + sqrt(max(b * b - 4.0f * r * r, vec3(0.0f))), vec3(1e-6f));
}

// The colour the hair shows as a material: its volume reflectance without the white surface reflection (what an artist
// paints as base colour; the original game's hair texture). Linear RGB.
vec3 ouHairAlbedo(HairShadingParams p) { return max(p.rInf - p.rWhite, vec3(0.0f)); }

// Fills the theta_d = 0 attenuations and the volume reflectance from sigmaA / eta.
HairShadingParams ouHairFinishParams(HairShadingParams p)
{
    HairAtten a = ouHairAtten(0.0f, 1.0f, p);
    p.aF = a.tt;
    p.aB = vec3(a.F) + a.trt + a.res;
    float w = kOuHairStrandOpacity;
    p.rInf = ouHairStack(w * p.aB, vec3(1.0f - w) + w * p.aF);
    p.rWhite = ouHairStack(vec3(w * a.F), vec3(1.0f - w));
    return p;
}

// Shading parameters of one hair fragment from hair::Material (Groom.hpp) fields, the root -> tip coordinate v (0 root,
// 1 tip), wetness (0 dry .. 1 soaked) and the strand's random number in [0, 1). melanin < 0: absorption whose
// ouHairAlbedo is baseColorSrgb (kOuHairInvAlbedo), before the root / tip / jitter / wetness factors.
HairShadingParams ouHairParamsFromMaterial(vec3 baseColorSrgb, float melanin, float redness, float rootDarken,
                                           float tipLighten, float roughnessR, float shift, float wetDarken, float v,
                                           float wetness, float strandRandom)
{
    HairShadingParams p;
    float jitter = 2.0f * strandRandom - 1.0f;
    if (melanin >= 0.0f) {
        float c = kOuHairMelaninScale * melanin / max(kOuHairMelaninPole - melanin, 0.02f);
        float red = clamp(redness + 0.05f * jitter, 0.0f, 1.0f);
        p.sigmaA = c * ((1.0f - red) * kOuHairEumelanin + red * kOuHairPheomelanin);
    } else {
        vec3 x = log(clamp(ouHairDisplayToLinear(baseColorSrgb), vec3(1e-3f), vec3(1.0f)));
        vec4 k = kOuHairInvAlbedo;
        vec3 s = max(k.x + x * (k.y + x * (k.z + x * k.w)), vec3(0.0f));
        p.sigmaA = s * s;
    }
    float wet = clamp(wetness, 0.0f, 1.0f);
    v = clamp(v, 0.0f, 1.0f);
    p.sigmaA *= (1.0f + rootDarken * (1.0f - v) * (1.0f - v)) * (1.0f - tipLighten * v * v) *
                (1.0f + kOuHairColorJitter * jitter) * (1.0f + 2.0f * wetDarken * wet);
    // A water film smooths the cuticle: narrower, less shifted lobes (a stronger, sharper R at the same energy).
    float bR = kOuHairRoughnessToBeta * max(roughnessR, 0.02f) * (1.0f - 0.4f * wet);
    float aRs = shift * (1.0f - 0.5f * wet);
    p.alpha = vec3(aRs, -0.5f * aRs, -1.5f * aRs);   // Marschner 2003: alpha_TT = -alpha_R / 2, alpha_TRT = -3 alpha_R / 2
    p.beta = vec3(bR, 0.5f * bR, 2.0f * bR);         // beta_TT = beta_R / 2, beta_TRT = 2 beta_R
    p.azimuthTT = (0.35f + 0.5f * max(roughnessR, 0.02f)) * (1.0f - 0.3f * wet);
    p.eta = kOuHairEta;
    p.backlit = 1.0f;
    return ouHairFinishParams(p);
}

// A strand of a dense groom seen against the hair behind it: the single-fiber TT lobe (light from behind the strand,
// through it toward the eye) is a narrow, strongly coloured beam (beta_TT = beta_R / 2, A_TT ~ 0.4 red): across a crown of
// varied fibre directions it lit isolated gold streaks wherever a strand happened to align with the sun, on a head the
// light from behind mostly reaches only through hair and skull (which the per-strand transmittance does not see: the
// deep map counts hair toward the sun, not the skull or the hair behind the strand). The groom's strands keep a fraction
// of it, spread over the TRT width: a soft rim glow on back-lit silhouettes instead of blotches (yacht deck crown, face
// close-up in front sun: docs/hair/MARSCHNER_SHADING.md "Calibration"). The removed energy is not re-added: it is the
// light the hair and head in front of the strand absorb.
const float kOuHairStrandBacklit = 0.25f;
HairShadingParams ouHairStrandParams(HairShadingParams p)
{
    p.backlit = kOuHairStrandBacklit;
    p.beta.y = p.beta.z;
    return p;
}

// Single scattering (R + TT + TRT + residual) of light from L seen from V, per unit lightRadiance, cosine included.
// f = sum_p g(theta_h - alpha_p; beta_p) A_p N_p / (2 cos theta_d max(cos theta_i, cos theta_o)): symmetric in L and V,
// and every lobe integrates to at most A_p over the sphere (d'Eon 2011 normalisation of the Marschner M term).
vec3 ouHairSingle(vec3 T, vec3 V, vec3 L, HairShadingParams p)
{
    float sinI = clamp(dot(L, T), -1.0f, 1.0f), sinO = clamp(dot(V, T), -1.0f, 1.0f);
    float thI = asin(sinI), thO = asin(sinO);
    float cosI = sqrt(1.0f - sinI * sinI), cosO = sqrt(1.0f - sinO * sinO);
    float thH = 0.5f * (thI + thO), thD = 0.5f * (thO - thI);
    float sinD = sin(thD), cosD = cos(thD);
    vec3 lp = L - T * sinI, vp = V - T * sinO;
    float cosPhi = clamp(dot(lp, vp) * inversesqrt(max(dot(lp, lp) * dot(vp, vp), 1e-12f)), -1.0f, 1.0f);
    float phi = acos(cosPhi);                    // 0 = same side (back-scatter), pi = through the fiber
    float cosHalf = sqrt(0.5f + 0.5f * cosPhi);
    float norm = cosI / (2.0f * max(cosD, 1e-2f) * max(max(cosI, cosO), 1e-2f));

    HairAtten a = ouHairAtten(sinD, cosD, p);
    float nR = 0.25f * cosHalf;                  // h uniform -> phi = 2 asin(h): pdf cos(phi/2) / 4
    float fR = ouHairFresnel(cosD * cosHalf, p.eta);
    float nTT = ouHairGauss(kOuHairPi - phi, p.azimuthTT);
    vec3 s = vec3(ouHairGauss(thH - p.alpha.x, p.beta.x) * fR * nR);
    s += ouHairGauss(thH - p.alpha.y, p.beta.y) * nTT * a.tt * p.backlit;
    s += ouHairGauss(thH - p.alpha.z, p.beta.z) * (nR * a.trt + a.res / (2.0f * kOuHairPi));
    return s * norm;
}

// The R (surface reflection) lobe of ouHairSingle alone: white, the cuticle's highlight, for lights whose TT / TRT / body
// response is already counted elsewhere (hair_strands.frag: the key light of the folded light state).
float ouHairSingleR(vec3 T, vec3 V, vec3 L, HairShadingParams p)
{
    float sinI = clamp(dot(L, T), -1.0f, 1.0f), sinO = clamp(dot(V, T), -1.0f, 1.0f);
    float thI = asin(sinI), thO = asin(sinO);
    float cosI = sqrt(1.0f - sinI * sinI), cosO = sqrt(1.0f - sinO * sinO);
    float thD = 0.5f * (thO - thI), cosD = cos(thD);
    vec3 lp = L - T * sinI, vp = V - T * sinO;
    float cosPhi = clamp(dot(lp, vp) * inversesqrt(max(dot(lp, lp) * dot(vp, vp), 1e-12f)), -1.0f, 1.0f);
    float cosHalf = sqrt(0.5f + 0.5f * cosPhi);
    float norm = cosI / (2.0f * max(cosD, 1e-2f) * max(max(cosI, cosO), 1e-2f));
    return ouHairGauss(0.5f * (thI + thO) - p.alpha.x, p.beta.x) * ouHairFresnel(cosD * cosHalf, p.eta) * 0.25f * cosHalf * norm;
}

// Direct light on a hair fragment: single scattering of the unscattered light (transmittance) plus multiple scattering
// of the light the hair in front scattered forward and the light the volume around the strand scatters back (Zinke
// 2008 split; each part an azimuthal cosine kernel normalised over the sphere). The fragment stands for the hair volume
// at that spot, so even an outermost strand (tau 1) shows the volume's coloured back-scatter (ouHairAlbedo, what makes
// dark hair brown in sunlight; integrated over all light directions it matches ouHairAmbient's body term).
// Energy: forward-surviving light Tf = tau^(log(1 - w + w aF) / log(1 - w)) >= tau; direct tau
// (at most aB + aF), forward-scattered Tf - tau (re-scattered aB + aF), local at most 1 - Tf (aB + aF): <= 1 in total.
vec3 ouHairShade(vec3 T, vec3 V, vec3 L, vec3 lightRadiance, HairShadingParams p, float transmittance)
{
    float tau = clamp(transmittance, 0.0f, 1.0f);
    vec3 single = ouHairSingle(T, V, L, p);
    float w = kOuHairStrandOpacity;
    vec3 tf = pow(vec3(max(tau, 1e-6f)), log(vec3(1.0f - w) + w * p.aF) / log(1.0f - w));
    if (tau <= 0.0f) tf = vec3(0.0f);
    vec3 fwd = max(tf - vec3(tau), vec3(0.0f));
    vec3 loc = min(tf * ouHairAlbedo(p), max(vec3(1.0f) - tf * (p.aB + p.aF), vec3(0.0f)));
    float sinI = clamp(dot(L, T), -1.0f, 1.0f), sinO = clamp(dot(V, T), -1.0f, 1.0f);
    vec3 lp = L - T * sinI, vp = V - T * sinO;
    float cosPhi = clamp(dot(lp, vp) * inversesqrt(max(dot(lp, lp) * dot(vp, vp), 1e-12f)), -1.0f, 1.0f);
    float cosI = sqrt(1.0f - sinI * sinI);
    // Forward-scattered light re-scatters at this strand: back share aB toward phi = 0, forward share aF toward pi.
    // Volume back-scatter returns toward the light's side (phi = 0).
    vec3 ms = fwd * (p.aB * (1.0f + cosPhi) + p.aF * (1.0f - cosPhi)) + loc * (1.0f + cosPhi);
    return lightRadiance * (tau * single + ms * (cosI / (kOuHairPi * kOuHairPi)));
}

// Fraction of the white sheen (R reflections) a uniform environment puts on the hair: R mirrors the environment about the
// fibre's normal plane, a cone whose half on the head's side sees the head, the hair under this strand and the body, not
// the sky (specular occlusion the screen AO cannot see: it is hair-local). Fitted so the strands' ambient-lit colour is
// as warm as Lara's original hair under the same light (docs/hair/MARSCHNER_SHADING.md "Calibration"); 1 = no occlusion.
const float kOuHairAmbientSheen = 0.15f;

// Uniform ambient / sky / indirect light of radiance `irradianceSH_or_env` (the engine's ambient colour, linear; an SH
// or probe is evaluated by the caller toward the strand's normal plane) with ambient occlusion ao: the hair volume's
// reflectance, its white sheen view-dependent (Fresnel at theta_d = theta_o: uniform light mirrors about the normal
// plane) and occluded like a specular (ao^2, kOuHairAmbientSheen). Lossless hair, ao 1: 1 minus the occluded sheen.
vec3 ouHairAmbient(vec3 T, vec3 V, vec3 irradianceSH_or_env, HairShadingParams p, float ao)
{
    float sinO = clamp(dot(V, T), -1.0f, 1.0f);
    float cosO = sqrt(1.0f - sinO * sinO);
    float sheen = min(p.rWhite.x * ouHairMeanFresnel(cosO, p.eta) / ouHairMeanFresnel(1.0f, p.eta), 1.0f);
    float a = clamp(ao, 0.0f, 1.0f);
    vec3 body = max(p.rInf - p.rWhite, vec3(0.0f)) * ((1.0f - sheen) / max(1.0f - p.rWhite.x, 1e-4f));
    return irradianceSH_or_env * (a * a * kOuHairAmbientSheen * sheen + a * body);
}

// tru.exe's IrradianceState (PS c70-c76, original::irradianceState) toward unit normal n, exactly as Lara's original hair
// pixel shader (lib 56) evaluates it: Red0/Green0/Blue0 . (xy, xz, yz, zz) + Red1/Green1/Blue1 . (x, y, z, x² - y²) + Base,
// saturated (to maxE: 1 in the game; more when the caller folded local lights into the state). Display-encoded irradiance
// (the game multiplies its texture colour by it).
vec3 ouHairIrradianceSH(vec3 n, vec4 r0, vec4 r1, vec4 g0, vec4 g1, vec4 b0, vec4 b1, vec4 base, float maxE)
{
    vec4 q = vec4(n.y * n.x, n.z * n.x, n.z * n.y, n.z * n.z);
    vec4 l = vec4(n.x, n.y, n.z, n.x * n.x - n.y * n.y);
    return clamp(vec3(dot(q, r0) + dot(l, r1), dot(q, g0) + dot(l, g1), dot(q, b0) + dot(l, b1)) + vec3(base), vec3(0.0f), vec3(maxE));
}

// CIE L*a*b* (D65) of a linear sRGB colour; ouHairDeltaE = CIE76 distance.
vec3 ouHairLab(vec3 lin)
{
    vec3 xyz = vec3(dot(lin, vec3(0.4124564f, 0.3575761f, 0.1804375f)) / 0.95047f,
                    dot(lin, vec3(0.2126729f, 0.7151522f, 0.0721750f)),
                    dot(lin, vec3(0.0193339f, 0.1191920f, 0.9503041f)) / 1.08883f);
    vec3 f = vec3(xyz.x > 0.008856f ? pow(xyz.x, 1.0f / 3.0f) : 7.787f * xyz.x + 16.0f / 116.0f,
                  xyz.y > 0.008856f ? pow(xyz.y, 1.0f / 3.0f) : 7.787f * xyz.y + 16.0f / 116.0f,
                  xyz.z > 0.008856f ? pow(xyz.z, 1.0f / 3.0f) : 7.787f * xyz.z + 16.0f / 116.0f);
    return vec3(116.0f * f.y - 16.0f, 500.0f * (f.x - f.y), 200.0f * (f.y - f.z));
}
float ouHairDeltaE(vec3 linA, vec3 linB) { return length(ouHairLab(linA) - ouHairLab(linB)); }

// (melanin, redness) whose ouHairAlbedo (dry, mid-length, strandRandom 0.5, Material roughness / shift) is closest in
// CIE76 to targetSrgb: coarse-to-fine grid search. Offline / CPU use (asset tools, tests): 243 parameter evaluations.
vec2 ouHairFitMelanin(vec3 targetSrgb, float roughnessR, float shift)
{
    vec3 target = ouHairDisplayToLinear(targetSrgb);
    vec2 best = vec2(0.5f, 0.5f);
    float span = 0.5f;
    for (int level = 0; level < 3; ++level) {
        vec2 centre = best;
        float bestE = 1e30f;
        for (int j = 0; j < 9; ++j)
            for (int i = 0; i < 9; ++i) {
                vec2 q = clamp(centre + span * (vec2(float(i), float(j)) / 4.0f - 1.0f), vec2(0.0f), vec2(1.0f));
                HairShadingParams p = ouHairParamsFromMaterial(targetSrgb, q.x, q.y, 0.0f, 0.0f, roughnessR, shift,
                                                               0.0f, 0.5f, 0.0f, 0.5f);
                float e = ouHairDeltaE(ouHairAlbedo(p), target);
                if (e < bestE) { bestE = e; best = q; }
            }
        span *= 0.25f;
    }
    return best;
}

#endif
