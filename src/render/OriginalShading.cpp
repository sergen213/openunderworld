#include "render/OriginalShading.hpp"
#include "formats/Formats.hpp"
#include "render/RenderCommon.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <thread>
#include <tuple>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace ou::render::original {
namespace {

void put(float (*regs)[4], int reg, float x, float y = 0, float z = 0, float w = 0) {
    regs[reg][0] = x, regs[reg][1] = y, regs[reg][2] = z, regs[reg][3] = w;
}
// Matrix columns into 4 consecutive registers: the shaders compute clip = v.x*c[n] + v.y*c[n+1] + v.z*c[n+2] + c[n+3].
void putMatrix(float (*regs)[4], int reg, const glm::mat4& m) {
    for (int c = 0; c < 4; ++c) put(regs, reg + c, m[c][0], m[c][1], m[c][2], m[c][3]);
}

constexpr int kLutWidth = 256, kLutRows = 128, kFogRow = kFogLutRow, kLightRow = 0;

} // namespace

glm::mat4 viewProjD3D(const Camera& camera, float aspect) {
    return camera.clipped(camera.jittered(glm::perspectiveRH_ZO(glm::radians(camera.verticalFovDeg), aspect, camera.nearZ, camera.farZ)), true) *
           camera.view();
}

void fillFrame(sm3::FrameBlock& f, const Camera& camera, Viewport vp, float t, const scene::Environment& env, bool flipY,
               const Underwater* underwater, std::span<const uint32_t> cookies, const Fog* fog, const Sky* sky) {
    std::memset(&f, 0, sizeof f);
    const float aspect = vp.height > 0 ? float(vp.width) / float(vp.height) : 1.0f;
    const glm::vec3 eye = camera.position;
    const float time = std::fmod(t, 1000.0f), dt = 1.0f / 30.0f; // TimeVector = (ms % 1e6 * 0.001, dt) (0x509630 cdc::PCRenderDevice::EndFrame)
    // ---- vertex shader registers ----
    putMatrix(f.vs, 12, viewProjD3D(camera, aspect)); // ViewProject
    put(f.vs, 21, 1, 0);                             // NormalScaleOffset (1, 0): FLOAT3 normals (0x529020 PCStreamDecl_CreateFromVertexDecl); ours are [-1, 1]
    // fogScaleAndOffset (-n/(f-n), 1/(f-n), ., f) from the unit render settings (0x514680 PCScene_UploadFogConstants); the translated VS reads it
    // only for materials with flag 0x04 (ShaderTranslate: material fixedParams.w bit 0), as tru.exe uploads it.
    if (env.valid) {
        const float n = env.fogNear, range = std::max(env.fogFar - env.fogNear, 1.0f);
        put(f.vs, 22, -n / range, 1.0f / range, 0, env.fogFar);
    }
    put(f.vs, 23, time, dt, 0, 0);                   // TimeVector (wind phase)
    put(f.vs, 24, eye.x, eye.y, eye.z, 0);           // CameraPos
    put(f.vs, 254, 1, 1, 0, 0);                      // TexcoordScales: uv / uv1 are pre-scaled by the loader
    // SkinMatrices bone 0 (c85-c87 = 3x4 rows, c88 = the bone's bend vector; tru.exe 0x50F0E0 SkinPalette_UploadBones uploads 4 rows per palette
    // bone, row 3 from the vec4s after the pose's matrices). Our programs are the unskinned slots (CPU skinning), but the
    // bend_* foliage VS (kelp, jungle broadleaf, bamboo) read bone 0 statically: pos = c85..c87 x (v0 + bend terms of
    // c88 and texcoord3-5). Identity + zero bend = the rest pose; zeros collapsed those objects to a point. The sway
    // (game::Bends) is applied to their vertices on the CPU (ou-game BendMeshes), so c88 stays zero.
    put(f.vs, 85, 1, 0, 0, 0);
    put(f.vs, 86, 0, 1, 0, 0);
    put(f.vs, 87, 0, 0, 1, 0);
    // ---- pixel shader registers ----
    if (env.valid) put(f.ps, 0, env.fogColor[0], env.fogColor[1], env.fogColor[2], 0); // FogColor
    if (const Underwater* u = underwater; u && u->fog) { // under water: the unit's water fog set / filter fog (0x5C1F50 Unit_GetFogSet)
        const float range = std::max(u->fogFar - u->fogNear, 1.0f);
        put(f.vs, 22, -u->fogNear / range, 1.0f / range, 0, u->fogFar);
        put(f.ps, 0, u->fogColor[0], u->fogColor[1], u->fogColor[2], 0);
    }
    if (fog) { // the frame's fog (filters' fog blocks + the unit's set, Fog); its curve is in the LUT's fog row
        const float range = std::max(fog->farZ - fog->nearZ, 1.0f);
        put(f.vs, 22, -fog->nearZ / range, 1.0f / range, 0, fog->farZ);
        put(f.ps, 0, fog->color[0], fog->color[1], fog->color[2], 0);
    }
    put(f.ps, 1, eye.x, eye.y, eye.z, 0);            // g_CameraPosition
    if (env.valid) put(f.ps, 15, env.ambient[0], env.ambient[1], env.ambient[2], 0); // g_Ambient
    put(f.ps, 53, time, dt, 0, 0);                   // TimeVectorPS
    put(f.ps, 54, 0, 0, (kFogRow + 0.5f) / kLutRows, 0); // HeightFogParams: no fog volumes -> (0, 0, fog row)
    // IrradianceState (c70-c76, per object: FrameBlock::irradiance slots, IrradianceSlots). Slot 0 = tru.exe's default
    // state, the SH of the ambient alone (L00 = ambient · 1.128, 0x507D60 cdc::PCRenderDevice::BuildIrradianceSH): Base = ambient, every other term 0. Objects
    // in units with light probes get theirs (IrradianceSlots); point/spot lights reach them through their light set.
    if (env.valid) put(f.irradiance, 6, env.ambient[0], env.ambient[1], env.ambient[2], 0);
    // GlobalParams: c140-c146 player position / bones (foliage interaction; unknown here, so far away),
    // c148/c149 light-map scale sets (default 1, 0x7731B0 ColourRamp_ResetToWhite; the time of day scales them, w = the mean).
    for (int r = 140; r < 147; ++r) put(f.ps, r, 0, 0, -1e9f, 1); // ponytail: no player -> no foliage bending
    const float* lm = sky ? sky->lightMaps : nullptr;
    const float lmR = lm ? lm[0] : 1, lmG = lm ? lm[1] : 1, lmB = lm ? lm[2] : 1, lmW = (lmR + lmG + lmB) / 3;
    put(f.ps, 148, lmR, lmG, lmB, lmW);
    put(f.ps, 149, lmR, lmG, lmB, lmW);
    f.unlit[0] = lmR, f.unlit[1] = lmG, f.unlit[2] = lmB, f.unlit[3] = 1;
    const bool tinted = sky && sky->backdropPass();
    for (int k = 0; k < 3; ++k) f.backdrop[k] = tinted ? sky->backdrop[k] : 1.0f;
    f.backdrop[3] = 1;
    f.bools[0] = 0; // vs b0-15
    // Sun = light slot 6 (c208 + 5*6): c209 direction, c212 colour (w = luminance), b6 (0x50A5F0 PCRenderLight_UploadSlot, 0x5042B0 PCRender_AssignLightSlots).
    fillLights(f, env, t, cookies, &eye);
    f.bools[1] = 0;
    if (env.valid && env.sun) {
        const float* c = env.sunColor;
        put(f.ps, 209, env.sunDirection[0], env.sunDirection[1], env.sunDirection[2], 0);
        put(f.ps, 212, c[0], c[1], c[2], 0.3f * c[0] + 0.6f * c[1] + 0.1f * c[2]);
        f.bools[1] |= 1u << 6;
    }
    // WorldToModulationMapSun c176/c177 (sun cookie s11, 0x50B910 PCRenderLight_BuildRegisters type 2): uv = light-space xy · 0.5 / (scale · 1000)
    // + 0.5 + scroll, light space from the record's rows (X, Y) about its origin, rotated by rotation deg/s [I signs].
    if (env.valid && env.sun && env.sunCookie) {
        const float s = 0.5f / std::max(env.cookieScale * 1000.0f, 1e-3f);
        const float a = glm::radians(env.cookieRotation * t), ca = std::cos(a), sa = std::sin(a);
        const glm::vec3 x0 = glm::make_vec3(env.sunAxes[0]), y0 = glm::make_vec3(env.sunAxes[1]), o = glm::make_vec3(env.sunOrigin);
        const glm::vec3 x = ca * x0 + sa * y0, y = ca * y0 - sa * x0;
        put(f.ps, 176, s * x.x, s * x.y, s * x.z, -s * glm::dot(x, o) + 0.5f + std::fmod(env.cookieScroll[0] * t, 1.0f));
        put(f.ps, 177, s * y.x, s * y.y, s * y.z, -s * glm::dot(y, o) + 0.5f + std::fmod(env.cookieScroll[1] * t, 1.0f));
    }
    f.screen[0] = float(vp.width), f.screen[1] = float(vp.height);
    f.screen[2] = vp.width ? 1.0f / float(vp.width) : 0.0f, f.screen[3] = vp.height ? 1.0f / float(vp.height) : 0.0f;
    // Screen-space reads of the back/depth buffer copies (globalSamplers). ScreenExtents c51: uv = vPos · zw + xy with
    // the D3D9 half-texel offset [I: the engine's values were not traced]; DepthFactors c3 dots the depth texel's .wxy
    // (ours: R = window depth); DepthToW c77: 1 / view depth = d · x + y for our [0, 1] perspective depth;
    // CameraDirection c97 (the PS dots it with the view vector).
    const float iw = f.screen[2], ih = f.screen[3];
    if (flipY) put(f.ps, 51, 0.5f * iw, 1.0f - 0.5f * ih, iw, -ih);
    else put(f.ps, 51, 0.5f * iw, 0.5f * ih, iw, ih);
    put(f.ps, 3, 0, 1, 0, 0);
    const float n = camera.nearZ, fz = camera.farZ;
    put(f.ps, 77, -(fz - n) / (fz * n), 1.0f / n, 0, 0);
    const glm::vec3 fwd = camera.forward();
    put(f.ps, 97, fwd.x, fwd.y, fwd.z, 0);
}

void fillMaterial(sm3::MaterialBlock& m, const scene::Material& mat, const scene::SubMesh& sub) {
    std::memset(&m, 0, sizeof m);
    std::copy_n(mat.vsParams.begin(), std::min(mat.vsParams.size(), size_t(4 * sm3::kMaterialVs)), &m.vs[0][0]);
    std::copy_n(mat.psParams.begin(), std::min(mat.psParams.size(), size_t(4 * sm3::kMaterialPs)), &m.ps[0][0]);
    // PCStateManager_SetBlendMode 0x527A80 -> 0x527940 PCStateManager_SetAlphaTestRef writes |ref| / 255 to c2: mode 1 the material threshold,
    // modes 2-6 ref 1, others 0. The fixed-function alpha test (ALPHAFUNC GREATEREQUAL) follows SubMesh::alphaRef.
    const int ref = mat.blendMode == 1 ? mat.alphaThreshold : (mat.blendMode >= 2 && mat.blendMode <= 6) ? 1 : 0;
    m.fixed[0] = float(ref) / 255.0f;
    m.fixed[1] = 1.0f; // MaterialOpacity: 1 (instance fades: ObjectBlock::opacity)
    m.fixed[2] = sub.alphaRef ? float(sub.alphaRef) / 255.0f : -1.0f;
    // Bit 0: fogged material (flags 0x04) -> VS c22; bit 1: additive modes 5/6 -> PS FogColor 0 (0x5068E6, 0x5066A0 PCDrawable_DrawTranslucent);
    // value 8: opaque (mode 0, alpha-blended as mode 4 while the instance fades, 0x5066A0 PCDrawable_DrawTranslucent); value 16: exterior terrain
    // (no FrameBlock::unlit tint: the time of day's backdrop pass tints it).
    // Value 32: reads the monitor view (readsMonitorView): PS c135-c138 from the object block (ShaderTranslate).
    m.fixed[3] = float(((mat.flags & 4) ? 1 : 0) | ((mat.blendMode == 5 || mat.blendMode == 6) ? 2 : 0) |
                       (sub.blend == scene::Blend::Opaque ? 8 : 0) | (sub.exterior ? 16 : 0) | (readsMonitorView(mat, sub.instanceTextures) ? 32 : 0));
}

void fillObject(sm3::ObjectBlock& o, const glm::mat4& viewProj, const glm::mat4& model, LightSet lights, float opacity) {
    putMatrix(o.v, 0, viewProj * model);
    putMatrix(o.v, 4, model);
    o.lightSet[0] = lights.packed[0], o.lightSet[1] = lights.packed[1], o.opacity = opacity;
}

void fillWaves(sm3::ObjectBlock& o, std::span<const WaterVolume> volumes, glm::vec3 center, float radius) {
    for (const auto& v : volumes) { // the first waved volume whose xy box the mesh bounds reach; z: max is the waved surface
        const bool waved = v.waves[3][0] != 0 || v.waves[3][1] != 0 || v.waves[3][2] != 0 || v.waves[3][3] != 0;
        if (waved && center.x + radius >= v.min[0] && center.x - radius <= v.max[0] && center.y + radius >= v.min[1] &&
            center.y - radius <= v.max[1]) {
            std::memcpy(o.waves, v.waves, sizeof o.waves);
            return;
        }
    }
}

void irradianceState(const float sh[9][3], float out[7][4]) {
    // 0x508570 cdc::PCRenderDevice::SetIrradianceState: c1 = 0.429043, c2 = 0.511664, c3 = 0.743125, c4 = 0.886227, c5 = 0.247708 (Ramamoorthi-Hanrahan).
    for (int c = 0; c < 3; ++c) {
        out[c][0] = sh[4][c] * 0.429043f * 2, out[c][1] = sh[7][c] * 0.429043f * 2;
        out[c][2] = sh[5][c] * 0.429043f * 2, out[c][3] = sh[6][c] * 0.743125f;
        out[3 + c][0] = sh[3][c] * 0.511664f * 2, out[3 + c][1] = sh[1][c] * 0.511664f * 2;
        out[3 + c][2] = sh[2][c] * 0.511664f * 2, out[3 + c][3] = sh[8][c] * 0.429043f;
        out[6][c] = sh[0][c] * 0.886227f - sh[6][c] * 0.247708f;
    }
    out[6][3] = 0;
}

void IrradianceSlots::begin(size_t meshes) {
    if (cache_.size() != meshes) cache_.assign(meshes, {});
    slot_.assign(meshes, 0);
    states_.clear();
}

uint32_t IrradianceSlots::place(const scene::Environment& env, size_t mesh, glm::vec3 center) {
    Cached& c = cache_[mesh];
    if (c.center != center) {
        float sh[9][3], add = 0;
        if (!formats::sampleIrradiance(env.irradiance, center, sh, &add)) return 0;
        c.center = center;
        irradianceState(sh, reinterpret_cast<float(*)[4]>(c.state.data()));
        c.state[28] = add;
    }
    for (size_t i = 0; i < states_.size(); ++i)
        if (states_[i] == c.state) return uint32_t(i + 1);
    if (states_.size() + 1 >= size_t(sm3::kIrradianceSlots)) return 0; // full -> ambient (cutscene actors are placed first: assign)
    states_.push_back(c.state);
    return uint32_t(states_.size());
}

void IrradianceSlots::fill(sm3::FrameBlock& f, const float* scale) const {
    for (size_t i = 0; i < states_.size(); ++i) {
        float* dst = f.irradiance[(i + 1) * sm3::kIrradianceRegs];
        std::memcpy(dst, states_[i].data(), sizeof(float) * 4 * sm3::kIrradianceRegs);
        if (!scale) continue;
        // irradianceState rows: 0-2 and 3-5 per colour channel (r, g, b), row 6 = Base rgb. The region's L00 offset reaches Base as
        // 0.886227 x offset (irradianceState) and is added after the scale (0x52ABF0: probe x tint x 0xAD7CB0 x scale, then + offset).
        const float offset = 0.886227f * states_[i][28];
        for (int c = 0; c < 3; ++c) {
            for (int k = 0; k < 4; ++k) dst[c * 4 + k] *= scale[c], dst[(3 + c) * 4 + k] *= scale[c];
            dst[6 * 4 + c] = dst[6 * 4 + c] * scale[c] + offset * (1.0f - scale[c]); // exact at scale 1 (play)
        }
    }
}

std::vector<int> falloffRows(const scene::Environment& env) {
    std::vector<int> rows;
    std::map<std::vector<uint8_t>, int> unique;
    for (const auto& l : env.lights) {
        auto [it, fresh] = unique.try_emplace(l.falloff, int(unique.size()));
        if (it->second >= kFogRow) it->second = 0; // ponytail: > 96 distinct curves share row 0
        rows.push_back(l.falloff.size() == 256 ? it->second : -1);
    }
    return rows;
}

void fillLights(sm3::FrameBlock& f, const scene::Environment& env, float t, std::span<const uint32_t> cookies, const glm::vec3* eye) {
    // Light table: ShadowLights/NonShadowLights registers per light (PCRenderLight 0x50B910 PCRenderLight_BuildRegisters, uploaded per slot by
    // 0x50A5F0 PCRenderLight_UploadSlot): R0 position (spots: moved back to the cone apex), R1 direction, R2 (1/radius, 0, -apex/radius,
    // falloff row v) -> AttenuationSampler u = (d - apex) / radius, R3 (cone scale, cone bias, apex plane, 0),
    // R4 colour x intensity (w = luminance). Points: cone (0, 1) and apex plane -radius - 1 = never clipped.
    const std::vector<int> rows = falloffRows(env);
    const size_t n = std::min(env.lights.size(), size_t(sm3::kMaxLights)); // ponytail: first 64 lights of the scene
    for (size_t i = 0; i < n; ++i) {
        const scene::Light& l = env.lights[i];
        float (*r)[4] = f.lights + i * sm3::kLightRegs;
        const glm::vec3 dir = glm::make_vec3(l.direction);
        const float radius = std::max(l.radius, 1.0f);
        float apex = 0, scale = 0, bias = 1, plane = -radius - 1;
        if (l.type == 1) {
            // 0x50A280 cdc::PCRenderLight::SetSpotAngles: scale = 1 / (cos(inner/2) - cos(outer/2)), bias = -cos(outer/2) · scale [I half angles];
            // apex offset = near width / tan(outer/2) (0x50B910 PCRenderLight_BuildRegisters).
            const float ci = std::cos(l.coneInner * 0.5f), co = std::cos(l.coneOuter * 0.5f);
            scale = 1.0f / std::max(ci - co, 1e-4f), bias = -co * scale;
            apex = l.nearWidth / std::max(std::tan(l.coneOuter * 0.5f), 1e-4f);
            plane = apex;
        }
        // Flicker: intensity x curve[phase · 255] lerped, phase = frac(ms · 0.001 · rate) (0x50A500 PCRenderLight_GetFlickerIntensity: ms = the
        // device clock 0x509190 +0xFA4C, plus the light's +0xF0 offset, 0 on all 32 l3_main_bedroom lights, Wine s12).
        float k = eye ? lightFade(l, *eye) : 1.0f; // camera distance switch (0x5CC190 SceneLight_UpdateDistanceSwitch)
        if (l.flickerRate > 0 && l.flicker.size() == 256) {
            const float p = std::fmod(t * l.flickerRate, 1.0f) * 255.0f;
            const int i0 = int(p);
            k *= glm::mix(l.flicker[size_t(i0)], l.flicker[size_t(std::min(i0 + 1, 255))], p - float(i0));
        }
        const glm::vec3 pos = glm::make_vec3(l.position) - apex * dir, c = glm::make_vec3(l.color) * k;
        const int row = rows[i] < 0 ? kLightRow : rows[i];
        put(r, 0, pos.x, pos.y, pos.z, 1);
        put(r, 1, dir.x, dir.y, dir.z, 0);
        put(r, 2, 1.0f / radius, 0, -apex / radius, (float(row) + 0.5f) / kLutRows);
        put(r, 3, scale, bias, plane, 0);
        put(r, 4, c.x, c.y, c.z, 0.3f * c.x + 0.6f * c.y + 0.1f * c.z);
        // Rows 5-7: WorldToModulationMapSpot (c170 + 3·slot for slots 0/1, s12/s13), 0x50B910 PCRenderLight_BuildRegisters spot branch: light space
        // q about the apex (rows X, Y, direction Z), rotated by rotation deg/s (sign as the sun cookie [I]); projection
        // x = s·qx + (su + 0.5)/radius·qz, y alike, w = qz/radius with s = 0.5 / (tan(outer/2) · (radius + apex) · scale),
        // su = frac(scroll · t) -> uv = s·radius·qx/qz + su + 0.5. No cookie: w row (0, 0, 0, 1), layer -1 (white).
        const auto layer = std::find(cookies.begin(), cookies.end(), l.cookie);
        put(r, 7, 0, 0, 0, 1);
        put(r, 8, l.cookie && layer != cookies.end() ? float(layer - cookies.begin()) : -1.0f);
        // Rows 9-12: WorldToShadowMap (PS c158 + 4·slot, slots 0-2): without a shadow map (fillPssm) texel (0, 0) at depth 0, which
        // always passes the compare.
        for (int j = 9; j < 12; ++j) put(r, j, 0);
        put(r, 12, 0, 0, 0, 1);
        if (!l.cookie || layer == cookies.end()) continue;
        glm::vec3 x0 = glm::make_vec3(l.axes[0]), y0 = glm::make_vec3(l.axes[1]);
        if (glm::dot(x0, x0) < 1e-6f) { // dynamic lights without a record: any basis about the direction
            x0 = glm::normalize(glm::cross(std::abs(dir.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0), dir));
            y0 = glm::cross(dir, x0);
        }
        const float a = glm::radians(l.cookieRotation * t), ca = std::cos(a), sa = std::sin(a);
        const glm::vec3 x = ca * x0 + sa * y0, y = ca * y0 - sa * x0;
        const float s = 0.5f / std::max(std::tan(l.coneOuter * 0.5f) * (radius + apex) * l.cookieScale, 1e-4f);
        const float su = std::fmod(l.cookieScroll[0] * t, 1.0f) + 0.5f, sv = std::fmod(l.cookieScroll[1] * t, 1.0f) + 0.5f;
        const glm::vec4 qx(x, -glm::dot(x, pos)), qy(y, -glm::dot(y, pos)), qz = glm::vec4(dir, -glm::dot(dir, pos)) / radius;
        const glm::vec4 rx = s * qx + su * qz, ry = s * qy + sv * qz;
        put(r, 5, rx.x, rx.y, rx.z, rx.w);
        put(r, 6, ry.x, ry.y, ry.z, ry.w);
        put(r, 7, qz.x, qz.y, qz.z, qz.w);
    }
}

std::vector<uint32_t> cookieIds(const scene::Environment& env) {
    std::vector<uint32_t> ids;
    for (const auto& l : env.lights) // ponytail: > 16 distinct cookies light uncut
        if (l.cookie && ids.size() < size_t(kCookieLayers) && std::find(ids.begin(), ids.end(), l.cookie) == ids.end()) ids.push_back(l.cookie);
    return ids;
}

EngineTexture cookieArray(std::span<const uint32_t> ids, std::span<const scene::TextureData> textures) {
    EngineTexture a{kCookieSize, kCookieSize, std::vector<uint8_t>(size_t(kCookieSize) * kCookieSize * 4 * kCookieLayers, 255), kCookieLayers};
    for (size_t layer = 0; layer < ids.size() && layer < size_t(kCookieLayers); ++layer) {
        const auto t = std::find_if(textures.begin(), textures.end(), [&](const auto& x) { return x.id == ids[layer]; });
        if (t == textures.end() || t->cube || t->mips.empty()) continue;
        const auto& m = t->mips[0];
        const std::vector<uint8_t> rgba = formats::toRgba8(t->format, m.width, m.height, m.data);
        if (m.width == 0 || m.height == 0 || rgba.size() < size_t(m.width) * m.height * 4) continue;
        uint8_t* dst = &a.rgba[layer * kCookieSize * kCookieSize * 4];
        for (int y = 0; y < kCookieSize; ++y) // nearest resample to the array's size (cookies are soft gobos)
            for (int x = 0; x < kCookieSize; ++x)
                std::memcpy(dst + (size_t(y) * kCookieSize + x) * 4,
                            &rgba[(size_t(y) * m.height / kCookieSize * m.width + size_t(x) * m.width / kCookieSize) * 4], 4);
    }
    return a;
}

void applyUnitLook(scene::Environment& env, const scene::Environment& look) {
    if (!env.valid || !look.valid) return;
    std::copy_n(look.fogColor, 3, env.fogColor), env.fogNear = look.fogNear, env.fogFar = look.fogFar;
    std::copy_n(look.waterFogColor, 3, env.waterFogColor), env.waterFogNear = look.waterFogNear, env.waterFogFar = look.waterFogFar;
    env.farPlane = look.farPlane;
    std::copy_n(look.ambient, 3, env.ambient), std::copy_n(look.pssmSplits, 4, env.pssmSplits);
}

SunFields sunFields(const scene::Environment& env) {
    SunFields s;
    s.sun = env.sun;
    std::copy_n(env.sunDirection, 3, s.direction), std::copy_n(env.sunColor, 3, s.color);
    std::copy_n(&env.sunAxes[0][0], 6, &s.axes[0][0]);
    return s;
}

void applySky(scene::Environment& env, const SunFields& own, const Sky* sky) {
    const bool replace = sky && sky->sun;
    env.sun = replace || own.sun;
    std::copy_n(replace ? sky->sunDirection : own.direction, 3, env.sunDirection);
    std::copy_n(replace ? sky->sunColor : own.color, 3, env.sunColor);
    std::copy_n(&own.axes[0][0], 6, &env.sunAxes[0][0]);
    if (!replace) return;
    // The record's rows 0 / 1 (PSSM light space, cookie projection) turned with the sun: the shortest rotation taking the
    // record's direction to the frame's, so they stay perpendicular to it.
    glm::vec3 from = glm::make_vec3(own.direction), to = glm::make_vec3(sky->sunDirection);
    if (glm::dot(from, from) < 1e-12f || glm::dot(to, to) < 1e-12f) return;
    from = glm::normalize(from), to = glm::normalize(to);
    const float c = glm::dot(from, to);
    glm::vec3 k = glm::cross(from, to);
    float s = glm::length(k);
    if (s < 1e-6f) {
        if (c > 0) return; // same direction
        k = glm::normalize(glm::cross(from, std::abs(from.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0))), s = 0; // half turn
    } else k /= s;
    for (auto& axis : env.sunAxes) { // Rodrigues: a cos + (k x a) sin + k (k . a)(1 - cos)
        const glm::vec3 a0 = glm::make_vec3(axis);
        const glm::vec3 a = a0 * c + glm::cross(k, a0) * s + k * glm::dot(k, a0) * (1.0f - c);
        axis[0] = a.x, axis[1] = a.y, axis[2] = a.z;
    }
}

float lightFade(const scene::Light& l, glm::vec3 eye) {
    // tru.exe 0x5CC190 SceneLight_UpdateDistanceSwitch per unit light and frame: off unless record +0x8A alwaysOn; with the +0x80 distanceFade fade, the distance d from the
    // camera (0x5CBFA0 SceneLight_GetCameraDistance: points |eye - position| - DTP radius, >= 0; spots [I] |eye - position|, the decompiled segment
    // term adds under a unit) switches it off from D + range - m (m = min(0.3 D, range / 2)) and fades it linearly over
    // the range before that; D = record +0x7C fadeDistance, range = +0x84 fadeRange.
    if (!l.lit) return 0;
    if (l.fadeRange <= 0) return 1;
    const float dist = glm::distance(eye, glm::make_vec3(l.position));
    const float d = l.type == 0 ? std::max(dist - l.fadeRadius, 0.0f) : dist;
    const float near = l.fadeDistance - std::min(0.3f * l.fadeDistance, 0.5f * l.fadeRange);
    if (d >= near + l.fadeRange) return 0;
    return d <= near ? 1.0f : 1.0f - (d - near) / l.fadeRange;
}

LightMap spotShadowMap(const scene::Light& l, int index, glm::ivec2 tile, int size) {
    LightMap m;
    m.light = index, m.tile = tile, m.size = size;
    // Shadow bias (PCRenderLight +0x10C depth, +0x110 slope, +0x114 caster scale - 1): 0x50B120 ctor / 0x50A450 vt0x48 defaults
    // 1.52587890625e-5 (0x37800000), 2.2, 0; only 0x5C6530 Light_ApplyRecordOverrides (unit lights) sets others [I: rig lights keep them].
    constexpr float kDepthBias = 1.52587890625e-5f;
    m.slopeBias = 2.2f;
    // 0x50B910 PCRenderLight_BuildRegisters: the view from the cone apex (position moved back by near width / tan(outer/2)) along the
    // light's rows X, Y, direction; far = radius + apex, fov = the outer cone.
    const glm::vec3 dir = glm::normalize(glm::make_vec3(l.direction));
    glm::vec3 X = glm::make_vec3(l.axes[0]), Y = glm::make_vec3(l.axes[1]);
    if (glm::dot(X, X) < 1e-6f) { // no recorded basis: any about the direction (the map is round)
        X = glm::normalize(glm::cross(std::abs(dir.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0), dir));
        Y = glm::cross(dir, X);
    }
    const float t = std::max(std::tan(l.coneOuter * 0.5f), 1e-4f), apex = l.nearWidth / t;
    const glm::vec3 pos = glm::make_vec3(l.position) - apex * dir;
    const float far = std::max(l.radius, 1.0f) + apex, near = std::max(far * 1e-5f, apex);
    // 0x50C420 PCRenderLight_RenderSpotShadowMap: 0x509E90 Matrix_BuildPerspectiveFov(fov, aspect 1, near, far) is x / t, y / t,
    // z' = (z - near) / (far - near), w = z. The spot caster programs (VS slot 0x10, 0x505A50 PCRender_SetShadowStateMode_guess) write
    // o0.z = |w|·z', so the map holds the linear depth z', which the receivers compare undivided.
    glm::mat4 clip(0.0f); // columns: x, y, z inputs, translation
    const float zs = 1.0f / (far - near);
    for (int i = 0; i < 3; ++i) clip[i] = glm::vec4(X[i] / t, Y[i] / t, dir[i] * zs, dir[i]);
    clip[3] = glm::vec4(-glm::dot(X, pos) / t, -glm::dot(Y, pos) / t, (-glm::dot(dir, pos) - near) * zs, -glm::dot(dir, pos));
    // WorldToShadowMap = texture matrix x clip: u = (x·h + w·(x0 + h + 0.5)) / W, v = (-y·h + w·(y0 + h + 0.5)) / H, h = size / 2.
    const float h = 0.5f * float(size);
    glm::mat4 tex(1.0f);
    tex[0][0] = h / kPssmWidth, tex[1][1] = -h / kPssmHeight;
    tex[3] = glm::vec4((float(tile.x) + h + 0.5f) / kPssmWidth, (float(tile.y) + h + 0.5f) / kPssmHeight, 0, 1);
    m.map = tex * clip;
    // Rendering it: the half texel moves into the rendering as for the splits (pssm); z = z' + D3DRS_DEPTHBIAS, which the backends'
    // linear-depth caster pass multiplies by |w| (the bias is added to the stored depth, after the divide).
    glm::mat4 shift(1.0f);
    shift[3] = glm::vec4(1.0f / float(size), -1.0f / float(size), 0, 1);
    clip[3].z += kDepthBias;
    m.tileClip = shift * clip;
    return m;
}

namespace {
Pssm sunSplits(const Camera& camera, float aspect, const scene::Environment& env) {
    Pssm p;
    if (!env.valid || !env.sun) return p;
    p.active = true;
    p.slopeBias = env.shadowBias[1];
    // Split far depths (0x513BE0 cdc::PCScene::PCScene): min(far plane, fog far) x the fractions, farthest first; then the near plane. The
    // far plane is the unit's (render settings +0x38 farPlane), not our camera's (which keeps more of the view).
    float far = env.farPlane > 0 ? env.farPlane : camera.farZ;
    if (env.fogFar > 0) far = std::min(far, env.fogFar);
    for (int k = 0; k < kPssmSplits; ++k) p.distances[k] = far * env.pssmSplits[kPssmSplits - 1 - k];
    p.distances[kPssmSplits] = camera.nearZ;
    constexpr glm::ivec2 kTiles[kPssmSplits] = {{2048, 1024}, {2048, 0}, {1024, 1024}, {1024, 0}}; // 0x50CCB0 PCRenderLight_RenderPssmShadows param_3
    constexpr float kDepthNear[kPssmSplits] = {-120000, -90000, -60000, -60000};                  // 0x849684 kPssmDepthNear
    const glm::vec3 X = glm::make_vec3(env.sunAxes[0]), Y = glm::make_vec3(env.sunAxes[1]), Z = glm::make_vec3(env.sunDirection);
    const float t = std::tan(glm::radians(camera.verticalFovDeg) * 0.5f);
    for (int k = 0; k < kPssmSplits; ++k) {
        // Bounding sphere of the frustum slice (0x50AC40 Pssm_ComputeFrustumSliceCorners corners, 0x50CB40 Pssm_FrustumSliceBoundingSphere): centred on the view axis where the near
        // and far corners are equally far (clamped to the slice), radius = the farthest corner.
        const float n = p.distances[k + 1], f = p.distances[k];
        const glm::vec3 cn(n * t * aspect, n * t, n), cf(f * t * aspect, f * t, f);
        const float zc = n == f ? n : glm::clamp((glm::dot(cn, cn) - glm::dot(cf, cf)) / (2.0f * (n - f)), std::min(n, f), std::max(n, f));
        const float r = std::max(glm::length(cn - glm::vec3(0, 0, zc)), glm::length(cf - glm::vec3(0, 0, zc)));
        const glm::vec3 c = camera.position + zc * camera.forward();
        // Light view about the centre: rows of the sun record, xy scaled by 512 / r, the xy translation rounded up (one
        // unit = one texel: the map moves in whole texels; 0x815520 = ceil); ortho x, y +-512, z from kDepthNear to r
        // (0x509F30 Matrix_BuildOrthoOffCenter).
        const float s = 512.0f / r;
        const glm::vec3 o(std::ceil(-s * glm::dot(c, X)), std::ceil(-s * glm::dot(c, Y)), -glm::dot(c, Z));
        const float zn = kDepthNear[k], zs = 1.0f / (r - zn);
        glm::mat4 clip(1.0f); // columns: x, y, z inputs, translation
        for (int i = 0; i < 3; ++i) clip[i] = glm::vec4(s * X[i] / 512.0f, s * Y[i] / 512.0f, Z[i] * zs, 0);
        clip[3] = glm::vec4(o.x / 512.0f, o.y / 512.0f, (o.z - zn) * zs, 1);
        // Atlas (u, v) of the tile, with D3D9's half-texel offset (0x50CCB0 PCRenderLight_RenderPssmShadows: (origin + 256·2 + 0.5) / size).
        const glm::ivec2 tl = p.tile[k] = kTiles[k];
        glm::mat4 bias(1.0f);
        bias[0][0] = 512.0f / kPssmWidth, bias[1][1] = -512.0f / kPssmHeight;
        bias[3] = glm::vec4((float(tl.x) + 512.5f) / kPssmWidth, (float(tl.y) + 512.5f) / kPssmHeight, 0, 1);
        p.map[k] = bias * clip;
        // Rendering it: our rasteriser samples pixel centres at +0.5, D3D9's at the integer, so the half texel the
        // lookup adds is moved into the rendering (x right, y up = rows up) instead; plus the constant depth bias.
        glm::mat4 shift(1.0f);
        shift[3] = glm::vec4(1.0f / kPssmTile, -1.0f / kPssmTile, env.shadowBias[0], 1);
        p.tileClip[k] = shift * clip;
    }
    return p;
}
} // namespace

Pssm pssm(const Camera& camera, float aspect, const scene::Environment& env, bool lightMaps) {
    Pssm p = sunSplits(camera, aspect, env);
    if (!lightMaps || !env.valid) return p;
    // 0x5050C0 PCShadowManager_RenderShadowMaps: the frame's shadow lights in list order, each 0x504F30 ShadowAtlas_AllocateLightTiles while it fits (DTP
    // +0x1454 texels, <= 2048; <= 16 tiles and a 4096 x 3072 pixel budget, the sun's 4 tiles first; a light that does not fit gets none). 0x504800
    // then sorts the tiles by (size << 16 | tile index) descending and gives each the top free square of a stack, splitting it into quadrants.
    // shortcut: tiles are at most 1024 and the free squares are the 1024² blocks the splits leave (8, the exe's budget after them); the exe
    // moves the splits when a 2048 tile comes first. Upgrade when a shadow light with a 2048 map is seen.
    // shortcut: "the frame's shadow lights" = lit shadow spots whose sphere meets the camera's view (the exe: lights of drawn entities
    // (+0x64) with a caster (+0x65)), in env.lights order (the exe's: first use in the frame; cutscene rig lights come first).
    struct Request { int size, index; };
    std::vector<Request> req;
    const glm::mat4 view = viewProjD3D(camera, aspect);
    int tiles = p.active ? kPssmSplits : 0;
    int64_t budget = 8 * int64_t(kPssmTile) * kPssmTile; // the free squares below (with the sun: the exe's budget; without it the exe has the whole atlas)
    for (size_t i = 0; i < env.lights.size() && i < size_t(sm3::kMaxLights); ++i) {
        const scene::Light& l = env.lights[i];
        const glm::vec3 c = glm::make_vec3(l.color);
        if (l.type != 1 || !l.shadow || !l.lit || l.shadowMapSize == 0 || glm::dot(c, c) <= 0 ||
            outsideClip(view, glm::make_vec3(l.position), l.radius))
            continue;
        const int size = int(std::min(l.shadowMapSize, uint32_t(kPssmTile)));
        if (tiles + 1 > 16 || int64_t(size) * size > budget) continue;
        ++tiles, budget -= int64_t(size) * size;
        req.push_back({size, int(i)});
    }
    std::vector<size_t> order(req.size()); // tile index = acceptance order
    for (size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return req[a].size != req[b].size ? req[a].size > req[b].size : a > b; });
    struct Square { glm::ivec2 at; int size; };
    std::vector<Square> free = {{{0, 2048}, 1024}, {{1024, 2048}, 1024}, {{2048, 2048}, 1024}, {{3072, 2048}, 1024},
                                {{3072, 1024}, 1024}, {{3072, 0}, 1024}, {{0, 1024}, 1024}, {{0, 0}, 1024}}; // popped from the back
    for (const size_t k : order) {
        Square s = free.back();
        free.pop_back();
        while (s.size > req[k].size) { // keep the top-left quadrant, push the others (0x5048C5)
            s.size /= 2;
            free.push_back({s.at + glm::ivec2(s.size, s.size), s.size});
            free.push_back({s.at + glm::ivec2(s.size, 0), s.size});
            free.push_back({s.at + glm::ivec2(0, s.size), s.size});
        }
        p.lights.push_back(spotShadowMap(env.lights[size_t(req[k].index)], req[k].index, s.at, req[k].size));
    }
    return p;
}

void fillPssm(sm3::FrameBlock& f, const Pssm& p, const Camera& camera) {
    // The mapped lights' WorldToShadowMap (0x50A5F0 PCRenderLight_UploadSlot: c158 + 4·slot for slots 0-2, the registers +0x140 that 0x50C420
    // PCRenderLight_RenderSpotShadowMap stores): x, y, z coefficients and translation of (u·w, v·w, depth, w).
    for (const LightMap& m : p.lights)
        for (int j = 0; j < 4; ++j) put(f.lights + m.light * sm3::kLightRegs, 9 + j, m.map[j].x, m.map[j].y, m.map[j].z, m.map[j].w);
    if (p.drawn()) f.bools[2] = 1;
    if (!p.active) return;
    // WorldToPSSM0: split 0's map with the 4th output replaced by the view depth along the camera's forward axis.
    glm::mat4 m = p.map[0];
    const glm::vec3 fwd = camera.forward();
    for (int i = 0; i < 3; ++i) m[i][3] = fwd[i];
    m[3][3] = -glm::dot(fwd, camera.position);
    putMatrix(f.vs, 81, m);
    // PSSMToMap{n}: split n's coordinates from split 0's, per axis (the splits share the light rotation): scale = the
    // ratio of their xyz coefficient sums, offset = split n's translation - split 0's x scale.
    for (int n = 1; n < kPssmSplits; ++n) {
        float lin[3], off[3];
        for (int j = 0; j < 3; ++j) {
            const float s0 = p.map[0][0][j] + p.map[0][1][j] + p.map[0][2][j], sn = p.map[n][0][j] + p.map[n][1][j] + p.map[n][2][j];
            lin[j] = sn / s0, off[j] = p.map[n][3][j] - p.map[0][3][j] * lin[j];
        }
        put(f.ps, 78 + 2 * n, lin[0], lin[1], lin[2], 0);
        put(f.ps, 79 + 2 * n, off[0], off[1], off[2], 1);
    }
    put(f.ps, 96, p.distances[0], p.distances[1], p.distances[2], p.distances[3]);
}

namespace {
// Slots of the lights `reaches` accepts, in env.lights order (see lightSet below).
template <class Reaches>
LightSet pickLights(const scene::Environment& env, const glm::vec3* eye, Reaches reaches) {
    // tru.exe per drawn entity (0x55FB60 RenderEntity_SetupLights -> device vfunc 0x70 = 0x5076A0 cdc::PCRenderDevice::SetLights -> 0x505530 PCRenderDevice_SetLightSet) lists the scene lights touching
    // it in scene order; 0x504CC0 PCRenderLight_BuildSpecialLightSet keeps, in that order, up to 3 "special" lights (cookie spots, at most 2, and shadow
    // casters, DTP +0x144C castsShadow) and 3 plain ones (a 4th+ plain light takes a free special place, else is dropped); 0x5042B0 PCRender_AssignLightSlots
    // then gives cookie spots slots 0, 1.., the other special lights the next slots, plain lights 3-5 (overflow after
    // the special ones). Read under Wine (OriginalShading.BedroomLightSetMatchesOriginal). Ours: "touching" = the
    // light's sphere reaches the object's bounding sphere, or a terrain group's leaf boxes (terrain takes its lights
    // per leaf the same way, 0x511810 PCRenderTerrain_DrawColourPass). [I] Not done: receiver masks (record +0x8C..+0xB7 vs the entity's +0xE4 lightReceiverMask /
    // cell terrain data +0x08 lightMask; 0x8300000F and 1 in l3_main_bedroom), spot cones (tested as spheres, except the inside-out cones wider than half a turn), and tru.exe's
    // per-frame light visibility (+0x2CA seenThisFrame: lights whose volume is not seen through the portals are left out, which
    // only frees slots). Lights switched off for the camera (lightFade 0, tru.exe SceneLight +0x64 enabled) are left out.
    std::array<int, sm3::kLightSlots> taken;
    int nTaken = 0, special = 0, plain = 0, cookies = 0;
    const size_t n = std::min(env.lights.size(), size_t(sm3::kMaxLights));
    for (size_t i = 0; i < n && nTaken < sm3::kLightSlots; ++i) {
        const scene::Light& l = env.lights[i];
        // A spot whose cone is wider than half a turn reaches nothing: 0x558FF1 SceneLight_SetSpotCone stores tan(+0x160 outer cone x 0.5)
        // at +0x180, 0x572DB0 SceneLight_UpdateVolume builds the light's cone volume (kind 1, 0x55B120) with far radius tan x range + near
        // width, which a negative tangent turns inside out, so the volume test (0x55B9D0 -> 0x4FBF40) never marks the light seen (+0x2CA)
        // and no entity lists it. Wine: 220_mex_exit rig light 2 (outer 190 deg) is on no entity's list at frames 106 and 355; the render
        // light's tan(outer / 2) field reads 0.268 / 1.428 / 2.145 for outers 30 / 110 / 130 deg.
        if (l.type == 1 && std::tan(l.coneOuter * 0.5f) < 0) continue;
        if (!reaches(l) || (eye && lightFade(l, *eye) <= 0)) continue;
        const bool cookie = l.type == 1 && l.cookie && cookies < 2;
        if (cookie || l.shadow) {
            if (special == 3) continue;
            ++special, cookies += cookie;
        } else if (plain < 3) ++plain;
        else if (special < 3) ++special;
        else continue;
        taken[size_t(nTaken++)] = int(i);
    }
    LightSet s{{~0u, ~0u}};
    int cookieSlot = 0, specialSlot = cookies, plainSlot = 3;
    for (int k = 0; k < nTaken; ++k) {
        const scene::Light& l = env.lights[size_t(taken[size_t(k)])];
        const int slot = l.type == 1 && l.cookie ? cookieSlot++ : l.shadow || plainSlot == 6 ? specialSlot++ : plainSlot++;
        if (slot >= sm3::kLightSlots) continue;
        s.packed[slot >> 2] &= ~(0xFFu << (8 * (slot & 3)));
        s.packed[slot >> 2] |= uint32_t(taken[size_t(k)]) << (8 * (slot & 3));
    }
    return s;
}

// The sun (type 2) reaches an entity only through its light list, with the same receiver-mask test as the other lights: Wine 110_tha_yachtexit
// frame 920 (hook after the device SetLights call in 0x55FB60): the sun (colour (0.96, 0.98, 0.69) x 1.5) is on the lists of the receiver-8
// entities, never on the actors' (receivers 0x10, 0x20, 4), whose draws so run without it (SunLightEnabled b6, 0x5042B0 PCRender_AssignLightSlots).
LightSet withSun(const scene::Environment& env, uint32_t receiver, LightSet s) {
    if (env.sun && !(env.sunMask & receiver))
        s.packed[sm3::kSunSlot >> 2] = (s.packed[sm3::kSunSlot >> 2] & ~(0xFFu << (8 * (sm3::kSunSlot & 3)))) | sm3::kSunMissed << (8 * (sm3::kSunSlot & 3));
    return s;
}
} // namespace

LightSet lightSet(const scene::Environment& env, glm::vec3 center, float radius, uint32_t receiver, const glm::vec3* eye) {
    return withSun(env, receiver, pickLights(env, eye, [&](const scene::Light& l) {
        return (l.mask & receiver) && glm::distance(glm::make_vec3(l.position), center) - radius < l.radius;
    }));
}

LightSet lightSet(const scene::Environment& env, std::span<const std::array<float, 6>> boxes, const glm::mat4& model, uint32_t receiver,
                  const glm::vec3* eye) {
    // World boxes: centre moved by `model`, half extents by |rotation-scale| (terrain models are translations).
    thread_local std::vector<std::array<float, 6>> world;
    world.clear();
    std::array<float, 6> all{1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
    const glm::mat3 a(glm::abs(model[0]), glm::abs(model[1]), glm::abs(model[2]));
    for (const auto& b : boxes) {
        const glm::vec3 lo(b[0], b[1], b[2]), hi(b[3], b[4], b[5]);
        const glm::vec3 c(model * glm::vec4((lo + hi) * 0.5f, 1.0f)), e = a * ((hi - lo) * 0.5f);
        std::array<float, 6>& w = world.emplace_back();
        for (int k = 0; k < 3; ++k) {
            w[size_t(k)] = c[k] - e[k], w[size_t(k) + 3] = c[k] + e[k];
            all[size_t(k)] = std::min(all[size_t(k)], w[size_t(k)]), all[size_t(k) + 3] = std::max(all[size_t(k) + 3], w[size_t(k) + 3]);
        }
    }
    return withSun(env, receiver, pickLights(env, eye, [&](const scene::Light& l) {
        if (!(l.mask & receiver) || !scene::sphereTouchesBox(l.position, l.radius, all)) return false;
        return std::ranges::any_of(world, [&](const auto& w) { return scene::sphereTouchesBox(l.position, l.radius, w); });
    }));
}

glm::vec4 boundingSphere(std::span<const scene::Vertex> vertices, const glm::mat4& model) {
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (const auto& v : vertices) {
        const glm::vec3 p(model * glm::vec4(v.position[0], v.position[1], v.position[2], 1.0f));
        lo = glm::min(lo, p), hi = glm::max(hi, p);
    }
    if (vertices.empty()) return glm::vec4(0);
    return glm::vec4((lo + hi) * 0.5f, glm::length(hi - lo) * 0.5f);
}

EngineTexture attenuationLut(const scene::Environment& env, const Fog* fog) {
    EngineTexture t{kLutWidth, kLutRows, std::vector<uint8_t>(size_t(kLutWidth) * kLutRows * 4, 0)};
    std::vector<const std::vector<uint8_t>*> curves(kFogRow, nullptr);
    const std::vector<int> rows = falloffRows(env);
    for (size_t i = 0; i < rows.size(); ++i)
        if (rows[i] >= 0) curves[size_t(rows[i])] = &env.lights[i].falloff;
    for (int y = 0; y < kLutRows; ++y)
        for (int x = 0; x < kLutWidth; ++x) {
            uint8_t* p = &t.rgba[(size_t(y) * kLutWidth + x) * 4];
            // Fog row: R the fog curve (Fog::curve; the engine's default, the identity ramp k -> k, 0x512CF0 Fog_AddLinearRamp), G the
            // height-fog curve (identity). Light rows: each distinct light falloff curve (Light::falloff, 0x50AFB0 cdc::PCLightResource::Init);
            // unused rows linear.
            int v = 0;
            if (y == kFogRow) v = x;
            else if (y < kFogRow) v = curves[size_t(y)] ? (*curves[size_t(y)])[size_t(x)] : 255 - x;
            p[0] = p[1] = uint8_t(v);
            if (y == kFogRow && fog) p[0] = fog->curve[size_t(x)];
            p[3] = 255;
        }
    return t;
}

std::array<uint8_t, 256 * 4> fogLutRow(const Fog* fog) {
    std::array<uint8_t, 256 * 4> row{};
    for (int x = 0; x < 256; ++x) {
        row[size_t(4 * x)] = fog ? fog->curve[size_t(x)] : uint8_t(x);
        row[size_t(4 * x + 1)] = uint8_t(x), row[size_t(4 * x + 3)] = 255;
    }
    return row;
}

Prepared prepare(const scene::SceneData& scene, bool vulkan) {
    Prepared out;
    std::unordered_map<uint64_t, const scene::ShaderCode*> code;
    for (const auto& c : scene.shaders) code.emplace(c.hash, &c);
    // Translations are memoised process-wide by (ShaderLib hash, backend, Material::skinParams): every streamed unit
    // re-uploads the whole scene's materials, and translating them all again cost the join frame ~4 ms. ShaderLib
    // hashes identify the bytecode (the scene keeps one program per hash).
    static std::mutex memoMutex;
    static std::map<std::tuple<uint64_t, bool, bool>, sm3::Glsl> memo;
    std::map<std::pair<uint64_t, bool>, const sm3::Glsl*> cache; // (hash, Material::skinParams)
    auto glsl = [&](uint64_t hash, bool pixel, std::string& why, bool skinParams = false) -> const sm3::Glsl* {
        if (auto it = cache.find({hash, skinParams}); it != cache.end()) return it->second->error.empty() ? it->second : (why = it->second->error, nullptr);
        const auto c = code.find(hash);
        if (c == code.end() || c->second->pixel != pixel) { why = "program not loaded"; return nullptr; }
        const std::lock_guard lock(memoMutex);
        auto [slot, fresh] = memo.try_emplace({hash, vulkan, skinParams});
        if (fresh) try {
                const auto prog = formats::d3d9::parse(std::span<const uint8_t>(c->second->bytecode));
                slot->second = sm3::translate(prog, vulkan, skinParams);
            } catch (const std::exception& e) {
                slot->second.error = e.what();
            }
        const sm3::Glsl* g = cache[{hash, skinParams}] = &slot->second; // std::map nodes stay put
        if (!g->error.empty()) { why = g->error; return nullptr; }
        return g;
    };
    std::map<std::tuple<uint64_t, uint64_t, bool>, int> pairs;
    for (const auto& m : scene.materials) {
        out.materials[m.id] = &m;
        std::string why;
        const sm3::Glsl* v = m.vertexShader ? glsl(m.vertexShader, false, why, m.skinParams) : nullptr;
        const sm3::Glsl* p = m.pixelShader ? glsl(m.pixelShader, true, why) : nullptr;
        if (!v || !p) {
            ++out.fallback;
            out.warnings.push_back("material " + std::to_string(m.id) + ": generic shading (" +
                                   (why.empty() ? "no composite programs" : why) + ")");
            continue;
        }
        auto [it, fresh] = pairs.try_emplace({m.vertexShader, m.pixelShader, m.skinParams}, int(out.programs.size()));
        if (fresh) out.programs.push_back({m.vertexShader, m.pixelShader, *v, *p});
        out.materialProgram[m.id] = it->second;
        ++out.translated;
    }
    return out;
}

VertexMotion vertexMotion(const scene::MeshData& m, const glm::mat4& model, const Prepared& p) {
    VertexMotion out;
    for (const auto& s : m.submeshes) {
        const int program = p.program(s.materialId);
        if (program < 0) continue;
        const sm3::Glsl& vs = p.programs[size_t(program)].vsGlsl;
        out.waves |= vs.readsWaves;
        if (!vs.readsTime) continue;
        const auto& c = p.materials.at(s.materialId)->vsParams; // from c25
        float reach = 0;
        for (size_t i = 0; i < std::min<size_t>(c.size(), 5); ++i) reach += std::abs(c[i]);
        out.wind = std::max(out.wind, reach);
    }
    out.wind *= std::max({glm::length(glm::vec3(model[0])), glm::length(glm::vec3(model[1])), glm::length(glm::vec3(model[2]))});
    return out;
}

float waveReach(std::span<const WaterVolume> volumes, glm::vec3 center, float radius) {
    sm3::ObjectBlock o{};
    fillWaves(o, volumes, center, radius);
    float h = 0;
    for (const float c63 : o.waves[3]) h += std::abs(c63);
    return 2 * h;
}

uint32_t samplerTexture(const scene::Material& mat, std::span<const uint32_t> inst, int reg) {
    for (const auto& s : mat.samplers) {
        if (s.reg != reg) continue;
        if (s.source == 2 && s.cls >= 1 && s.cls <= inst.size() && inst[s.cls - 1]) return inst[s.cls - 1];
        return s.textureId;
    }
    return 0;
}

uint32_t screenSamplers(const scene::Material& mat, std::span<const uint32_t> inst, bool readsDepth) {
    uint32_t mask = 0;
    for (const auto& s : mat.samplers) {
        if (s.reg >= 16) continue;
        const bool unsupplied = s.source == 2 && s.cls >= 1 && (s.cls > inst.size() || !inst[s.cls - 1]);
        if ((s.source == 1 && s.cls == 9) || (readsDepth && unsupplied && s.cls == 2)) mask |= 1u << s.reg;
        if ((s.source == 1 && s.cls == 10) || (readsDepth && unsupplied && s.cls == 3)) mask |= 1u << (16 + s.reg);
    }
    return mask;
}

uint32_t reflectionSamplers(const scene::Material& mat) {
    uint32_t mask = 0;
    for (const auto& s : mat.samplers)
        if (s.reg < 16 && s.source == 1 && s.cls == 5) mask |= 1u << s.reg;
    return mask;
}

uint32_t reflectionSamplers(const scene::Material& mat, std::span<const uint32_t> inst) {
    uint32_t mask = reflectionSamplers(mat);
    for (const auto& s : mat.samplers)
        if (s.reg < 16 && s.source == 2 && s.cls >= 1 && s.cls <= inst.size() && inst[s.cls - 1] == kMonitorViewTexture) mask |= 1u << s.reg;
    return mask;
}

bool readsMonitorView(const scene::Material& mat, std::span<const uint32_t> inst) {
    return reflectionSamplers(mat, inst) != reflectionSamplers(mat);
}

float reflectionPlaneZ(const scene::MeshData& m, const glm::mat4& model,
                       const std::unordered_map<uint32_t, const scene::Material*>& materials) {
    double z = 0;
    size_t n = 0;
    for (const auto& s : m.submeshes) {
        const auto it = materials.find(s.materialId);
        if (it == materials.end() || !reflectionSamplers(*it->second)) continue;
        for (uint32_t i = s.firstIndex; i < s.firstIndex + s.indexCount && i < m.indices.size(); ++i, ++n)
            z += (model * glm::vec4(glm::make_vec3(m.vertices[m.indices[i]].position), 1.0f)).z;
    }
    return n ? float(z / double(n)) : std::numeric_limits<float>::quiet_NaN();
}

// PS c132-c134 of the reflecting draws from r.camera: q = R.x c132 + R.y c133 + R.z c134 of the reflected eye ray R, uv = q.xy / q.z.
static void lookupRows(Reflection& r, float aspect, bool flipY) {
    const glm::mat4 pv = r.camera.projection(aspect) * r.camera.view();
    auto row = [&](int i) { return glm::vec3(pv[0][i], pv[1][i], pv[2][i]); };
    const glm::vec3 rows[3] = {0.5f * (row(0) + row(3)), 0.5f * ((flipY ? 1.0f : -1.0f) * row(1) + row(3)), row(3)};
    for (int c = 0; c < 3; ++c) r.rows[c][0] = rows[0][c], r.rows[c][1] = rows[1][c], r.rows[c][2] = rows[2][c], r.rows[c][3] = 0;
}

Reflection reflection(const Camera& camera, float aspect, float planeZ, bool flipY) {
    Reflection r;
    Camera& m = r.camera;
    m = camera;
    m.position.z = 2.0f * planeZ - camera.position.z;
    m.pitch = -camera.pitch;
    m.jitter = glm::vec2(0.0f);
    m.clipPlane = glm::vec4(0, 0, 1, -planeZ);
    // InstanceParams 0-2 (0x5CE800 Reflection_RenderMirroredScene -> 0x5C5B80 TerrainCallback::RegisterReflection) hold the columns of a 3x3 map: q = R.x c132 + R.y c133 + R.z c134 of
    // the reflected eye ray R, uv = q.xy / q.z on the reflection target. The mirror camera sees along R what the plane
    // reflects there.
    lookupRows(r, aspect, flipY);
    return r;
}

Reflection monitorReflection(const Camera& camera, float aspect, const MonitorView& view, bool flipY) {
    Reflection r;
    Camera& m = r.camera;
    if (view.mode == MonitorView::Mode::Camera) {
        m = view.camera;
    } else {
        const float len = glm::length(glm::vec3(view.mirrorPlane));
        const glm::vec3 n = glm::vec3(view.mirrorPlane) / len;
        const float d = view.mirrorPlane.w / len, side = glm::dot(n, camera.position) + d;
        auto reflect = [&](glm::vec3 v) { return v - 2.0f * glm::dot(v, n) * n; };
        m = camera;
        m.position = camera.position - 2.0f * side * n;
        const glm::vec3 f = reflect(camera.forward()); // from the direction: a look point would round at the world position's float grid
        m.yaw = std::atan2(f.y, f.x), m.pitch = std::asin(glm::clamp(f.z, -1.0f, 1.0f));
        m.up = reflect(camera.up);
        m.clipPlane = (side >= 0.0f ? 1.0f : -1.0f) * glm::vec4(n, d); // keep the camera's side: what the glass faces
    }
    m.jitter = glm::vec2(0.0f);
    lookupRows(r, aspect, flipY);
    return r;
}

void fillMirror(sm3::ObjectBlock& o, const MonitorView& view) {
    const glm::vec3 n = glm::normalize(glm::vec3(view.mirrorPlane));
    const float c137[4] = {view.mirrorOpacity, n.x, n.y, n.z}, c138[4] = {view.mirrorPoint.x, view.mirrorPoint.y, view.mirrorPoint.z, 0.0f};
    std::memcpy(o.waves[2], c137, sizeof c137);
    std::memcpy(o.waves[3], c138, sizeof c138);
}

std::vector<uint32_t> spirv(const std::string& glsl, bool pixel, std::string& error) {
    // ponytail: one lock, cleared past kMax entries (a few levels' programs), never compiled under the lock.
    static constexpr size_t kMax = 4096;
    static std::mutex m;
    static std::map<std::string, std::vector<uint32_t>> memo; // key: 'v' / 'p' + source
    const std::string key = (pixel ? "p" : "v") + glsl;
    {
        const std::lock_guard lock(m);
        if (const auto it = memo.find(key); it != memo.end()) return it->second;
    }
    auto spv = sm3::compileSpirv(glsl, pixel, true, error);
    if (spv.empty()) return spv; // failures are not kept: the error message comes with a retry
    const std::lock_guard lock(m);
    if (memo.size() >= kMax) memo.clear();
    memo.emplace(key, spv);
    return spv;
}

void warmSpirv(const scene::SceneData& scene, bool rays) {
    const auto programs = prepare(scene, true).programs;
    std::atomic<size_t> next{0};
    auto work = [&] { // one program per task, its variants in order (VkRenderer drops a program without its VS)
        std::string error;
        for (size_t i; (i = next++) < programs.size();) {
            const auto& p = programs[i];
            if (spirv(p.vsGlsl.source, false, error).empty()) continue;
            spirv(p.psGlsl.source, true, error);
            spirv(originalPixelSource(p.psGlsl.source, true, false), true, error);
            if (rays) spirv(originalPixelSource(p.psGlsl.source, true, true), true, error);
            // The depth pre-pass pair (screen-space AO / RT): VkRenderer compiles both for every program.
            if (!spirv(originalPrepassVertex(p.vsGlsl.source), false, error).empty())
                spirv(originalPixelSource(p.psGlsl.source, true, false, true), true, error);
        }
    };
    // Half the cores: the render thread keeps the others.
    std::vector<std::jthread> pool(std::clamp<size_t>(std::thread::hardware_concurrency() / 2, 1, 8) - 1);
    for (auto& t : pool) t = std::jthread(work);
    work();
}

} // namespace ou::render::original
