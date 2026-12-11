// Underwater post: tru.exe's full-screen water pass and light rays + Enhanced caustics and sun shafts on the submerged scene.
// Included by the post shaders after their own declarations; returns the input colour unchanged
// when the camera is not submerged, so Original output stays byte-identical.
#ifdef VULKAN
layout(set = 1, binding = 0) uniform Water {
#else
layout(binding = 4) uniform Water {
#endif
    mat4 viewProj; mat4 invViewProj;
    vec4 eye; vec4 screen; vec4 sunDir; vec4 sunColor; vec4 fogColor; vec4 fogRange;
    vec4 ripple; vec4 rippleInfo; vec4 ambient;
    vec4 detail; vec4 lamps[4]; vec4 lampColor[4]; vec4 haze; vec4 mist; vec4 weather; vec4 volumes[16];
    vec4 filters[9]; uvec4 filterLut[640]; // original screen filters (shaders/filter.glsl)
    vec4 waterPass[4]; // tru.exe's full-screen under-water pass (ouWaterPass); [2].y light-ray weight (ouRays)
    uvec4 rays[157];   // tru.exe's under-water light rays, 50 x 50 bytes (ouRays)
    mat4 seaWaves;     // tru.exe's sea waves at the camera (caustics: shaders/waves.glsl)
    vec4 optics[3];    // Enhanced water colour (render::waterOptics; water.frag ouWaterLook): all 0 = the unit's own
    vec4 ocean[2];     // the FFT ocean (caustics: shaders/waves.glsl ouOcean*)
    vec4 medium;       // the medium's light (render::Underwater::light; uw_medium.glsl agSkyK / agSunK)
    vec4 shafts[24];   // tru.exe's interior light shafts (render::Underwater::shafts; ouInteriorShafts), 6 per shaft
    uvec4 shaftMask[32];
    vec4 shaftTint;    // rgb tint, w shaft count
} w;
#ifdef VULKAN
layout(set = 1, binding = 1) uniform sampler2D uDepth;
layout(set = 1, binding = 3) uniform sampler2D uRipples; // the interactive wave field (caustics)
layout(set = 1, binding = 5) uniform sampler2DArray uOcean; // the FFT ocean (caustics; shaders/ocean.comp)
layout(set = 1, binding = 10) uniform sampler2D uAgWater; // the animated water texture (render/Water.hpp kAgWaterSize; VkRenderer recordAgWater)
#define OU_NDC_Y(uv) (1.0 - 2.0 * (uv).y)
#define OU_NDC_Z(d) (d)
#else
layout(binding = 6) uniform sampler2D uDepth;
layout(binding = 9) uniform sampler2D uRipples;
layout(binding = 12) uniform sampler2DArray uOcean;
layout(binding = 18) uniform sampler2D uAgWater; // the animated water texture (GlRenderer drawAgWater)
#define OU_NDC_Y(uv) (2.0 * (uv).y - 1.0)
#define OU_NDC_Z(d) (2.0 * (d) - 1.0)
#endif
vec3 ouWorld(vec2 uv, float depth, mat4 invViewProj) {
    vec4 clip = vec4(2.0 * uv.x - 1.0, OU_NDC_Y(uv), OU_NDC_Z(depth), 1.0);
    vec4 p = invViewProj * clip;
    return p.xyz / p.w;
}
// tru.exe's under-water pass (0x6D8C20 drawing the unit's water material, PS lib 410 slot 0; RENDERING.md "Under
// water"), both water qualities: the colour runs from the deep colour (looking down) to the surface colour (looking
// up), its alpha from the eye's value to 1 at the material's distance (view depth). The PS's noise texture wobble
// (+-0.05 of the gradient, 0.004 of the colour) and the scripted murk (c134.y) are left out.
// Enhanced water colour preset (w.optics[0].w, only set with Enhanced water): the colour takes the preset's in-scatter
// hue at the unit colour's luminance (as water.frag ouWaterLook), the alpha its per-channel extinction from the eye's
// value (red fogs first), so the view under water matches the surface seen from above.
vec3 ouPresetHue(vec3 gammaCol) { // gamma colour -> the preset hue at its luminance, gamma
    float lum = dot(pow(max(gammaCol, vec3(0.0)), vec3(2.2)), vec3(0.2126, 0.7152, 0.0722));
    return pow(max(w.optics[1].rgb * lum, vec3(0.0)), vec3(1.0 / 2.2));
}
// Enhanced under-water scene (ours, camera submerged: w.fogColor.w; RENDERING.md "Under water"): abyssal-garden's W_SOLID
// light and S_B fog (shaders/uw_medium.glsl, ag section) per pixel. An opaque point under its water surface is relit
// (agRelight: the depth falloff, the uAgWater caustics, ambient and side light; agCausLod with levels from the pixel
// footprint: p comes from the depth buffer), then fogged: agFog(c, p) = c e^(-sg d) ss(230, 185, d) + fogIn. Rays that
// leave through the surface (looking up from under it: water.frag's Snell's window, drawn over the sky too) fog up to it
// and keep that colour (W_SURF's fog(c, wp)); sky pixels are the demo's background (vsB / fsB): fog(0, eye + dir 240 m).
#include "shaders/water_surface.glsl" // kM, the interactive field (its caustics)
#include "shaders/uw_medium.glsl"
float ouSunShadowVisibility(vec3 p); // shaders/atmosphere.glsl (after render/sun.glsl in both renderers)
// The from-below surface (water.frag) comes encoded in the scene colour (agSurfEncode: the window and, outside it, the
// total internal reflection of the water below).
vec3 ouUwFog(vec3 c, vec2 uv) {
    float depth = texture(uDepth, uv).r;
    vec3 q = ouWorld(uv, depth, w.invViewProj);
    vec3 n = cross(dFdx(q), dFdy(q)); // before any branch
    bool sky = depth >= 0.999999;
    vec3 far = ouWorld(uv, 1.0, w.invViewProj);
    vec3 rd = normalize((sky ? far : q) - w.eye.xyz);
    float len = sky ? 1e30 : distance(q, w.eye.xyz), surf = ouUwSurfaceZ();
    bool through = rd.z > 1e-4 && w.eye.z < surf && (surf - w.eye.z) / rd.z < len;
    vec3 lin = pow(max(c, vec3(0.0)), vec3(2.2));
    vec3 cam = agEye(), dir = agDir(rd), lit, p;
    if (through) { // the window's HDR colour comes encoded through the 8-bit scene target
        p = cam + dir * ((surf - w.eye.z) / rd.z / kM);
        lit = agSurfDecode(lin);
    } else if (sky) p = cam + dir * 240.0, lit = vec3(0.0);
    else {
        p = agPos(q);
        lit = agUnpost(lin); // TRU's display colour -> the demo's scene-referred HDR (uw_medium.glsl)
        float ps = -1e30; // the point's own water surface
        for (int i = 0; i < int(w.detail.w); ++i) {
            vec3 lo = w.volumes[2 * i].xyz, hi = w.volumes[2 * i + 1].xyz;
            if (all(greaterThanEqual(q, lo)) && all(lessThan(q, hi))) { ps = hi.z; break; }
        }
        if (ps > q.z) {
            n = dot(n, n) > 0.0 ? normalize(n) : vec3(0.0, 0.0, 1.0);
            if (dot(n, w.eye.xyz - q) < 0.0) n = -n;
            float d = distance(p, cam);
            // the pixel's footprint: distance x the angle between neighbouring pixels' rays
            vec3 f1 = ouWorld(uv + vec2(0.0, w.screen.w), 1.0, w.invViewProj);
            float fp = d * length(normalize(f1 - w.eye.xyz) - normalize(far - w.eye.xyz));
            vec3 ca = w.sunColor.w > 0.0 ? agCausLod(uAgWater, p, d, fp) : vec3(kAgCausMean); // no sun: no pattern
            // x the interactive field's caustics (water_surface.glsl ouFieldCaustic), as water.frag's bed from above
            if (w.sunColor.w > 0.0) ca *= ouFieldCaustic(q, ps, w.sunDir.xyz, 1.0 - smoothstep(1.5, 6.0, fp * kM / max(w.ripple.z, 1.0)));
            ca = mix(vec3(kAgCausMean), ca, agSat(agSunK())); // ours: the pattern fades with the sun (time of day; none by moonlight)
            lit = agRelight(lit, p, agDir(n), -dir, ca, ouSunShadowVisibility(q + n * (0.35 * kM)));
        }
    }
    vec3 fogged = agFog(lit, p, kAgZone);
    return pow(max(mix(lin, fogged, w.waterPass[2].x), vec3(0.0)), vec3(1.0 / 2.2));
}
vec3 ouWaterPass(vec3 c, vec2 uv) {
    if (w.waterPass[2].x <= 0.0) return c;
    if (w.fogColor.w > 0.5) return ouUwFog(c, uv); // Enhanced, submerged
    vec3 far = ouWorld(uv, 1.0, w.invViewProj);
    float up = clamp(0.5 + 0.5 * normalize(far - w.eye.xyz).z, 0.0, 1.0);
    vec3 col = mix(w.waterPass[1].rgb, w.waterPass[0].rgb, up);
    vec3 q = ouWorld(uv, texture(uDepth, uv).r, w.invViewProj);
    float viewZ = (w.viewProj * vec4(q, 1.0)).w;
    if (w.optics[0].w > 0.5) {
        vec3 a = 1.0 - (1.0 - w.waterPass[0].w) * exp(-w.optics[0].rgb * min(viewZ, 1e5));
        return mix(c, ouPresetHue(col), clamp(a * w.waterPass[2].x, 0.0, 1.0));
    }
    // tru.exe PS lib 410: the far colour (InstanceParams c132, c133 = (on, range, strength)) by k = sat(viewZ / range):
    // the colour leans toward it and the alpha adds it, sat(mix(c100.w, 1, x) + k) x strength. The attenuation LUT's
    // max() term is the fog curve, identity under water, below the mix (not drawn).
    float k = w.waterPass[3].w > 0.0 ? clamp(viewZ / w.waterPass[3].w, 0.0, 1.0) : 0.0;
    col = mix(col, w.waterPass[3].rgb, k);
    float a = clamp(mix(w.waterPass[0].w, 1.0, clamp(viewZ / w.waterPass[1].w, 0.0, 1.0)) + k, 0.0, 1.0) * w.waterPass[2].x;
    return mix(c, col, clamp(a, 0.0, 1.0));
}
// tru.exe's under-water light rays (render::UnderwaterRays, both water qualities): the 50 x 50 additive image of the
// record's light columns, which the +0x6C material (PS lib 405) adds over the screen, bilinear, x the weight.
float ouRayTexel(ivec2 p) {
    p = clamp(p, ivec2(0), ivec2(49));
    uint i = uint(p.y * 50 + p.x);
    return float((w.rays[i >> 4][(i >> 2) & 3u] >> (8u * (i & 3u))) & 255u) / 255.0;
}
vec3 ouRays(vec3 c, vec2 uv) {
    if (w.waterPass[2].y <= 0.0) return c;
    vec2 t = vec2(uv.x, 0.5 - 0.5 * OU_NDC_Y(uv)) * 50.0 - 0.5; // texels, rows down
    ivec2 i = ivec2(floor(t));
    vec2 f = t - vec2(i);
    float r = mix(mix(ouRayTexel(i), ouRayTexel(i + ivec2(1, 0)), f.x), mix(ouRayTexel(i + ivec2(0, 1)), ouRayTexel(i + ivec2(1, 1)), f.x), f.y);
    return c + r * w.waterPass[2].y;
}
// Enhanced (RENDERING.md "Under water"): volumetric sun shafts, abyssal-garden's (Noniv, MIT; docs/RESEARCH.md 8.11)
// shaders.js W_RAYS + W_RBLUR literally, in ag space (shaders/uw_medium.glsl), two half-resolution passes before the post
// pass while ouShaftsOn(); uw_grade.frag adds them with W_POST's depth-aware 4-tap upsample after the bloom chain read the
// frame (main.js: scene -> rays -> blur -> bloom of the scene -> post). VK post set 1 bindings 6 (march output: the blur's
// input) and 7 (blurred: the grade's, through its own set 2); GL units 13 and 14.
#ifdef VULKAN
layout(set = 1, binding = 6) uniform sampler2D uShaftsRaw;
#else
layout(binding = 13) uniform sampler2D uShaftsRaw;
#endif
float ouSunTapVisibility(vec3 p); // shaders/atmosphere.glsl
const float kAgRayn = 34.0;  // quality.js RAYN (high)
const float kAgRays = 0.54;  // g.mis.y = main.js RAYS
const float kAgZFar = 6e4;   // view depth of sky pixels, metres: the demo's NEAR / 1e-6 = 1e5 clamped under half float's 65504
// Shafts this frame: Enhanced water (fogColor.w), the camera below the nearest surface, a sun above the horizon, sunlight
// (medium.w: the time of day; 0 by moonlight). Mirrors render::underwaterShaftsActive (Water.cpp), which records the passes.
bool ouShaftsOn() {
    return w.fogColor.w > 0.5 && w.sunColor.w > 0.0 && w.sunDir.z >= 0.05 && w.detail.w > 0.5 && w.eye.z < w.volumes[1].z &&
           w.medium.w > 0.0;
}
// The demo's zl = g.fwd.w / depth: linear view depth (metres) of the opaque scene at full-resolution pixel `fp`, sky
// kAgZFar. The post pass stores it in its linear frame's alpha for uw_grade.frag's upsample.
float agViewDepth(ivec2 fp) {
    float d = texelFetch(uDepth, fp, 0).r;
    if (d >= 0.999999) return kAgZFar;
    vec2 uv = (vec2(fp) + 0.5) / vec2(textureSize(uDepth, 0));
    return min((w.viewProj * vec4(ouWorld(uv, d, w.invViewProj), 1.0)).w / kM, kAgZFar);
}
// W_RAYS fs at half-resolution pixel `hp` (fc.xy = hp + 0.5): rgb = in-scattered sun light, a = zl. The ray leaves the
// eye through uv = fc.xy * 2 / full size (our inverse view-projection instead of fwd/right/up x tan), rl = 1 / its
// forward component (viewProj's w row), tm = min(zl rl, 120 m), cut at the surface (y = 0) for rising rays, RAYN steps
// jittered by ign(fc.xy). Per step: the sun shadow map (one compare tap: ouSunTapVisibility at the world point, our own
// bias, for textureSampleCompareLevel(.., s.z - .0006)), the streak pattern ss(.3, .7, tW(q / 27) lod 2.5) x ss(.15, .6,
// tW(q.yx / 11 + .3) lod 2), q = p.xz - sun.xz p.y / sun.y, weight exp(-sg t + kd p.y / sun.y). The demo's mist term
// (1 + 1.2 mist^2, mist = sat(1 - (vol(p).r - .5) 3.4): vol().r = its openness, 1 in open water, so mist is 0 there and
// only rises next to its rock) has no volume here: mist = 0. Zone z = kAgZone (sun.w = 0): ph = .2 + 2 mu^3, wc = WCOL +
// (.04, .07, .05), (1 - .55 z) = 1.
vec4 agRays(ivec2 hp) {
    vec2 fc = vec2(hp) + 0.5;
    ivec2 fp = min(hp * 2, textureSize(uDepth, 0) - 1);
    vec2 uv = fc * 2.0 / vec2(textureSize(uDepth, 0));
    vec3 rw = normalize(ouWorld(uv, 1.0, w.invViewProj) - w.eye.xyz); // world, z up
    vec3 rd = agDir(rw);
    float rl = 1.0 / max(dot(vec3(w.viewProj[0][3], w.viewProj[1][3], w.viewProj[2][3]), rw), 1e-6);
    float zl = agViewDepth(fp);
    vec3 ro = agEye();
    float tm = min(zl * rl, 120.0);
    if (rd.y > 1e-4) tm = min(tm, -ro.y / rd.y);
    tm = max(tm, 0.0);
    vec3 sx = agSun(), k = agKd(kAgZone), sgz = agSg(kAgZone);
    float dt = tm / kAgRayn;
    float j = agIgn(fc);
    vec3 acc = vec3(0.0);
    for (int n = 0; n < int(kAgRayn); ++n) {
        float t = (float(n) + j) * dt;
        vec3 p = ro + rd * t;
        float vis = ouSunTapVisibility(agShadowPoint(w.eye.xyz + rw * (t * kM))); // along agSun (uw_medium.glsl)
        vec2 q = p.xz - sx.xz * (p.y / sx.y);
        float pat = agSs(0.3, 0.7, textureLod(uAgWater, q / 27.0, 2.5).r) *
                    agSs(0.15, 0.6, textureLod(uAgWater, q.yx / 11.0 + 0.3, 2.0).r);
        acc += exp(-sgz * t + k * (agLightY(p.y) / sx.y)) * (vis * (0.012 + pat * 6.0)); // agLightY [I]: uw_medium.glsl
    }
    float mu = max(dot(rd, sx), 0.0);
    float ph = mix(0.2 + 2.0 * mu * mu * mu, 0.8, kAgZone);
    vec3 wc = mix(kAgWcol + vec3(0.04, 0.07, 0.05), kAgPcol + vec3(0.28, 0.16, 0.12), kAgZone);
    return vec4(min(acc * dt * sgz * wc * kAgSunc * agSunK() * ph * kAgRays * (1.0 - 0.55 * kAgZone), vec3(20.0)), zl);
}
// W_RBLUR: depth-aware 3x3 blur of agRays at half resolution, weights 1 / (.03 + |r.a - c.a| / c.a).
vec4 agRaysBlur(ivec2 p) {
    ivec2 mx = textureSize(uShaftsRaw, 0) - 1;
    vec4 c = texelFetch(uShaftsRaw, p, 0);
    vec3 acc = vec3(0.0);
    float ws = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            vec4 r = texelFetch(uShaftsRaw, clamp(p + ivec2(x, y), ivec2(0), mx), 0);
            float wk = 1.0 / (0.03 + abs(r.a - c.a) / max(c.a, 1e-6));
            acc += r.rgb * wk, ws += wk;
        }
    return vec4(acc / ws, c.a);
}
// tru.exe's interior light shafts (0x6D9660 UnderwaterRays_DrawInterior; render::Underwater::shafts): each masked cell of a
// shaft's grid is a column (0x6D83C0) from the window rectangle (size xy at the origin) toward the far one (size zw),
// of its own random length lengthBase + r (length - lengthBase), drawn additively and depth-tested (VS lib 624 slot 32,
// PS lib 623: colour c136.w toward the fog colour, alpha linear from the window to the column's end, negative =
// nothing) into a half-size 8-bit target, blurred (5381) and added x the tint (6502: c100.x x the +0xC4 colour) before
// the screen filters. Ours walks the view ray to the scene depth inside each shaft: every grid line it crosses into a
// masked cell is a column it enters, weighted by the alpha there averaged over the random lengths [I: the grid spread
// at the mean length; the fog linear; the counted crossings stand in for the blur].
float ouShaftAlpha(float d, float a0, float a1, float lmax, float lbase) { // E over r in [0, 1] of max(a0 - (a0 - a1) d / L(r), 0), d <= L(r)
    float k = a0 - a1, a = lmax - lbase;
    if (a0 <= 0.0 || d < 0.0) return 0.0;
    float need = d * max(1.0, k / a0); // the column must reach d with alpha left
    if (a < 1.0) return need <= lbase ? a0 - k * d / lbase : 0.0;
    float r0 = clamp((need - lbase) / a, 0.0, 1.0);
    return max(a0 * (1.0 - r0) - k * d / a * log(lmax / (r0 * a + lbase)), 0.0);
}
vec3 ouInteriorShafts(vec3 c, vec2 uv) {
    int n = int(w.shaftTint.w);
    if (n <= 0) return c;
    vec3 e = w.eye.xyz, r = ouWorld(uv, texture(uDepth, uv).r, w.invViewProj) - e;
    float rl = length(r), fogSpan = max(w.fogRange.y - w.fogRange.x, 1.0);
    vec3 sum = vec3(0.0);
    for (int b = 0; b < n; ++b) {
        vec4 b0 = w.shafts[6 * b], b1 = w.shafts[6 * b + 1], b2 = w.shafts[6 * b + 2], b3 = w.shafts[6 * b + 3], b4 = w.shafts[6 * b + 4];
        float lbase = w.shafts[6 * b + 5].x, lmean = 0.5 * (b0.w + lbase);
        vec3 o = e - b0.xyz;
        vec3 lo = vec3(dot(o, b1.xyz), dot(o, b2.xyz), dot(o, b3.xyz)), ld = vec3(dot(r, b1.xyz), dot(r, b2.xyz), dot(r, b3.xyz));
        vec3 hi = vec3(0.5 * max(b1.w, b3.w), 0.5 * max(b2.w, b4.x), b0.w), mn = vec3(-hi.xy, 0.0);
        vec3 inv = 1.0 / mix(ld, vec3(1e-9), lessThan(abs(ld), vec3(1e-9)));
        vec3 t0 = (mn - lo) * inv, t1 = (hi - lo) * inv;
        vec3 ta = min(t0, t1), tb = max(t0, t1);
        float tn = max(max(ta.x, ta.y), max(ta.z, 0.0)), tf = min(min(tb.x, tb.y), min(tb.z, 1.0));
        if (tn >= tf) continue;
        float g = b4.w;
        vec2 prev = vec2(0.0);
        const int kSteps = 48;
        for (int k = 0; k <= kSteps; ++k) {
            float t = mix(tn, tf, float(k) / float(kSteps));
            vec3 p = lo + ld * t;
            vec2 q = p.xy / (0.5 * mix(vec2(b1.w, b2.w), vec2(b3.w, b4.x), clamp(p.z / lmean, 0.0, 1.0))); // the grid's [-1, 1]
            if (k > 0) {
                vec2 m = 0.5 * (q + prev);
                ivec2 cell = ivec2(floor((m + 1.0) * 0.5 * g));
                if (all(greaterThanEqual(cell, ivec2(0))) && all(lessThan(cell, ivec2(int(g))))) {
                    uint i = uint(cell.y * int(g) + cell.x), word = i >> 5u;
                    if ((w.shaftMask[8 * b + int(word >> 2u)][word & 3u] & (1u << (i & 31u))) != 0u) {
                        float a = ouShaftAlpha(p.z, b4.y, b4.z, b0.w, lbase);
                        vec3 col = mix(vec3(1.0), w.fogColor.rgb, clamp((t * rl - w.fogRange.x) / fogSpan, 0.0, 1.0));
                        sum += (abs(q.x - prev.x) + abs(q.y - prev.y)) * 0.5 * g * a * col;
                    }
                }
            }
            prev = q;
        }
    }
    return c + clamp(sum, 0.0, 1.0) * w.shaftTint.rgb;
}
vec3 ouUnderwater(vec3 c, vec2 uv) {
    // the water pass relights and fogs the scene (Enhanced: ouUwFog), then tru.exe's rays add light (0x6D8C20 order;
    // Original water only: ou-game leaves them out with Enhanced water); the Enhanced sun shafts are added by uw_grade.frag
    return ouRays(ouWaterPass(c, uv), uv);
}
