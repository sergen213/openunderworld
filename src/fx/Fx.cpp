// See Fx.hpp and docs/formats/EFFECTS.md. tru.exe references: particle start 0x543F70 FX_StartParticleEmitter, emitter update 0x540B80 Fx_UpdateEmitters,
// particle update 0x54C300 Particle_Update, sprite draw 0x54AEC0 FX_DrawParticleSprites, effect command switch 0x547B40 FX_RunEffectCommand, birth events 0x5BA480 INSTANCE_InitModelBirthEffects -> 0x5BA000 ObjectEvents_RunMatching.
#include "fx/Fx.hpp"

#include "formats/Formats.hpp"
#include "formats/Shader.hpp"
#include "physics/Physics.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <limits>

namespace ou::fx {

bool isBubbleTexture(uint32_t id) { return (id >= 147 && id <= 149) || id == 164 || (id >= 1103 && id <= 1105); }

bool ParticleDef::bubble() const {
    bool any = false;
    auto take = [&](uint32_t t) {
        if (isBubbleTexture(t)) any = true;
        return isBubbleTexture(t) || t == 145;
    };
    if (!materials.empty()) {
        for (const auto& m : materials)
            if (!take(m.texture)) return false;
    } else if (!textures.empty()) {
        for (const uint32_t t : textures)
            if (!take(t)) return false;
    } else if (!take(texture)) {
        return false;
    }
    return any;
}

namespace {

template <class T>
T rd(std::span<const uint8_t> d, size_t off) {
    T v{};
    if (off + sizeof(T) <= d.size()) std::memcpy(&v, d.data() + off, sizeof v);
    return v;
}
glm::vec3 vec3At(std::span<const uint8_t> d, size_t off) { return {rd<float>(d, off), rd<float>(d, off + 4), rd<float>(d, off + 8)}; }

// DTP section index with this id, or -1.
int dtpIndex(const cdc::Drm& drm, uint32_t id) {
    for (size_t i = 0; i < drm.sections.size(); ++i)
        if (drm.sections[i].type == cdc::SectionType::DtpData && drm.sections[i].id == id) return int(i);
    return -1;
}

// Resource reference to a DTP at `off` of the object section (the id stays in the data), resolved in the DRM.
int objectDtp(const cdc::Drm& drm, const cdc::Section& obj, uint32_t off) {
    if (cdc::resourceRefType(obj, off) != int(cdc::SectionType::DtpData)) return -1;
    return dtpIndex(drm, rd<uint32_t>(obj.data, off));
}

float frac(int16_t percent) { return std::clamp(float(percent) / 100.0f, 0.0f, 1.0f); }
constexpr float kModelSprite = 1.5f; // half-size of a model particle's stand-in sprite, units [I]

// MaterialParams float (c100 + i / 4) that scales the refraction offset, by composite pixel ShaderLib (material +0x30 compositePS),
// from the disassembled shaders' `mad r.yz, n, c10x.s, vPos * ScreenExtents`: lib 174 (Thor's hammer) c100.x, 159 / 163
// (fireball, explosions) c101.z, 487 / 1624 (Amanda, thralls) c100.w, 21 / 167 / 228 / 483 c100.z. Others: c100.z [I].
int distortParam(uint32_t pixelLib) {
    switch (pixelLib) {
    case 174: return 0;
    case 159: case 163: return 6;
    case 487: case 1624: return 3;
    default: return 2;
    }
}

// Whether the first program of pixel ShaderLib section `lib` declares a colour input (dcl_color v#): material particle programs
// that do not (ShaderLib 286: oC0.rgb = texture (fogged), oC0.a = texture alpha x c98 MaterialOpacity) never see the particle colour.
bool readsVertexColour(const cdc::Drm& drm, uint32_t lib) {
    const auto s = std::find_if(drm.sections.begin(), drm.sections.end(),
                                [&](const cdc::Section& x) { return x.type == cdc::SectionType::ShaderLib && x.id == lib; });
    if (s == drm.sections.end()) return true;
    try {
        const auto sl = formats::d3d9::parseShaderLib(s->data);
        if (!sl.pixel || sl.entries.empty()) return true;
        for (const auto& i : formats::d3d9::parse(sl.entries.front().bytecode).instructions)
            if (i.op == formats::d3d9::Dcl && i.usage == formats::d3d9::Usage::Color && i.hasDst && i.dst.type == formats::d3d9::Reg::Input)
                return true;
        return false;
    } catch (const std::exception&) {
    }
    return true;
}

// Whether the first program of pixel ShaderLib section `lib` reads PS c133 or c135 (InstanceParams 1 / 3).
bool readsLightColours(const cdc::Drm& drm, uint32_t lib) {
    const auto s = std::find_if(drm.sections.begin(), drm.sections.end(),
                                [&](const cdc::Section& x) { return x.type == cdc::SectionType::ShaderLib && x.id == lib; });
    if (s == drm.sections.end()) return false;
    try {
        const auto sl = formats::d3d9::parseShaderLib(s->data);
        if (!sl.pixel || sl.entries.empty()) return false;
        for (const auto& i : formats::d3d9::parse(sl.entries.front().bytecode).instructions)
            for (const auto& r : i.src)
                if (r.type == formats::d3d9::Reg::Const && (r.num == 133 || r.num == 135)) return true;
    } catch (const std::exception&) {
    }
    return false;
}

// A material particle's pixel program gets the particle colour as its vertex colour unscaled, 0xFF = 1.0 [O]: 0x54A510 (the
// material sprite draw 0x54AEC0 FX_DrawParticleSprites calls for a particle with a material, +0xC0) unpacks the colour bytes / 255
// (0x52AD80) and repacks them x 255 into the D3DCOLOR (0x54A567..0x54A618); the vertex programs pass it through and the pixel
// programs read it as is (ShaderLib 652 soft fire: rgb = texture x colour, alpha = texture alpha x colour alpha x soft fade x c98;
// lib 17 likewise; the distortion libs 21 / 159 / 228 take texture alpha x colour alpha). rendercap10 bedroom, VB of D3D9 call
// 19971575: the flame keys C8C8C8 / alpha D7 reach the soft-sprite draw 19974139 as vertex colour 0xD7C8C8C8. The sprite renderer
// reads colour bytes with 0x80 = 1.0 (render::FxVertex), so a material sprite's bytes are halved, rounded; lit sprites read their
// bytes as they are (render::FxBatch::lit). Before, the prologue flames drew at twice their colour and at full alpha.
uint32_t materialSpriteColour(uint32_t rgba) {
    uint32_t out = 0;
    for (int c = 0; c < 4; ++c) out |= ((((rgba >> (8 * c)) & 0xFFu) + 1u) >> 1) << (8 * c);
    return out;
}

ParticleMaterial particleMaterial(const cdc::Drm& drm, uint32_t id) {
    ParticleMaterial pm;
    pm.id = id;
    const auto s = std::find_if(drm.sections.begin(), drm.sections.end(),
                                [&](const cdc::Section& x) { return x.type == cdc::SectionType::Material && x.id == id; });
    if (s == drm.sections.end()) return pm;
    formats::MaterialShaderLibs libs;
    const auto m = formats::decodeMaterial(*s, &libs);
    pm.additive = m.blendMode == 5;
    bool backBuffer = false, depth = false;
    for (const auto& t : m.samplers) {
        if (t.source == 1) backBuffer |= t.cls == 9, depth |= t.cls == 10; // engine-global targets (SHADERS.md)
        else if (t.source == 0 && t.category == 3) pm.normal = pm.normal ? pm.normal : t.textureId;
        else if (t.source == 0) pm.texture = pm.texture ? pm.texture : t.textureId;
    }
    const auto param = [&](size_t i) { return i < m.psParams.size() ? m.psParams[i] : 0.0f; };
    // Without a normal map the back-buffer shaders (lib 17) only blend texture x colour over the scene: a plain sprite.
    pm.distort = backBuffer && pm.normal;
    if (pm.distort) pm.distortScale = param(size_t(distortParam(libs.pixel)));
    // Soft shaders (651 fire, 657 steam, 628): the negative MaterialParams entry scales, c100.y biases by 1 - alpha.
    if (depth && !pm.distort) {
        float lo = 0;
        for (size_t i = 0; i < 4; ++i) lo = std::min(lo, param(i));
        pm.softScale = -lo, pm.softBias = param(1);
    }
    // Lit sprites: the pixel shader reads InstanceParams c133 / c135 (the emitter's light colours, ParticleDef::lights).
    // Of the install's 15 pixel shaders reading both only one is a sprite program (ShaderLib 655, smoke material 6946):
    // normal map s1 in the sprite's frame, f = sat(-n.z), s = smoothstep(sat((2f - c100.x) / (c100.y - c100.x))),
    // rgb = texture x (mix(c135, c133, s) + vertex colour) (rendercap10 bedroom, D3D9 call 1504259; BUGS OU-REN-012).
    if (!backBuffer && !depth && pm.normal && readsLightColours(drm, libs.pixel))
        pm.lit = true, pm.litLow = param(0), pm.litHigh = param(1);
    pm.vertexColour = readsVertexColour(drm, libs.pixel);
    return pm;
}

// Screen filter resource with this DTP id (records share them: parsed once per `cache`).
std::shared_ptr<const FilterResource> filterResource(const cdc::Drm& drm, uint32_t id,
                                                     std::map<uint32_t, std::shared_ptr<const FilterResource>>& cache) {
    if (const auto it = cache.find(id); it != cache.end()) return it->second;
    const int i = id ? dtpIndex(drm, id) : -1;
    auto& r = cache[id];
    if (i >= 0 && drm.sections[size_t(i)].data.size() >= 0x31C0)
        r = std::make_shared<const FilterResource>(parseFilterResource(drm.sections[size_t(i)].data));
    return r;
}

} // namespace

std::optional<FilterMaterial> filterMaterial(const cdc::Drm& drm, uint32_t id) {
    const auto s = std::find_if(drm.sections.begin(), drm.sections.end(),
                                [&](const cdc::Section& x) { return x.type == cdc::SectionType::Material && x.id == id; });
    if (s == drm.sections.end()) return std::nullopt;
    const auto m = formats::decodeMaterial(*s);
    FilterMaterial fm;
    fm.id = id;
    bool backBuffer = false;
    for (const auto& t : m.samplers) {
        if (t.source == 1) backBuffer |= t.cls == 9;
        else if (t.source == 0 && t.category == 3) fm.normal = fm.normal ? fm.normal : t.textureId;
        else if (t.source == 0) fm.texture = fm.texture ? fm.texture : t.textureId;
    }
    using K = render::ScreenOverlay::Kind;
    fm.kind = !backBuffer ? K::Texture : fm.normal ? K::Grade : K::ScanLines;
    for (size_t i = 0; i < 12 && i < m.psParams.size(); ++i) fm.params[i] = m.psParams[i];
    return fm;
}

FilterResource parseFilterResource(std::span<const uint8_t> d) {
    FilterResource f;
    auto tables = [&](FilterResource::Matrix& m, size_t off) { std::memcpy(m.data(), d.data() + off, m.size()); };
    f.colorDof = rd<uint8_t>(d, 0x130E), f.dof = rd<uint8_t>(d, 0x130C), f.matrix1 = rd<uint8_t>(d, 0x130D);
    f.blur = rd<float>(d, 0x1300), f.alpha = rd<float>(d, 0x1304), f.tint = rd<uint32_t>(d, 0x1308) & 0xFFFFFF;
    f.dofNear = rd<float>(d, 0x1310), f.dofFar = rd<float>(d, 0x1314);
    tables(f.m1, 0), tables(f.m2, 0x900);
    std::memcpy(f.dofCurve.data(), d.data() + 0x1200, 256);
    constexpr size_t c = 0x2640;
    f.finish = rd<uint8_t>(d, c + 0x909), f.finishCurves = rd<uint8_t>(d, c + 0x90A), f.finishFull = rd<uint8_t>(d, c + 0x908);
    f.finishBlur = rd<float>(d, c + 0x900), f.finishAmount = rd<float>(d, c + 0x904);
    tables(f.mf, c);
    constexpr size_t fb = 0x2F74, nz = 0x2F60;
    f.feedback = rd<uint8_t>(d, fb + 0x20);
    // +0 the previous frame's amount, +4 the scene's keep: 0x51A190 sums them into the effect's +0x14 / +0x18, 0x51A460 fills the
    // rest of the weight into +0x18 (keep 1: an untouched scene), and 0x51A390 swaps them into the drawable (+0x14 keep, +0x18
    // amount), whose draw 0x51A530 darkens the scene by 1 - keep and adds the previous frame at amount. Up to 0.71 these two were
    // read the other way round: a filter with amount 0, keep 1 (245_val_yeti's grade) replaced the frame by its half-size copy, a smear.
    f.fbAmount = rd<float>(d, fb), f.fbKeep = rd<float>(d, fb + 4), f.fbBlur = rd<float>(d, fb + 8);
    f.fbZoomX = rd<float>(d, fb + 0xC), f.fbZoomY = rd<float>(d, fb + 0x10);
    f.fbAngle = rd<float>(d, fb + 0x14), f.fbAngle2 = rd<float>(d, fb + 0x18), f.fbColour = rd<uint32_t>(d, fb + 0x1C);
    f.noise = rd<uint8_t>(d, nz + 0x10), f.noiseColour = rd<uint32_t>(d, nz);
    f.noiseAlpha = float(rd<int32_t>(d, nz + 4)), f.noiseCells = float(rd<int32_t>(d, nz + 8));
    constexpr size_t fog = 0x2FA4;
    f.fog = rd<uint8_t>(d, fog) != 0, f.fogColour = rd<uint32_t>(d, fog + 4) & 0xFFFFFF;
    f.fogNear = rd<float>(d, fog + 8), f.fogFar = rd<float>(d, fog + 0xC);
    std::memcpy(f.fogCurve.data(), d.data() + fog + 0x10, f.fogCurve.size());
    return f;
}

void FogSum::add(const FilterResource& r, float w) {
    if (!r.fog) return;
    auto sat = [](uint8_t& b, float v) { b = uint8_t(std::min(255L, long(b) + std::lround(v))); };
    weight += w, nearZ += r.fogNear * w, farZ += r.fogFar * w;
    for (int k = 0; k < 3; ++k) sat(colour[size_t(k)], float((r.fogColour >> (8 * k)) & 0xFF) * w);
    for (size_t k = 0; k < curve.size(); ++k) sat(curve[k], float(r.fogCurve[k]) * w);
}

void FogSum::add(const FogSum& o) {
    auto sat = [](uint8_t& b, uint8_t v) { b = uint8_t(std::min(255, b + v)); };
    weight += o.weight, nearZ += o.nearZ, farZ += o.farZ;
    for (size_t k = 0; k < 3; ++k) sat(colour[k], o.colour[k]);
    for (size_t k = 0; k < curve.size(); ++k) sat(curve[k], o.curve[k]);
}

render::Fog FogSum::resolve(const render::Fog& set) const {
    render::Fog f;
    const float rest = std::clamp(1.0f - weight, 0.0f, 1.0f);
    auto sat = [](uint8_t b, float v) { return uint8_t(std::min(255L, long(b) + std::lround(v))); };
    for (size_t k = 0; k < 3; ++k) f.color[k] = float(sat(colour[k], set.color[k] * 255.0f * rest)) / 255.0f;
    for (size_t k = 0; k < curve.size(); ++k) f.curve[k] = sat(curve[k], float(k) * rest);
    f.nearZ = nearZ + set.nearZ * rest;
    f.farZ = std::min(farZ + set.farZ * rest, set.farZ);
    if (f.farZ - f.nearZ < 1) f.farZ = f.nearZ + 1;
    return f;
}

std::shared_ptr<const FilterResource> loadFilterResource(const cdc::Drm& drm, uint32_t id) {
    std::map<uint32_t, std::shared_ptr<const FilterResource>> cache;
    return filterResource(drm, id, cache);
}

ParticleDef parseParticleDef(std::span<const uint8_t> d) {
    ParticleDef p;
    p.size0 = rd<float>(d, 0x00);
    p.flags4 = rd<uint8_t>(d, 0x04), p.flags5 = rd<uint8_t>(d, 0x05), p.mode = rd<int8_t>(d, 0x06);
    p.id = rd<int8_t>(d, 0x72), p.stopTicks = rd<uint8_t>(d, 0x08);
    // Flat on the world XY plane (water rings): def +0x05 flags5 & 1 -> emitter +0x24 flags_24 & 1 -> particle +0x2C flags & 4 unless
    // def +0x14C flags14C & 2 (0x540B80 Fx_UpdateEmitters spawn) or mode 2; drawn by 0x54AEC0 FX_DrawParticleSprites -> 0x549500 FX_BuildFlatSpriteQuad as a horizontal quad.
    p.flat = (p.flags5 & 1) && !(rd<uint8_t>(d, 0x14C) & 2) && p.mode != 2;
    // Square to its velocity (amanda's particle 14, the dark wisps she throws in 330_hel_thralls): def +0x05 flags5 & 2 -> emitter +0x24 |= 0x2000
    // (0x544AA9) -> particle +0x30 |= 0x400 for a mode-0/1 particle (0x540B80 spawn, 0x542ABC / 0x543209). 0x54AEC0 FX_DrawParticleSprites then
    // draws it (0x54B6F6, before the flat test) with 0x549EF0 as a world quad in the plane square to its velocity (+0x60, = +0x40 at 330's frame 796
    // [O Wine]) [O].
    p.facesVelocity = (p.flags5 & 2) && p.mode != 2;
    p.segment = rd<int16_t>(d, 0x0A), p.segment2 = rd<int16_t>(d, 0x0C);
    p.radiusMax = rd<float>(d, 0x10), p.radiusMin = rd<float>(d, 0x6C); // emitter +0x90 / +0x92 (0x5445B8)
    p.velocity = vec3At(d, 0x14), p.velocityRandom = vec3At(d, 0x20), p.accel = vec3At(d, 0x2C), p.offset = vec3At(d, 0x4C);
    p.colour0 = rd<uint32_t>(d, 0x38), p.colourLast = rd<uint32_t>(d, 0x3C);
    p.duration = rd<int16_t>(d, 0x44), p.life = std::max<uint16_t>(1, rd<uint16_t>(d, 0x46)), p.lifeVar = rd<uint8_t>(d, 0x7C);
    p.rate = rd<float>(d, 0x48);
    p.water = (rd<uint8_t>(d, 0x88) >> 5) & 3, p.relativeSizes = rd<uint8_t>(d, 0x88) & 8;
    p.sortGroupMode = (rd<uint8_t>(d, 0x89) >> 2) & 3;
    p.fadeFar = rd<uint16_t>(d, 0x5A), p.fadeNear = rd<uint16_t>(d, 0x5C);
    p.screenFadeStart = rd<float>(d, 0x60), p.screenFadeEnd = rd<float>(d, 0x64);
    p.shape = rd<uint8_t>(d, 0x68);
    p.maxDistance = rd<float>(d, 0x74), p.minDistance = rd<float>(d, 0x78);
    p.radialSegment = rd<int16_t>(d, 0x94), p.velocitySegment = rd<int16_t>(d, 0x96), p.offsetSegment = rd<int16_t>(d, 0xAA);
    p.attachSegment = rd<int16_t>(d, 0xA8);
    p.animStart = rd<int8_t>(d, 0x91), p.animRate = rd<uint8_t>(d, 0xB1);
    p.rot0 = rd<int16_t>(d, 0xF4), p.rotRange = rd<int16_t>(d, 0xF6);
    p.spin = rd<float>(d, 0xF8), p.spinRange = rd<float>(d, 0xFC);
    p.texture = rd<uint32_t>(d, 0x110);
    p.depthBias = rd<int16_t>(d, 0x15E), p.rateLength = rd<int16_t>(d, 0x164);
    p.eventModes = rd<uint16_t>(d, 0x14A); // the lists (+0x150 / +0x154) are resolved by parseFxSections
    p.birthAnim = rd<uint8_t>(d, 0x148), p.deathAnim = rd<uint8_t>(d, 0x149);
    p.atlasCols = rd<uint8_t>(d, 0x174), p.atlasRows = rd<uint8_t>(d, 0x175);
    p.atlasFrames = rd<uint8_t>(d, 0x176), p.atlasFirst = rd<uint8_t>(d, 0x177);
    // Keys (0x544078..0x5442B9): key 0 always; middle keys when their colour is set or their size is >= 0; last key.
    const auto size = [](float s) { return s >= 0 ? std::trunc(s) : -1.0f; };
    p.keys.push_back({p.colour0, std::trunc(p.size0), rd<int16_t>(d, 0x86), 0.0f, rd<uint8_t>(d, 0x11C), rd<float>(d, 0xE0)});
    for (const auto& [c, s, v, t, k] : {std::tuple{0xB8, 0xBC, 0xC0, 0xCE, 1}, std::tuple{0xC4, 0xC8, 0xCC, 0xD0, 2}})
        if (rd<uint32_t>(d, c) != 0 || rd<float>(d, s) >= 0)
            p.keys.push_back({rd<uint32_t>(d, c), size(rd<float>(d, s)), rd<int16_t>(d, v), frac(rd<int16_t>(d, t)),
                              rd<uint8_t>(d, 0x11C + k), rd<float>(d, 0xE0 + 4 * k)});
    const float last = rd<float>(d, 0x80);
    p.keys.push_back({p.colourLast, size(last), last >= 0 ? rd<int16_t>(d, 0x84) : rd<int16_t>(d, 0x86), 1.0f,
                      rd<uint8_t>(d, 0x11F), rd<float>(d, 0xEC)});
    for (size_t k = 1; k < p.keys.size(); ++k) p.keys[k].time = std::max(p.keys[k].time, p.keys[k - 1].time);
    // Middle colour 0 = interpolated between its neighbours (0x5441F6 loop over emitter +0x148 colourKeys keys, 0x548D40 Color_LerpRGBA).
    for (size_t k = 1; k + 1 < p.keys.size(); ++k)
        if (!p.keys[k].rgba) {
            const auto& a = p.keys[k - 1];
            size_t n = k + 1;
            while (n + 1 < p.keys.size() && !p.keys[n].rgba) ++n;
            const auto& b = p.keys[n];
            const float f = b.time > a.time ? (p.keys[k].time - a.time) / (b.time - a.time) : 0.0f;
            uint32_t out = 0;
            for (int c = 0; c < 32; c += 8)
                out |= uint32_t(std::lround(float((a.rgba >> c) & 0xFF) * (1 - f) + float((b.rgba >> c) & 0xFF) * f)) << c;
            p.keys[k].rgba = out;
        }
    return p;
}

// Records until 0xFFFF, `header` + (info >> 12) * 4 bytes each, from `o`: object / animation lists have 8-byte headers (event byte at +4,
// command at +8); cinstream lists 12-byte ones (u32 target intro uid at +4, u16 uber index at +8, event byte at +10, command at +12; tru.exe
// 0x5BBFD0 AnimEvent_RunEffectRecords), whose targets go to `targets`.
// Sound records (AUDIO.md §9.7): info & 3 == 0 command {u8 kind, u8 flags, i16 segment, Plex* (kind 0) | u8 ... u32 DTP
// at +8 (kind 1)}; == 3 {i16, u8 weight[3], volumes, u32 DTP[3] at +0xC}.
static std::vector<Event> parseEvents(const cdc::Drm& drm, size_t section, size_t o, size_t header = 8,
                                      std::vector<int32_t>* targets = nullptr) {
    const auto d = std::span<const uint8_t>(drm.sections[section].data);
    std::unordered_map<uint32_t, cdc::Pointer> ptrs;
    bool havePtrs = false;
    std::vector<Event> out;
    while (o + 2 <= d.size()) {
        const auto info = rd<uint16_t>(d, o);
        if (info == 0xFFFF) break;
        const size_t size = header + size_t(info >> 12) * 4;
        const size_t c = o + header;
        Event e{info, rd<uint16_t>(d, o + 2), rd<uint8_t>(d, header == 12 ? o + 10 : o + 4),
                {rd<uint16_t>(d, c), rd<uint16_t>(d, c + 2), rd<uint16_t>(d, c + 4), rd<uint16_t>(d, c + 6)}};
        if (targets) targets->push_back(rd<int32_t>(d, o + 4));
        if ((info & 3) == 0 && size >= 16 && o + size <= d.size()) {
            const uint8_t kind = d[c];
            if (kind == 0) {
                if (!havePtrs) ptrs = cdc::sectionPointers(drm, uint32_t(section)), havePtrs = true;
                if (const auto it = ptrs.find(uint32_t(c + 4)); it != ptrs.end())
                    e.sound = {0, bool(d[c + 1] & 1), rd<int16_t>(d, c + 2), it->second};
            } else if (kind == 1 && size >= 20) {
                e.sound = {1, false, int16_t(int8_t(d[c + 1])), {~0u, 0}, {rd<uint32_t>(d, c + 8)}};
                e.sound.volume = d[c + 6] / 127.0f, e.sound.volumeVar = d[c + 7] / 127.0f;
                if (size >= 8 + 0x1C) // 0x5B99C0 AnimEvent_PlaySound: semitones and delay, each ± variance
                    e.sound.semitones = rd<float>(d, c + 0xC), e.sound.semitonesVar = rd<float>(d, c + 0x10),
                    e.sound.delay = rd<float>(d, c + 0x14), e.sound.delayVar = rd<float>(d, c + 0x18);
            }
        } else if ((info & 3) == 3 && size >= 8 + 0x18 && o + size <= d.size()) {
            e.sound = {3, false, 0, {~0u, 0}, {rd<uint32_t>(d, c + 0xC), rd<uint32_t>(d, c + 0x10), rd<uint32_t>(d, c + 0x14)},
                       {d[c + 2], d[c + 3], d[c + 4]}};
        }
        if ((info & 3) == 1 && e.cmd.type == 0xD && size >= 24 && o + size <= d.size()) { // padshock {name, rate, scale}
            if (!havePtrs) ptrs = cdc::sectionPointers(drm, uint32_t(section)), havePtrs = true;
            if (const auto it = ptrs.find(uint32_t(c + 4)); it != ptrs.end() && it->second.section < drm.sections.size())
                for (size_t k = it->second.offset, n = drm.sections[it->second.section].data.size(); k < n && drm.sections[it->second.section].data[k]; ++k)
                    e.cmd.padshock += char(drm.sections[it->second.section].data[k]);
            e.cmd.rate = rd<float>(d, c + 8), e.cmd.scale = rd<float>(d, c + 12);
        }
        out.push_back(e);
        o += size;
    }
    return out;
}

StreamEvents parseStreamEvents(const cdc::Drm& cinstream) {
    StreamEvents s;
    if (!cinstream.sections.empty()) s.events = parseEvents(cinstream, 0, 0, 12, &s.targets);
    return s;
}

// Event list `ev`, GenericFXObject `gen` and ObjectBase `base` (section indices, -1 = none) of `drm`.
static ObjectFx parseFxSections(const cdc::Drm& drm, int ev, int gen, int base, std::vector<std::string>* warnings) {
    ObjectFx fx;
    if (ev >= 0) fx.events = parseEvents(drm, size_t(ev), 0);
    if (base >= 0) { // animation list: {i16 anim, i16, u32 event-list DTP id, char* name}
        const auto& s = drm.sections[size_t(base)];
        const auto ptrs = cdc::sectionPointers(drm, uint32_t(base));
        const uint32_t n = rd<uint32_t>(s.data, 0x54);
        if (const auto list = ptrs.find(0x58); list != ptrs.end() && list->second.section == uint32_t(base) && n < 4096)
            for (uint32_t i = 0; i < n; ++i) {
                const uint32_t e = list->second.offset + 12 * i;
                const auto name = ptrs.find(e + 8);
                if (name == ptrs.end() || name->second.section != uint32_t(base)) continue;
                std::string nm;
                for (size_t k = name->second.offset; k < s.data.size() && s.data[k]; ++k) nm += char(s.data[k]);
                fx.animNames.resize(n), fx.animNames[i] = nm;
                const int list19 = dtpIndex(drm, rd<uint32_t>(s.data, e + 4));
                if (list19 < 0) continue;
                auto events = parseEvents(drm, size_t(list19), 4); // u32 header
                if (std::any_of(events.begin(), events.end(), [](const Event& x) { return x.effect() || x.isSound() || x.slotSound(); }))
                    fx.clips.emplace(std::move(nm), std::move(events));
            }
        const uint32_t slots = rd<uint32_t>(s.data, 0xA8); // SoundComponent slots {Plex*, i16 segment, i16} (0x58D6A0, 0x593D50 SoundComponent::Command)
        if (const auto arr = ptrs.find(0xAC); arr != ptrs.end() && slots < 256)
            for (uint32_t i = 0; i < slots; ++i) {
                const auto& as = drm.sections[arr->second.section];
                const uint32_t at = arr->second.offset + 8 * i;
                if (at + 8 > as.data.size()) break;
                const auto aptrs = arr->second.section == uint32_t(base) ? ptrs : cdc::sectionPointers(drm, arr->second.section);
                const auto p = aptrs.find(at);
                fx.soundSlots.push_back({p == aptrs.end() ? cdc::Pointer{~0u, 0} : p->second, rd<int16_t>(as.data, at + 4)});
            }
    }
    if (gen >= 0) {
        const auto& s = drm.sections[size_t(gen)];
        const auto ptrs = cdc::sectionPointers(drm, uint32_t(gen));
        const uint32_t n = rd<uint32_t>(s.data, 0x0C);
        if (const auto it = ptrs.find(0x10); n && it != ptrs.end()) {
            const auto& arr = drm.sections[it->second.section];
            const auto aptrs = it->second.section == uint32_t(gen) ? ptrs : cdc::sectionPointers(drm, it->second.section);
            for (uint32_t k = 0; k < n && n < 4096; ++k) {
                const size_t off = it->second.offset + kParticleDefSize * k;
                if (off + kParticleDefSize > arr.data.size()) {
                    if (warnings) warnings->push_back("particle definition " + std::to_string(k) + " past the end of its section");
                    break;
                }
                auto def = parseParticleDef(arr.data.subspan(off, kParticleDefSize));
                if (const auto t = aptrs.find(uint32_t(off + 0x114)); t != aptrs.end()) {
                    const auto td = drm.sections[t->second.section].data;
                    const auto cnt = rd<uint32_t>(td, t->second.offset);
                    for (uint32_t i = 0; i < cnt && i < 256; ++i) def.textures.push_back(rd<uint32_t>(td, t->second.offset + 4 + 4 * i));
                }
                // Materials: +0x168 one, else +0x16C materialList {u32 n, material ids[n]} picked per frame like a texture list.
                if (cdc::resourceRefType(arr, uint32_t(off + 0x168)) == int(cdc::SectionType::Material))
                    def.materials.push_back(particleMaterial(drm, rd<uint32_t>(arr.data, off + 0x168)));
                else if (const auto t = aptrs.find(uint32_t(off + 0x16C)); t != aptrs.end()) {
                    const auto td = drm.sections[t->second.section].data;
                    for (uint32_t i = 0, cnt = rd<uint32_t>(td, t->second.offset); i < cnt && i < 256; ++i)
                        def.materials.push_back(particleMaterial(drm, rd<uint32_t>(td, t->second.offset + 4 + 4 * i)));
                }
                // Light record (+0x170 lights): 0x53E320 FxEmitter_UpdateLightParams copies each light's rgba bytes / 255 into the emitter's InstanceParams.
                if (const auto t = aptrs.find(uint32_t(off + 0x170)); t != aptrs.end()) {
                    const auto td = drm.sections[t->second.section].data;
                    for (int l = 0; l < 2; ++l)
                        for (int c = 0; c < 3; ++c) def.lights[l][c] = float(rd<uint8_t>(td, t->second.offset + 0x18 * l + c)) / 255.0f;
                }
                // Particle event lists (+0x150 birth / +0x154 death, u16 event-list DTP ids: {u32 GenericFXObject id, records}); the
                // exe runs them on this object's effects [I: every list seen names its own object, fx_fire 6702].
                for (const auto& [at, list] : {std::pair{0x150u, &def.birthEvents}, std::pair{0x154u, &def.deathEvents}})
                    if (const uint16_t id = rd<uint16_t>(arr.data, off + at); id) {
                        if (const int s = dtpIndex(drm, id); s >= 0) *list = parseEvents(drm, size_t(s), 4);
                        else if (warnings) warnings->push_back("particle definition " + std::to_string(k) + ": event list " + std::to_string(id) + " not in the DRM");
                    }
                fx.particles.push_back(std::move(def));
            }
        }
        // Records `size` bytes each of the array the pointer at +ptrOff names (count at +countOff): f(record, the
        // array section's pointers, record offset).
        auto records = [&](uint32_t countOff, uint32_t ptrOff, size_t size, auto&& f) {
            const uint32_t n = rd<uint32_t>(s.data, countOff);
            const auto it = ptrs.find(ptrOff);
            if (!n || n >= 4096 || it == ptrs.end()) return;
            const auto& arr = drm.sections[it->second.section];
            const auto aptrs = it->second.section == uint32_t(gen) ? ptrs : cdc::sectionPointers(drm, it->second.section);
            for (uint32_t k = 0; k < n && it->second.offset + size * (k + 1) <= arr.data.size(); ++k)
                f(arr.data.subspan(it->second.offset + size * k, size), aptrs, uint32_t(it->second.offset + size * k));
        };
        auto list = [&](const std::unordered_map<uint32_t, cdc::Pointer>& p, uint32_t at) { // {u32 n, u32[n]} at a pointer
            std::vector<uint32_t> out;
            if (const auto t = p.find(at); t != p.end()) {
                const auto td = drm.sections[t->second.section].data;
                for (uint32_t i = 0, cnt = rd<uint32_t>(td, t->second.offset); i < cnt && i < 256; ++i)
                    out.push_back(rd<uint32_t>(td, t->second.offset + 4 + 4 * i));
            }
            return out;
        };
        records(0x1C, 0x20, 0x58, [&](std::span<const uint8_t> r, const auto& p, uint32_t at) {
            GlowDef g;
            g.flags = rd<uint8_t>(r, 0), g.kind = rd<int8_t>(r, 1);
            g.segment = rd<int16_t>(r, 2), g.segment2 = rd<int16_t>(r, 4);
            g.colours = list(p, at + 8);
            g.id = rd<uint8_t>(r, 0x0C), g.lifeVar = rd<uint8_t>(r, 0x0F);
            g.period = std::max<int16_t>(1, rd<int16_t>(r, 0x10));
            g.facing = float(rd<int16_t>(r, 0x12)) / 180.0f;
            g.width = rd<uint16_t>(r, 0x14), g.height = rd<uint16_t>(r, 0x16);
            g.endWidth = rd<int16_t>(r, 0x18), g.endHeight = rd<int16_t>(r, 0x1A);
            g.life = rd<int32_t>(r, 0x1C);
            g.fadeIn = rd<uint16_t>(r, 0x20), g.fadeOut = rd<uint16_t>(r, 0x22);
            g.depthBias = rd<int16_t>(r, 0x24);
            g.facingMode = int8_t(uint8_t(rd<uint8_t>(r, 0x26) << 4)) >> 4;
            g.axisSegment = rd<int16_t>(r, 0x28), g.axisSegment2 = rd<int16_t>(r, 0x2A);
            g.rot0 = rd<float>(r, 0x2C), g.rotRange = rd<float>(r, 0x30), g.spin = rd<float>(r, 0x34), g.spinRange = rd<float>(r, 0x38);
            g.texRate = rd<uint8_t>(r, 0x3C), g.condition = rd<uint8_t>(r, 0x3D);
            g.texture = rd<uint32_t>(r, 0x40);
            g.textures = list(p, at + 0x44);
            g.offset = {float(rd<int16_t>(r, 0x48)), float(rd<int16_t>(r, 0x4A)), float(rd<int16_t>(r, 0x4C))};
            g.fadeFar = rd<uint16_t>(r, 0x4E), g.fadeNear = rd<uint16_t>(r, 0x50);
            fx.glows.push_back(std::move(g));
        });
        records(0x3C, 0x40, 0x24, [&](std::span<const uint8_t> r, const auto&, uint32_t) {
            LightDef l;
            l.kind = rd<uint8_t>(r, 0), l.life = rd<int16_t>(r, 2), l.segment = rd<int16_t>(r, 6);
            for (int c = 0; c < 3; ++c)
                l.colour[c] = rd<uint8_t>(r, 0x0A + c) / 255.0f, l.colour2[c] = rd<uint8_t>(r, 0x0E + c) / 255.0f;
            l.birth = rd<uint8_t>(r, 0x11) & 1;
            l.radius = rd<uint16_t>(r, 0x12), l.radius2 = rd<uint16_t>(r, 0x14);
            l.duration = rd<int16_t>(r, 0x16), l.fadeIn = rd<int16_t>(r, 0x18), l.fadeOut = rd<int16_t>(r, 0x1A);
            if (const uint32_t id = rd<uint32_t>(r, 0x20); id) // plain DTP id (formats::objectLights)
                if (const int i = dtpIndex(drm, id); i >= 0) l.dtp = formats::lightFromDtp(drm, uint32_t(i));
            fx.lights.push_back(std::move(l));
        });
        std::map<uint32_t, std::shared_ptr<const FilterResource>> resources;
        records(0x34, 0x38, 0x28, [&](std::span<const uint8_t> r, const auto&, uint32_t) {
            FilterDef f;
            f.birth = rd<uint8_t>(r, 1) & 1, f.fadeIn = rd<int16_t>(r, 2), f.rgba = rd<uint32_t>(r, 4);
            f.id = rd<uint8_t>(r, 9), f.fadeOut = rd<int16_t>(r, 0x0A), f.hold = rd<int16_t>(r, 0x0C);
            f.intensity = float(rd<int16_t>(r, 0x0E)) / 128.0f, f.radius = rd<uint16_t>(r, 0x10);
            f.playerMix = float(rd<int16_t>(r, 0x12)) / 4096.0f, f.screen = rd<float>(r, 0x18), f.other = rd<uint32_t>(r, 0x1C);
            f.resource = filterResource(drm, rd<uint32_t>(r, 0x14), resources); // plain DTP id
            if (f.other)
                if (auto m = filterMaterial(drm, f.other)) f.material = std::make_shared<const FilterMaterial>(*m);
            fx.filters.push_back(std::move(f));
        });
        records(0x14, 0x18, 0x2C, [&](std::span<const uint8_t> r, const auto&, uint32_t) {
            RibbonDef b;
            b.id = rd<uint8_t>(r, 0);
            b.birth = rd<uint8_t>(r, 1) & 1, b.alphaBlend = (rd<uint8_t>(r, 1) >> 6) == 1;
            if (const uint32_t mat = rd<uint32_t>(r, 4)) // material id (face +0xC0)
                if (std::any_of(drm.sections.begin(), drm.sections.end(),
                                [&](const cdc::Section& x) { return x.type == cdc::SectionType::Material && x.id == mat; }))
                    b.material = particleMaterial(drm, mat);
            b.segment = rd<int16_t>(r, 8), b.segment2 = rd<int16_t>(r, 0x0A), b.kind = rd<uint8_t>(r, 0x0C);
            b.life = rd<int16_t>(r, 0x0E), b.faceLife = std::max<int16_t>(1, rd<int16_t>(r, 0x10));
            b.startFade = std::clamp(float(rd<int16_t>(r, 0x12)) * 2.0f / 8192.0f, 0.0f, 1.0f);
            b.rgba = rd<uint32_t>(r, 0x14), b.rgba2 = rd<uint32_t>(r, 0x18), b.texture = rd<uint32_t>(r, 0x20);
            b.fadeIn = rd<uint8_t>(r, 0x25), b.fadeOut = rd<uint8_t>(r, 0x26);
            fx.ribbons.push_back(std::move(b));
        });
        records(0x24, 0x28, 0xB8, [&](std::span<const uint8_t> r, const auto& aptrs, uint32_t off) {
            LightningDef l;
            auto v3 = [&](size_t o) { return glm::vec3(rd<int16_t>(r, o), rd<int16_t>(r, o + 2), rd<int16_t>(r, o + 4)); };
            l.id = rd<uint8_t>(r, 0x4D), l.kind = rd<uint8_t>(r, 0), l.life = rd<int16_t>(r, 2);
            l.birth = rd<uint8_t>(r, 0x4C) & 1, l.alphaBlend = (rd<uint8_t>(r, 0x4C) & 0xC0) == 0x40;
            l.offset = v3(0x10), l.segment = rd<int16_t>(r, 0x16), l.offset2 = v3(0x18), l.segment2 = rd<int16_t>(r, 0x20);
            l.segments = std::max(1, int(rd<uint8_t>(r, 0x22)));
            // 0x5374D2 -> 0x5317E7..0x531882: the start/end texture lists each reserve one step.
            const int repeat = rd<int8_t>(r, 0x4E);
            const int caps = aptrs.contains(off + 0x90) + aptrs.contains(off + 0x94);
            const float span = float(std::max(1, std::abs(repeat) - caps));
            l.vStep = repeat < 0 ? 1.0f / span : span;
            l.width = rd<int16_t>(r, 0x24), l.width2 = rd<int16_t>(r, 0x52), l.glow = rd<int16_t>(r, 0x26), l.glow2 = rd<int16_t>(r, 0x54);
            l.wave = rd<int16_t>(r, 0x28), l.jag = rd<int16_t>(r, 0x2A);
            l.core = rd<uint32_t>(r, 0x2C), l.core2 = rd<uint32_t>(r, 0x30), l.outer = rd<uint32_t>(r, 0x34), l.outer2 = rd<uint32_t>(r, 0x38);
            l.fadeIn = rd<int16_t>(r, 0x56), l.fadeOut = rd<int16_t>(r, 0x58);
            l.texture = rd<uint32_t>(r, 0x64), l.texture2 = rd<uint32_t>(r, 0x68);
            l.spread = rd<uint16_t>(r, 0x6C), l.spread2 = rd<uint16_t>(r, 0x6E);
            l.speed = rd<int16_t>(r, 0xA8), l.length = rd<int16_t>(r, 0xAA);
            l.endTargetMode = rd<int8_t>(r, 0x5C), l.endTargetUid = rd<uint16_t>(r, 0x5A);
            fx.bolts.push_back(std::move(l));
        });
        records(0x44, 0x48, 0x0C, [&](std::span<const uint8_t> r, const auto&, uint32_t) {
            fx.fades.push_back({float(rd<int16_t>(r, 0)) / 4096.0f, float(rd<int16_t>(r, 2)) / 4096.0f, rd<int16_t>(r, 4),
                                rd<int16_t>(r, 6), rd<uint8_t>(r, 0x0B)});
        });
        if (const auto it = ptrs.find(0x08); it != ptrs.end()) { // effect map: u16 n at +4, {u8 id, i8 class, u8 index, pad}
            const auto md = drm.sections[it->second.section].data;
            for (uint32_t k = 0, n = rd<uint16_t>(s.data, 4); k < n && k < 256; ++k)
                fx.effectMap.push_back({rd<uint8_t>(md, it->second.offset + 4 * k), rd<int8_t>(md, it->second.offset + 4 * k + 1),
                                        rd<uint8_t>(md, it->second.offset + 4 * k + 2)});
        }
    }
    if (base >= 0) try { // segments / HInfo markers of the object's model (unit FX point sets bring their own)
        auto phys = physics::loadObjectPhysics(drm);
        fx.segments = std::move(phys.segments);
        // 0x46DACC..0x46DB9A: after the current model, search the other HInfo lists by id. Uber clips
        // share one FX object; sa_uo_light_beams has its mirror and crystal markers on models 1..4.
        // Keep the primary model's entries on collision and apply the playing section's pose in frame().
        const uint32_t count = phys.physClass == 79 && !fx.clips.empty() ? rd<uint16_t>(drm.sections[size_t(base)].data, 0xA0) : 1;
        for (uint32_t model = 0; model < count; ++model) {
            if (model) phys = physics::loadObjectPhysics(drm, model);
            for (const auto& m : phys.hmarkers) {
                glm::mat4 r = glm::translate(glm::mat4(1), m.pos);
                r = glm::rotate(r, m.rot.x, {1, 0, 0}), r = glm::rotate(r, m.rot.y, {0, 1, 0}), r = glm::rotate(r, m.rot.z, {0, 0, 1});
                fx.markers.emplace(m.id, ObjectFx::Marker{m.segment, r});
            }
        }
    } catch (const std::exception& e) {
        if (warnings) warnings->push_back(std::string("effect segments: ") + e.what());
    }
    return fx;
}

std::optional<ObjectFx> parseObjectFx(const cdc::Drm& drm, std::vector<std::string>* warnings) {
    const auto obj = std::find_if(drm.sections.begin(), drm.sections.end(), [](const auto& s) { return s.type == cdc::SectionType::Object; });
    if (obj == drm.sections.end() || obj->data.size() < 12) return std::nullopt;
    const int ev = objectDtp(drm, *obj, 4), gen = objectDtp(drm, *obj, 8), base = objectDtp(drm, *obj, 0);
    auto fx = parseFxSections(drm, ev, gen, base, warnings);
    if (ev < 0 && gen < 0 && fx.clips.empty()) return std::nullopt;
    return fx;
}

std::vector<PointSet> parsePointSets(const cdc::Drm& unit, std::vector<std::string>* warnings) {
    std::vector<PointSet> out;
    if (unit.sections.empty()) return out;
    const auto level = cdc::sectionPointers(unit, 0);
    const auto ud = level.find(0x74); // Level+0x74 unitData -> unit data (LEVELS.md)
    if (ud == level.end()) return out;
    const auto& us = unit.sections[ud->second.section];
    const auto uptrs = cdc::sectionPointers(unit, ud->second.section);
    const uint32_t n = rd<uint32_t>(us.data, ud->second.offset + 0x120);
    const auto arr = uptrs.find(ud->second.offset + 0x124);
    if (!n || n >= 65536 || arr == uptrs.end()) return out;
    const auto& as = unit.sections[arr->second.section];
    const auto aptrs = arr->second.section == ud->second.section ? uptrs : cdc::sectionPointers(unit, arr->second.section);
    std::map<uint32_t, std::shared_ptr<const ObjectFx>> byGfx; // GenericFXObject DTP id -> parsed once
    for (uint32_t k = 0; k < n; ++k) {
        const uint32_t r = arr->second.offset + 0x70 * k;
        if (r + 0x70 > as.data.size()) break;
        const int list = dtpIndex(unit, rd<uint32_t>(as.data, r + 0x58));
        if (list < 0) continue;
        const auto ld = unit.sections[size_t(list)].data;
        const uint32_t gfxId = rd<uint32_t>(ld, 0);
        auto& fx = byGfx[gfxId];
        if (!fx) {
            const int gen = dtpIndex(unit, gfxId);
            if (gen < 0) {
                if (warnings) warnings->push_back("FX point set list " + std::to_string(unit.sections[size_t(list)].id) +
                                                  ": GenericFXObject " + std::to_string(gfxId) + " not in the unit");
                continue;
            }
            fx = std::make_shared<const ObjectFx>(parseFxSections(unit, -1, gen, -1, warnings));
        }
        PointSet ps;
        ps.id = rd<int32_t>(as.data, r + 0x44);
        if (const auto nm = aptrs.find(r + 0x40); nm != aptrs.end())
            for (size_t i = nm->second.offset; i < unit.sections[nm->second.section].data.size() && unit.sections[nm->second.section].data[i]; ++i)
                ps.name += char(unit.sections[nm->second.section].data[i]);
        ps.fx = fx;
        ps.events = parseEvents(unit, size_t(list), 4);
        ps.distance = rd<float>(as.data, r + 0x5C);
        glm::mat4 m;
        std::memcpy(&m[0][0], as.data.data() + r, sizeof m); // D3D row-major = column-major memory (LEVELS.md IMFs)
        ps.segments.push_back(m);
        if (const auto pts = aptrs.find(r + 0x64); pts != aptrs.end()) {
            const auto pd = unit.sections[pts->second.section].data;
            for (uint32_t i = 0, cnt = rd<uint32_t>(as.data, r + 0x60); i < cnt && i < 64; ++i) {
                if (pts->second.offset + 0x50 * (i + 1) > pd.size()) break;
                std::memcpy(&m[0][0], pd.data() + pts->second.offset + 0x50 * i, sizeof m);
                // Some points store translation w = 0 (l3_bedroom_hall 50089 / 50099): 0x53F200 FX_StartPointSetInstance adds the unit offset
                // to +0x30..+0x38 as is, so w must not cancel the `world` translation (OU-REN-016: those flames burnt 449 units off).
                m[3][3] = 1;
                ps.segments.push_back(m);
            }
        }
        if (ps.segments.size() > 1) { // the exe's set instance sits at the mean of the points (0x53F430 FX_StartPointSets -> record +0x30 center)
            glm::vec3 c(0);
            for (size_t i = 1; i < ps.segments.size(); ++i) c += glm::vec3(ps.segments[i][3]);
            ps.segments[0][3] = glm::vec4(c / float(ps.segments.size() - 1), 1);
        }
        out.push_back(std::move(ps));
    }
    return out;
}

std::optional<PointSet> parseEffectList(const cdc::Drm& unit, uint32_t listId, std::vector<std::string>* warnings) {
    const int list = listId ? dtpIndex(unit, listId) : -1;
    if (list < 0 || unit.sections[size_t(list)].data.size() < 4) return std::nullopt;
    const int gen = dtpIndex(unit, rd<uint32_t>(unit.sections[size_t(list)].data, 0));
    if (gen < 0) return std::nullopt;
    PointSet ps;
    ps.id = int32_t(listId);
    ps.fx = std::make_shared<const ObjectFx>(parseFxSections(unit, -1, gen, -1, warnings));
    ps.events = parseEvents(unit, size_t(list), 4);
    return ps;
}

glm::mat4 ObjectFx::frame(int16_t s, std::span<const glm::mat4> bones) const {
    auto seg = [&](int i) {
        if (i >= 0 && size_t(i) < bones.size()) return bones[size_t(i)];
        return i >= 0 && size_t(i) < segments.size() ? segments[size_t(i)] : glm::mat4(1);
    };
    if (s >= 0) return seg(s);
    const auto it = markers.find(-s);
    return it != markers.end() ? seg(it->second.segment) * it->second.local : glm::mat4(1); // -125 (0x538570 FX_BuildMarker125Matrix_guess), ids >= 100: root [U]
}

std::vector<uint32_t> ObjectFx::textureIds() const {
    std::vector<uint32_t> out;
    for (const auto& p : particles) {
        if (p.model()) continue;
        if (!p.materials.empty()) {
            for (const auto& m : p.materials)
                for (const uint32_t id : {m.texture, m.normal}) if (id) out.push_back(id);
        } else if (!p.textures.empty()) out.insert(out.end(), p.textures.begin(), p.textures.end());
        else if (p.texture) out.push_back(p.texture);
    }
    for (const auto& g : glows) {
        out.insert(out.end(), g.textures.begin(), g.textures.end());
        if (g.texture) out.push_back(g.texture);
    }
    for (const auto& r : ribbons) {
        if (r.material) for (const uint32_t id : {r.material->texture, r.material->normal}) if (id) out.push_back(id);
        if (r.texture) out.push_back(r.texture);
    }
    for (const auto& b : bolts)
        for (const uint32_t id : {b.texture, b.texture2}) if (id) out.push_back(id);
    for (const auto& f : filters)
        if (f.material)
            for (const uint32_t id : {f.material->texture, f.material->normal}) if (id) out.push_back(id);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

bool ObjectFx::usesGlowTexture() const {
    return std::any_of(glows.begin(), glows.end(), [](const GlowDef& g) { return !g.texture && g.textures.empty(); }) ||
           std::any_of(ribbons.begin(), ribbons.end(), [](const RibbonDef& r) { return !r.texture && !r.material; }) ||
           std::any_of(bolts.begin(), bolts.end(), [](const LightningDef& b) { return !b.texture || !b.texture2; });
}

Blend blendFor(uint8_t keyBlend) {
    switch (keyBlend & 7) {
    case 1: return Blend::Alpha;    // mode 4
    case 3: return Blend::Alpha;    // mode 0 (opaque) [I] drawn as alpha
    case 4: return Blend::Subtract; // mode 6
    case 5: return Blend::Multiply; // mode 7
    default: return Blend::Additive; // mode 5
    }
}

uint32_t System::rand15() {
    seed_ = seed_ * 0x41C64E6Du + 0x3039u;
    return (seed_ >> 16) & 0x7FFF;
}

bool System::start(std::shared_ptr<const ObjectFx> fx, int def, const glm::mat4& world, int32_t owner, int16_t segment,
                   int16_t segment2, std::span<const glm::mat4> bones) {
    if (!fx || def < 0 || size_t(def) >= fx->particles.size()) return false;
    const auto& d = fx->particles[size_t(def)];
    Emitter e;
    e.fx = fx, e.def = &d, e.owner = owner;
    e.segment = segment ? segment : d.segment, e.segment2 = segment2 ? segment2 : d.segment2;
    place(e, world, bones);
    e.burst = d.duration == 0;
    // Emitter +0x12 = def +0x44 as is, counted down by the elapsed 60 Hz ticks (0x538640 Fx_UpdatePrimLifetime, DAT_00ADB690, the same count that
    // ages particles, whose +0x34 life is 2 x def frames): ticks, not 30 Hz frames [O; Wine: <= 24 sparks per fx_fire spark emitter, 10 x 5 / 2 = 25].
    e.ticksLeft = d.duration < 0 ? -1 : d.duration;
    // Draw-sort group (0x543F70 FX_StartParticleEmitter, emitter +0x54): a new one (0x8A37F0++, 0 skipped) per emitter, one per owner
    // instance (first emitter allocates it into instance +0x1C8), or 0. Mode 1 on an owner that already has one leaves +0x54 stale in
    // tru.exe (pool slot not cleared by 0x543DD0); taken as the owner's group [I]. Mode 3 assigns nothing: 0 [I].
    auto newGroup = [&] { const uint16_t g = nextSortGroup_++; if (!nextSortGroup_) nextSortGroup_ = 1; return g; };
    if (d.sortGroupMode == 0) e.sortGroup = newGroup();
    else if (d.sortGroupMode == 1) {
        auto [it, fresh] = ownerSortGroup_.try_emplace(owner, uint16_t(0));
        if (fresh) it->second = newGroup();
        e.sortGroup = it->second;
    }
    e.fx = std::move(fx);
    emitters_.push_back(std::move(e));
    return true;
}

// Emitter position from its segments in `world` / `bones`. 0x540B80 Fx_UpdateEmitters re-reads them every frame from the instance's
// current matrices (instance +0x90 segmentMatrices + 0x40 segment; HInfo markers 0x46DF20 HInfo_GetMarkerMatrix), so an emitter follows a moving owner (the
// drips swim_climbout starts on Lara's head); -126 (the emitter's own matrix, 0x43B760 Matrix_SetTranslation) stays where it started.
void System::place(Emitter& e, const glm::mat4& world, std::span<const glm::mat4> bones) const {
    const ParticleDef& d = *e.def;
    auto at = [&](int16_t s) { return segmentFrame(*e.fx, s, world, bones); };
    const int16_t s1 = e.segment, s2 = e.segment2;
    e.origin = at(s1)[3], e.origin2 = d.shape == 7 && s2 != kNoSegment ? glm::vec3(at(s2)[3]) : e.origin;
    if (d.velocitySegment != kNoSegment) e.velocityFrame = glm::mat3(at(d.velocitySegment));
    if (d.offsetSegment != kNoSegment) e.offsetFrame = glm::mat3(at(d.offsetSegment));
    if (d.attachSegment != kNoSegment) e.attachFrame = at(d.attachSegment);
    // 0x543F70 FX_StartParticleEmitter -> 0x5386F0 FX_EmitterLineRateScale: def +0x164 lineLength scales the rate by the distance between the emitter's two segments (the second
    // = the first when none: no emission) over +0x164, i.e. +0x164 units of line per authored rate.
    if (d.rateLength) e.rateScale = glm::length(glm::vec3(at(s2 == kNoSegment ? s1 : s2)[3]) - glm::vec3(at(s1)[3])) / float(d.rateLength);
}

glm::mat4 System::segmentFrame(const ObjectFx& fx, int16_t s, const glm::mat4& world, std::span<const glm::mat4> bones) const {
    if (s == -100 && target_) return glm::translate(glm::mat4(1), *target_); // 0x46DA20 Instance_GetHInfoMarkerMatrix runtime marker list [I: the shot]
    return world * fx.frame(s, bones);
}

void System::track(int32_t owner, const glm::mat4& world, std::span<const glm::mat4> bones) {
    auto& p = poses_[owner];
    p.world = world, p.bones.assign(bones.begin(), bones.end());
}

bool System::startRibbon(const std::shared_ptr<const ObjectFx>& fx, int def, int32_t owner, int16_t s1, int16_t s2) {
    const RibbonDef& d = fx->ribbons[size_t(def)];
    if (d.kind == 1 || !d.faceLife) return false; // 0x545570 FX_CreateRibbon: chains [U, unused]; no face life: nothing
    Ribbon r;
    r.fx = fx, r.def = &d, r.owner = owner;
    r.segment = s1 || s2 ? s1 : d.segment, r.segment2 = s1 || s2 ? s2 : d.segment2;
    r.left = d.life < 0 ? -1 : 2 * std::max<int16_t>(1, d.life);
    ribbons_.push_back(std::move(r));
    return true;
}

// A bolt end's instance without effects of its own (System::BoltEndInstance::fx null): its posed segments; its markers are not known (the root).
const ObjectFx kNoEffects{};

bool System::startBolt(const std::shared_ptr<const ObjectFx>& fx, int def, const glm::mat4& world, int32_t owner,
                       int16_t s1, int16_t s2, std::span<const glm::mat4> bones) {
    const LightningDef& d = fx->bolts[size_t(def)];
    if (!d.life) return false; // 0x537230 FX_StartLightning: +2 == 0 starts nothing
    Bolt b;
    b.fx = fx, b.def = &d, b.owner = owner, b.id = nextId_++;
    b.segment = s1 ? s1 : d.segment, b.segment2 = s2 ? s2 : d.segment2;
    b.left = d.life < 0 ? -1 : 2 * d.life;
    // +0x6C randomEndOffsetA / +0x6E randomEndOffsetB: random end offsets, fixed for the bolt's life (0x537230 FX_StartLightning rand & 0x1FFF - 0x1000) / 4096 x range.
    auto jitter = [&](float r) { return r ? glm::vec3(randSigned(), randSigned(), randSigned()) * r : glm::vec3(0); };
    b.jitterA = jitter(d.spread), b.jitterB = jitter(d.spread2);
    b.a = glm::vec3(segmentFrame(*fx, b.segment, world, bones) * glm::vec4(d.offset, 1)) + b.jitterA;
    // The end's instance (0x537230 -> prim +0x7C): +0x5C 0 = uid +0x5A (0: the owner), 2 / 3 = the owner, else the player [O 0x5373D4..0x53743D].
    const bool endElsewhere = d.endTargetMode == 0 ? d.endTargetUid != 0 : d.endTargetMode != 2 && d.endTargetMode != 3;
    if (const auto end = endElsewhere && boltEndInstance ? boltEndInstance(d.endTargetMode, d.endTargetUid) : std::nullopt; end) {
        b.endOwner = end->owner, b.endFx = end->fx;
        b.b = glm::vec3(end->world * (end->fx ? *end->fx : kNoEffects).frame(b.segment2, end->bones) * glm::vec4(d.offset2, 1)) + b.jitterB;
    } else {
        b.b = glm::vec3(segmentFrame(*fx, b.segment2, world, bones) * glm::vec4(d.offset2, 1)) + b.jitterB;
    }
    bolts_.push_back(std::move(b));
    return true;
}

bool System::runCommand(const std::shared_ptr<const ObjectFx>& fx, const Command& c, const glm::mat4& world, int32_t owner,
                        std::span<const glm::mat4> bones, bool birth) {
    // a2 = segment (0xFF: the record's own), a3 = second segment (0x547B40 FX_RunEffectCommand). At birth particles / glows / lights /
    // ribbons / lightning need their record's birth bit (0x543F70 FX_StartParticleEmitter +4 & 1, 0x536B70 FX_CreateGlow +0 & 1, 0x546710 +0x11 flags & 1,
    // 0x545810 FX_CreateRibbon_545810 +1 & 1, 0x537230 +0x4C flags & 1).
    if (c.type >= 0xD && c.type <= 0x10) { // pad rumble (also with --fx off); starts no effect
        if (rumble) rumble(c, owner, glm::vec3(world[3]));
        return false;
    }
    if (c.type == 0x34) { // 0xAE3C90 g_FxEasedGlobalFloat = f32 at +4; frames u32 at +8 == 0: 0xAE3C94 g_ScreenFilterUnitWeight at once
        // shortcut: the eased change (frames > 0, 0xAE3C98 step per frame) is not modelled; every cinstream record has 0 frames.
        unitFilterWeight_ = std::bit_cast<float>(uint32_t(c.a2) | uint32_t(c.a3) << 16);
        return false;
    }
    if (!visuals && c.type != 0x21 && c.type != 0x22) return false; // --fx off: instance fades (pickups vanishing) stay
    const int16_t seg = int16_t(c.a2 == 0xFF ? 0 : c.a2);
    auto particle = [&](int i, int16_t s, int16_t s2) {
        return size_t(i) < fx->particles.size() && (!birth || fx->particles[size_t(i)].flags4 & 1) && start(fx, i, world, owner, s, s2, bones);
    };
    auto glow = [&](int i, int16_t s) {
        return size_t(i) < fx->glows.size() && (!birth || fx->glows[size_t(i)].flags & 1) && startGlow(fx, i, world, owner, s, bones);
    };
    auto light = [&](int i, int16_t s) {
        return size_t(i) < fx->lights.size() && (!birth || fx->lights[size_t(i)].birth) && startLight(fx, i, world, owner, s, bones);
    };
    auto filter = [&](int i) { // 0x535CC0 FX_StartScreenFilter: at birth only records with +1 & 1 (none in the game data)
        return size_t(i) < fx->filters.size() && (!birth || fx->filters[size_t(i)].birth) && startFilter(fx, i, world, owner, -126, bones);
    };
    auto ribbon = [&](int i, int16_t s, int16_t s2) {
        if (size_t(i) >= fx->ribbons.size() || (birth && !fx->ribbons[size_t(i)].birth)) return false;
        track(owner, world, bones); // its first pair: where the owner is now
        return startRibbon(fx, i, owner, s, s2);
    };
    auto bolt = [&](int i, int16_t s, int16_t s2) {
        return size_t(i) < fx->bolts.size() && (!birth || fx->bolts[size_t(i)].birth) && startBolt(fx, i, world, owner, s, s2, bones);
    };
    auto fade = [&](int i) { // 0x52C920 FX_StartInstanceFade (model crossfades, flags 0x80, not done)
        if (size_t(i) >= fx->fades.size() || (fx->fades[size_t(i)].flags & 0x80)) return false;
        const FadeDef& d = fx->fades[size_t(i)];
        setFade(owner, d.frames ? d.from : d.to, d.to, d.frames);
        return true;
    };
    switch (c.type) {
    case 3: return particle(c.a1, seg, int16_t(c.a3)); // particle (seg, seg2)
    case 0x1D: return particle(c.a1, 0, 0);           // particle, root
    case 0x20: return particle(c.a1, 0, 0);
    case 4: { // the particle on every segment from a2 (0x547C8E)
        bool any = false;
        const int n = c.a3 ? c.a3 : int(fx->segments.size());
        for (int s = c.a2; s < n; ++s) any |= particle(c.a1, int16_t(s), 0);
        return any;
    }
    case 5: return ribbon(c.a1, seg, int16_t(c.a3));   // 0x545810 FX_CreateRibbon_545810 (a1, seg, seg2)
    case 0x16: return ribbon(c.a1, int16_t(c.a2), int16_t(c.a3)); // 0x545810 FX_CreateRibbon_545810 with its own life a2 [I] / face life a3
    case 6: return glow(c.a1, seg);
    case 9: return bolt(c.a1, seg, int16_t(c.a3));     // 0x537230 FX_StartLightning (a1, seg, seg2)
    case 0x19: return bolt(c.a1, 0, 0);
    case 0x11: return light(c.a1, seg);
    case 0xB: return filter(c.a1);
    case 0x22: return !c.a2 && fade(c.a1); // a2 != 0: the instance at +0x218 childList instead [U]
    case 0x21: // 0x52C890 INSTANCE_SetFadeOverFrames: to a1 / 255 over a2 frames from the current fade (a3 != 0: the +0x218 instance)
        if (c.a3) return false;
        setFade(owner, c.a2 ? -1.0f : float(c.a1) / 255.0f, float(c.a1) / 255.0f, c.a2);
        return true;
    case 0x1C: case 0x2F: // effect map id a1 -> {class, index} (classes 4, 8: not implemented, EFFECTS.md)
        for (const auto& m : fx->effectMap)
            if (m.id == c.a1) {
                if (m.cls == 0) return particle(m.index, 0, 0);
                if (m.cls == 1) return ribbon(m.index, 0, 0);
                if (m.cls == 2) return glow(m.index, 0);
                if (m.cls == 3) return bolt(m.index, 0, 0);
                if (m.cls == 6) return light(m.index, 0);
                if (m.cls == 5) return filter(m.index);
                if (m.cls == 7) return fade(m.index);
                return false;
            }
        return false;
    case 0x15: case 0x1A: stopId(owner, int16_t(c.a1), Stop::Fade); return false; // 0x53D070 FX_FadeOutPrimsById
    case 0x18: case 0x1B: stopId(owner, int16_t(c.a1), Stop::Remove); return false; // 0x52F4D0 Fx_RemovePrimsById
    default: return false; // the other commands: docs/formats/EFFECTS.md "Commands"
    }
}

int System::startPointSet(const PointSet& set, const glm::mat4& world, int32_t owner) {
    int n = 0;
    if (!set.fx || !visuals) return 0;
    // 0x53F430 FX_StartPointSets -> 0x53F200 FX_StartPointSetInstance: an instance of the particle object with the points as segments 1.., at their mean (segment
    // 0), plays the list as an event sequence (0x535EB0 Fx_StartEventSequence, not a birth: no birth bits).
    for (const auto& e : set.events)
        if (e.effect() && e.event == 0 && !(e.info & 0x3F0))
            n += e.cmd.type == 0xB ? startFilter(set.fx, e.cmd.a1, world, owner, 0, set.segments)
                                   : runCommand(set.fx, e.cmd, world, owner, set.segments, false);
    return n;
}

// Event::slotSound -> System::slotSound at the slot's segment (0x593D50 SoundComponent::Command -> 0x5875A0 Sound_GetSegmentPosition).
static void runSlotSound(const System& s, const ObjectFx& fx, const Event& e, const glm::mat4& world, int32_t owner, uint8_t material,
                      std::span<const glm::mat4> bones) {
    const uint8_t slot = uint8_t(e.cmd.a2 & 0xFF);
    if (!s.slotSound || slot >= fx.soundSlots.size()) return;
    s.slotSound(fx, slot, uint8_t(e.cmd.a2 >> 8), owner, glm::vec3((world * fx.frame(fx.soundSlots[slot].segment, bones))[3]), material);
}

int System::startBirth(const std::shared_ptr<const ObjectFx>& fx, const glm::mat4& world, int32_t owner, bool commands) {
    int n = 0;
    if (!fx) return 0;
    for (const auto& e : fx->events)
        if (e.event == 0 && !(e.info & 0x3F0)) {
            if (e.effect()) n += commands ? runCommand(fx, e.cmd, world, owner, {}, true) : 0;
            else if (e.slotSound()) runSlotSound(*this, *fx, e, world, owner, 0, {});
        }
    return n;
}

void System::placeGlow(Glow& g, const glm::mat4& world, std::span<const glm::mat4> bones) {
    const GlowDef& d = *g.def;
    auto at = [&](int16_t s) { return world * g.fx->frame(s, bones); };
    const glm::mat4 m = at(g.segment);
    g.pos = glm::vec3(m * glm::vec4(d.offset, 1));
    if (d.facingMode && d.facingMode != 4) { // 0x52F660 FX_GlowFacingFactor: axis of axisSegment, or axisSegment -> axisSegment2
        const glm::mat4 a = at(d.axisSegment);
        g.axisFrom = a[3];
        if (d.axisSegment == d.axisSegment2) g.axis = glm::vec3(a[std::abs(d.facingMode) - 1]) * (d.facingMode < 0 ? -1.0f : 1.0f);
        else g.axis = glm::vec3(at(d.axisSegment2)[3]) - g.axisFrom;
        if (glm::dot(g.axis, g.axis) > 0) g.axis = glm::normalize(g.axis);
    }
}

bool System::startGlow(const std::shared_ptr<const ObjectFx>& fx, int def, const glm::mat4& world, int32_t owner,
                       int16_t segment, std::span<const glm::mat4> bones) {
    const GlowDef& d = fx->glows[size_t(def)];
    if (d.kind != 1) return false;
    Glow g;
    g.fx = fx, g.def = &d, g.owner = owner, g.segment = segment ? segment : d.segment;
    placeGlow(g, world, bones);
    g.period = d.period;
    if (d.lifeVar) g.period = int16_t(std::max(1, int(d.period) + int(rand15() % (2u * d.lifeVar + 1u)) - d.lifeVar));
    if (d.flags & 0x10) g.phase = uint16_t(rand15() & 0xFFF);
    // Transient owners (< 0: one-shot sequences, characters) have no instance to outlive: endless glows last 1 s [I].
    g.left = d.life > 0 ? 2 * d.life : owner < 0 ? 60 : -1;
    // Size growth per tick: ((end / start) - 1) / life (0x536B70 FX_CreateGlow -> prim +0x54 growW / +0x5C growH).
    if (d.life > 0 && d.endWidth >= 0 && d.width > 0) g.growW = (d.endWidth / d.width - 1.0f) / float(g.left);
    if (d.life > 0 && d.endHeight >= 0 && d.height > 0) g.growH = (d.endHeight / d.height - 1.0f) / float(g.left);
    constexpr float kDeg = 3.14159265f / 180.0f;
    g.rot = (d.rot0 + rand01() * d.rotRange - d.rotRange * 0.5f) * kDeg;
    g.spin = (d.spin + rand01() * d.spinRange - d.spinRange * 0.5f) * kDeg * 0.5f;
    if (!d.textures.empty() && !d.texRate) g.frame = uint16_t(rand15() % d.textures.size());
    glows_.push_back(std::move(g));
    return true;
}

bool System::startLight(const std::shared_ptr<const ObjectFx>& fx, int def, const glm::mat4& world, int32_t owner,
                        int16_t segment, std::span<const glm::mat4> bones) {
    const LightDef& d = fx->lights[size_t(def)];
    FxLight l;
    l.fx = fx, l.def = &d, l.owner = owner;
    const glm::mat4 m = world * fx->frame(segment ? segment : d.segment, bones);
    l.pos = glm::vec3(m[3]), l.dir = glm::normalize(glm::vec3(m[1])); // spots point along the segment's Y [I]
    const int frames = d.life ? d.life : d.duration; // timed prim (0x5463E0 FX_UpdateTimedLight) or the attached light's duration
    l.life = frames < 0 ? (owner < 0 ? 60 : -1) : 2 * std::max(1, frames);
    lights_.push_back(std::move(l));
    return true;
}

void System::stopId(int32_t owner, int id, Stop mode) {
    const bool now = mode == Stop::Remove;
    // 0x52F4D0 Fx_RemovePrimsById marks every prim of the owner dead, emitters and particle chains (type 0x87) included: 030_med_yacht's frame-350
    // `0x18 0xFFFF` on 1808 ends fx_cine_ship_funnel's plume.
    const auto matches = [&](const auto& p) { return p.owner == owner && (id < 0 || (p.def->id & 0xFFF) == id); };
    if (now) {
        std::erase_if(emitters_, matches);
        std::erase_if(particles_, matches);
    } else {
        // 0x53D0B9 -> 0x52F58E: stop spawning, or shorten to the authored tail.
        // Already emitted particles live out their own lifetimes.
        for (auto& e : emitters_) if (matches(e)) {
            if (mode == Stop::Unload || !e.def->stopTicks) e.stopped = true;
            else if (e.ticksLeft < 0 || e.ticksLeft > e.def->stopTicks) e.ticksLeft = e.def->stopTicks;
        }
    }
    for (auto& g : glows_)
        if (g.owner == owner && (id < 0 || g.def->id == id) && g.fadeOut < 0) g.fadeOut = now ? 0 : 2 * g.def->fadeOut;
    for (auto& l : lights_)
        if (l.owner == owner && l.fadeOut < 0) l.fadeOut = now ? 0 : 2 * std::max<int16_t>(0, l.def->fadeOut);
    // Filters (0x52F580 FX_StopPrim type 0x85): an endless one jumps to the end of its fade-in and fades out; timed ones run on.
    for (auto& f : filters_)
        if (f.owner == owner && (id < 0 || f.def->id == id)) {
            if (now) f.age = std::numeric_limits<int32_t>::max() / 2, f.holdEnd = 0;
            else if (f.holdEnd < 0) f.age = f.holdEnd = 2 * std::max<int16_t>(0, f.def->fadeIn);
        }
    // Ribbons stop adding quads (their quads fade on); lightning fades over its fade-out (0x53D070 FX_FadeOutPrimsById / 0x52F4D0 Fx_RemovePrimsById).
    for (auto& r : ribbons_)
        if (r.owner == owner && (id < 0 || r.def->id == id)) r.left = 0;
    for (auto& b : bolts_)
        if (b.owner == owner && (id < 0 || b.def->id == id) && b.fadeOut < 0) b.fadeOut = now ? 0 : 2 * std::max<int16_t>(0, b.def->fadeOut);
}

bool System::startFilter(const std::shared_ptr<const ObjectFx>& fx, int def, const glm::mat4& world, int32_t owner,
                         int16_t segment, std::span<const glm::mat4> bones) {
    if (!fx || def < 0 || size_t(def) >= fx->filters.size()) return false;
    const FilterDef& d = fx->filters[size_t(def)];
    if (!d.resource && !d.other && !(d.rgba & 0xFFFFFF)) return false; // neither a filter resource, a material nor a tint colour
    Filter f;
    f.fx = fx, f.def = &d, f.owner = owner;
    f.pos = segment == -126 ? glm::vec3(world[3]) : glm::vec3((world * fx->frame(segment, bones))[3]); // the instance
    const int32_t in = 2 * std::max<int16_t>(0, d.fadeIn);
    f.holdEnd = d.hold >= 0 ? in + 2 * d.hold : owner < 0 ? in + 60 : -1; // transient owners: 1 s [I]
    filters_.push_back(std::move(f));
    return true;
}

std::vector<std::pair<float, float>> clipEventSpans(double prevT, double t, double duration, bool sameClip, std::optional<double> start) {
    if (duration <= 0) return {};
    // tru.exe's fixed 60 Hz step advances a layer by timeMult 0.50001 frames (16 667 us; Wine anim traces: clip time
    // 50.001, 100.002, 150.003 x 0.01 frames after its first ticks), so a record at frame k fires on the tick that
    // reaches k, not the next one (Wine stand_jump_open sound log: ng_standing_jump frame 1 on the jump's second tick)
    // [O-runtime]. Ours steps exactly 0.5: both window ends move up by kEdge (the start of a fresh window stays).
    constexpr double kEdge = 1e-3;
    const double len = duration * 30.0, to = t * 30.0;
    const bool fresh = start || !sameClip;
    double from = start ? *start * 30.0 : sameClip ? prevT * 30.0 : -1.0;
    // A clock kept inside the clip (script objects' loops: fmod, Objects.cpp) went back past its end: the rest of the
    // cycle, then its start (Lara's and enemies' clocks are unbounded; a restart of Lara's clip comes with `start`).
    if (!start && sameClip && to < from)
        return {{float(std::fmod(std::max(from, 0.0), len) + kEdge), 1e9f}, {-1.0f, float(std::fmod(std::max(to, 0.0), len) + kEdge)}};
    // A new clip standing at its first frame fires nothing yet: its first advance, [0, step), reaches frame 0 (tru.exe
    // fires nothing for an empty advance either).
    if (to <= 0 || to <= from) return {};
    if (from < 0) from = -1.0; // the lead before frame 0 holds no records
    const double base = from < 0 ? 0.0 : std::floor(from / len) * len; // a looping clip: the cycle `from` is in
    // (a window from exactly 0 is inclusive: frame 0 of a clip that stood at its start for a tick, legacy Player::play)
    const float a = float(from - base + (fresh || from <= 0 ? 0.0 : kEdge));
    if (to - base < len) return {{a, float(to - base + kEdge)}};
    if (to - base > len) return {{a, 1e9f}, {-1.0f, float(to - base - len + kEdge)}}; // wrapped
    return {{a, 1e9f}};                                                                 // at its end
}

int System::runEvents(const std::shared_ptr<const ObjectFx>& fx, const std::vector<Event>& events, const glm::mat4& world,
                      int32_t owner, uint8_t material, float from, float to, std::span<const glm::mat4> bones) {
    int n = 0;
    for (const auto& e : events) {
        if (float(e.frame) < from || float(e.frame) >= to) continue;
        // Effect records with event byte 0x2C (Lara's breath condensation in ng_idle & co.) run only while the snow amount
        // 0xAE4D80 g_WeatherSnowAmount is set (tru.exe 0x7181A0 LaraAnim_NotifyCallback Lara, 0x5B9C40 INSTANCE_ProcessEffectEvent_guess others). Only globaleffect 8 (0x4A4F90 GlobalEffect_SetSnow) and effect command
        // 7 (0x547B40 FX_RunEffectCommand) set it, and no script or effect list in the data uses either: the breath never shows.
        if (e.runsOn(material)) n += e.suppressed(material) ? 0 : runCommand(fx, e.cmd, world, owner, bones);
        else if (sound && fx && e.soundOn(material))
            sound(*fx, e, glm::vec3((world * (e.sound.kind == 3 ? glm::mat4(1) : fx->frame(e.sound.segment, bones)))[3]), material);
        else if (fx && e.slotSound() && e.matches(material))
            runSlotSound(*this, *fx, e, world, owner, material, bones);
    }
    return n;
}

void System::play(std::shared_ptr<const ObjectFx> fx, const std::vector<Event>& events, const glm::mat4& world, int32_t owner,
                  uint8_t material, std::optional<glm::vec3> target) {
    if (!fx) return;
    Sequence s{std::move(fx), &events, world, owner, 0, material, target};
    target_ = target;
    runEvents(s.fx, events, world, owner, material, 0.0f, 0.5f); // frame 0 now, later frames as ticks pass
    target_.reset();
    sequences_.push_back(std::move(s));
}

int System::runVariant(const std::shared_ptr<const ObjectFx>& fx, const std::vector<Event>& events, const glm::mat4& world,
                       int32_t owner, int variant, uint8_t material, std::span<const glm::mat4> bones) {
    int n = 0;
    if (!fx) return 0;
    for (const auto& e : events) {
        if (e.variant() != variant || (e.material() && e.material() != material)) continue;
        if (e.effect()) n += e.suppressed(material) ? 0 : runCommand(fx, e.cmd, world, owner, bones);
        else if (sound && e.isSound())
            sound(*fx, e, glm::vec3((world * (e.sound.kind == 3 ? glm::mat4(1) : fx->frame(e.sound.segment, bones)))[3]), material);
        else if (e.slotSound()) runSlotSound(*this, *fx, e, world, owner, material, bones);
    }
    return n;
}

int System::runEvent(const std::shared_ptr<const ObjectFx>& fx, uint8_t event, const glm::mat4& world, int32_t owner,
                     uint8_t material) {
    if (!fx) return 0;
    int n = 0;
    for (const auto& e : fx->events) {
        if (e.event != event || (e.material() && e.material() != material)) continue;
        if (e.effect()) n += runCommand(fx, e.cmd, world, owner);
        else if (sound && e.isSound()) sound(*fx, e, glm::vec3(world[3]), material);
    }
    return n;
}

void System::setFade(int32_t owner, float from, float to, int frames) {
    Fade& f = fades_[owner];
    if (from >= 0) f.value = from;
    f.target = to;
    f.step = frames ? (to - f.value) / float(frames) : 0.0f;
    if (!frames) f.value = to;
}

float System::fade(int32_t owner) const {
    const auto it = fades_.find(owner);
    return it == fades_.end() ? 0.0f : it->second.value;
}

bool System::fading(int32_t owner) const {
    const auto it = fades_.find(owner);
    return it != fades_.end() && it->second.value != it->second.target;
}

void System::fadedOwners(std::vector<std::pair<int32_t, float>>& out) const {
    out.clear();
    for (const auto& [owner, f] : fades_)
        if (f.value > 0) out.emplace_back(owner, std::min(f.value, 1.0f));
}

void System::moveOwner(int32_t owner, const glm::vec3& delta) {
    for (auto& e : emitters_)
        if (e.owner == owner) e.origin += delta, e.origin2 += delta;
    for (auto& g : glows_) // a glow on a segment rides its instance (0x536280 FX_DrawGlow reads the segment each frame) unless flag 0x20 fixes it where it started
        if (g.owner == owner && !(g.def->flags & 0x20)) g.pos += delta, g.axisFrom += delta;
}

void System::stopOwner(int32_t owner) {
    if (ownerStopped) ownerStopped(owner);
    stopId(owner, -1, Stop::Unload);
    fades_.erase(owner); // the instance is gone
}

bool System::hasOwner(int32_t owner) const {
    return std::any_of(emitters_.begin(), emitters_.end(), [&](const Emitter& e) { return e.owner == owner && !e.stopped; }) ||
           std::any_of(glows_.begin(), glows_.end(), [&](const Glow& g) { return g.owner == owner && g.fadeOut < 0; }) ||
           std::any_of(lights_.begin(), lights_.end(), [&](const FxLight& l) { return l.owner == owner && l.fadeOut < 0; }) ||
           std::any_of(filters_.begin(), filters_.end(), [&](const Filter& f) { return f.owner == owner && f.holdEnd < 0; }) ||
           std::any_of(ribbons_.begin(), ribbons_.end(), [&](const Ribbon& r) { return r.owner == owner && r.left != 0; }) ||
           std::any_of(bolts_.begin(), bolts_.end(), [&](const Bolt& b) { return b.owner == owner && b.fadeOut < 0; });
}

void System::clear() {
    emitters_.clear(), particles_.clear(), sequences_.clear(), particleEvents_.clear(), glows_.clear(), lights_.clear(), filters_.clear();
    ribbons_.clear(), faces_.clear(), bolts_.clear(), poses_.clear(), fades_.clear();
}
// 0x5B55D0 INSTANCE_UpdateFade, every frame: fade += step x timeMult (0.5 per 60 Hz tick), stopping at the target.
static void advance(float& value, float target, float step) {
    const float v = value + step * 0.5f;
    value = step == 0 || (step < 0 && v <= target) || (step > 0 && v >= target) ? target : v;
}

void System::spawn(Emitter& e, const glm::vec3& camera) {
    const ParticleDef& d = *e.def;
    Particle p;
    p.def = &d, p.fx = e.fx, p.id = nextId_++, p.sortGroup = e.sortGroup;
    // Shell radius in [min, max] (0x5416E0), shape offset (switch on emitter +0x3C = def +0x68 spawnShape).
    const float r = d.radiusMin + rand01() * (d.radiusMax - d.radiusMin);
    glm::vec3 off(0);
    if (r != 0) switch (d.shape) {
        case 0: case 1: case 7: {
            glm::vec3 v(randSigned(), randSigned(), randSigned());
            const float len = std::max(glm::length(v), 1e-4f);
            off = v * (r / len);
            if (d.shape == 1) off.z = std::abs(off.z);
            break;
        }
        case 2: case 8: { const float a = rand01() * 6.2831853f; off = {std::cos(a) * r, std::sin(a) * r, 0}; break; }
        case 3: { const float a = rand01() * 6.2831853f; off = {std::cos(a) * r, 0, std::sin(a) * r}; break; }
        case 4: { const float a = rand01() * 6.2831853f; off = {0, std::cos(a) * r, std::sin(a) * r}; break; }
        default: break; // 5/6 mesh surface, 9 camera: [U]
        }
    const glm::vec3 base = e.offsetFrame * (d.offset + off); // def +0xAA offsetSegment: offset in that segment's frame
    const float t = rand01();
    p.pos = e.origin + t * (e.origin2 - e.origin) + base;
    // Velocity: base + random range, in a segment frame when +0x96 velocitySegment is set, halved (30 Hz authoring -> 60 Hz ticks).
    glm::vec3 v = d.velocity + glm::vec3(randSigned() * d.velocityRandom.x, randSigned() * d.velocityRandom.y,
                                         randSigned() * d.velocityRandom.z);
    p.vel = e.velocityFrame * v * 0.5f;
    p.acc = d.accel * 0.25f; // emitter +0xA8 = def +0x2C * 0.25 (0x544331)
    if (d.attachSegment != kNoSegment) {
        // 0x541E37: born in the segment's frame. Its local position is the def offset plus the shape offset as is (0x541EC0 0x435220: segment
        // matrix x local; 290_hel_gate's hammer glow, particle 0 on segment 1: tru.exe's particle = bone 1 x (0, 69.54, 0) at frame 434 [O Wine],
        // not the offset turned by +0xAA's frame and added to segment 0). A line (shape 7, 0x541EF2) keeps its world spot, stored in that frame.
        // Velocity and acceleration then move the local position (0x54C941) [I: in the segment's frame, without +0x96's].
        p.attachSegment = d.attachSegment, p.attachFrame = e.attachFrame;
        p.attachLocal = d.shape == 7 ? glm::vec3(glm::inverse(e.attachFrame) * glm::vec4(p.pos, 1)) : d.offset + off;
        p.pos = glm::vec3(e.attachFrame * glm::vec4(p.attachLocal, 1));
        p.vel = v * 0.5f;
    }
    int life = d.life;
    if (d.lifeVar) life += int(rand15() % (2u * d.lifeVar + 1u)) - d.lifeVar;
    p.life = std::max(1, life) * 2; // key times scale by 2 * life (0x54223F >> 11)
    float prev = -1; // the last set size (relative keys)
    for (size_t k = 0; k < d.keys.size() && k < 4; ++k) {
        const auto& key = d.keys[k];
        p.sizes[k] = key.size;
        if (key.size >= 0 && key.sizeVar) p.sizes[k] = std::max(0.0f, key.size + float(int(rand15() % (2u * key.sizeVar + 1u)) - key.sizeVar));
        // Def +0x88 & 8 (emitter +0x28 flag 0x40000000, 0x543F70): each later key's size adds to the previous set size, at least 1
        // (0x540B80 Fx_UpdateEmitters key loop): the prologue's smoke and flames grow over their life.
        if (d.relativeSizes && k && key.size >= 0 && prev >= 0) p.sizes[k] = std::max(1.0f, p.sizes[k] + prev);
        if (p.sizes[k] >= 0) prev = p.sizes[k];
    }
    constexpr float kDeg = 3.14159265f / 180.0f;
    p.rot = (d.rot0 + (rand01() - 0.5f) * d.rotRange) * kDeg;
    p.spin = (d.spin + (rand01() - 0.5f) * d.spinRange) * kDeg * 0.5f; // [I] degrees per 30 Hz frame
    const size_t cells = size_t(d.atlasCols) * d.atlasRows;
    const size_t list = d.materials.empty() ? d.textures.size() : d.materials.size() > 1 ? d.materials.size() : 0;
    const size_t frames = list ? list : cells ? (d.atlasFrames ? d.atlasFrames : cells) : 1;
    p.frame = uint16_t(rand15() % frames);
    (void)camera;
    p.owner = e.owner;
    // 0x540B80 Fx_UpdateEmitters: a list of mode 1 starts as the particle is born (0x537E90 Fx_SpawnEmitterInstance), how it is tied
    // to the particle from def +0x14A bits 5-6 (birth list) / 12-13 (death list) (0x543F70: emitter +0x134 -> particle +0xF2 bits 13-14 / 7-8).
    if (d.birthMode() == 1)
        if (const auto* list = particleList(*p.fx, d, true)) {
            p.animationInstance = list != &d.birthEvents;
            startParticleList(p, *list, (d.eventModes >> 5) & 3);
        }
    if (d.deathMode() == 1)
        if (const auto* list = particleList(*p.fx, d, false)) startParticleList(p, *list, (d.eventModes >> 12) & 3);
    particles_.push_back(std::move(p));
    if (d.mode == 2) e.persistent = particles_.back().id;
}

const std::vector<Event>* System::particleList(const ObjectFx& fx, const ParticleDef& d, bool birth) {
    if (const auto& events = birth ? d.birthEvents : d.deathEvents; !events.empty()) return &events;
    const uint8_t anim = birth ? d.birthAnim : d.deathAnim;
    const size_t index = anim == 0xFF ? 0 : anim; // 0x537E90: 0xFF plays the first animation
    return index < fx.animNames.size() ? fx.clip(fx.animNames[index]) : nullptr;
}

// 0x537E90 Fx_SpawnEmitterInstance: the list runs on a new instance at the particle. Tie 1: the particle dies at once (life 0); 2 / 3: the
// instance is the particle's (+0x2C & 2, +0xF4; one at a time, a second one is not started), follows it every tick (0x543B00 ->
// 0x5CAC30) and is killed when the particle is freed (0x52CAD0 FX_FreePrim sets instance +0x14 & 0x20); the particle dies once the
// instance is gone (0x543B00, serial +0xF8 no longer matching). Wine s2 pool: the prologue's fire carriers (def +0x14A 0x41, tie 2)
// carry +0xF2 0x4400 and an instance each, so their sparks stop with the carrier.
void System::startParticleList(Particle& p, const std::vector<Event>& events, int attach) {
    if (attach < 2) {
        particleEvents_.push_back({p.fx, &events, p.pos, p.owner});
        if (attach == 1) p.life = p.age + 1;
        return;
    }
    if (p.attached) return;
    p.attached = int32_t(0x60000000u | (p.id & 0x0FFFFFFFu)); // ours: a synthetic owner id per particle instance
    poses_[p.attached] = Pose{glm::translate(glm::mat4(1), p.pos), {}};
    particleEvents_.push_back({p.fx, &events, p.pos, p.attached});
}

void System::tick(const glm::vec3& camera) {
    for (auto& [owner, f] : fades_) advance(f.value, f.target, f.step);
    for (auto& s : sequences_) { // frame f fires at tick 2f (30 Hz authoring)
        ++s.age;
        target_ = s.target;
        runEvents(s.fx, *s.events, s.world, s.owner, s.material, 0.5f * float(s.age), 0.5f * float(s.age + 1));
    }
    target_.reset();
    std::erase_if(sequences_, [](const Sequence& s) {
        return std::none_of(s.events->begin(), s.events->end(), [&](const Event& e) { return 2 * int(e.frame) > s.age; });
    });
    for (auto& p : particles_) {
        ++p.age;
        if (p.attachSegment != kNoSegment) { // re-derived from its owner's segment as it is now (0x54C952)
            p.attachLocal += p.vel, p.vel += p.acc, p.rot += p.spin;
            if (const auto pose = poses_.find(p.owner); pose != poses_.end())
                p.attachFrame = segmentFrame(*p.fx, p.attachSegment, pose->second.world, pose->second.bones);
            p.pos = glm::vec3(p.attachFrame * glm::vec4(p.attachLocal, 1));
        } else
            p.pos += p.vel, p.vel += p.acc, p.rot += p.spin;
        if (!p.attached) continue;
        // its instance is gone [I: once nothing of it runs: no emitter or sequence]; one playing an animation (ParticleDef::birthAnim)
        // lives on until the particle frees it [I: the gulls (fx_seabird defs 0 / 2, life 546) stay in tru.exe's sky while their
        // "bird_call" instance has nothing left to run]
        if (p.age > 1 && !p.animationInstance && !hasOwner(p.attached) &&
            std::none_of(sequences_.begin(), sequences_.end(), [&](const Sequence& s) { return s.owner == p.attached; }))
            p.life = std::min(p.life, p.age);
        else poses_[p.attached].world = glm::translate(glm::mat4(1), p.pos);
    }
    for (auto& e : emitters_) {
        if (e.stopped) continue;
        if (e.segment != -126 && e.segment != -100)
            if (const auto pose = poses_.find(e.owner); pose != poses_.end()) place(e, pose->second.world, pose->second.bones);
        const ParticleDef& d = *e.def;
        const float dist2 = glm::dot(camera - e.origin, camera - e.origin);
        // Emitter +0x2C camRangeMinSq / +0x30 camRangeMaxSq = def +0x74 spawnRangeNear / +0x78 spawnRangeFar squared: outside that camera range nothing spawns (0x540D82); nor
        // while the camera's side of the water is not the def's (ParticleDef::water, just before 0x540D82).
        // 0x540B80 also skips an owner instance that was not seen (for one with a drawable, emitter +0x24 & 0x20000, the drawn-last-frame
        // flag +0x14 & 0x200 that 0x5C0380 clears each frame; else 0x5EA3D0 Camera_IsSphereInViewFrustum (instance +0x20, radius +0xB0)).
        // Wine `wmem emitters` (s7) finds that flag on 425 of the prologue's 434 point-set instances and on the fire objects (4502-4515)
        // also outside the view, so ours gates only the instances tied to carrier particles (0x537E90): their spark emitters (s7: rate
        // +0x34 5 / 6, `+0x28` 0x86000000, no 0x80 bypass) carry `+0x24 & 0x20000` and the drawn flag was set on 3 of the 6 in view and
        // on none of the 11 out of view, so tru.exe skips them off screen. shortcut: the instance position in the screen's frustum,
        // radius 0; tru.exe also leaves some in-view ones undrawn (scene cell / portal culling, not ported).
        bool inView = true;
        if (e.gated && view && !(d.flags4 & 4) && d.shape != 9)
            if (const auto pose = poses_.find(e.owner); pose != poses_.end()) {
                const glm::vec4 c = *view * pose->second.world[3];
                inView = c.w > 0 && std::abs(c.x) <= c.w && std::abs(c.y) <= c.w;
            }
        const bool inRange = inView && !(d.maxDistance > 0 && dist2 > d.maxDistance * d.maxDistance) &&
                             !(d.minDistance > 0 && dist2 < d.minDistance * d.minDistance) && waterShows(d);
        if (!waterShows(d) && e.burst) e.stopped = true; // a burst on the wrong side never fires later [I]
        if (!inView && e.burst) e.stopped = true;        // nor one out of view: its prim's life ends that frame [I]
        if (d.mode == 2) { // one persistent particle (emitter +0x11 == 2) [I]: spawned once, kept alive
            auto it = std::find_if(particles_.begin(), particles_.end(), [&](const Particle& p) { return p.id == e.persistent; });
            if (it == particles_.end()) { if (waterShows(d)) spawn(e, camera); }
            else it->age = std::min(it->age, it->life / 2);
        } else if (inRange) {
            int n = 0;
            if (e.burst) n = std::max(1, int(d.rate)), e.stopped = true;
            else {
                // emitter +0x34 rate (0x5446EB), x the +0x164 lineLengthFactor line-length factor (0x5386F0 FX_EmitterLineRateScale)
                const float rate = (d.rate < 0 ? 0.5f / -d.rate : d.rate * 0.5f) * e.rateScale;
                if (rate >= 0.5f) {
                    const float a = e.accum + rate;
                    n = int(a), e.accum = a - float(n);
                } else n = float(rand15()) <= rate * 32767.0f;
            }
            for (int k = 0; k < n && particles_.size() < 20000; ++k) spawn(e, camera);
        }
        if (e.ticksLeft > 0 && --e.ticksLeft == 0) e.stopped = true;
    }
    for (const auto& p : particles_) // 0x543B00 Particle_ProcessList_guess: lists of mode 7 start where the particle dies
        if (p.age >= p.life) {
            if (p.def->birthMode() == 7)
                if (const auto* list = particleList(*p.fx, *p.def, true)) particleEvents_.push_back({p.fx, list, p.pos, p.owner});
            if (p.def->deathMode() == 7)
                if (const auto* list = particleList(*p.fx, *p.def, false)) particleEvents_.push_back({p.fx, list, p.pos, p.owner});
        }
    // A tied instance dies with its particle, and with it its sequence; the particles its emitters made live on (Wine s11: 173
    // sparks in the pool, no carrier alive) [O].
    for (const auto& p : particles_)
        if (p.attached && p.age >= p.life) {
            stopOwner(p.attached), poses_.erase(p.attached);
            std::erase_if(sequences_, [&](const Sequence& s) { return s.owner == p.attached; });
        }
    std::erase_if(particles_, [](const Particle& p) { return p.age >= p.life; });
    // Each list runs once (sequence repeat 0, 0x535E10) on a new instance at the particle, unrotated (def +0x14A & 0x10 / 0x800 would
    // turn it to the particle's velocity, 0x537E90; the prologue's fx_fire carriers, 0x41, set neither).
    for (auto& pe : particleEvents_) {
        const size_t first = emitters_.size();
        play(std::move(pe.fx), *pe.events, glm::translate(glm::mat4(1), pe.pos), pe.owner, 0);
        if (poses_.count(pe.owner) && (uint32_t(pe.owner) & 0xF0000000u) == 0x60000000u)
            for (size_t i = first; i < emitters_.size(); ++i) emitters_[i].gated = true;
    }
    particleEvents_.clear();
    for (auto& g : glows_) { // 0x535FA0: age, spin, growth, life; 0x536280 FX_DrawGlow: texture-list step every texRate frames
        if (!(g.def->flags & 0x20))
            if (const auto pose = poses_.find(g.owner); pose != poses_.end())
                placeGlow(g, pose->second.world, pose->second.bones);
        ++g.age, g.rot += g.spin, g.scaleW += g.growW, g.scaleH += g.growH;
        if (g.left > 0) --g.left;
        if (g.fadeOut > 0) --g.fadeOut;
        if (g.def->texRate && !g.def->textures.empty() && g.age % (2 * g.def->texRate) == 0)
            g.frame = uint16_t((g.frame + 1) % g.def->textures.size());
    }
    std::erase_if(glows_, [](const Glow& g) { return g.left == 0 || g.fadeOut == 0; });
    for (auto& l : lights_) {
        ++l.age;
        if (l.life > 0) --l.life;
        if (l.fadeOut > 0) --l.fadeOut;
    }
    std::erase_if(lights_, [](const FxLight& l) { return l.life == 0 || l.fadeOut == 0; });
    for (auto& f : filters_) ++f.age;
    std::erase_if(filters_, [](const Filter& f) { return f.holdEnd >= 0 && f.age >= f.holdEnd + 2 * std::max<int16_t>(0, f.def->fadeOut); });
    // Ribbons (0x539500 Ribbon_Update): the segment pair now; with the last pair a quad (0x52DBC0 Ribbon_AddFaceQuad) whose newer edge has the ribbon's
    // fade (start fade, eased from clear over the ribbon's fade-in / out frames, prim +0x4E fadeInFrames / +0x4F fadeOutFrames) and whose older
    // edge continues the last quad's; both edges fade toward clear (0x2000) by (0x2000 - start) / face life per frame.
    for (auto& f : faces_) ++f.age, f.fadeOld += f.step, f.fadeNew += f.step;
    std::erase_if(faces_, [](const Face& f) { return f.age >= f.life; });
    for (auto& r : ribbons_) {
        const auto pose = poses_.find(r.owner);
        if (pose == poses_.end()) { r.left = 0; continue; } // the owner is gone: no more quads
        if (r.left == 0) continue;
        const RibbonDef& d = *r.def;
        const glm::vec3 a = segmentFrame(*r.fx, r.segment, pose->second.world, pose->second.bones)[3];
        const glm::vec3 b = segmentFrame(*r.fx, r.segment2, pose->second.world, pose->second.bones)[3];
        float fade = d.startFade;
        if (r.age < 2 * d.fadeIn) fade = glm::mix(1.0f, d.startFade, float(r.age) / float(2 * d.fadeIn));
        else if (r.left >= 0 && r.left < 2 * d.fadeOut) fade = glm::mix(1.0f, d.startFade, float(r.left) / float(2 * d.fadeOut));
        if (r.havePrev) {
            const float step = (1.0f - d.startFade) / float(2 * d.faceLife);
            faces_.push_back({r.fx, &d, {r.prev[0], r.prev[1], b, a}, r.prevFade + step, fade, step, 0, 2 * d.faceLife});
        }
        r.prev[0] = a, r.prev[1] = b, r.prevFade = fade, r.havePrev = true;
        ++r.age;
        if (r.left > 0) --r.left;
    }
    std::erase_if(ribbons_, [](const Ribbon& r) { return r.left == 0; });
    for (auto& b : bolts_) { // 0x5370C0 Lightning_Update: life / fade; endpoints follow a tracked owner (0x53F8C0 Lightning_Draw reads the segments)
        ++b.age;
        if (b.left > 0) --b.left;
        if (b.fadeOut > 0) --b.fadeOut;
        if (const auto pose = poses_.find(b.owner); pose != poses_.end()) {
            const auto& p = pose->second;
            b.a = glm::vec3(segmentFrame(*b.fx, b.segment, p.world, p.bones) * glm::vec4(b.def->offset, 1)) + b.jitterA;
            if (b.segment2 != -100 && !b.endOwner)
                b.b = glm::vec3(segmentFrame(*b.fx, b.segment2, p.world, p.bones) * glm::vec4(b.def->offset2, 1)) + b.jitterB;
        }
        if (b.endOwner) // the end on its own instance (prim +0x7C)
            if (const auto pose = poses_.find(*b.endOwner); pose != poses_.end()) {
                const auto& p = pose->second;
                b.b = glm::vec3(p.world * (b.endFx ? *b.endFx : kNoEffects).frame(b.segment2, p.bones) * glm::vec4(b.def->offset2, 1)) + b.jitterB;
            }
    }
    std::erase_if(bolts_, [](const Bolt& b) { return b.left == 0 || b.fadeOut == 0; });
    poses_.clear();
    // Each particle keeps its own FX alive. Waiting for all particles of
    // the same definition retains every spent burst in a repeating effect.
    std::erase_if(emitters_, [](const Emitter& e) { return e.stopped; });
}

// System::spritesBelowZ: 1 below the surface; above it, how much of a sprite at `pos` the eye sees through Snell's window
// (0 = behind the surface, culled). TRU units: 290 per metre.
static float windowVisibility(const glm::vec3& pos, const glm::vec3& eye, float surfaceZ) {
    if (pos.z <= surfaceZ) return 1.0f;
    const glm::vec3 d = pos - eye;
    const float len = glm::length(d);
    if (len <= 0.0f || d.z <= 0.0f) return 0.0f;
    const float c = d.z / len; // cos of the angle from vertical
    const float cone = std::clamp((c - 0.6613f) / (0.7071f - 0.6613f), 0.0f, 1.0f);   // 48.6 .. 45 deg
    const float range = std::clamp((60.0f * 290.0f - len) / (10.0f * 290.0f), 0.0f, 1.0f); // 60 .. 50 m
    return cone * range;
}

void System::build(const render::Camera& camera, float aspect, std::vector<render::FxVertex>& vertices,
                   std::vector<render::FxBatch>& batches, std::vector<render::Bubble>* bubbles) const {
    vertices.clear(), batches.clear();
    if (bubbles) bubbles->clear();
    struct Sprite { float depth; glm::vec3 c; float hw, hh, rot; uint32_t rgba, tex; float u0, v0, u1, v1; uint8_t blend; float pull;
                    const ParticleMaterial* mat = nullptr; const glm::vec3* lights = nullptr; // ParticleDef::lights
                    bool quad = false; glm::vec3 q[4]{}; uint32_t corner[4]{}; // quad: world corners + colours (ribbons, bolts)
                    bool flat = false;   // lying on the world XY plane (ParticleDef::flat)
                    bool refracts = false;
                    uint16_t group = 0; }; // particle draw-sort group (Particle::sortGroup); glows, ribbons and bolts 0 [I]
    std::vector<Sprite> sprites;
    sprites.reserve(particles_.size());
    const glm::vec3 fwd = camera.forward(), right = camera.right(), up = glm::cross(right, fwd);
    const float cot = 1.0f / std::tan(glm::radians(camera.verticalFovDeg) * 0.5f);
    (void)aspect;
    // OU_FX_SPRITES=N:path: the N-th build's drawn particles (object def x y z size yScale rgba tex blend group), for comparisons
    // with tru.exe's particle pool (tools/wine-ref `wmem fxpool`).
    static const char* dumpSpec = std::getenv("OU_FX_SPRITES");
    static long builds = 0;
    FILE* dump = nullptr;
    if (dumpSpec && ++builds == std::strtol(dumpSpec, nullptr, 10))
        if (const char* c = std::strchr(dumpSpec, ':')) dump = std::fopen(c + 1, "w");
    if (!spriteDumpPath.empty()) dump = std::fopen(spriteDumpPath.c_str(), "w"), spriteDumpPath.clear();
    for (const auto& p : particles_) {
        const ParticleDef& d = *p.def;
        const float depth = glm::dot(p.pos - camera.position, fwd);
        if (depth < 16.0f || d.keys.empty() || !waterShows(d)) continue; // 0x54B0A0: 16 <= z; 0x54AEC0 +0xA7
        const float window = windowVisibility(p.pos, camera.position, spritesBelowZ); // spritesBelowZ
        if (window <= 0.0f) continue;
        // Neither texture, list nor material: nothing to draw.
        if (!d.model() && !d.texture && d.textures.empty() && d.materials.empty()) continue;
        const float t = std::clamp(float(p.age) / float(p.life), 0.0f, 1.0f);
        size_t k = 0;
        while (k + 2 < d.keys.size() && t > d.keys[k + 1].time) ++k;
        const auto& a = d.keys[k];
        const auto& b = d.keys[std::min(k + 1, d.keys.size() - 1)];
        const float f = b.time > a.time ? std::clamp((t - a.time) / (b.time - a.time), 0.0f, 1.0f) : 0.0f;
        float rgba[4];
        for (int c = 0; c < 4; ++c) rgba[c] = float((a.rgba >> (8 * c)) & 0xFF) * (1 - f) + float((b.rgba >> (8 * c)) & 0xFF) * f;
        // Size: lerp between the nearest keys that define one.
        float s0 = -1, s1 = -1, t0 = 0, t1 = 1;
        for (size_t i = 0; i < d.keys.size() && i < 4; ++i) {
            if (p.sizes[i] < 0) continue;
            if (d.keys[i].time <= t) s0 = p.sizes[i], t0 = d.keys[i].time;
            if (d.keys[i].time >= t && s1 < 0) s1 = p.sizes[i], t1 = d.keys[i].time;
        }
        if (s0 < 0) s0 = s1;
        if (s1 < 0) s1 = s0;
        // Model particles (def +0x04 flags & 0x80: shell casings, debris meshes) are not decoded as meshes; drawn as a small
        // sprite in their key colour, alpha-blended [I] (ponytail: no mesh, upgrade = the particle's model segment).
        const float size = d.model() ? kModelSprite : s0 < 0 ? 0.0f : t1 > t0 ? s0 + (s1 - s0) * (t - t0) / (t1 - t0) : s0;
        if (size <= 0) continue;
        if (d.model()) rgba[3] = 255;
        const float ys = a.yScale * (1 - f) + b.yScale * f;
        // Camera-distance fade band (particle +0xB8 camFadeNear / +0xBA camFadeFar from def +0x5A fadeNear / +0x5C fadeFar, 0x54B1A6).
        if (d.fadeFar > d.fadeNear) {
            if (depth < d.fadeNear) continue;
            if (depth < d.fadeFar) rgba[3] *= (depth - d.fadeNear) / float(d.fadeFar - d.fadeNear);
        }
        // On-screen size fade (particle +0xA4 screenSizeFadeMin / +0xA5 screenSizeFadeMax = def +0x60 screenFadeStart / +0x64 screenFadeEnd * 255; 2x / 255 in NDC, 0x54B130).
        const float half = size * cot / depth, s4 = d.screenFadeStart * 2, s5 = d.screenFadeEnd * 2;
        if (s5 > s4) {
            if (half > s5) continue;
            if (half > s4) rgba[3] *= 1.0f - (half - s4) / (s5 - s4);
        }
        rgba[3] *= window;
        // 0x54AEC0 draws a particle only while its colour alpha byte, after the size and distance fades, is non-zero, whatever program draws it.
        if (rgba[3] < 0.5f) continue;
        if (bubbles && d.water == 1 && !d.model() && d.bubble()) { // Enhanced water: shaded as a bubble (render/Water.hpp), alpha 0x80 = 1;
                                                                    // moved by the effect itself (no shader sway)
            const uint32_t h = (p.id + 1u) * 0x9E3779B9u;
            bubbles->push_back({{p.pos.x, p.pos.y, p.pos.z}, size, std::min(1.0f, rgba[3] / 128.0f), float(h >> 8) / 16777216.0f});
            continue;
        }
        // Depth bias (def +0x15E depthBias -> emitter +0x10C depthBias -> particle +0x28 depthBias, flag 0x200; 0x54B0E8): z += bias, >= 16. Drawn by
        // scaling the quad about the eye so its screen footprint stays put [I] (0x400 = biased projection depth).
        const float biased = std::max(16.0f, depth + float(d.depthBias));
        Sprite sp{biased, p.pos, size, size * (ys > 0 ? ys : 1), p.rot, 0, 0, 0, 0, 1, 1,
                  uint8_t(d.model() ? Blend::Alpha : blendFor(d.keys[0].blend)),
                  biased / depth};
        sp.flat = d.flat;
        for (int c = 0; c < 4; ++c) sp.rgba |= uint32_t(std::clamp(std::lround(rgba[c]), 0L, 255L)) << (8 * c);
        // Texture frame: list or atlas; animRate 0 = the particle's random frame, 255 = over its life [I], else
        // one frame per animRate 30 Hz frames [I].
        auto frameOf = [&](size_t n) -> size_t {
            if (n <= 1) return 0;
            if (d.animRate == 0) return p.frame % n;
            if (d.animRate == 255) return std::min(n - 1, size_t(t * float(n)));
            return (size_t(std::max<int>(0, d.animStart)) + size_t(p.age / (2 * d.animRate))) % n;
        };
        if (!d.materials.empty()) { // material path: the material's blend, texture and screen reads; atlas UVs as below
            sp.mat = &d.materials[d.materials.size() > 1 ? frameOf(d.materials.size()) : 0], sp.lights = d.lights;
            sp.refracts = sp.mat->distort && sp.mat->distortScale > 0;
            if (!sp.mat->vertexColour) sp.rgba = 0x80808080u; // 0x80 = 1.0 under the sprite shader's MODULATE2X: texture as is
            else if (!sp.mat->lit) sp.rgba = materialSpriteColour(sp.rgba);
            sp.tex = sp.mat->texture;
            sp.blend = uint8_t(sp.mat->distort || !sp.mat->additive ? Blend::Alpha : Blend::Additive);
        }
        if (d.materials.empty() && !d.textures.empty()) sp.tex = d.textures[frameOf(d.textures.size())];
        else if (d.materials.size() <= 1) {
            if (d.materials.empty()) sp.tex = d.model() ? 0 : d.texture;
            if (d.atlasCols && d.atlasRows) {
                const size_t cells = size_t(d.atlasCols) * d.atlasRows;
                const size_t n = std::clamp<size_t>(d.atlasFrames ? d.atlasFrames : cells, 1, cells);
                const size_t first = d.atlasFirst ? std::min<size_t>(d.atlasFirst - 1u, cells - 1) : 0;
                const size_t cell = (first + frameOf(n)) % cells;
                sp.u0 = float(cell % d.atlasCols) / d.atlasCols, sp.v0 = float(cell / d.atlasCols) / d.atlasRows;
                sp.u1 = sp.u0 + 1.0f / d.atlasCols, sp.v1 = sp.v0 + 1.0f / d.atlasRows;
            }
        }
        if (d.facesVelocity) {
            // 0x549EF0: axes A = the velocity (no direction: not drawn, 0x4354D0), C = A x (0, 0, -1) ((-1, 0, 0) when A is vertical) and
            // D = A x C; corners (+-width, +-height) on C / D, turned by particle +0x94 [U: what sets it; 0 on all 19 of amanda's particle 14 at
            // 330's frame 796, Wine], not by the random sprite rotation (+0x34).
            const glm::vec3 vel = p.attachSegment != kNoSegment ? glm::mat3(p.attachFrame) * p.vel : p.vel;
            if (glm::dot(vel, vel) < 1e-12f) continue;
            const glm::vec3 a = glm::normalize(vel);
            glm::vec3 c = glm::cross(a, glm::vec3(0, 0, -1));
            c = glm::dot(c, c) > 1e-12f ? glm::normalize(c) : glm::vec3(-1, 0, 0);
            const glm::vec3 rx = c * sp.hw, ry = glm::cross(a, c) * sp.hh;
            sp.quad = true;
            sp.q[0] = p.pos - rx - ry, sp.q[1] = p.pos + rx - ry, sp.q[2] = p.pos + rx + ry, sp.q[3] = p.pos - rx + ry;
            std::fill(std::begin(sp.corner), std::end(sp.corner), sp.rgba);
        }
        if (dump)
            std::fprintf(dump, "%s %ld %.0f %.0f %.0f %.1f %.2f %08x %u %u %u\n", p.fx->name.c_str(), long(p.def - p.fx->particles.data()),
                         p.pos.x, p.pos.y, p.pos.z, size, ys, sp.rgba, sp.tex, unsigned(sp.blend), unsigned(p.sortGroup));
        sp.group = p.sortGroup;
        sprites.push_back(sp);
    }
    if (dump) std::fclose(dump);
    // Glows (0x536280 FX_DrawGlow): one sprite each at the projected position, depth >= 20 after the bias.
    for (const auto& g : glows_) {
        const GlowDef& d = *g.def;
        if (d.condition == 1) continue; // drawn only while 0x5EA390 Camera_IsUnderwater (a camera mode [U]) is set: taken as unset
        const float window = windowVisibility(g.pos, camera.position, spritesBelowZ); // spritesBelowZ
        if (window <= 0.0f) continue;
        const float depth = glm::dot(g.pos - camera.position, fwd);
        if (depth < 20.0f) continue;
        // Colour: one, or the list cycled with `period` frames per entry, prev -> current lerp (0x548D40 Color_LerpRGBA) [I: weights].
        const size_t n = d.colours.size();
        uint32_t c = n ? d.colours[0] : 0x80808080u;
        if (n >= 2) {
            const uint32_t per = uint32_t(g.period), f = g.phase + uint32_t(g.age / 2);
            const uint32_t cur = (f + per) % uint32_t(n * per) / per % uint32_t(n), prev = (cur ? cur : uint32_t(n)) - 1;
            const float w = float(f % per) / float(per);
            c = 0;
            for (int k = 0; k < 32; k += 8)
                c |= uint32_t(std::lround(float((d.colours[prev] >> k) & 0xFF) * (1 - w) + float((d.colours[cur] >> k) & 0xFF) * w)) << k;
        }
        // 0x536280 FX_DrawGlow: a faded instance's opacity (1 - fade, < 4 / 4096 not drawn) replaces the fade in / out, unless flag 4.
        float fade = 1;
        if (const float f = d.flags & 4 ? 0.0f : System::fade(g.owner); f != 0) {
            if ((fade = 1.0f - f) < 4.0f / 4096.0f) continue;
        } else if (g.age < 2 * d.fadeIn) fade = float(g.age) / float(2 * d.fadeIn);
        else if (g.fadeOut >= 0 && d.fadeOut) fade = float(g.fadeOut) / float(2 * d.fadeOut);
        else if (g.left >= 0 && g.left < 2 * d.fadeOut) fade = float(g.left) / float(2 * d.fadeOut);
        fade *= window;
        if (d.facingMode && d.facingMode != 4 && glm::dot(g.axis, g.axis) > 0) { // 0x52F660 FX_GlowFacingFactor facing threshold
            const float t = glm::dot(glm::normalize(camera.position - g.axisFrom), g.axis) - 1.0f + d.facing;
            if (t <= 0) continue;
            fade *= std::min(1.0f, t / std::max(d.facing, 1e-3f)); // [I] the exe's scale (0x814D20 ftol) is not decoded
        }
        if (d.fadeFar > d.fadeNear && depth < d.fadeFar) { // prim +0x78 / +0x7A band
            if (depth <= d.fadeNear) continue;
            fade *= (depth - d.fadeNear) / float(d.fadeFar - d.fadeNear);
        }
        // Mode 1 fades RGB (0x52AE20 Color_ScaleRGB; drawn additive), mode 2 alpha [I: which D3D blend each mode is].
        float rgba[4];
        for (int k = 0; k < 4; ++k) rgba[k] = float((c >> (8 * k)) & 0xFF);
        if (d.alphaBlend()) rgba[3] *= fade;
        else for (int k = 0; k < 3; ++k) rgba[k] *= fade;
        if (rgba[3] < 0.5f || (!d.alphaBlend() && rgba[0] + rgba[1] + rgba[2] < 1.5f)) continue;
        // 0x536280 FX_DrawGlow -> 0x52B670 FX_BuildScreenSprite: NDC half-size 2 size scale / z x (4/3) (x also / aspect), whatever the field of view: in
        // world units size x (8/3) tan(fov y / 2) at our camera (1.105 at 45 degrees).
        const float k = 8.0f / 3.0f / cot, hw = d.width * g.scaleW * k, hh = d.height * g.scaleH * k;
        if (hw <= 0 || hh <= 0) continue;
        const float biased = std::max(20.0f, depth + float(d.depthBias));
        Sprite sp{biased, g.pos, hw, hh, g.rot, 0, 0, 0, 0, 1, 1, uint8_t(d.alphaBlend() ? Blend::Alpha : Blend::Additive), biased / depth};
        for (int k = 0; k < 4; ++k) sp.rgba |= uint32_t(std::clamp(std::lround(rgba[k]), 0L, 255L)) << (8 * k);
        sp.tex = !d.textures.empty() ? d.textures[g.frame % d.textures.size()] : d.texture ? d.texture : kGlowTexture;
        sprites.push_back(sp);
    }
    auto lerpRgba = [](uint32_t a, uint32_t b, float f) {
        uint32_t o = 0;
        for (int k = 0; k < 32; k += 8)
            o |= uint32_t(std::lround(float((a >> k) & 0xFF) * (1 - f) + float((b >> k) & 0xFF) * f)) << k;
        return o;
    };
    auto scaleRgba = [](uint32_t c, float k, bool alpha) { // alpha blend: fade alpha; additive: fade RGB
        uint32_t o = 0;
        for (int i = 0; i < 4; ++i) {
            const float v = float((c >> (8 * i)) & 0xFF) * ((i == 3) == alpha ? std::clamp(k, 0.0f, 1.0f) : 1.0f);
            o |= uint32_t(std::lround(v)) << (8 * i);
        }
        return o;
    };
    // Ribbon quads (0x52DBC0 Ribbon_AddFaceQuad type-3 particles): colour new -> old over the fade [I], 1 - fade = opacity.
    for (const auto& f : faces_) {
        const RibbonDef& d = *f.def;
        Sprite sp{};
        sp.quad = true, sp.pull = 1, sp.u1 = sp.v1 = 1;
        sp.q[0] = f.p[0], sp.q[1] = f.p[3], sp.q[2] = f.p[2], sp.q[3] = f.p[1]; // u: old -> new, v: a -> b
        const glm::vec3 mid = 0.25f * (f.p[0] + f.p[1] + f.p[2] + f.p[3]);
        sp.depth = glm::dot(mid - camera.position, fwd);
        if (sp.depth < 16.0f) continue;
        sp.mat = d.material ? &*d.material : nullptr;
        sp.refracts = sp.mat && sp.mat->distort && sp.mat->distortScale > 0;
        sp.tex = sp.mat ? sp.mat->texture : d.texture ? d.texture : kRibbonTexture;
        const bool alpha = sp.mat ? (sp.mat->distort || !sp.mat->additive) : d.alphaBlend;
        sp.blend = uint8_t(alpha ? Blend::Alpha : Blend::Additive);
        auto edge = [&](float fade) {
            const float span = std::max(1e-3f, 1.0f - d.startFade);
            return scaleRgba(lerpRgba(d.rgba, d.rgba2, std::clamp((fade - d.startFade) / span, 0.0f, 1.0f)), 1.0f - fade, alpha);
        };
        sp.corner[0] = sp.corner[3] = edge(f.fadeOld), sp.corner[1] = sp.corner[2] = edge(f.fadeNew);
        sprites.push_back(sp);
    }
    // Lightning / beams (0x531770 Lightning_DrawStrip): `segments` steps from a to b; per step the core and glow colours / widths (constant
    // for kind 0, along the bolt for 2, colours and widths along for 3), points jittered across the view by the jag
    // (random, re-drawn every frame) and wave amplitudes under a sine envelope [I: the exe's sine-table indexing];
    // camera-facing bands, glow under core; faded by life, fade in / out and below 896 units of view depth (0x531B40).
    auto hash = [](uint32_t x) { x ^= x >> 16, x *= 0x7FEB352Du, x ^= x >> 15, x *= 0x846CA68Bu, x ^= x >> 16; return x; };
    for (const auto& bt : bolts_) {
        const LightningDef& d = *bt.def;
        glm::vec3 a = bt.a, b = bt.b;
        const float len = glm::length(b - a);
        if (len < 1) continue;
        if (d.speed > 0) { // moving section (prim +0x70 / +0x72 length, flag 0x200): tracers
            const float head = d.speed * 0.5f * float(bt.age), tail = std::max(0.0f, head - d.length);
            if (tail >= len) continue;
            const glm::vec3 dir = (b - a) / len;
            b = a + dir * std::min(head, len), a += dir * tail;
        }
        float k = 1;
        if (bt.age < 2 * d.fadeIn) k = float(bt.age) / float(2 * d.fadeIn);
        else if (bt.fadeOut >= 0) k = d.fadeOut ? float(bt.fadeOut) / float(2 * d.fadeOut) : 0.0f;
        else if (bt.left >= 0 && bt.left < 2 * d.fadeOut) k = float(bt.left) / float(2 * d.fadeOut);
        if (k <= 0) continue;
        const int n = d.segments;
        const uint32_t frame = uint32_t(bt.age / 2), phase = hash(bt.id);
        std::vector<glm::vec3> pts(size_t(n) + 1);
        for (int i = 0; i <= n; ++i) {
            const float t = float(i) / float(n), env = std::sin(3.14159265f * t);
            const uint32_t h = hash(bt.id * 7919u + frame * 131u + uint32_t(i));
            const float jx = (float(h & 0xFFFF) / 65535.0f - 0.5f) * d.jag, jy = (float(h >> 16) / 65535.0f - 0.5f) * d.jag;
            const float wv = d.wave * std::sin(6.2831853f * (t + float(phase & 0xFFF) / 4096.0f + 0.05f * float(bt.age)));
            pts[size_t(i)] = glm::mix(a, b, t) + (right * (jx + wv) + up * jy) * env;
        }
        auto zfade = [&](const glm::vec3& p) { return std::clamp((glm::dot(p - camera.position, fwd) * 16.0f - 6144.0f) / 8192.0f, 0.0f, 1.0f); };
        for (int band = 0; band < 2; ++band) { // 0 glow (outer), 1 core
            const uint32_t c0 = band ? d.core : d.outer, c1 = d.kind ? (band ? d.core2 : d.outer2) : c0;
            const float w0 = band ? d.width : d.glow, w1 = d.kind == 3 ? (band ? d.width2 : d.glow2) : w0;
            if (w0 <= 0 && w1 <= 0) continue;
            const uint32_t tex = band ? (d.texture ? d.texture : kRibbonTexture) : (d.texture2 ? d.texture2 : kRibbonTexture);
            for (int i = 0; i < n; ++i) {
                const glm::vec3 p0 = pts[size_t(i)], p1 = pts[size_t(i) + 1];
                const glm::vec3 mid = 0.5f * (p0 + p1);
                const float depth = glm::dot(mid - camera.position, fwd);
                if (depth < 16.0f) continue;
                glm::vec3 side = glm::cross(p1 - p0, mid - camera.position);
                if (glm::dot(side, side) < 1e-6f) continue;
                side = glm::normalize(side) * 0.5f;
                const float t0 = float(i) / float(n), t1 = float(i + 1) / float(n);
                Sprite sp{};
                // 0x531E4A..0x531E7B, 0x532E06..0x532EA9: U across the strip, V advances along it.
                // Texture 131 is transparent at both U edges; running U along each step cuts the beam into dots.
                sp.quad = true, sp.pull = 1, sp.u1 = 1, sp.tex = tex;
                sp.v1 = float(i) * d.vStep, sp.v0 = float(i + 1) * d.vStep;
                sp.depth = depth - float(band); // core drawn after (over) the glow
                sp.blend = uint8_t(d.alphaBlend ? Blend::Alpha : Blend::Additive);
                const float wa = glm::mix(w0, w1, t0), wb = glm::mix(w0, w1, t1);
                sp.q[0] = p0 + side * wa, sp.q[1] = p0 - side * wa, sp.q[2] = p1 - side * wb, sp.q[3] = p1 + side * wb;
                const uint32_t ca = scaleRgba(lerpRgba(c0, c1, t0), k * zfade(p0), d.alphaBlend);
                const uint32_t cb = scaleRgba(lerpRgba(c0, c1, t1), k * zfade(p1), d.alphaBlend);
                sp.corner[0] = sp.corner[1] = ca, sp.corner[2] = sp.corner[3] = cb;
                sprites.push_back(sp);
            }
        }
    }
    // 0x52B000 queues one key per particle, (particle +0x0C group << 16) | (0xFFFF - (view z + bias) / 2), sorted ascending by
    // 0x54BEB0 and drawn in that order by 0x54BAB0 / 0x54AEC0: group by group (lowest first), each back to front.
    // Both backends snapshot scene colour once, before FX. Composite refraction against that
    // background first: a later heat-haze quad would paste the original background over flames
    // already drawn (Manor staircase). Keep the authored order within each pass.
    std::stable_sort(sprites.begin(), sprites.end(), [](const Sprite& a, const Sprite& b) {
        if (a.refracts != b.refracts) return a.refracts;
        return a.group != b.group ? a.group < b.group : a.depth > b.depth;
    });
    vertices.reserve(sprites.size() * 6);
    for (const auto& s : sprites) {
        const float cs = std::cos(s.rot), sn = std::sin(s.rot);
        const glm::vec3 ax = s.flat ? glm::vec3(1, 0, 0) : right, ay = s.flat ? glm::vec3(0, 1, 0) : up;
        const glm::vec3 rx = (ax * cs + ay * sn) * s.hw, ry = (ay * cs - ax * sn) * s.hh;
        glm::vec3 q[4] = {s.c - rx - ry, s.c + rx - ry, s.c + rx + ry, s.c - rx + ry};
        if (s.quad) std::copy(std::begin(s.q), std::end(s.q), q);
        if (s.pull != 1.0f)
            for (auto& v : q) v = camera.position + (v - camera.position) * s.pull;
        const float uv[4][2] = {{s.u0, s.v1}, {s.u1, s.v1}, {s.u1, s.v0}, {s.u0, s.v0}};
        render::FxBatch b{uint32_t(vertices.size()), 0, s.tex, s.blend};
        if (s.mat && s.mat->distort) b.normalId = s.mat->normal, b.distort = s.mat->distortScale;
        else if (s.mat && s.mat->lit) {
            b.normalId = s.mat->normal, b.lit = true, b.litLow = s.mat->litLow, b.litHigh = s.mat->litHigh;
            if (s.lights)
                for (int c = 0; c < 3; ++c) b.light0[c] = s.lights[0][c], b.light1[c] = s.lights[1][c];
        } else if (s.mat) b.softScale = s.mat->softScale, b.softBias = s.mat->softBias;
        // Lit sprites' frame as tru.exe's particle vertices carry it: normal toward the viewer (d(pos)/du x -d(pos)/dv),
        // tangent -d(pos)/du; the shader's binormal cross(tangent, normal) is then -d(pos)/dv.
        uint32_t normal = 0, tangent = 0;
        if (b.lit) {
            const glm::vec3 du = (q[1] - q[0]) * (s.u1 >= s.u0 ? 1.0f : -1.0f), dv = (q[0] - q[3]) * (s.v1 >= s.v0 ? 1.0f : -1.0f);
            auto pack = [](glm::vec3 v) {
                const float len = glm::length(v);
                if (len < 1e-6f) return 0u;
                v /= len;
                uint32_t r = 0;
                for (int c = 0; c < 3; ++c) r |= uint32_t(uint8_t(int8_t(std::lround(std::clamp(v[c], -1.0f, 1.0f) * 127.0f)))) << (8 * c);
                return r;
            };
            normal = pack(glm::cross(du, -dv)), tangent = pack(-du);
        }
        const auto& l = batches.empty() ? b : batches.back();
        if (batches.empty() || l.textureId != b.textureId || l.blend != b.blend || l.normalId != b.normalId ||
            l.distort != b.distort || l.softScale != b.softScale || l.softBias != b.softBias || l.lit != b.lit ||
            l.litLow != b.litLow || l.litHigh != b.litHigh || !std::equal(l.light0, l.light0 + 3, b.light0) ||
            !std::equal(l.light1, l.light1 + 3, b.light1))
            batches.push_back(b);
        for (int i : {0, 1, 2, 0, 2, 3})
            vertices.push_back({{q[i].x, q[i].y, q[i].z}, {uv[i][0], uv[i][1]}, s.quad ? s.corner[i] : s.rgba, normal, tangent});
        batches.back().count += 6;
    }
}

uint64_t System::checksum() const {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) {
        for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 1099511628211ull;
    };
    for (const auto& p : particles_) mix(&p.pos, sizeof p.pos), mix(&p.age, sizeof p.age), mix(&p.frame, sizeof p.frame);
    for (const auto& g : glows_) mix(&g.pos, sizeof g.pos), mix(&g.age, sizeof g.age), mix(&g.rot, sizeof g.rot);
    for (const auto& l : lights_) mix(&l.pos, sizeof l.pos), mix(&l.age, sizeof l.age);
    return h;
}

std::string System::inventory() const {
    std::map<std::tuple<int32_t, std::string, std::string, long>, int> n;
    auto add = [&](int32_t owner, const std::shared_ptr<const ObjectFx>& fx, const char* kind, const auto* def, const auto& defs) {
        ++n[{owner, fx ? fx->name : std::string("?"), kind, def && !defs.empty() ? long(def - defs.data()) : -1L}];
    };
    for (const auto& e : emitters_) add(e.owner, e.fx, "emitter", e.def, e.fx->particles);
    for (const auto& p : particles_) add(p.owner, p.fx, "particle", p.def, p.fx->particles);
    for (const auto& g : glows_) add(g.owner, g.fx, "glow", g.def, g.fx->glows);
    for (const auto& l : lights_) add(l.owner, l.fx, "light", l.def, l.fx->lights);
    for (const auto& f : filters_) add(f.owner, f.fx, "filter", f.def, f.fx->filters);
    for (const auto& r : ribbons_) add(r.owner, r.fx, "ribbon", r.def, r.fx->ribbons);
    for (const auto& b : bolts_) add(b.owner, b.fx, "bolt", b.def, b.fx->bolts);
    std::string out;
    for (const auto& [k, c] : n) {
        const auto& [owner, name, kind, idx] = k;
        out += std::to_string(owner) + ' ' + name + ' ' + kind + ' ' + std::to_string(idx) + ' ' + std::to_string(c) + '\n';
    }
    return out;
}

void System::lights(std::vector<LiveLight>& out) const {
    out.clear();
    for (const auto& l : lights_) {
        const LightDef& d = *l.def;
        // Record colour / radius win over the DTP's (0x5C35D0 LIGHT_CreateDynamic takes them as arguments); colour -> colour2 and radius ->
        // radius2 over a timed light's life, fades by +0x18 fadeInFrames / +0x1A fadeOutFrames frames [I: the timed update 0x5463E0 FX_UpdateTimedLight not decoded].
        const float total = float(l.age + std::max(0, l.life)), t = l.life < 0 || total <= 0 ? 0.0f : float(l.age) / total;
        glm::vec3 c = glm::mix(d.colour, d.colour2 != glm::vec3(0) ? d.colour2 : d.colour, t);
        float k = 1;
        if (d.fadeIn > 0 && l.age < 2 * d.fadeIn) k = float(l.age) / float(2 * d.fadeIn);
        if (l.fadeOut >= 0) k *= d.fadeOut > 0 ? float(l.fadeOut) / float(2 * d.fadeOut) : 0.0f;
        else if (d.fadeOut > 0 && l.life >= 0 && l.life < 2 * d.fadeOut) k *= float(l.life) / float(2 * d.fadeOut);
        const float r = d.radius > 0 ? (d.radius2 > 0 ? glm::mix(d.radius, d.radius2, t) : d.radius) : d.dtp ? d.dtp->radius : 0;
        out.push_back({l.pos, l.dir, c * k, r, d.dtp ? &*d.dtp : nullptr, l.owner, l.life < 0});
    }
}

void System::screenFilter(const glm::vec3& camera, const glm::vec3& player, render::ScreenFilter& out,
                          const glm::mat4* viewProj, const std::function<bool(const glm::vec3&)>& visible,
                          std::span<const std::pair<const FilterResource*, float>> extra, FogSum* fog,
                          std::span<const std::pair<const FilterResource*, float>> direct) const {
    out = {};
    if (filters_.empty() && extra.empty() && direct.empty()) return;
    // tru.exe sums each running filter's resource x weight into the effects' accumulators (0x516E70 PCColorDOFEffect_Accumulate ColorDOF,
    // 0x51AAB0 PCFinishEffect_Accumulate Finish; tables: + round(t x w), saturating at 255) and fills what the weights leave below 1 with the
    // identity (0x517570 PCColorDOFEffect_FillIdentity, 0x51AE50 PCFinishEffect_FillIdentity).
    using Acc = std::array<float, 256 * 9>;
    Acc m1{}, m2{}, mf{};
    std::array<float, 256> curve{};
    float wA = 0, wM1 = 0, wDof = 0, wF = 0, dofNear = 0, dofFar = 0, blurA = 0, alphaA = 0, blurC = 0, amountC = 0;
    float wFb = 0, fbKeep = 0, fbAmount = 0, fbBlur = 0, fbZoomX = 0, fbZoomY = 0, fbAngle = 0, noiseAlpha = 0, noiseCells = 0, wN = 0;
    glm::vec3 tint(0), fbColour(0), noiseColour(0);
    auto rgb = [](uint32_t c) { return glm::vec3(float(c & 0xFF), float((c >> 8) & 0xFF), float((c >> 16) & 0xFF)) / 255.0f; };
    auto add = [](Acc& acc, const FilterResource::Matrix& m, float w) {
        for (size_t i = 0; i < acc.size(); ++i) acc[i] += float(m[i]) * w;
    };
    auto identity = [](Acc& acc, float w) { // diagonal tables 0, 4, 8
        if (w > 0)
            for (int c = 0; c < 3; ++c)
                for (int x = 0; x < 256; ++x) acc[size_t(4 * c * 256 + x)] += float(x) * w;
    };
    // colorDofOn: tru.exe 0x516E70 PCColorDOFEffect_Accumulate drops every resource's ColorDOF block unless the EnableDepthOfField display
    // setting is on (colorDofEnabled); the direct span (Enhanced cutscene DOF) always draws it.
    auto accumulate = [&](const FilterResource& r, float w, bool colorDofOn) {
        if (r.feedback) { // 0x51A190 PCFeedbackEffect_Accumulate
            wFb += w, fbKeep += r.fbKeep * w, fbAmount += r.fbAmount * w, fbBlur += r.fbBlur * w;
            fbZoomX += r.fbZoomX * w, fbZoomY += r.fbZoomY * w, fbAngle += r.fbAngle * w, fbColour += rgb(r.fbColour) * w;
        }
        if (r.noise) wN += w, noiseAlpha += r.noiseAlpha * w, noiseCells += r.noiseCells * w, noiseColour += rgb(r.noiseColour) * w; // 0x51B110 PCNoiseEffect_Accumulate
        if (r.colorDof && colorDofOn) {
            wA += w, blurA += r.blur * w, alphaA += r.alpha * w;
            tint += glm::vec3(float(r.tint & 0xFF), float((r.tint >> 8) & 0xFF), float((r.tint >> 16) & 0xFF)) * w;
            add(m2, r.m2, w);
            if (r.matrix1) wM1 += w, add(m1, r.m1, w);
            if (r.dof) {
                wDof += w, dofNear += r.dofNear * w, dofFar += r.dofFar * w;
                for (size_t k = 0; k < 256; ++k) curve[k] += float(r.dofCurve[k]) * w;
            }
        }
        if (r.finish) {
            blurC += r.finishBlur * w, amountC += r.finishAmount * w;
            if (r.finishCurves) {
                wF += w;
                if (r.finishFull) add(mf, r.mf, w);
                else identity(mf, w);
            }
        }
    };
    // 0x5D9F90 GAMELOOP_FillMainScene queues the unit's own / water filters (0x5C7CA0 -> 0x5C78A0 Unit_ApplyOwnScreenFilter) before the effects'
    // (0x548CF0 FX_DrawEffects -> 0x5469A0 FX_DrawScreenFilter), each through 0x52C480 ScreenFilter_QueueResource, which keeps the first five
    // non-zero weights of the frame and drops the rest; 0x52C4C0 ScreenFilter_FlushQueued then hands them to the device (vfunc 0x5C). The
    // effects' filters queue in the draw list's order, oldest first [I: 0x52B130 FX_InsertEffect links each new prim behind the update list's
    // head, and 0x547220 rebuilds the draw list reversed]. Tints are drawn as quads, not queued.
    constexpr int kQueuedFilters = 5;
    int queued = 0;
    for (const auto& [r, w] : extra)
        if (r && w > 0 && queued < kQueuedFilters) accumulate(*r, w, colorDofEnabled), ++queued;
    for (const auto& f : filters_) {
        // Weight (0x5469A0 FX_DrawScreenFilter): intensity x fade in / out x (1 - d^2 / radius^2), d from mix(camera, player) to the owner.
        const FilterDef& d = *f.def;
        const int32_t in = 2 * std::max<int16_t>(0, d.fadeIn), fade = 2 * std::max<int16_t>(0, d.fadeOut);
        float k = 1; // fade in / out
        if (f.age < in) k = float(f.age) / float(in);
        else if (f.holdEnd >= 0 && f.age > f.holdEnd) k = fade ? std::max(0.0f, 1.0f - float(f.age - f.holdEnd) / float(fade)) : 0.0f;
        if (!d.resource && !d.other) { // a tint (0x52B860 FX_DrawScreenTintQuad): the record colour over the screen, mode 1 (alpha 0x80) added, else blended
            const float a = float(d.rgba >> 24) / 128.0f * k;
            if ((d.rgba >> 24) == 0x80) {
                const glm::vec3 c = rgb(d.rgba) * a;
                for (int i = 0; i < 3; ++i) out.tintAdd[i] += c[i];
            } else if (a > 0) { // successive alpha tints compose over each other
                const glm::vec3 c = rgb(d.rgba);
                const float keep = 1 - std::min(a, 1.0f);
                for (int i = 0; i < 3; ++i) out.tintMix[i] = out.tintMix[i] * keep + c[i] * std::min(a, 1.0f);
                out.tintMix[3] = 1 - (1 - out.tintMix[3]) * keep;
            }
            continue;
        }
        float w = k;
        if (d.radius > 0) {
            const glm::vec3 v = glm::mix(camera, player, d.playerMix) - f.pos;
            w *= std::max(0.0f, 1.0f - glm::dot(v, v) / (d.radius * d.radius));
        }
        if (d.screen != 0) { // sun glares (record +0x18): by the owner's distance from the screen centre, occlusion-faded
            if (!viewProj) continue;
            const glm::vec4 clip = *viewProj * glm::vec4(f.pos, 1);
            if (clip.w <= 16.0f) continue;
            const float r2 = glm::length(glm::vec2(clip) / clip.w); // x / 512, y / 448 of the 1024 x 896 screen
            w *= std::max(0.0f, 1.0f - r2 / 0.65f / d.screen);
            const bool seen = !visible || visible(f.pos); // 0x535C50 FX_ScreenFilterOwnerVisible; the fade moves 0.25 per 30 Hz frame [I: 60 fps]
            f.hidden = std::clamp(f.hidden + (seen ? -0.125f : 0.125f), 0.0f, 1.0f);
            w *= 1 - f.hidden;
        }
        if (w <= 0) continue;
        if (d.material) { // 0x546340 FX_DrawFilterSecondEffect: alpha = record alpha x weight (no intensity), 0x53EF30's quad
            render::ScreenOverlay& o = out.overlays.emplace_back();
            const FilterMaterial& m = *d.material;
            o.kind = m.kind, o.texture = m.texture, o.normal = m.normal;
            const glm::vec3 c = rgb(d.rgba);
            for (int i = 0; i < 3; ++i) o.colour[i] = c[i];
            o.colour[3] = float(std::min(std::lround(float(d.rgba >> 24) * w), 255L)) / 255.0f;
            std::copy_n(m.params, 12, o.params);
        }
        if (d.resource && queued < kQueuedFilters) { // 0x52C480 ScreenFilter_QueueResource(resource, intensity x weight)
            w *= d.intensity;
            if (w <= 0) continue;
            ++queued;
            accumulate(*d.resource, w, colorDofEnabled);
            if (fog) fog->add(*d.resource, w);
        }
    }
    // Submitted straight to the device after the flush (0x4547D0 Cinematic_ApplyDofFilter: vfunc 0x5C, weight 1), outside the queue.
    for (const auto& [r, w] : direct)
        if (r && w > 0) accumulate(*r, w, true);
    identity(m1, 1.0f - wM1), identity(m2, 1.0f - wA), identity(mf, 1.0f - wF);
    tint += glm::vec3(255.0f * std::max(0.0f, 1.0f - wA));
    out.colourMatrix = wM1 > 0, out.dof = wDof > 0, out.finishMatrix = wF > 0;
    out.alphaA = std::min(alphaA, 1.0f), out.blurA = std::min(blurA, 4.0f);
    for (int c = 0; c < 3; ++c) out.tintA[c] = std::min(tint[c], 255.0f) / 255.0f;
    if (wDof > 0 && dofFar != dofNear) { // DOF range: weighted mean (the scene's default range for the rest is [U])
        out.dofScale = wDof / (dofFar - dofNear), out.dofBias = -dofNear / (dofFar - dofNear);
    }
    out.blurC = std::min(blurC, 4.0f), out.amountC = std::min(amountC, 2.0f) * 0.5f; // vertex alpha f x 127.5 (0x51AEF0 cdc::PCFinishEffect::EffectDrawable::Draw)
    if (wFb > 0) { // the rest of the weight keeps the scene as it is [I: the exe's accumulators start at 0]
        const float rest = std::max(0.0f, 1.0f - wFb);
        out.feedbackKeep = std::min(fbKeep + rest, 1.0f), out.feedbackAmount = std::min(fbAmount, 1.0f);
        out.feedbackBlur = std::min(fbBlur, 4.0f);
        out.feedbackZoom[0] = std::min(fbZoomX + rest, 4.0f), out.feedbackZoom[1] = std::min(fbZoomY + rest, 4.0f);
        out.feedbackAngle = std::clamp(fbAngle, -1.0f, 1.0f);
        const glm::vec3 c = fbColour / wFb;
        for (int i = 0; i < 3; ++i) out.feedbackColour[i] = c[i];
    }
    if (noiseAlpha > 0) {
        out.noiseAlpha = std::min(noiseAlpha, 255.0f) / 255.0f, out.noiseCells = std::min(noiseCells, 255.0f);
        const glm::vec3 c = noiseColour / wN;
        for (int i = 0; i < 3; ++i) out.noiseColour[i] = std::min(c[i], 1.0f);
        out.noiseSeed = filters_.empty() ? 0.0f : float(filters_.front().age % 997); // 0x51B1D0 cdc::PCNoiseEffect::EffectDrawable::EffectDrawable re-rolls every frame
    }
    auto byte = [](float v) { return uint8_t(std::clamp(std::lround(v), 0L, 255L)); };
    const Acc* mats[3] = {&m1, &m2, &mf};
    for (int m = 0; m < 3; ++m)
        for (int c = 0; c < 3; ++c)
            for (int x = 0; x < 256; ++x) {
                uint8_t* p = &out.lut[size_t(((3 * m + c) * 256 + x) * 4)];
                for (int o = 0; o < 3; ++o) p[o] = byte((*mats[m])[size_t((3 * c + o) * 256 + x)]);
                p[3] = 255;
            }
    for (int x = 0; x < 256; ++x) {
        uint8_t* p = &out.lut[size_t((9 * 256 + x) * 4)];
        p[0] = p[1] = p[2] = byte(curve[size_t(x)]), p[3] = 255;
    }
}

void Library::loadTextures(const cdc::Drm& drm, const std::string& name, const std::vector<uint32_t>& ids,
                           std::vector<std::string>* warnings) {
    for (const uint32_t id : ids) {
        if (textureIds_.contains(id)) continue;
        for (const auto& s : drm.sections)
            if (s.type == cdc::SectionType::Texture && s.id == id) {
                std::string why;
                if (auto t = formats::decodeTexture(s, &why)) {
                    t->origin = "pc-w\\" + name + ".drm#fx texture " + std::to_string(id);
                    textures_.push_back(std::move(*t));
                    textureIds_.insert(id);
                } else if (warnings) warnings->push_back(name + ": fx texture " + std::to_string(id) + ": " + why);
                break;
            }
    }
}

std::shared_ptr<const ObjectFx> Library::get(const std::string& name, std::vector<std::string>* warnings) {
    if (const auto it = objects_.find(name); it != objects_.end()) return it->second.fx;
    Entry& e = objects_[name];
    try {
        const auto shared = bigfile_.objectDrm(name);
        if (!shared) return nullptr;
        const cdc::Drm& drm = *shared;
        e.flags = formats::objectFlags(drm);
        // Object data block (object section +0 -> ObjectBase, +0xC8 -> data, as game::loadWeapon reads it).
        if (const auto obj = std::find_if(drm.sections.begin(), drm.sections.end(), [](const auto& s) { return s.type == cdc::SectionType::Object; });
            obj != drm.sections.end())
            if (const int base = objectDtp(drm, *obj, 0); base >= 0) {
                const auto ptrs = cdc::sectionPointers(drm, uint32_t(base));
                if (const auto it = ptrs.find(0xC8); it != ptrs.end()) {
                    const auto d = drm.sections[it->second.section].data;
                    if (it->second.offset < d.size()) e.data.assign(d.begin() + it->second.offset, d.end());
                }
            }
        auto fx = parseObjectFx(drm, warnings);
        if (!fx || (fx->particles.empty() && fx->glows.empty() && fx->lights.empty() && fx->events.empty() && fx->clips.empty()))
            return nullptr;
        loadTextures(drm, name, fx->textureIds(), warnings);
        if (fx->usesGlowTexture() && !textureIds_.contains(kRibbonTexture)) // particle.drm: always loaded by the exe (0x5D4090 FX_LoadParticleObjects)
            if (auto p = bigfile_.read("pc-w\\particle.drm")) loadTextures(cdc::parseDrm(std::move(*p)), "particle", {kGlowTexture, kRibbonTexture}, warnings);
        fx->drm = shared, fx->name = name;
        e.fx = std::make_shared<const ObjectFx>(std::move(*fx));
    } catch (const std::exception& ex) {
        if (warnings) warnings->push_back("pc-w\\" + name + ".drm effects: " + ex.what());
    }
    return e.fx;
}

const std::vector<PointSet>& Library::pointSets(const cdc::Drm& unit, const std::string& unitName,
                                               std::vector<std::string>* warnings) {
    if (const auto it = pointSets_.find(unitName); it != pointSets_.end()) return it->second;
    auto& sets = pointSets_[unitName];
    sets = parsePointSets(unit, warnings);
    // 0x53F200 creates an instance per set. Streaming out the bedroom must not
    // extinguish the adjoining hall's fire with the same authored id (e.g. 50099).
    for (auto& s : sets) s.owner = nextPointOwner_++;
    std::set<const ObjectFx*> seen;
    for (const auto& s : sets)
        if (seen.insert(s.fx.get()).second) {
            loadTextures(unit, unitName, s.fx->textureIds(), warnings);
            if (s.fx->usesGlowTexture() && !textureIds_.contains(kRibbonTexture))
                if (auto p = bigfile_.read("pc-w\\particle.drm")) loadTextures(cdc::parseDrm(std::move(*p)), "particle", {kGlowTexture, kRibbonTexture}, warnings);
        }
    return sets;
}

const PointSet* Library::effectList(const cdc::Drm& unit, const std::string& unitName, uint32_t listId,
                                   std::vector<std::string>* warnings) {
    const auto key = std::make_pair(unitName, listId);
    if (const auto it = lists_.find(key); it != lists_.end()) return it->second ? &*it->second : nullptr;
    auto& l = lists_[key] = parseEffectList(unit, listId, warnings);
    if (!l) return nullptr;
    loadTextures(unit, unitName, l->fx->textureIds(), warnings);
    if (l->fx->usesGlowTexture() && !textureIds_.contains(kRibbonTexture))
        if (auto p = bigfile_.read("pc-w\\particle.drm")) loadTextures(cdc::parseDrm(std::move(*p)), "particle", {kGlowTexture, kRibbonTexture}, warnings);
    return &*l;
}

uint32_t Library::flags(const std::string& name) const {
    const auto it = objects_.find(name);
    return it == objects_.end() ? 0 : it->second.flags;
}

uint16_t Library::dataU16(const std::string& name, uint32_t off) {
    get(name);
    const auto& d = objects_[name].data;
    return rd<uint16_t>(d, off);
}

const WeatherDef* Library::weather(const std::string& name, std::vector<std::string>* warnings) {
    const auto fx = get(name, warnings);
    Entry& e = objects_[name];
    if (!e.weatherRead) {
        e.weatherRead = true;
        e.weather = parseWeatherDef(e.data);
        if (e.weather && fx && fx->drm)
            loadTextures(*fx->drm, name, {e.weather->textures.begin(), e.weather->textures.end()}, warnings);
    }
    return e.weather ? &*e.weather : nullptr;
}

} // namespace ou::fx
