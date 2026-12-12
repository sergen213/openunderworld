// CPU evaluation of a material's SM3 composite pixel program on a canonical unlit surface (materialEmissive).
// Background: docs/audit/RT_GI_ASSESSMENT_2026-12.md (material audit); consumer: VkRenderer GpuMesh::emissive.
#include "formats/Shader.hpp"
#include "scene/Assets.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <set>

namespace ou::formats::d3d9 {
namespace {

using V4 = std::array<float, 4>;

struct Vm {
    V4 r[32]{}, v[16]{}, c[256]{}, oC{};
    bool b[16]{};
    bool cube[16]{}, normal[16]{};
    uint16_t dark = 0;     // sampler registers forced to read 0 (dependency probe)
    uint16_t albedoRegs = 0; // category-1 material samplers read `albedo` (probe of how the emission scales)
    V4 albedo{1, 1, 1, 1};
    const scene::Material* m = nullptr;

    V4 fetch(const Src& s) const {
        V4 a{};
        switch (s.type) {
        case Reg::Temp: a = r[s.num & 31]; break;
        case Reg::Input: a = v[s.num & 15]; break;
        case Reg::Const: a = c[s.num & 255]; break;
        case Reg::ConstBool: a = {float(b[s.num & 15]), 0, 0, 0}; break;
        case Reg::Misc: a = {1, 1, 1, 1}; break; // vFace = front facing (vPos unused by the composite programs)
        default: break;
        }
        V4 raw, o;
        for (int i = 0; i < 4; ++i) raw[i] = a[(s.swizzle >> (2 * i)) & 3];
        for (int i = 0; i < 4; ++i) {
            float x = raw[i];
            switch (s.mod) {
            case 1: x = -x; break;
            case 2: x -= 0.5f; break;
            case 3: x = -(x - 0.5f); break;
            case 4: x = 2 * (x - 0.5f); break;
            case 5: x = -2 * (x - 0.5f); break;
            case 6: x = 1 - x; break;
            case 7: x *= 2; break;
            case 8: x *= -2; break;
            case 9: x /= raw[2]; break;
            case 10: x /= raw[3]; break;
            case 11: x = std::fabs(x); break;
            case 12: x = -std::fabs(x); break;
            default: break;
            }
            o[i] = x;
        }
        return o;
    }

    // Neutral textures, see materialEmissive.
    V4 sample(int reg) const {
        if (reg == 15) return {0, 0, 0, 0}; // AttenuationSampler: fog row 0 = no fog (its light rows only feed lights, all off)
        if (reg >= 11) return {1, 1, 1, 1}; // modulation maps (cookies / PSSM): white, reached only under light branches
        if (dark >> reg & 1) return {0, 0, 0, 0};
        if (albedoRegs >> reg & 1) return albedo;
        if (cube[reg]) return {0, 0, 0, 0}; // environment cube: probe term off
        for (const auto& s : m->samplers)
            if (s.reg == reg) {
                if (s.source == 1) return {0, 0, 0, 0}; // back / depth buffer
                if (s.source == 2) {                     // instance: light map (cls 1) and blend masks (cls 3) 0, occlusion 1
                    const float t = s.cls == 1 || s.cls == 3 ? 0.0f : 1.0f;
                    return {t, t, t, t};
                }
                break;
            }
        if (normal[reg]) return {0.5f, 0.5f, 1, 1};
        return {1, 1, 1, 1};
    }

    // False on an instruction this evaluator does not implement (loops, calls, predication, relative addressing, ...).
    bool run(const Program& p) {
        const auto& ins = p.instructions;
        auto skip = [&](size_t i, bool toElse) {
            int d = 0;
            for (size_t k = i + 1; k < ins.size(); ++k) {
                if (ins[k].op == If || ins[k].op == IfC) ++d;
                else if (ins[k].op == EndIf) {
                    if (d == 0) return k;
                    --d;
                } else if (ins[k].op == Else && d == 0 && toElse) return k;
            }
            return ins.size();
        };
        for (size_t pc = 0; pc < ins.size(); ++pc) {
            const auto& in = ins[pc];
            const auto& s = in.src;
            if (in.predicated) return false;
            for (const auto& x : s)
                if (x.relative) return false;
            switch (in.op) {
            case Nop: case Dcl: case DefB: case DefI: case EndIf: case TexKill: continue;
            case Def: std::memcpy(c[in.dst.num & 255].data(), in.value, 16); continue;
            case If:
                if (!b[s[0].num & 15]) pc = skip(pc, true);
                continue;
            case IfC: {
                const float a = fetch(s[0])[0], q = fetch(s[1])[0];
                bool t = false;
                switch (in.control) {
                case 1: t = a > q; break;
                case 2: t = a == q; break;
                case 3: t = a >= q; break;
                case 4: t = a < q; break;
                case 5: t = a != q; break;
                case 6: t = a <= q; break;
                default: return false;
                }
                if (!t) pc = skip(pc, true);
                continue;
            }
            case Else: pc = skip(pc, false); continue;
            default: break;
            }
            if (!in.hasDst) return false;
            V4 a{}, q{}, w{}, o{};
            const bool tex = in.op == Tex || in.op == TexLdl || in.op == TexLdd;
            if (!tex) {
                if (s.size() > 0) a = fetch(s[0]);
                if (s.size() > 1) q = fetch(s[1]);
                if (s.size() > 2) w = fetch(s[2]);
            }
            switch (in.op) {
            case Mov: case MovA: o = a; break;
            case Add: for (int i = 0; i < 4; ++i) o[i] = a[i] + q[i]; break;
            case Sub: for (int i = 0; i < 4; ++i) o[i] = a[i] - q[i]; break;
            case Mad: for (int i = 0; i < 4; ++i) o[i] = a[i] * q[i] + w[i]; break;
            case Mul: for (int i = 0; i < 4; ++i) o[i] = a[i] * q[i]; break;
            case Rcp: for (int i = 0; i < 4; ++i) o[i] = a[i] == 0 ? 3.4e38f : 1 / a[i]; break;
            case Rsq: for (int i = 0; i < 4; ++i) o[i] = a[i] == 0 ? 3.4e38f : 1 / std::sqrt(std::fabs(a[i])); break;
            case Dp3: o.fill(a[0] * q[0] + a[1] * q[1] + a[2] * q[2]); break;
            case Dp4: o.fill(a[0] * q[0] + a[1] * q[1] + a[2] * q[2] + a[3] * q[3]); break;
            case Dp2Add: o.fill(a[0] * q[0] + a[1] * q[1] + w[0]); break;
            case Min: for (int i = 0; i < 4; ++i) o[i] = std::min(a[i], q[i]); break;
            case Max: for (int i = 0; i < 4; ++i) o[i] = std::max(a[i], q[i]); break;
            case Slt: for (int i = 0; i < 4; ++i) o[i] = a[i] < q[i]; break;
            case Sge: for (int i = 0; i < 4; ++i) o[i] = a[i] >= q[i]; break;
            case Exp: for (int i = 0; i < 4; ++i) o[i] = std::exp2(a[i]); break;
            case Log: for (int i = 0; i < 4; ++i) o[i] = a[i] == 0 ? -3.4e38f : std::log2(std::fabs(a[i])); break;
            case Lrp: for (int i = 0; i < 4; ++i) o[i] = a[i] * (q[i] - w[i]) + w[i]; break;
            case Frc: for (int i = 0; i < 4; ++i) o[i] = a[i] - std::floor(a[i]); break;
            case Pow: for (int i = 0; i < 4; ++i) o[i] = std::pow(std::fabs(a[i]), q[i]); break;
            case Crs: o = {a[1] * q[2] - a[2] * q[1], a[2] * q[0] - a[0] * q[2], a[0] * q[1] - a[1] * q[0], 0}; break;
            case Sgn: for (int i = 0; i < 4; ++i) o[i] = float((a[i] > 0) - (a[i] < 0)); break;
            case Abs: for (int i = 0; i < 4; ++i) o[i] = std::fabs(a[i]); break;
            case Nrm: {
                const float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]), k = l > 0 ? 1 / l : 0;
                for (int i = 0; i < 4; ++i) o[i] = a[i] * k;
                break;
            }
            case SinCos: o = {std::cos(a[0]), std::sin(a[0]), 0, 0}; break;
            case Cmp: for (int i = 0; i < 4; ++i) o[i] = a[i] >= 0 ? q[i] : w[i]; break;
            case Dsx: case Dsy: o = {0, 0, 0, 0}; break; // constant surface
            case Tex: case TexLdl: case TexLdd: {
                const V4 t = sample(s[1].num & 15);
                for (int i = 0; i < 4; ++i) o[i] = t[(s[1].swizzle >> (2 * i)) & 3];
                break;
            }
            default: return false;
            }
            if (in.dst.mod & 1)
                for (auto& x : o) x = std::clamp(x, 0.0f, 1.0f);
            V4* d = in.dst.type == Reg::Temp ? &r[in.dst.num & 31]
                    : in.dst.type == Reg::ColorOut && in.dst.num == 0 ? &oC
                                                                      : nullptr;
            if (!d) continue;
            for (int i = 0; i < 4; ++i)
                if (in.dst.mask & (1 << i)) (*d)[i] = o[i];
        }
        return true;
    }
};

} // namespace

bool materialEmissive(const scene::Material& m, const Program& ps, float out[3], scene::EmissiveSource* source) {
    out[0] = out[1] = out[2] = 0;
    if (source) *source = scene::EmissiveSource::Constant;
    Vm vm;
    vm.m = &m;
    for (size_t i = 0; i < m.psParams.size() && i < 160; ++i) vm.c[100 + i / 4][i % 4] = m.psParams[i];
    vm.c[98] = {1, 1, 1, 1};                                       // MaterialOpacity
    for (int r = 140; r < 147; ++r) vm.c[r] = {0, 0, -1e9f, 1};    // as the audit (no PSSM split reached)
    vm.c[148] = vm.c[149] = {1, 1, 1, 1};                          // light-map scales (the light map itself reads 0)
    vm.c[54] = {0, 0, 0.754f, 0};                                  // as the audit
    vm.c[1] = {0, 0, 1000, 1};                                     // camera along the normal
    // Fog c0, ambient c15, SH c70-c76, every light (b0-b6 false, c158-c212 0): zero.
    for (const auto& c : ps.constants) { // CTAB sampler class "p_default_Normal..._" (or a bare "Normal..." name): flat
        std::string_view cls = c.name;
        if (cls.starts_with("p_default_")) cls.remove_prefix(10);
        if (c.registerSet == 3 && cls.starts_with("Normal"))
            for (int k = 0; k < c.registerCount; ++k) vm.normal[(c.registerIndex + k) & 15] = true;
    }
    for (const auto& s : m.samplers)
        if (s.category == 3) vm.normal[s.reg & 15] = true;
    for (const auto& in : ps.instructions) {
        if (in.op != Dcl) continue;
        if (in.dst.type == Reg::Sampler && in.textureType == 3) vm.cube[in.dst.num & 15] = true;
        if (in.dst.type != Reg::Input) continue;
        V4& v = vm.v[in.dst.num & 15];
        if (in.usage == Usage::Color) v = {0, 0, 0, 0}; // COLOR0 = 0: the unskinned composite VS writes 0 (Material::skinParams)
        else if (in.usage == Usage::Texcoord) switch (in.usageIndex) {
            case 2: v = {0, 0, 1, 0}; break; // normal
            case 3: v = {1, 0, 0, 0}; break; // tangent
            case 4: v = {0, 1, 0, 0}; break; // binormal
            case 5: v = {0, 0, 0, 0}; break; // position
            case 6: v = {0, 0, 0, 1}; break;
            default: v = {0.37f, 0.61f, 0, 1}; break; // uv
            }
    }
    const Vm init = vm;
    if (!vm.run(ps)) return false;
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(vm.oC[i])) return false;
    for (int i = 0; i < 3; ++i) out[i] = std::max(0.0f, vm.oC[i]);
    if (std::max({out[0], out[1], out[2]}) <= 0) return true;
    // Engine registers the bake cannot know (time c53, the camera c1, instance opacity c98, ...): when the emission
    // changes with one of them it is not a constant of the material -> 0. Changed: 0 -> 1, non-zero -> 0, the camera
    // 60 degrees off the normal. Material constants, def'd registers and the zeroed lighting terms are not probed.
    {
        const float tol = 0.02f * std::max({out[0], out[1], out[2]});
        std::set<int> defd, used;
        for (const auto& in : ps.instructions) {
            if (in.op == Def) defd.insert(in.dst.num);
            for (const auto& x : in.src)
                if (x.type == Reg::Const) used.insert(x.num);
        }
        for (const int r : used) {
            if (defd.count(r) || (r >= 100 && r < 140) || r == 0 || r == 15 || (r >= 70 && r <= 76) || (r >= 158 && r <= 212))
                continue;
            Vm d = init;
            if (r == 1) d.c[1] = {866, 0, 500, 1};
            else {
                const bool zero = d.c[r] == V4{};
                for (auto& x : d.c[r]) x = zero ? 1.0f : 0.0f;
            }
            bool changed = !d.run(ps);
            for (int i = 0; i < 3 && !changed; ++i) changed = std::fabs(std::max(0.0f, d.oC[i]) - out[i]) > tol;
            if (changed) {
                out[0] = out[1] = out[2] = 0;
                return true;
            }
        }
    }
    if (!source) return true;
    // Which textures the emission depends on: each sampler the program declares (below the engine ones, not a cube, a
    // normal map or one that already reads 0) set to black in turn. A change > 2 % of the brightest channel counts.
    const float tol = 0.02f * std::max({out[0], out[1], out[2]});
    auto changes = [&](uint16_t regs) {
        Vm d = init;
        d.dark = regs;
        if (!d.run(ps)) return true;
        for (int i = 0; i < 3; ++i)
            if (std::fabs(std::max(0.0f, d.oC[i]) - out[i]) > tol) return true;
        return false;
    };
    uint16_t albedo = 0;
    bool masked = false;
    for (const auto& in : ps.instructions) {
        if (in.op != Dcl || in.dst.type != Reg::Sampler) continue;
        const int reg = in.dst.num & 15;
        if (reg >= 11 || init.cube[reg] || init.normal[reg] || init.sample(reg)[0] == 0) continue;
        const scene::MaterialSampler* smp = nullptr;
        for (const auto& x : m.samplers)
            if (x.reg == reg) smp = &x;
        if (!changes(uint16_t(1u << reg))) continue;
        if (smp && smp->category == 1 && smp->source == 0) albedo |= uint16_t(1u << reg);
        else masked = true;
    }
    // Albedo / AlbedoAlpha: only category-1 textures matter and the output is proportional to their rgb (texel 0.5 halves
    // it, which also rules out an added constant) and either independent of their alpha or proportional to it too.
    if (masked) *source = scene::EmissiveSource::Masked;
    else if (!albedo) *source = scene::EmissiveSource::Constant;
    else {
        auto scale = [&](const V4& texel) { // output / out, or -1 when not a uniform scale of it
            Vm d = init;
            d.albedoRegs = albedo, d.albedo = texel;
            if (!d.run(ps)) return -1.0f;
            const int k = out[0] >= out[1] && out[0] >= out[2] ? 0 : out[1] >= out[2] ? 1 : 2;
            const float f = std::max(0.0f, d.oC[k]) / out[k];
            for (int i = 0; i < 3; ++i)
                if (std::fabs(std::max(0.0f, d.oC[i]) - f * out[i]) > tol) return -1.0f;
            return f;
        };
        auto near = [](float a, float b) { return std::fabs(a - b) < 0.02f; };
        const bool rgb = near(scale({0.5f, 0.5f, 0.5f, 1}), 0.5f);
        const float a = scale({1, 1, 1, 0.5f});
        *source = rgb && near(a, 1)      ? scene::EmissiveSource::Albedo
                  : rgb && near(a, 0.5f) ? scene::EmissiveSource::AlbedoAlpha
                                         : scene::EmissiveSource::Masked;
    }
    return true;
}

} // namespace ou::formats::d3d9
