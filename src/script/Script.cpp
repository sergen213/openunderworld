// Script types, intro links, trigger shapes and the object runtime. Evidence: docs/formats/SCRIPTS.md.
#include "script/Script.hpp"
#include "script/Vm.hpp"

#include "collision/Collision.hpp"
#include "formats/Formats.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <unordered_map>
#include <cctype>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <set>
#include <utility>

namespace ou::script {
namespace {

using cdc::FormatError;

// generalbank.drm type 5 derives from gameglobalsbase. +16 (stickyint 195) is ReachedLevel.
constexpr uint32_t kGameGlobals = 5, kReachedLevel = 16;

// One section's bytes, relocated pointers and resource references (type-3/type-5 relocations:
// patch offset -> referenced section type; the id stays in the data, as in formats/Level.cpp).
struct View {
    const cdc::Drm& drm;
    uint32_t index;
    std::unordered_map<uint32_t, cdc::Pointer> ptrs;
    std::unordered_map<uint32_t, uint32_t> refs;

    View(const cdc::Drm& d, uint32_t i) : drm(d), index(i), ptrs(cdc::sectionPointers(d, i)) {
        const auto r = d.sections[i].relocations;
        if (r.size() < 20) return;
        uint32_t c[5];
        std::memcpy(c, r.data(), sizeof c);
        const size_t t3 = 20 + 8 * size_t(c[0]) + 8 * size_t(c[1]), t5 = t3 + 4 * (size_t(c[2]) + c[3]);
        for (const auto& [p0, n] : {std::pair{t3, c[2]}, std::pair{t5, c[4]}})
            for (uint32_t k = 0; k < n; ++k) {
                if (p0 + 4 * (k + 1ull) > r.size()) throw FormatError("resource relocation table truncated");
                uint32_t v;
                std::memcpy(&v, r.data() + p0 + 4 * size_t(k), 4);
                refs[(v & 0x1FFFFFF) * 4] = v >> 25;
            }
    }
    template <class T>
    T at(size_t off) const {
        const auto d = drm.sections[index].data;
        if (off > d.size() || d.size() - off < sizeof(T))
            throw FormatError("script section " + std::to_string(index) + ": read past end at " + std::to_string(off));
        T v;
        std::memcpy(&v, d.data() + off, sizeof v);
        return v;
    }
    std::optional<cdc::Pointer> ptr(uint32_t off) const {
        const auto it = ptrs.find(off);
        return it == ptrs.end() ? std::nullopt : std::optional(it->second);
    }
    std::string string(uint32_t off) const {
        const auto d = drm.sections[index].data;
        if (off >= d.size()) throw FormatError("script string past section end");
        const char* s = reinterpret_cast<const char*>(d.data() + off);
        return {s, strnlen(s, d.size() - off)};
    }
    uint32_t ref(uint32_t off) const { return refs.contains(off) ? at<uint32_t>(off) : 0; }
};

// Views of the sections a script type points into (members/functions/code are usually in its own).
struct Views {
    const cdc::Drm& drm;
    std::map<uint32_t, View> v;
    const View& operator[](uint32_t i) {
        if (i >= drm.sections.size()) throw FormatError("script pointer to section " + std::to_string(i));
        return v.try_emplace(i, drm, i).first->second;
    }
    // SArray {T* data} with the element count stored at data - 4.
    std::pair<cdc::Pointer, uint32_t> array(const View& s, uint32_t off) {
        const auto p = s.ptr(off);
        if (!p) return {{}, 0};
        if (p->offset < 4) throw FormatError("script array without a count");
        return {*p, (*this)[p->section].at<uint32_t>(p->offset - 4)};
    }
};

constexpr uint32_t kAnchorBit = 0x80000000u; // uberobjectbase 2 result: Object value bits = this | HInfo marker id

const char* kEventNames[] = {"enter", "firstin", "in", "out", "cross", "use", "activate", "start", "main", "checkpoint",
                             "cinematicend", "playermessage", "autosave", "wetness"};

glm::mat3 rotation(vec3 r) { // Rx(x) * Ry(y) * Rz(z) (cdc_Matrix_Build_XYZOrder 0x49D500, LEVELS.md)
    return glm::mat3(glm::rotate(glm::mat4(1), r.x, {1, 0, 0}) * glm::rotate(glm::mat4(1), r.y, {0, 1, 0}) *
                     glm::rotate(glm::mat4(1), r.z, {0, 0, 1}));
}

bool contains(const std::string& s, const char* sub) { return s.find(sub) != std::string::npos; }
bool endsWith(const std::string& s, const char* suf) {
    const size_t n = std::strlen(suf);
    return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}

// [I] behaviour classes by objectlist.txt name (the exe binds C++ object types per object; not decoded).
std::optional<Kind> classify(const std::string& n) {
    // triggervolume, soundtriggervolume, firetriggervolume, ...; soundvolume's script derives from
    // triggervolumebase too (soundvolume.drm 3485 -> 3516 -> 3515) [O]
    if (endsWith(n, "triggervolume") || n == "soundvolume") return Kind::Volume;
    if (n == "triggerplane") return Kind::Plane;
    if (contains(n, "cheat")) return std::nullopt;
    // "swich": l7_helheim01's fourth rune symbol is spelled ar_uo_rune_wall_swich_a in the object list [O data].
    if (contains(n, "switch") || contains(n, "swich") || contains(n, "lever")) return Kind::Switch;
    if (contains(n, "door") || contains(n, "gate")) return Kind::Door;
    return std::nullopt;
}

constexpr float kReach = 200;          // [I] switch use distance (horizontal) from Lara's root
constexpr float kReachHeight = 250;    // [I]
constexpr double kDt = 1.0 / 60.0;     // ticks are game::kTickSeconds
constexpr uint32_t kTriggerMover = 0x100; // ObjectBase oflags: the instance is on the triggers' list (0x5BA810 INSTANCE_InitFromObject -> 0x5CF680 TRIGGER_AddMoverInstance)

} // namespace

const char* eventName(EventKind k) { return kEventNames[size_t(k)]; }

// ---- script types ----------------------------------------------------------------------------------

// tru.exe's link pass 0x57EE20 Script_LinkCode walks code with operandWords() and rewrites operands: relocated words (functions,
// prototypes, strings, type references), and CALLU words with bit 0 set and no relocation, builtin container methods
// {u8 1, u8 DataType, u16 index}. The earlier rule (an unrelocated word ends the operands) decoded the fire volumes'
// CALLU 0x00000701 as CALLU without operand + NOP 1793, and START's null function word as NOP 0.
std::vector<Instr> decodeCode(std::span<const CodeWord> words) {
    std::vector<Instr> code;
    int operands = 0; // operand words the last opcode still takes
    for (uint32_t w = 0; w < words.size(); ++w) {
        const CodeWord& c = words[w];
        if (operands > 0) {
            --operands;
            Instr& in = code.back();
            if (c.ptr) in.ptrs.push_back(*c.ptr);
            else if (c.ref) in.ref = c.value;
            else if (in.op == kOpCallU && (c.value & 1))
                in.builtinType = uint8_t(c.value >> 8), in.builtinIndex = uint16_t(c.value >> 16);
            else in.imm = c.value;
            continue;
        }
        if (c.ptr || c.ref) {
            if (code.empty()) throw FormatError("script code starts with an operand");
            if (c.ptr) code.back().ptrs.push_back(*c.ptr);
            else code.back().ref = c.value;
            continue;
        }
        Instr in;
        in.op = uint8_t(c.value >> 24);
        in.arg = int32_t(c.value << 8) >> 8;
        in.word = w;
        if (in.op >= kOpCount) throw FormatError("unknown script opcode " + std::to_string(in.op));
        operands = operandWords(in.op);
        code.push_back(std::move(in));
    }
    return code;
}

ScriptType parseScriptType(const cdc::Drm& drm, uint32_t index) {
    if (index >= drm.sections.size() || drm.sections[index].type != cdc::SectionType::Script)
        throw FormatError("not a script section");
    Views views{drm, {}};
    const View& s = views[index];
    ScriptType t;
    if (const auto v = s.at<uint32_t>(0); v != 4) throw FormatError("script type version " + std::to_string(v));
    t.id = drm.sections[index].id;
    t.superId = s.ref(0x18);
    t.size = s.at<uint16_t>(0x1C);
    if (const auto p = s.ptr(0x10)) {
        const auto d = drm.sections.at(p->section).data;
        if (p->offset >= d.size()) throw FormatError("native script name out of section");
        const auto* c = reinterpret_cast<const char*>(d.data() + p->offset);
        t.nativeName.assign(c, strnlen(c, d.size() - p->offset));
    }

    // The initial value at `ip` (a member's +0x10 init, a dynamic-array element's pointer) of a record whose type is set.
    auto readInit = [&](Member& m, cdc::Pointer ip) {
        const View& iv = views[ip.section];
        const uint8_t base = m.type & 0x0F;
        if (base == 10 || base == 11) { // NATIVE/SCRIPT: init points at a pointer to the value
            if (const auto vp = iv.ptr(ip.offset)) {
                m.init = views[vp->section].at<uint32_t>(vp->offset);
                m.initAt = *vp;
                if (const auto tp = views[vp->section].ptr(vp->offset); tp && tp->section < drm.sections.size()) {
                    const auto& d = drm.sections[tp->section].data;
                    for (size_t i = tp->offset; i < d.size() && d[i] >= 0x20 && d[i] < 0x7F && m.initText.size() < 256; ++i)
                        m.initText += char(d[i]);
                }
                if (vp->offset <= drm.sections[vp->section].data.size() &&
                    drm.sections[vp->section].data.size() - vp->offset >= 8) {
                    m.init2 = views[vp->section].at<uint32_t>(vp->offset + 4);
                    for (size_t w = 0; w < m.initWords.size() && drm.sections[vp->section].data.size() - vp->offset >= 8 + 4 * w; ++w)
                        m.initWords[w] = views[vp->section].at<uint32_t>(uint32_t(vp->offset + 4 + 4 * w));
                    // messagechannel {mode, name}: 0x4A3680 NtMessageChannel::NtMessageChannel calls 0x5D0700 MessageChannel_SubscribeByName.
                    if (const auto np = views[vp->section].ptr(vp->offset + 4); m.initText.empty() && np &&
                        np->section < drm.sections.size())
                        for (size_t i = np->offset, n = drm.sections[np->section].data.size(); i < n; ++i) {
                            const char c = char(drm.sections[np->section].data[i]);
                            if (c < 0x20 || c >= 0x7F || m.initText.size() >= 256) break;
                            m.initText += c;
                        }
                }
            }
        } else if (base == 4) { // A string member's initial value points directly at the characters.
            const auto& d = drm.sections[ip.section].data;
            if (ip.offset >= d.size()) throw FormatError("script string outside its section");
            const char* p = reinterpret_cast<const char*>(d.data() + ip.offset);
            m.initText.assign(p, strnlen(p, d.size() - ip.offset));
            m.init = 0;
        } else {
            m.init = iv.at<uint32_t>(ip.offset);
        }
    };
    // Members: 0x14-byte DataMember {DataType {u8 type, ..., +8 type ref or Compound*}, u16 offset, u16 name, init*}.
    // Function locals use the same record (DXHR cdc::Function +0x0C m_locals).
    auto dataMember = [&](const View& v, uint32_t b) {
        Member m;
        m.type = v.at<uint8_t>(b);
        if (m.type & 0x80) { // Compound {A ref, DataType* B}
            if (const auto c = v.ptr(b + 8)) {
                const View& cv = views[c->section];
                m.typeId = cv.ref(c->offset);
                if (const auto sub = cv.ptr(c->offset + 4)) m.argTypeId = views[sub->section].ref(sub->offset + 8);
            }
        } else {
            m.typeId = v.ref(b + 8);
        }
        m.offset = v.at<uint16_t>(b + 0xC);
        m.name = v.at<uint16_t>(b + 0xE);
        if (const auto ip = v.ptr(b + 0x10)) {
            readInit(m, *ip);
            // DYNARRAY: +8 points at the element DataType; the initial value is {u32 count, u32 0, {u32 index, element
            // init*} x count} (l3_main_bedroom 6516 +16: 4 playersensors, indices 0..3).
            const View& iv = views[ip->section];
            const auto et = (m.type & 0x8F) == kDataDynArray ? v.ptr(b + 8) : std::nullopt;
            const uint32_t n = m.init.value_or(0);
            if (et && n && n <= kMaxElements && ip->offset + 8ull + 8ull * n <= drm.sections[ip->section].data.size()) {
                Member e;
                e.type = views[et->section].at<uint8_t>(et->offset);
                e.typeId = views[et->section].ref(et->offset + 8);
                m.elements.assign(n, e);
                for (uint32_t k = 0; k < n; ++k) {
                    const uint32_t index = iv.at<uint32_t>(ip->offset + 4 + 8 * k);
                    if (const auto ep = iv.ptr(ip->offset + 8 + 8 * k); ep && index < n) readInit(m.elements[index], *ep);
                }
            }
        } else if (const uint8_t base = m.type & 0x0F; !(m.type & 0x80) && base >= 1 && base <= 3) {
            m.init = v.at<uint32_t>(b + 0x10); // BOOL/INT/FLOAT: the value itself (lara.drm 205 +40 = 10) [O]
            m.inlineInit = true;
        }
        return m;
    };
    const auto [mp, mn] = views.array(s, 0x2C);
    for (uint32_t k = 0; k < mn; ++k) t.members.push_back(dataMember(views[mp.section], mp.offset + 0x14 * k));
    // Prototypes: 0x1C bytes, +6 = i16 vtIndex (NsDispatcherBase bind 0x7B3E60 NsDispatcherBase_ScriptType::Bind reads entries 7/8 by index).
    if (const auto [pp, pn] = views.array(s, 0x34); pn)
        for (uint32_t k = 0; k < pn; ++k) t.prototypes.push_back(views[pp.section].at<int16_t>(pp.offset + 0x1C * k + 6));

    // Functions: 0x1C bytes {Prototype*, ..., +0x18 code SArray of u32 words}; Prototype +6 = i16 vtIndex.
    const auto [fp, fn] = views.array(s, 0x38);
    for (uint32_t k = 0; k < fn; ++k) {
        const View& v = views[fp.section];
        const uint32_t b = fp.offset + 0x1C * k;
        Function f;
        f.self = {fp.section, b};
        f.native = (v.at<uint8_t>(b + 4) & 1) != 0;
        const auto [lp, ln] = views.array(v, b + 0x0C);
        f.localCount = ln;
        for (uint32_t l = 0; l < ln; ++l) f.locals.push_back(dataMember(views[lp.section], lp.offset + 0x14 * l));
        if (const auto pp = v.ptr(b)) {
            f.proto = *pp;
            const View& pv = views[pp->section];
            f.vtIndex = pv.at<int16_t>(pp->offset + 6);
            const auto [ap, an] = views.array(pv, pp->offset + 0x0C);
            f.argCount = uint16_t(an);
            for (uint32_t a = 0; a < an; ++a) f.argOffsets.push_back(views[ap.section].at<uint16_t>(ap.offset + 0x14 * a + 0x0C));
            f.returnType = pv.at<uint8_t>(pp->offset + 0x10) & 0x0F;
        }
        const auto [cp, cn] = views.array(v, b + 0x18);
        f.wordCount = cn;
        if (cn) {
            const View& cv = views[cp.section];
            std::vector<CodeWord> words(cn);
            for (uint32_t w = 0; w < cn; ++w) {
                const uint32_t off = cp.offset + 4 * w;
                words[w] = {cv.at<uint32_t>(off), cv.ptr(off), cv.refs.contains(off)};
            }
            f.code = decodeCode(words);
            for (Instr& in : f.code)
                if (in.op == 0x05 && !in.ptrs.empty()) in.text = views[in.ptrs.front().section].string(in.ptrs.front().offset);
        }
        t.functions.push_back(std::move(f));
    }
    if (const uint8_t n = s.at<uint8_t>(0x3E))
        if (const auto sp = s.ptr(0x40))
            for (uint32_t k = 0; k < n; ++k)
                t.states.push_back(views[sp->section].ptr(sp->offset + 4 * k).value_or(cdc::Pointer{}));
    return t;
}

std::vector<int32_t> functionTargets(const ScriptType& t, const Function& f) {
    std::vector<int32_t> out;
    std::set<const Function*> seen;
    auto walk = [&](auto&& self, const Function& fn) -> void {
        if (!seen.insert(&fn).second) return;
        for (const auto& in : fn.code) {
            if (in.op == kOpPushSA) {
                for (const auto& m : t.members)
                    if (m.typeId == kInstanceRefType && m.offset == in.arg && m.init &&
                        std::find(out.begin(), out.end(), int32_t(*m.init)) == out.end())
                        out.push_back(int32_t(*m.init));
            } else if (in.op >= kOpCall1 && in.op <= kOpCall5) {
                for (const auto& p : in.ptrs)
                    for (const auto& g : t.functions)
                        if (g.vtIndex < 0 && g.proto.section == p.section && g.proto.offset == p.offset) self(self, g);
            }
        }
    };
    walk(walk, f);
    return out;
}

// ---- shapes ----------------------------------------------------------------------------------------

std::optional<Shape> parseShape(const cdc::Drm& unit, const cdc::Pointer& data, bool plane) {
    if (data.section >= unit.sections.size()) throw FormatError("intro data section out of range");
    const View v(unit, data.section);
    Shape s;
    const uint32_t b = data.offset;
    s.half = {v.at<float>(b + 0x34), v.at<float>(b + 0x38), v.at<float>(b + 0x3C)};
    s.radius = v.at<float>(b + 0x40);
    if (plane) {
        s.kind = ShapeKind::Plane;
        s.oneSided = v.at<uint8_t>(b + 0x44) != 0;
        return s;
    }
    const uint8_t type = v.at<uint8_t>(b + 0x30);
    if (type != 1 && type != 2) return std::nullopt;
    s.kind = ShapeKind(type);
    return s;
}

bool inside(const Shape& s, vec3 pos, vec3 rot, vec3 p) {
    if (s.kind == ShapeKind::Sphere) {
        const vec3 d = p - pos;
        return glm::dot(d, d) < s.radius * s.radius;
    }
    if (s.kind != ShapeKind::Box) return false;
    const vec3 l = glm::transpose(rotation(rot)) * (p - pos);
    return std::abs(l.x) <= s.half.x && std::abs(l.y) <= s.half.y && std::abs(l.z) <= s.half.z;
}

bool crosses(const Shape& s, vec3 pos, vec3 rot, vec3 a, vec3 b) {
    if (s.kind != ShapeKind::Plane) return false;
    const glm::mat3 rt = glm::transpose(rotation(rot));
    const vec3 la = rt * (a - pos), lb = rt * (b - pos);
    // One-sided (data +0x44 != 0): tru.exe tests the segment as it is against the quad's triangles (v0 (-x, -z), v1 (x, -z),
    // v2 (x, z); 0x461640 COLLIDE_SegmentTriangleOneSided culls by -(dir . (v1 - v0) x (v2 - v0)) > 0, the normal being local -Y), so only a move toward
    // local +Y counts [O decomp 0x5CCC20 ScriptTrigger_TestPlane; data: l3_bedroom_hall 4375 faces the hallway she comes along, l3_main_hall 4129
    // lies flat and fires as she drops through it, l1_ship_sinking_hall 1074 as she climbs up through it].
    if (s.oneSided ? !(la.y <= 0 && lb.y > 0) : !((la.y > 0) != (lb.y > 0))) return false;
    if (la.y == lb.y) return false;
    const vec3 h = la + (lb - la) * (la.y / (la.y - lb.y));
    return std::abs(h.x) <= s.half.x && std::abs(h.z) <= s.half.z;
}

// ---- runtime ---------------------------------------------------------------------------------------

namespace {
// 0x5C0980 ScriptSpline_UpdatePlacement / 0x5C6F60 ScriptSpline_GoToKey: the path value at t is the instance's position and rotation; ours as Object::body (model space).
void placeSpline(Object& o) {
    const auto& s = *o.spline;
    const auto& p = *s.path;
    vec3 pos = o.pos;
    glm::mat3 rot = rotation(o.rot);
    if (p.position) {
        const auto v = formats::evalSpline(*p.position, s.t, false);
        pos = vec3(v[0], v[1], v[2]) + vec3(p.origin[0], p.origin[1], p.origin[2]) + s.offset;
    }
    if (p.rotation) {
        const auto q = formats::evalSpline(*p.rotation, s.t, true);
        rot = glm::mat3_cast(glm::quat(q[3], q[0], q[1], q[2])); // xyzw, same handedness as the intro Euler angles
    }
    glm::mat4 world(rot), intro(rotation(o.rot));
    world[3] = glm::vec4(pos, 1), intro[3] = glm::vec4(o.pos, 1);
    o.body = glm::inverse(intro) * world;
}

// Older VMs omitted initialized uberobjectquery members. Merely reading one inserted a lone
// zero at +4 in the save (l4_ballcourt 5477: query 5 became 0). Never discard a standalone field.
bool authoredQueryIndex(const vm::Instance& instance, uint32_t offset) {
    const auto& program = instance.program;
    if (!program || offset < 4 || isElement(offset)) return false;
    const Member* m = program->member(instance.typeId, offset - 4);
    return m && m->init && m->init2.value_or(0) && !std::strcmp(program->nativeName(m->typeId), "uberobjectquery") &&
           !program->member(instance.typeId, offset);
}
nlohmann::json stateOf(const Object& o) {
    nlohmann::json fields = nlohmann::json::object(), strings = nlohmann::json::object(), properties = nlohmann::json::object();
    if (o.script) {
        for (const auto& [offset, value] : o.script->fields) {
            const auto initial = o.script->initial.find(offset);
            if (initial != o.script->initial.end() && initial->second == value) continue;
            // An explicitly selected query zero must remain distinct from the old orphaned index.
            if (!value && authoredQueryIndex(*o.script, offset))
                fields[std::to_string(offset - 4)] = o.script->fields.at(offset - 4);
            fields[std::to_string(offset)] = value;
        }
        for (const auto& [offset, value] : o.script->strings) {
            const auto initial = o.script->initialStrings.find(offset);
            if (initial == o.script->initialStrings.end() || initial->second != value) strings[std::to_string(offset)] = value;
        }
        for (const auto& [key, value] : o.script->properties) {
            const auto initial = o.script->initialProperties.find(key);
            if (initial == o.script->initialProperties.end() || initial->second != value)
                properties[std::to_string(key)] = value;
        }
    }
    if (o.state == 0 && !o.inside && !o.firstIn && o.hidden == o.hiddenAtIntro && !o.hiddenGroups && !o.dead && !o.interactionDisabled &&
        o.engagement < 0 && o.offset == vec3(0) && fields.empty() && strings.empty() && properties.empty() && !o.spline &&
        (!o.joint || o.joint->position == 0) && !o.loose && !o.releasedAtoms && o.holds.empty() && (!o.lastAt || *o.lastAt == o.pos + o.offset) &&
        (!o.graph || (o.graph->state == o.graph->initial && o.graph->transition < 0 && o.graph->frames == 0 && o.graph->t == 0 &&
                      (o.graph->set->graph || o.graph->clip < 0)))) // a graphless object's single clip (`animated` 1) just started is state
        return nullptr; // birth state
    nlohmann::json out = {{"state", o.state}, {"t", o.t}, {"inside", o.inside}, {"firstIn", o.firstIn},
            {"offset", {o.offset.x, o.offset.y, o.offset.z}}, {"hidden", o.hidden}, {"dead", o.dead}, {"engagement", o.engagement}, {"scriptFields", std::move(fields)},
            {"scriptStrings", std::move(strings)}, {"scriptProperties", std::move(properties)}};
    if (o.interactionDisabled) out["interactionDisabled"] = true;
    if (o.hiddenAtIntro && !o.hidden) out["shown"] = true;
    if (o.hiddenGroups) out["hiddenGroups"] = o.hiddenGroups;
    if (const auto& s = o.spline)
        out["spline"] = {s->t, s->dir, s->mode, s->playing, s->toKey, s->clip, s->target, s->from, s->to, s->count};
    if (o.joint && o.joint->position != 0) out["joint"] = o.joint->position;
    if (o.releasedAtoms) out["releasedAtoms"] = o.releasedAtoms;
    if (o.loose) { // its tumbled rotation too (World poses a loose body by offset + body)
        out["loose"] = true;
        out["body"] = nlohmann::json::array();
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r) out["body"].push_back(o.body[c][r]);
    }
    if (const auto& g = o.graph) out["graph"] = {g->state, g->transition, g->frames, g->clip, g->t, g->loop};
    if (!o.holds.empty()) out["holds"] = o.holds;
    if (o.lastAt && *o.lastAt != o.pos + o.offset) out["lastAt"] = {o.lastAt->x, o.lastAt->y, o.lastAt->z};
    return out;
}
// 0x6B5F3D checks the insert destination (+8) before the current state (+4).
// The socket takes over the mesh while the outgoing clip can still play its sound.
bool portableMeshRetired(const Object::Graph& g) {
    const auto& graph = g.set->graph;
    if (!graph || !graph->portable) return false;
    int state = g.state;
    if (g.transition >= 0) {
        const auto& t = graph->transitions[size_t(g.transition)];
        if ((t.mask & formats::kStimulusInsert) && t.target >= 0) state = t.target;
    }
    return graph->states[size_t(state)].flags & 1;
}

static void forUnitStickies(const vm::Instance& owner, auto visit) {
    const auto& program = *owner.program;
    for (auto* t = program.type(owner.typeId); t; t = program.type(t->superId))
        for (const auto& m : t->members) {
            if (!m.init || !uint16_t(*m.init)) continue;
            const std::string_view type = program.nativeName(m.typeId);
            if (type == "stickybool" || type == "stickyint" || type == "stickyfloat") visit(uint16_t(*m.init), m.offset);
        }
}

void applyState(Object& o, const nlohmann::json* s) {
    o.state = 0, o.t = 0, o.inside = o.firstIn = false, o.offset = vec3(0);
    o.hidden = o.hiddenAtIntro, o.dead = o.interactionDisabled = false, o.engagement = -1, o.loose = false;
    o.hiddenGroups = 0;
    o.releasedAtoms = 0;
    o.holds.clear(), o.lastAt.reset(); // a missing lastAt is the current point (Runtime::tickTrackedInstances)
    o.machine.reset();
    o.fibers.clear();
    if (o.script) {
        o.script->fields = o.script->initial;
        o.script->strings = o.script->initialStrings;
        o.script->properties = o.script->initialProperties;
    }
    if (const float p = s && s->is_object() ? s->value("joint", 0.0f) : 0.0f; o.joint || p != 0) {
        auto& j = o.joint ? *o.joint : o.joint.emplace(Object::Joint{});
        j.position = p, j.speed = 0; // a saved object's watches and motor: its setup (resume)
        for (auto& r : j.ranges) r.inside = true;
    }
    if (auto& g = o.graph) { // the intro's state (Runtime::addUnit), or the saved one
        g->state = g->initial, g->transition = -1, g->frames = 0, g->clip = -1, g->t = 0, g->loop = false;
        const auto* G = g->set->graph ? &*g->set->graph : nullptr;
        // (An object without a graph plays single clips, `animated` 1: its clip and time are saved the same way.)
        if (const auto a = s && s->is_object() ? s->find("graph") : nlohmann::json::const_iterator{}; s && s->is_object() && a != s->end() &&
            a->is_array() && a->size() == 6) {
            const int state = (*a)[0], transition = (*a)[1], clip = (*a)[3];
            if (G && state >= 0 && size_t(state) < G->states.size()) g->state = state;
            if (G && transition >= 0 && size_t(transition) < G->transitions.size()) g->transition = transition;
            g->frames = (*a)[2], g->t = (*a)[4], g->loop = (*a)[5];
            if (clip >= 0 && size_t(clip) < g->set->clips.size()) g->clip = clip;
        } else if (G && G->states[size_t(g->state)].anim >= 0) {
            g->clip = G->states[size_t(g->state)].anim, g->loop = G->states[size_t(g->state)].flags & 2;
        }
    }
    if (!s || !s->is_object()) return;
    o.state = s->value("state", 0), o.t = s->value("t", 0.0);
    o.inside = s->value("inside", false), o.firstIn = s->value("firstIn", false);
    // Legacy records wrote hidden=false even for hidden intros. Only an explicit show overrides that default.
    o.hidden = o.hiddenAtIntro ? !s->value("shown", false) : s->value("hidden", false);
    // Older saves left both the inserted key and the socket's handle visible.
    if (o.graph && portableMeshRetired(*o.graph)) o.hidden = true;
    o.dead = s->value("dead", false), o.engagement = s->value("engagement", -1), o.loose = s->value("loose", false);
    o.interactionDisabled = s->value("interactionDisabled", false);
    o.hiddenGroups = s->value("hiddenGroups", 0u);
    o.releasedAtoms = s->value("releasedAtoms", uint16_t(0));
    const auto off = s->value("offset", std::vector<float>{0, 0, 0});
    if (off.size() == 3) o.offset = {off[0], off[1], off[2]};
    o.holds = s->value("holds", std::set<int32_t>{});
    if (const auto at = s->value("lastAt", std::vector<float>{}); at.size() == 3) o.lastAt = vec3(at[0], at[1], at[2]);
    if (const auto body = s->value("body", std::vector<float>{}); o.loose && body.size() == 16)
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r) o.body[c][r] = body[size_t(c * 4 + r)];
    if (o.script) {
        const auto fields = s->find("scriptFields");
        if (fields != s->end() && fields->is_object())
            for (const auto& [key, value] : fields->items())
                if (value.is_number_unsigned() || value.is_number_integer()) {
                    const uint32_t offset = uint32_t(std::stoul(key)), word = value.get<uint32_t>();
                    if (!word && authoredQueryIndex(*o.script, offset) && !fields->contains(std::to_string(offset - 4))) continue;
                    o.script->fields[offset] = word;
                }
        // Pre-mask saves already ran the eye wheels' constructors. Rebuild their
        // instance 61 calls from the saved glyphs (vt 54) and side handle, not
        // the initial puzzle layout: the player may already have turned a wheel.
        if (o.graph && o.graph->turnField && !s->contains("hiddenGroups")) {
            forUnitStickies(*o.script, [&](uint16_t symbol, uint32_t offset) {
                const auto it = o.script->fields.find(offset);
                if (it == o.script->fields.end() || it->second) return;
                if (symbol >= 6733 && symbol <= 6738) o.hiddenGroups |= 1u << (symbol - 6732);
                if (symbol == 6749) o.hiddenGroups |= 0x80u;
            });
        }
        const auto strings = s->find("scriptStrings");
        if (strings != s->end() && strings->is_object())
            for (const auto& [key, value] : strings->items())
                if (value.is_string()) o.script->strings[uint32_t(std::stoul(key))] = value.get<std::string>();
        const auto properties = s->find("scriptProperties");
        if (properties != s->end() && properties->is_object())
            for (const auto& [key, value] : properties->items())
                if (value.is_number_unsigned() || value.is_number_integer())
                    o.script->properties[uint64_t(std::stoull(key))] = value.get<uint32_t>();
    }
    if (o.state < 0 || o.state > 2 || (o.state == 1 && !o.clips)) o.state = 2;
    if (const auto sp = s->find("spline"); o.spline && sp != s->end() && sp->is_array() && sp->size() == 10) {
        auto& p = *o.spline;
        const auto& a = *sp;
        p.t = a[0].get<float>(), p.dir = a[1].get<int>() < 0 ? -1 : 1, p.mode = uint8_t(std::min(a[2].get<int>(), 4));
        p.playing = a[3].get<bool>(), p.toKey = a[4].get<bool>(), p.clip = a[5].get<bool>();
        p.target = a[6].get<int16_t>(), p.from = a[7].get<int16_t>(), p.to = a[8].get<int16_t>(), p.count = a[9].get<int16_t>();
        placeSpline(o);
    }
}
// The offset of the first `modifiable` member in the instance's type chain (its anim component).
std::optional<uint16_t> modifiableMember(const vm::Instance& in) {
    if (!in.program) return std::nullopt;
    for (const ScriptType* t = in.program->type(in.typeId); t; t = in.program->type(t->superId))
        for (const Member& m : t->members)
            if (!std::strcmp(in.program->nativeName(m.typeId), "modifiable")) return m.offset;
    return std::nullopt;
}
} // namespace

void Runtime::setBigfile(const cdc::BigfileSet* bigfile) {
    bigfile_ = bigfile;
    playerScript_.reset();
    playerHidden_ = false;
    playerHiddenGroups_ = playerGearGroups_ = 0;
    playerObjects_.clear();
    pullStrength_ = 1;
    if (!bigfile_) return;
    const auto bytes = bigfile_->read("pc-w\\lara.drm");
    if (!bytes) return;
    const auto drm = cdc::parseDrm(*bytes);
    std::vector<ScriptType> types;
    for (uint32_t i = 0; i < drm.sections.size(); ++i)
        if (drm.sections[i].type == cdc::SectionType::Script) types.push_back(parseScriptType(drm, i));
    auto program = std::make_shared<vm::Program>(std::move(types));
    playerScript_ = program->instantiate(nextAuxiliaryUid_--, 205); // LaraBase player instance script
    // Gear groups (type 205 ints +40/+44/+48, shown by its vt 62-64 / hidden by vt 65-67 through instance native 61)
    // start hidden: Lara shows Thor's gauntlets and belt only where a script puts them on (GAMEPLAY.md "Thor's gear").
    if (const ScriptType* lara = program->type(205))
        for (const auto& m : lara->members) {
            if (m.inlineInit) playerScript_->fields[m.offset] = playerScript_->initial[m.offset] = *m.init; // floats 1.0, gear ids
            if ((m.offset == 40 || m.offset == 44 || m.offset == 48) && m.init && *m.init >= 1 && *m.init <= 32)
                playerGearGroups_ |= 1u << (*m.init - 1);
        }
    playerHiddenGroups_ = playerGearGroups_;
}

// Unit properties live in the global store under the unit and symbol (0x4B0D60/0x4B0DD0,
// 0x4B1990, 0x4B1A60), not under the short-lived script uid or its member offsets.
static void restoreUnitStickies(vm::Instance& owner, nlohmann::json& stash) {
    const auto saved = stash.find("unit:" + owner.program->unit);
    forUnitStickies(owner, [&](uint16_t symbol, uint32_t offset) {
        owner.fields.erase(offset); // a load can also rewind a currently resident unit
        if (saved != stash.end())
            if (const auto value = saved->find(std::to_string(symbol)); value != saved->end())
                owner.fields[offset] = value->get<uint32_t>();
    });
    if (saved != stash.end()) stash.erase(saved);
}

void Runtime::setUnits(const std::vector<UnitRef>& units) {
    residentOnly_.clear();
    for (const auto& u : units)
        if (u.resident && std::none_of(units.begin(), units.end(), [&](const UnitRef& v) { return !v.resident && v.name == u.name; }))
            residentOnly_.insert(u.name);
    if (std::any_of(units.begin(), units.end(), [&](const UnitRef& u) { return !u.resident && u.name == carriedUnit_; }))
        for (const int32_t uid : withLara_) // with Lara: into her unit rather than out with the one they were in
            if (Object* o = findMut(uid); o && o->unit != carriedUnit_) rehome(*o, carriedUnit_);
    std::erase_if(objects_, [&](const Object& o) {
        if (std::any_of(units.begin(), units.end(), [&](const UnitRef& u) { return u.name == o.unit; })) return false;
        if (auto s = stateOf(o); !s.is_null()) stash_[std::to_string(o.uid)] = std::move(s); // kept for streaming back
        if (const auto a = away_.find(o.uid); a != away_.end()) { // where it lay in the frame of the unit it leaves with
            const auto home = unitRefs_.find(o.unit);
            a->second.at = o.pos + o.offset - (home == unitRefs_.end() ? vec3(0) : home->second.offset);
        }
        return true;
    });
    unitRefs_.clear();
    for (const auto& u : units)
        if (!u.resident) unitRefs_.insert_or_assign(u.name, u);
    if (std::erase_if(overlayUnits_, [&](const auto& name) { return !unitRefs_.contains(name); })) ++overlayVersion_;
    for (auto it = unitScripts_.begin(); it != unitScripts_.end();) { // streamed out: the unit script ends with its unit
        if (std::any_of(units.begin(), units.end(), [&](const UnitRef& u) { return u.name == it->first; })) { ++it; continue; }
        if (const auto a = auxiliary_.find(it->second); a != auxiliary_.end()) {
            const auto& owner = *a->second;
            // A caller in another unit can be suspended inside this unit's script.
            // Its frame borrows the receiver and function until the thread ends.
            const auto usesOwner = [&](const auto& m) { return m && m->uses(owner); };
            std::erase_if(threads_, [&](const auto& t) { return t.first == owner.uid || usesOwner(t.second); });
            for (auto& o : objects_) {
                if (usesOwner(o.machine)) o.machine.reset();
                std::erase_if(o.fibers, usesOwner);
            }
            nlohmann::json values;
            forUnitStickies(owner, [&](uint16_t symbol, uint32_t offset) {
                if (const auto field = owner.fields.find(offset); field != owner.fields.end() && field->second)
                    values[std::to_string(symbol)] = field->second;
            });
            if (!values.empty()) stash_["unit:" + it->first] = std::move(values);
            auxiliary_.erase(a);
        }
        it = unitScripts_.erase(it);
    }
    std::erase_if(units_, [&](const std::string& n) { return std::none_of(units.begin(), units.end(), [&](const UnitRef& u) { return u.name == n; }); });
    std::erase_if(dormant_, [&](const auto& kv) { return !units_.contains(kv.second.unit.name); });
    // Carried objects and restored generator children can precede the unit's own intros.
    for (const auto& u : units)
        if (!units_.contains(u.name) &&
            std::none_of(objects_.begin(), objects_.end(), [&](const Object& o) {
                return o.unit == u.name && !generatedEnemy(o.uid) && !away_.contains(o.uid);
            }))
            addUnit(u);
    introduceBorn(true);
    for (const auto& [uid, a] : std::map<int32_t, Away>(away_))
        if (!find(uid)) materialize(uid, a);
    applySavedOrder(); // right after a load: the objects as the saved world had them
    attachSavedThreads();
    for (const auto& u : units)
        if (!u.resident && deferredUnits_.erase(u.name)) startUnitScript(u.name);
}

void Runtime::travel(int32_t uid, const std::string& unit) {
    Object* o = findMut(uid);
    if (o && o->unit != unit && unitRefs_.contains(unit)) rehome(*o, unit);
}

void Runtime::rehome(Object& o, const std::string& unit) {
    const auto a = away_.find(o.uid);
    const std::string birth = a == away_.end() ? o.unit : a->second.birth;
    if (birth == unit) {
        if (a != away_.end()) away_.erase(a); // home again
    } else {
        away_[o.uid] = {birth, unit, vec3(0)};
    }
    o.unit = unit;
}

void Runtime::setCarried(std::vector<int32_t> uids, const std::string& unit) {
    withLara_ = std::move(uids), carriedUnit_ = unit;
    for (const int32_t uid : withLara_) travel(uid, unit);
}

std::shared_ptr<const cdc::Drm> Runtime::birthDrm(const std::string& unit) {
    if (const auto u = unitRefs_.find(unit); u != unitRefs_.end() && u->second.drm) return u->second.drm;
    if (awayDrm_.first == unit && awayDrm_.second) return awayDrm_.second;
    auto bytes = bigfile_ ? bigfile_->read("pc-w\\" + unit + ".drm") : std::nullopt;
    if (!bytes) return nullptr;
    awayDrm_ = {unit, std::make_shared<const cdc::Drm>(cdc::parseDrm(std::move(*bytes)))};
    return awayDrm_.second;
}

std::vector<int32_t> Runtime::summon(const std::string& object, const std::string& birth, const std::string& unit) {
    std::vector<int32_t> out;
    if (!bigfile_ || unitRefs_.contains(birth) || !unitRefs_.contains(unit)) return out;
    try {
        const auto drm = birthDrm(birth);
        if (!drm) return out;
        if (objectNames_.empty()) {
            const auto list = bigfile_->read("\\tr8\\pc-w\\objectlist.txt");
            if (!list) return out;
            objectNames_ = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
        }
        for (const auto& in : formats::parseUnit(*drm).intros) {
            const auto n = objectNames_.find(in.objectId);
            if (n == objectNames_.end() || n->second != object || find(in.uniqueId) || away_.contains(in.uniqueId)) continue;
            const Away a{birth, unit, vec3(in.position[0], in.position[1], in.position[2])};
            away_[in.uniqueId] = a;
            if (materialize(in.uniqueId, a)) out.push_back(in.uniqueId);
            else away_.erase(in.uniqueId);
        }
    } catch (const FormatError&) {
    }
    return out;
}

void Runtime::setHidden(int32_t uid, bool hidden) {
    if (Object* o = findMut(uid); o && o->hidden != hidden) o->hidden = hidden, ++visibilityVersion_;
}

// The object of an instance that lives in a loaded unit other than its birth unit (it streamed out with that unit, or
// a save holds it there): made from its intro, which is in its birth unit's DRM (the loaded one, else read again), with
// its stashed state, where it lay.
bool Runtime::materialize(int32_t uid, const Away& a) {
    const auto home = unitRefs_.find(a.unit);
    if (home == unitRefs_.end() || !bigfile_) return false;
    // introduce consumes the saved object state, including its offset. Keep the live intro's
    // matching world origin: its birth unit may have been translated or streamed out.
    std::optional<vec3> origin;
    if (const auto state = stash_.find(std::to_string(uid)); state != stash_.end()) {
        if (const auto p = state->find("awayOrigin"); p != state->end() && p->is_array() && p->size() == 3 &&
            (*p)[0].is_number() && (*p)[1].is_number() && (*p)[2].is_number())
            origin = vec3((*p)[0].get<float>(), (*p)[1].get<float>(), (*p)[2].get<float>());
    }
    UnitRef birth{a.birth, nullptr, vec3(0)};
    std::shared_ptr<vm::Program> program;
    if (const auto b = unitRefs_.find(a.birth); b != unitRefs_.end()) {
        birth.drm = b->second.drm;
        for (const auto& o : objects_)
            if (o.unit == a.birth && o.script && o.script->program && o.script->program->unit == a.birth) {
                program = o.script->program;
                break;
            }
    }
    try {
        if (!birth.drm) birth.drm = birthDrm(a.birth);
        if (!birth.drm) return false;
        if (!program) {
            std::vector<ScriptType> types;
            for (uint32_t i = 0; i < birth.drm->sections.size(); ++i)
                if (birth.drm->sections[i].type == cdc::SectionType::Script) types.push_back(parseScriptType(*birth.drm, i));
            program = std::make_shared<vm::Program>(std::move(types));
            program->unit = a.birth;
        }
        if (objectNames_.empty()) {
            const auto list = bigfile_->read("\\tr8\\pc-w\\objectlist.txt");
            if (!list) return false;
            objectNames_ = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
        }
        const auto unit = formats::parseUnit(*birth.drm);
        const auto in = std::ranges::find_if(unit.intros, [&](const formats::Intro& i) { return i.uniqueId == uid; });
        if (in == unit.intros.end()) return false;
        materializing_ = true;
        introduce(birth, program, *in, false);
        materializing_ = false;
    } catch (const FormatError&) {
        materializing_ = false;
        return false;
    }
    Object* o = findMut(uid);
    if (!o) return false;
    o->unit = a.unit;
    // A different stream layout still needs the destination unit's local point, as do older saves and summons.
    if (origin && *origin + o->offset - home->second.offset == a.at) o->pos = *origin;
    else o->offset = home->second.offset + a.at - o->pos;
    if (!resume(*o)) { // streamed back in during play: its constructor runs, as every object's of that unit
        fire(EventKind::Start, *o);
        if (Object* again = findMut(uid)) again->mainPending = true, fire(EventKind::Main, *again);
    }
    return true;
}

// Older saves can contain a second NsUnit in the caller's program. Its fields and
// threads do not belong to the real owner; keep the latter's own save row and UID.
void Runtime::discardUnitProxies(const vm::Program& program, uint32_t ownType) {
    std::erase_if(savedAux_, [&](const auto& entry) {
        const auto& [unit, type] = entry.first;
        if (unit != program.unit || type == ownType || !program.isA(type, 4)) return false;
        const int32_t uid = entry.second.at(0);
        std::erase_if(savedThreads_, [&](const auto& t) { return t.first == uid; });
        return true;
    });
}
void Runtime::addUnit(const UnitRef& u) {
    if (!bigfile_ || !u.drm) return;
    units_.insert(u.name); // before parsing: a unit that fails is not retried on every call
    if (objectNames_.empty()) {
        const auto list = bigfile_->read("\\tr8\\pc-w\\objectlist.txt");
        if (!list) throw FormatError("\\tr8\\pc-w\\objectlist.txt not in bigfile");
        objectNames_ = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    }
    const auto unit = formats::parseUnit(*u.drm);
    const size_t firstNew = objects_.size();
    std::vector<ScriptType> types;
    for (uint32_t i = 0; i < u.drm->sections.size(); ++i)
        if (u.drm->sections[i].type == cdc::SectionType::Script) types.push_back(parseScriptType(*u.drm, i));
    auto program = std::make_shared<vm::Program>(std::move(types));
    program->unit = u.name;
    // Intro constructors can already call unitref.Get (l2_puzzleroom disables box 475).
    // Publish the owner before those calls, but don't start the unit thread until after the intros.
    const bool hasUnitScript = program->type(unit.scriptId) != nullptr;
    if (hasUnitScript) unitScripts_[u.name] = {program.get(), unit.scriptId};
    discardUnitProxies(*program, unit.scriptId);
    const bool unitResumed = savedAux_.contains({u.name, unit.scriptId});
    // Restore before even the intro constructors can consult unitref.Get. The unit still starts afresh.
    if (hasUnitScript && !unitResumed && stash_.contains("unit:" + u.name))
        restoreUnitStickies(*auxiliaryInstance(program, unit.scriptId), stash_);
    { // a load: the unit / global scripts of the save exist before the intros resume (their threads address them)
        std::vector<uint32_t> saved;
        for (const auto& [key, a] : savedAux_)
            if (key.first == u.name && program->type(key.second)) saved.push_back(key.second);
        for (const uint32_t typeId : saved) auxiliaryInstance(program, typeId);
    }

    for (const auto& in : unit.intros) {
        if (formats::dormant(in)) { // not introduced at unit load (0x5C2360 Unit_IntroduceInstancesAtLoad); born ones: introduceBorn
            dormant_.insert_or_assign(in.uniqueId, Dormant{u, program, in, {}});
            continue;
        }
        introduce(u, program, in, false);
    }
    std::vector<bool> resumed(objects_.size() - firstNew);
    for (size_t i = firstNew; i < objects_.size(); ++i) resumed[i - firstNew] = resume(objects_[i]);
    for (size_t i = firstNew; i < objects_.size(); ++i) {
        if (resumed[i - firstNew]) continue;
        fire(EventKind::Start, objects_[i]);
        objects_[i].mainPending = true;
        fire(EventKind::Main, objects_[i]);
    }
    // The unit script (Level+0x70 renderSettings DTP +0x1C0, an NsUnit type; LEVELS.md "Unit script") is created with its unit and
    // enters state 0 as its own thread (e.g. l3_main_bedroom: Run, then the hint_01 help condition via vt 28).
    // unitref.Get returns the same instance. [I: started after the unit's intros so its instancerefs resolve]
    // A unit script without a startup function still listens (l1_cine_ship_sinking 5997: only vt 11 / 13).
    // A load resumes the saved one instead (its threads: attachSavedThreads). A resident unit's (UnitRef::resident) startup
    // waits until the stream loads the unit (setUnits): tru.exe runs it only then, and l3_mansion_exterior_afterburn's
    // (11388: globaleffect 11 Rain 20) set every level's rain at the game start.
    if (hasUnitScript) {
        const auto self = auxiliaryInstance(program, unit.scriptId);
        if (!unitResumed) {
            if (u.resident) deferredUnits_.insert(u.name);
            else startUnitScript(u.name);
            notifyPlayerUnit(self->uid); // 0x4B0050 UnitScripts_SendCurrentUnitToNew: a new listener gets the player's current unit(s)
        }
    }
    attachSavedThreads();
}

void Runtime::introduce(const UnitRef& u, const std::shared_ptr<vm::Program>& program, const formats::Intro& in, bool start) {
    const auto n = objectNames_.find(in.objectId);
    if (n == objectNames_.end()) return;
    // An instance that left this unit is alive elsewhere, or saved with the unit it is in (tru.exe's Birth wants it
    // "not alive", 0x5B3950 INSTANCE_Find): its birth unit does not introduce it again.
    if (!materializing_ && away_.contains(in.uniqueId)) return;
    auto kind = classify(n->second);
    // The native base decides plane vs volume, not the object name: l3_main_hall "triggervolume" intros 4128 / 4129
    // run triggerplane scripts (3529 -> triggerplanebase) whose vt 54 is the crossing handler [O bytecode].
    if (kind == Kind::Volume || kind == Kind::Plane)
        for (const ScriptType* t = in.scriptId ? program->type(in.scriptId) : nullptr; t; t = program->type(t->superId))
            if (t->nativeName == "triggerplanebase" || t->nativeName == "triggervolumebase") {
                kind = t->nativeName == "triggerplanebase" ? Kind::Plane : Kind::Volume;
                break;
            }
    // A weightbreak urn's hit, smash and optional birth (action 0x13) belong to the uber object.
    // 38 of 101 reward urns and 141 ordinary urns have no intro script. Scriptless receptacles
    // also stay (e.g. the pole holes in l4_temple). Limit the graph lookup to puzzle objects.
    // INSTANCE_CreateInstance (0x5D0BF2) registers model markup even without a script.
    // Horizontal poles need an owner for their grip, e.g. the lower pole of l4_temple's pair.
    if (!kind && !in.scriptId && !in.spline && !contains(n->second, "_pt_weightbreak") && !contains(n->second, "_ei_hpole_") &&
        !(contains(n->second, "_pt_") && receptacleGraph(n->second))) return;
    Object o;
    o.uid = in.uniqueId, o.unit = u.name, o.name = n->second, o.kind = kind.value_or(Kind::Scripted);
    // 0x5BCC30 sets instance +0x18 bit 0x20000000. The pair filter 0x48D780 rejects even
    // enemy-solid shapes while hidden (bat generators 4846..4848 would trap their own spawns).
    o.hidden = o.hiddenAtIntro = formats::introHidden(in);
    o.pos = vec3(in.position[0], in.position[1], in.position[2]) + u.offset;
    o.rot = {in.rotation[0], in.rotation[1], in.rotation[2]};
    if (in.spline) { // 0x5BA280 INSTANCE_SetupSplineMover (no saved spline state): key 0, then the intro's mode, direction, key / clip
        Object::Spline s;
        s.path = in.spline, s.offset = u.offset;
        const uint32_t m = in.splineMode & 0xF;
        s.mode = m == 1 ? 1 : m == 2 ? 2 : m == 4 ? 3 : m == 8 ? 4 : 0;
        s.playing = s.mode != 0;
        s.dir = in.flags[0] & 1 ? -1 : 1;
        if (in.splineFlags & 1) s.toKey = s.playing = in.splineTo != 0, s.target = in.splineTo;
        if (in.splineFlags & 2) s.clip = true, s.from = in.splineFrom, s.to = in.splineTo;
        o.spline = std::move(s);
        placeSpline(o);
    }
    if (o.kind == Kind::Volume || o.kind == Kind::Plane) {
        if (!in.data) return;
        const auto shape = parseShape(*u.drm, *in.data, o.kind == Kind::Plane);
        if (!shape) return;
        o.shape = *shape;
        if (o.kind == Kind::Volume) { // camera commands, inline lists only (kind 0; kind 1 = AnchoredCamera, not kept)
            const auto& d = u.drm->sections.at(in.data->section).data;
            const uint32_t b = in.data->offset;
            uint32_t head[4] = {}; // +0x18 kind, +0x24 count
            if (b + 0x28 <= d.size()) std::memcpy(head, d.data() + b + 0x18, sizeof head);
            if (head[0] == 0 && head[3] != 0) {
                const View v(*u.drm, in.data->section);
                if (const auto cmds = v.ptr(b + 0x28); cmds && cmds->section < u.drm->sections.size()) {
                    const View c(*u.drm, cmds->section);
                    for (uint32_t k = 0; k < head[3]; ++k) {
                        const uint32_t at = cmds->offset + 0x18 * k;
                        Object::CameraCommand cc;
                        cc.command = c.at<uint32_t>(at);
                        for (uint32_t i = 0; i < 5; ++i) cc.arg[i] = c.at<float>(at + 4 + 4 * i);
                        // 0x17 / 0x18 {angle, speed, dir, count, forces*} (0x609C40 CameraForces_SwitchSet reads the set as the global ones)
                        if (cc.command == 0x17 || cc.command == 0x18)
                            if (const uint32_t n = c.at<uint32_t>(at + 0x10); n && n < 16)
                                if (const auto f = c.ptr(at + 0x14); f && f->section < u.drm->sections.size()) {
                                    const View fv(*u.drm, f->section);
                                    for (uint32_t i = 0; i < n; ++i) {
                                        Object::CameraForce force;
                                        force.type = fv.at<uint32_t>(f->offset + 0x44 * i);
                                        force.k = fv.at<float>(f->offset + 0x44 * i + 4);
                                        for (uint32_t j = 0; j < 64; ++j) force.curve[j] = fv.at<uint8_t>(f->offset + 0x44 * i + 4 + j);
                                        cc.forces.push_back(force);
                                    }
                                }
                        if (cc.command == 0x12)
                            if (const auto r = c.ptr(at + 4)) cc.record = r;
                        o.camera.push_back(std::move(cc));
                    }
                    o.cameraLate = v.at<uint8_t>(b + 0x2C) != 0;
                }
            }
        }
    }
    if (in.data) { // [O] l2_puzzleroom pole 2967 -> hole 2969, l2_norsehub gems -> their portable_key_preinsert holders
        const auto& d = u.drm->sections.at(in.data->section).data;
        uint32_t w[2] = {};
        if (in.data->offset + 8 <= d.size()) std::memcpy(w, d.data() + in.data->offset, 8);
        if (w[0] == 0x405 && (w[1] & 0xFFFF) == 1) o.placedIn = int32_t(w[1] >> 16);
    }
    if (const ScriptType* t = in.scriptId ? program->type(in.scriptId) : nullptr) {
        const auto d = dormant_.find(o.uid);
        if (d != dormant_.end() && d->second.pending) o.script = std::move(d->second.pending);
        else o.script = program->instantiate(o.uid, in.scriptId);
        if (playerScript_)
            for (const ScriptType* type = t; type; type = program->type(type->superId))
                for (const auto& member : type->members)
                    if (member.typeId == 205)
                        o.script->fields[member.offset] = o.script->initial[member.offset] = uint32_t(playerScript_->uid);
        for (const auto& f : t->functions)
            if (f.vtIndex >= 0)
                for (const int32_t target : functionTargets(*t, f)) o.links[f.vtIndex].push_back(target);
    }
    if (o.kind == Kind::Switch || o.kind == Kind::Door) {
        auto& set = animSets_[o.name];
        if (!set) {
            set = std::make_shared<AnimSet>();
            if (const auto resource = bigfile_->objectDrm(o.name)) {
                const auto& drm = *resource;
                uint32_t model = 0;
                for (const uint32_t id : formats::objectRenderModels(drm))
                    if ((model = id)) break;
                std::vector<std::string> warnings;
                for (auto& sk : anim::decodeSkeletons(drm, warnings))
                    if (model && sk.renderModelId == model) set->skeleton = std::make_shared<scene::Skeleton>(std::move(sk));
                // [I] clip choice by name: switches pull ("active_pulling") then hold ("active_idle");
                // doors play their opening clip ("doors_opening", "10_opening", "gate_opening", "open")
                // then hold the open idle ("idle_door_open", "20_idle_open", "gate_open", "idleopen").
                const auto list = anim::animList(drm);
                auto pick = [&](auto pred) -> const anim::AnimEntry* {
                    const auto e = std::find_if(list.begin(), list.end(), pred);
                    return e == list.end() ? nullptr : &*e;
                };
                const anim::AnimEntry* tr = nullptr;
                const anim::AnimEntry* hold = nullptr;
                if (o.kind == Kind::Switch) {
                    tr = pick([](const anim::AnimEntry& e) { return e.name == "active_pulling"; });
                    hold = pick([](const anim::AnimEntry& e) { return e.name == "active_idle"; });
                } else {
                    tr = pick([](const anim::AnimEntry& e) { return contains(e.name, "opening"); });
                    if (!tr) tr = pick([](const anim::AnimEntry& e) { return e.name == "open"; });
                    hold = pick([&](const anim::AnimEntry& e) {
                        return &e != tr && contains(e.name, "open") && (contains(e.name, "idle") || endsWith(e.name, "_open"));
                    });
                }
                auto clips = std::make_shared<std::vector<anim::Clip>>();
                auto names = std::make_shared<std::vector<std::string>>();
                for (const auto* e : {tr, hold}) {
                    if (!e) break;
                    for (const auto& s : drm.sections)
                        if (s.type == cdc::SectionType::Animation && s.id == e->animId) {
                            clips->push_back(anim::decodeClip(s.data)), names->push_back(e->name);
                            break;
                        }
                }
                if (set->skeleton && clips->size() == 2) set->clips = std::move(clips), set->names = std::move(names);
                // [O] a switch rests in its own "inactive_idle" clip (frame 0; the model's bind pose is the middle one), also
                // when it lacks the pulling / held clips.
                if (set->skeleton && o.kind == Kind::Switch)
                    if (const auto* e = pick([](const anim::AnimEntry& x) { return x.name == "inactive_idle"; }))
                        for (const auto& sec : drm.sections)
                            if (sec.type == cdc::SectionType::Animation && sec.id == e->animId) {
                                set->rest = std::make_shared<const anim::Clip>(anim::decodeClip(sec.data));
                                break;
                            }
                // [O] Lara's clip for the switch is in its DRM (113-track lara skeleton animations; ids shared between
                // DRMs). [I] choice by name: the lever pull, else the button press, else the rune switches' interact.
                if (o.kind == Kind::Switch)
                    for (const std::string_view want : {"obj_pull_lever", "obj_pushbutton", "hosted_push_button", "interact"})
                        if (const auto* e = pick([&](const anim::AnimEntry& x) { return x.name == want; }); e && !set->laraClip)
                            set->laraClip = e->animId;
                // [O] Switch reset: physical-class record (object base +0xC8 data) +0x34 stateRecords -> its first state record: +4 flags
                // (bit 0 one-way: ms_ei_switch_oneway_wall, ma_ei_wall_switch_electric), +0xC resetDelay reset delay in frames
                // (ma_ei_switch_wall_chapel 1, ca_ei_switch_wall_autoreset 60, ms_ei_resetting_switch 150) [I: units].
                if (const auto base = formats::objectBaseSection(drm); base && o.kind == Kind::Switch) {
                    const auto& ob = drm.sections[*base];
                    const auto rec = cdc::internalPointer(ob, 0xC8);
                    const auto list = rec ? cdc::internalPointer(ob, *rec + 0x34) : std::nullopt;
                    const auto first = list ? cdc::internalPointer(ob, *list) : std::nullopt;
                    if (first && *first + 0x10 <= ob.data.size()) {
                        uint32_t flags;
                        float delay;
                        std::memcpy(&flags, ob.data.data() + *first + 4, 4);
                        std::memcpy(&delay, ob.data.data() + *first + 0xC, 4);
                        if (!(flags & 1) && delay > 0) set->resetAfter = delay / 30.0f;
                    }
                    // [O] Engagement list (tru.exe 0x719620: instance query 0x53, 0x8C-byte records, shape test
                    // 0x6F3C60 Engagement_TestRecord): record +4 -> records, +8 count, at physical record +0x70 on the switches. [I] record
                    // +0x44 useDistance = where Lara stands, units in front of the switch (wall switch 135; 139 from her hand arc).
                    const auto recs = rec ? cdc::internalPointer(ob, *rec + 0x74) : std::nullopt;
                    uint32_t count = 0;
                    if (recs && *rec + 0x7C <= ob.data.size()) std::memcpy(&count, ob.data.data() + *rec + 0x78, 4);
                    if (recs && count && *recs + 0x48 <= ob.data.size()) std::memcpy(&set->useDistance, ob.data.data() + *recs + 0x44, 4);
                }
            }
        }
        o.skeleton = set->skeleton;
        o.clips = set->clips;
        o.rest = set->rest;
        o.clipNames = set->names;
        o.resetAfter = set->resetAfter;
        o.laraClip = set->laraClip;
        o.useDistance = set->useDistance;
    }
    // Objects whose scripts reach their anim component (a `modifiable` / `animated` member) run its state graph
    // (docs/formats/ANIMGRAPH.md). [O] The intro's physob data word 15 picks the initial state (record index; <= 0:
    // the first), 0x6B5890 Portable_MessageHandler message 0x23 -> 0x6B4440 AnimGraph_HandleMessage -> 0x6A5660 AnimGraph_EnterState; its vt 20 is not sent [I: no script yet].
    // [I] Switches keep their own use flow (Object::state) and get no Object::graph, but their scripts' modifiable
    // member answers fn 8 (state id, query 0xE8) from its field: it holds the intro's state id, and each use moves
    // it along the use transition (Runtime::switchUsed). l5_valaskjalf_entryb lever 7188 acts only while switch
    // 7192 is not in its "on" state 0; 7192 starts in state 1.
    if ((o.kind == Kind::Scripted || o.kind == Kind::Switch) && (o.script || receptacleGraph(o.name))) {
        bool uses = false;
        uint16_t turnField = 0;
        const auto modifiable = o.script ? modifiableMember(*o.script) : std::nullopt;
        for (const ScriptType* t = o.script ? program->type(o.script->typeId) : nullptr; t && !uses; t = program->type(t->superId))
            for (const Member& m : t->members) {
                const char* native = program->nativeName(m.typeId);
                uses |= !std::strcmp(native, "modifiable") || !std::strcmp(native, "animated");
                // Both wheel scripts' vt 20 increment stickyint symbol 6732 ("Eye Position Changed") on completing a turn.
                if (m.init == 6732 && !std::strcmp(native, "stickyint")) turnField = m.offset;
            }
        // [O] 0x6B4B10 AnimGraph_SetupComponent gives every instance with graph data an anim component; ours those whose scripts reach it and
        // every receptacle: a graph taking the insert stimulus (0x6C2530 AnimGraphObject_MessageHandler posts it; World::insertHeld), switches too
        // (l4_ballcourt pole lever 6502 polls its modifiable state id), scriptless ones too (l4_temple holes 5230-5232).
        auto set = uses ? graphSet(o.name) : nullptr;
        const auto receptacle = receptacleGraph(o.name);
        if (receptacle && !(set && set->graph)) set = receptacle;
        // A class-50 portable has its own graph even without a modifiable script member. Its 0x20
        // transition is the carried object's side of insertion. Never initialise it as an empty socket.
        // Other scripted objects can start a loop without a script call (0x6B4B10 sets up the
        // component; 0x6A573F tests the state's clip and 0x6A5867 its loop flag). In Valhalla
        // the two banded weights are anchored to markers driven by just such a loop on their pair.
        bool requireLoop = false;
        if (!set) {
            auto p = graphSet(o.name, true);
            if (p && p->graph && (p->graph->portable || (o.kind == Kind::Scripted && o.script))) {
                requireLoop = !p->graph->portable;
                set = std::move(p);
            }
        }
        // An intro without data starts in the graph's own start state (record +0x2C; l3_bedroom_hall floor 4359: `idle`,
        // not its first record `idle_collapsed`); with data, message 0x23 picks the record below.
        int initial = set && set->graph && !in.data ? set->graph->initial : 0;
        if (set && set->graph && in.data) {
            const auto& d = u.drm->sections.at(in.data->section).data;
            int32_t first = 0;
            if (in.data->offset + 0x40 <= d.size()) std::memcpy(&first, d.data() + in.data->offset + 0x3C, 4);
            if (first > 0 && size_t(first) < set->graph->states.size()) initial = first;
        }
        if (requireLoop) {
            const auto& s = set->graph->states[size_t(initial)];
            if (s.anim < 0 || !(s.flags & 2)) set.reset();
        }
        // [I] A receptacle whose start record is the one its insert transition enters (the pole holes and levers, keyholes,
        // l1 eye pieces, portable_key_preinsert) starts empty, in the state that transition leaves; a portable placed in it
        // (World: the portable's intro reference, 0x6B5890 Portable_MessageHandler message 0x23 -> 0x6A6DC0 Portable_PlaceInReceptacle) then inserts itself.
        if (receptacle) {
            const auto& G = *set->graph;
            const auto inserts = [&](uint32_t ti) { return (G.transitions[ti].mask & formats::kStimulusInsert) && G.transitions[ti].target == initial; };
            for (size_t si = 0; si < G.states.size(); ++si)
                if (std::ranges::any_of(G.states[si].out, inserts)) { initial = int(si); break; }
        }
        // The simple two-clip switch path cannot play an underwater refusal:
        // it always runs active_pulling and chooses the outcome only afterwards.
        // Keep the real graph when a switch supplies paired swimming requests.
        if (set && o.kind == Kind::Switch && !receptacle && set->swimUses.empty()) {
            if (set->graph && modifiable)
                o.script->fields[*modifiable] = o.script->initial[*modifiable] = uint32_t(int32_t(set->graph->states[size_t(initial)].index));
        } else if (set) {
            auto& g = o.graph.emplace(Object::Graph{});
            g.set = set;
            if (turnField && set->graph)
                for (const auto& t : set->graph->transitions)
                    if ((t.mask & formats::kStimulusTimer) && t.anim >= 0 && size_t(t.anim) < set->clips.size()) {
                        g.turnField = turnField;
                        g.turnClip = t.anim;
                        break;
                    }
            if (set->laraClip) o.laraClip = set->laraClip;
            g.state = g.initial = initial;
            if (set->graph && set->graph->states[size_t(g.state)].anim >= 0) {
                const auto& s = set->graph->states[size_t(g.state)];
                g.clip = s.anim, g.loop = s.flags & 2;
            }
        }
    }
    if (o.kind != Kind::Volume && o.kind != Kind::Plane) o.mover = objectFlags(o.name) & kTriggerMover;
    // [I] Ship hall doors without a script (chapter 6's l6_ship_upper_hallway_a/b copies of the l1 doors): their
    // volumes' door calls ISTYPE-fail on them, so nothing can open them, yet chapter 6 walks through. They stand
    // open, as the l1 doors once opened.
    const bool openDoor = o.kind == Kind::Door && !o.script && o.clipNames &&
                          std::ranges::find(*o.clipNames, "idle_open") != o.clipNames->end();
    const int32_t uid = o.uid;
    addObject(std::move(o), start);
    if (Object* added = openDoor ? findMut(uid) : nullptr; added && added->state == 0) added->state = 2;
}

void Runtime::birth(int32_t uid) {
    const auto d = dormant_.find(uid);
    if (d == dormant_.end() || born(uid) || std::ranges::find(births_, uid) != births_.end()) return;
    births_.push_back(uid);
    // 0x4AC0D0 introduces synchronously. Birth → Get can immediately send a waypoint
    // (5919 vt66) or activate a checkpoint (5612 → 5505, checkpointbase 3511).
    // Expose that same instance now; attach and start it after object iteration.
    auto& entry = d->second;
    const auto type = entry.intro.scriptId;
    if (type && (entry.program->isA(type, 5816) || entry.program->isA(type, 3511))) {
        entry.pending = entry.program->instantiate(uid, type);
        if (onBirth) onBirth(uid);
    }
}

void Runtime::introduceBorn(bool start) {
    for (const int32_t uid : born_)
        if (const auto d = dormant_.find(uid); d != dormant_.end() && !find(uid)) introduce(d->second.unit, d->second.program, d->second.intro, start);
}

// CALLU can synchronously enter another VM. Bound the whole tree, not each listener
// independently. A suspended thread gets fresh fuel when the scheduler resumes it.
template<class F>
bool Runtime::execute(int32_t uid, const std::shared_ptr<vm::Machine>& machine, F work) {
    if (!dispatchDepth_) dispatchSteps_ = 0;
    if (dispatchDepth_ >= 32 || dispatchSteps_ >= vm::Machine::stepLimit) {
        dispatchSteps_ = vm::Machine::stepLimit;
        ++failures_[{uid, "budget"}];
        machine->cancel();
        return false;
    }
    struct Scope {
        uint8_t& depth;
        ~Scope() { --depth; }
    } scope{dispatchDepth_};
    ++dispatchDepth_;
    const bool ok = work();
    if (!ok) {
        const auto* o = find(uid);
        recordFailure(uid, o ? o->name : "unit script", *machine);
    }
    adopt();
    return ok;
}

void Runtime::startThread(vm::Instance& self, const Function& f, std::span<const vm::Value> args) {
    const auto thread = makeMachine(self.uid);
    // Register before entering: a nested listener's STATE must see a running unit thread too.
    threads_.emplace_back(self.uid, thread);
    execute(self.uid, thread, [&] { return thread->start(self, f, args); });
    if (!thread->active() && !threads_.empty() && threads_.back().second == thread) threads_.pop_back();
}

void Runtime::startUnitScript(const std::string& unit) {
    const auto it = unitScripts_.find(unit);
    const auto a = it == unitScripts_.end() ? auxiliary_.end() : auxiliary_.find(it->second);
    if (a == auxiliary_.end()) return;
    if (const Function* f = it->second.first->startup(it->second.second)) startThread(*a->second, *f);
}

bool Runtime::resume(Object& o) {
    // 0x5BCC30 checks the dead bit (0x555A10) before introducing an intro.
    // Keep the saved object for visibility, but never restart a killed script on stream-in.
    if (!savedLive_.erase(o.uid)) return o.dead;
    o.machine.reset(), o.fibers.clear(), o.mainPending = false;
    const auto it = savedMachines_.find(o.uid);
    if (it == savedMachines_.end()) return true;
    const auto machine = [&](const nlohmann::json& m) {
        auto out = makeMachine(o.uid);
        return out->load(m) && out->active() ? out : nullptr;
    };
    try {
        // Older saves can catch a killed intro partway through an erroneous restart.
        // Drop that startup, not the saved visibility or the constructor's setup below.
        const bool pending = it->second.at(2);
        if (!(o.dead && pending)) {
            if (!it->second.at(0).is_null()) o.machine = machine(it->second.at(0));
            for (const auto& f : it->second.at(1))
                if (auto m = machine(f)) o.fibers.push_back(std::move(m));
            o.mainPending = pending;
        }
        const auto& setup = it->second.at(3);
        if (const auto j = setup.find("joint"); j != setup.end()) {
            auto& joint = o.joint ? *o.joint : o.joint.emplace(Object::Joint{}); // its position: the object state (applyState)
            joint.prismatic = j->at(0), joint.ranges.clear();
            for (const auto& r : j->at(1))
                joint.ranges.push_back({r.at(0).get<float>(), r.at(1).get<float>(), r.at(2).get<int32_t>(), r.at(3).get<bool>(),
                                        r.size() > 4 ? r.at(4).get<uint32_t>() : 1u, r.size() > 5 ? r.at(5).get<uint32_t>() : 0u});
            joint.speed = j->size() > 2 ? j->at(2).get<float>() : 0.0f;
        }
        o.tracksLara = setup.value("tracksLara", false);
        o.added = setup.value("added", std::vector<int32_t>{});
        if (const auto s = setup.find("splineRanges"); s != setup.end() && o.spline) o.spline->ranges = s->get<std::vector<std::array<int32_t, 3>>>();
    } catch (const nlohmann::json::exception&) { // checked by restoreRuntime; an odd entry resumes idle
    }
    savedMachines_.erase(it);
    return true;
}

void Runtime::attachSavedThreads() {
    std::erase_if(savedThreads_, [&](const auto& t) {
        if (!instance(t.first)) return false; // its unit script is not created yet
        auto m = makeMachine(t.first);
        if (m->load(t.second) && m->active()) threads_.emplace_back(t.first, std::move(m));
        return true;
    });
}

// 0x4B0690 keys both a stickybool and a remote reference to it by (owner, symbol).
// A caller's member offset has no meaning in a different unit's program.
static void forBoolSymbols(vm::Instance& owner, auto visit) {
    if (!owner.program || owner.uid <= 0) return;
    const auto& program = *owner.program;
    for (auto* type = program.type(owner.typeId); type; type = program.type(type->superId))
        for (const auto& m : type->members)
            if (m.init && !std::strcmp(program.nativeName(m.typeId), "stickybool"))
                visit(uint16_t(*m.init), m.offset);
}

void Runtime::bindBoolProperties(vm::Instance& owner) {
    // Older saves keyed a remote write by the caller's instanceref offset.
    // A newer write from a different caller must win when this one streams back in.
    for (const auto& [key, value] : owner.properties) {
        const auto offset = uint32_t(key >> 32);
        const auto* member = owner.program ? owner.program->member(owner.typeId, offset) : nullptr;
        const auto field = owner.fields.find(offset);
        const int32_t target = int32_t(field != owner.fields.end() ? field->second :
                                       member && member->init ? *member->init : 0);
        if (target > 0 && uint16_t(key))
            boolProperties_.try_emplace(std::pair{target, uint16_t(key)}, value != 0);
    }
    // A remote setter can precede the owner's birth. Older saves store only the member.
    forBoolSymbols(owner, [&](uint16_t symbol, uint32_t offset) {
        const auto key = std::pair{owner.uid, symbol};
        if (const auto it = boolProperties_.find(key); it != boolProperties_.end())
            owner.fields[offset] = it->second;
        else if (const auto old = owner.fields.find(offset); old != owner.fields.end() && old->second)
            boolProperties_[key] = true;
    });
}

void Runtime::addObject(Object o, bool start) {
    const auto key = std::to_string(o.uid);
    if (stash_.contains(key)) applyState(o, &stash_[key]), stash_.erase(key); // restored / streamed back in
    if (o.script) bindBoolProperties(*o.script);
    objects_.push_back(std::move(o));
    if (!start || resume(objects_.back())) return;
    fire(EventKind::Start, objects_.back());
    objects_.back().mainPending = true;
    fire(EventKind::Main, objects_.back());
}

// 0x798D20 -> 0x4AB3A0 removes the receiver (0x5BCBA0) and introduces its own
// intro again (0x5BD080). The three Manor dispatchers do this to selected
// objects, not to the unit. Keep the slot stable while its caller is running.
void Runtime::resetIntro(Object& o) {
    const int32_t uid = o.uid;
    endOtherThreads(uid, nullptr);
    const auto owned = [uid](const auto& e) { return uint32_t(e.first >> 32) == uint32_t(uid); };
    std::erase_if(clocks_, owned);
    std::erase_if(sensors_, owned);
    std::erase_if(boolProperties_, [uid](const auto& e) { return e.first.first == uid; });
    std::erase_if(floatProperties_, [uid](const auto& e) { return e.first.first == uid; });
    anchors_.erase(uid);
    grappleOff_.erase(uid);
    o.joint.reset();
    o.added.clear();
    o.tracksLara = false;
    o.body = glm::mat4(1);
    o.animPose.clear();
    if (o.graph) {
        o.graph->sums.fill(0);
        o.graph->total = o.graph->damage = 0;
        o.graph->usedSwimPattern = UINT16_MAX;
    }
    applyState(o, nullptr);
    bindBoolProperties(*o.script);
    ++visibilityVersion_;
    if (onReset) onReset(o);
    fire(EventKind::Start, o);
    o.mainPending = true;
    fire(EventKind::Main, o);
}

const Object* Runtime::find(int32_t uid) const {
    const auto it = std::find_if(objects_.begin(), objects_.end(), [&](const Object& o) { return o.uid == uid; });
    return it == objects_.end() ? nullptr : &*it;
}
Object* Runtime::findMut(int32_t uid) { return const_cast<Object*>(find(uid)); }

std::shared_ptr<vm::Instance> Runtime::instance(int32_t uid) const {
    for (const auto& candidate : objects_) if (candidate.uid == uid) return candidate.script;
    if (const auto d = dormant_.find(uid); d != dormant_.end() && d->second.pending) return d->second.pending;
    if (playerScript_ && playerScript_->uid == uid) return playerScript_;
    for (const auto& [key, instance] : auxiliary_) if (instance->uid == uid) return instance;
    return {};
}

uint32_t Runtime::memberBits(int32_t uid, uint32_t offset) const {
    const auto in = instance(uid);
    if (!in) return 0;
    const auto it = in->fields.find(offset);
    return it == in->fields.end() ? 0 : it->second;
}

void Runtime::setMemberBits(int32_t uid, uint32_t offset, uint32_t bits) {
    if (const auto in = instance(uid)) in->fields[offset] = bits;
}

void Runtime::restartClock(int32_t uid, uint32_t offset, float alarmSeconds) {
    clocks_[(uint64_t(uint32_t(uid)) << 32) | offset] = {2, 0, alarmSeconds, false}; // Stop, SetAlarm, Start
}

void Runtime::screenWipe(bool out, int32_t frames) {
    fadeTarget_ = out ? 1.0f : 0.0f;
    frames = std::max<int32_t>(frames, 1);
    fadeStep_ = std::fabs(fadeTarget_ - fade_) / float(frames);
    if (frames < 2) fade_ = fadeTarget_;
}

void Runtime::recordFailure(int32_t uid, const std::string& name, const vm::Machine& m) {
    if (failures_[{uid, m.failure()}]++ == 0)
        std::fprintf(stderr, "script: uid %d (%s) handler stopped: %s\n", uid, name.c_str(), m.failure().c_str());
}

// STATE (0x57C830 ScriptObject_ChangeState) ends every thread of the object but the one now running its new state.
void Runtime::endOtherThreads(int32_t uid, const vm::Machine* keep) {
    // Do not erase underneath the scheduler or clear a frame in a running native.
    // The normal tick sweep reclaims cancelled threads.
    for (const auto& [owner, m] : threads_) if (owner == uid && m.get() != keep) m->cancel();
    Object* o = findMut(uid);
    if (!o) return;
    for (const auto& m : o->fibers) if (m.get() != keep) m->cancel();
    if (o->machine && o->machine.get() != keep) o->machine->cancel();
}

void Runtime::adopt() {
    if (!soundCues_.empty()) {
        for (const auto& [uid, offset] : std::exchange(soundCues_, {})) {
            vm::Value cue;
            cue.kind = vm::Value::Kind::Member, cue.uid = uid, cue.offset = offset;
            callback(uid, "gamebase", 8, std::span(&cue, 1));
        }
    }
    if (flushingStickies_) return; // the outer adopt delivers what handlers queue
    flushingStickies_ = true;
    for (size_t i = 0; i < stickyChanges_.size(); ++i) {
        const StickyChange c = stickyChanges_[i];
        vm::Value args[2] = {{}, vm::Value::scalar(c.value)};
        args[0].kind = vm::Value::Kind::Member, args[0].uid = c.uid, args[0].offset = c.offset;
        stickyNotifying_.insert({c.uid, c.offset});
        run(c.uid, c.vt, args);
        stickyNotifying_.erase({c.uid, c.offset});
    }
    stickyChanges_.clear();
    flushingStickies_ = false;
}

bool Runtime::grapplePulled(int32_t uid) {
    Object* o = findMut(uid);
    if (!o || !o->script) return false;
    for (int16_t vt = 55; vt <= 60; ++vt) {
        const Function* f = o->script->program->method(o->script->typeId, vt);
        if (!f || f->native || f->returnType || f->wordCount <= 1) continue;
        if (o->machine && o->machine->active()) o->fibers.push_back(std::move(o->machine));
        if (o->name.find("_rb_grapple") != std::string::npos) o->loose = true;
        const auto machine = makeMachine(uid);
        o->machine = machine;
        return execute(uid, machine, [&] { return machine->call(*o->script, vt); });
    }
    return false;
}

bool Runtime::pollsRope(int32_t uid) const {
    const Object* o = find(uid);
    if (!o || !o->script || !o->script->program) return false;
    const auto& p = *o->script->program;
    for (const ScriptType* t = p.type(o->script->typeId); t; t = p.type(t->superId))
        for (const Function& f : t->functions)
            for (const Instr& in : f.code)
                for (const cdc::Pointer& ptr : in.ptrs)
                    if (const Function* c = p.method(ptr); c && c->native && p.functionIndex(c) == 26 && !std::strcmp(p.nativeName(p.owner(c)), "larabase"))
                        return true;
    return false;
}

void Runtime::recordEvent(Event event) {
    events_.push_back(event);
    if (onEvent) onEvent(event);
}

void Runtime::endCinematic(int32_t uid) {
    playerHiddenSlots_ = 0; // [I] the end handlers show every slot their start hid (3523's end, 030's 997); a skipped or broken one leaves none hidden in play
    // Event 1 calls vt 61 which enters the object's own state (4070 enters state 3).
    // A second call to the first non-virtual function would run its timed sequence twice.
    recordEvent({EventKind::CinematicEnd, uid, uid, tick_});
}

uint32_t Runtime::cameraSplineValue(const vm::Value& v) {
    if (v.kind != vm::Value::Kind::Member) return v.bits;
    const auto holder = instance(v.uid);
    if (!holder || !holder->program) return 0xFFFFFFFFu;
    const Member* m = holder->program->member(holder->typeId, v.offset);
    const auto field = holder->fields.find(v.offset);
    if (field == holder->fields.end() && (!m || !m->init)) return 0xFFFFFFFFu;
    // The unit is the owner's (0x775760 ScriptCameraSpline_SetUnit); unit/global scripts (auxiliary instances) use the unit of their program.
    const auto owner = std::find_if(objects_.begin(), objects_.end(), [&](const Object& o) {
        return o.uid == holder->uid || (holder->uid < 0 && o.script && o.script->program == holder->program);
    });
    if (owner == objects_.end()) return 0xFFFFFFFFu;
    auto unit = std::find(cameraUnits_.begin(), cameraUnits_.end(), owner->unit);
    if (unit == cameraUnits_.end()) unit = cameraUnits_.insert(unit, owner->unit);
    const uint32_t index = field != holder->fields.end() ? field->second : *m->init;
    return uint32_t(unit - cameraUnits_.begin()) << 16 | (index & 0xFFFF);
}

void Runtime::uberEvent(int32_t uid, uint32_t event) {
    const auto arg = vm::Value::scalar(event);
    callback(uid, "uberobjectbase", 6, std::span(&arg, 1)); // prototype 6 = vt 54
}

void Runtime::callback(int32_t uid, const char* base, size_t prototype, std::span<const vm::Value> args) {
    const auto self = instance(uid);
    if (!self || !self->program) return;
    for (const ScriptType* t = self->program->type(self->typeId); t; t = self->program->type(t->superId))
        if (t->nativeName == base) {
            if (t->prototypes.size() > prototype && t->prototypes[prototype] >= 0) run(uid, t->prototypes[prototype], args);
            return;
        }
}

// Generator_Spawn 0x781233..0x78123D passes the table's script id at +0x18 to 0x780A90.
// All 79 campaign entries use zero. 0x5B7260 -> 0x5B70A0 then uses the object script (ObjectBase
// +0xD8). The generator's own script remains alive and receives the child's script as its argument.
void Runtime::introduceEnemy(int32_t uid, const cdc::Drm& drm, std::string_view unit, const std::string& name, vec3 pos, float yaw) {
    const auto base = formats::objectBaseSection(drm);
    if (!base || drm.sections[*base].data.size() < 0xDC) return;
    uint32_t scriptId;
    std::memcpy(&scriptId, drm.sections[*base].data.data() + 0xD8, sizeof scriptId);
    if (!scriptId || find(uid)) return;
    std::shared_ptr<vm::Program> program;
    for (const auto& o : objects_)
        if (generatedEnemy(o.uid) && o.unit == unit && o.script && o.script->typeId == scriptId) {
            program = o.script->program;
            break;
        }
    if (!program) {
        std::vector<ScriptType> types;
        for (uint32_t i = 0; i < drm.sections.size(); ++i)
            if (drm.sections[i].type == cdc::SectionType::Script) types.push_back(parseScriptType(drm, i));
        program = std::make_shared<vm::Program>(std::move(types));
        program->unit = unit;
    }
    if (!program->type(scriptId)) return;
    Object o;
    o.uid = uid, o.unit = unit, o.name = name, o.kind = Kind::Scripted;
    o.pos = pos, o.rot.z = yaw + 1.57079632679f;
    o.script = program->instantiate(uid, scriptId);
    addObject(std::move(o));
    if (!savedOrder_.empty()) applySavedOrder();
}

void Runtime::generatorBirth(int32_t generator, int32_t child) {
    const auto arg = vm::Value::object(child);
    callback(generator, "generatorbase", 0, std::span(&arg, 1)); // 0x781354 -> 0x798770
}

// 0x5BCC10 removes instances marked +0x14 bit 0x20. 0x5BC4E0 calls 0x798FA0 before releasing
// the instance. Slot 0x105B828 is prototype 29 (0x7B5066), never the final-death notification.
void Runtime::removeGenerated(int32_t uid) {
    if (!generatedEnemy(uid) || !find(uid)) return;
    callback(uid, "instance", 29, {});
    std::erase_if(threads_, [uid](const auto& t) { return t.first == uid; });
    std::erase_if(objects_, [uid](const Object& o) { return o.uid == uid; });
}

void Runtime::instanceDeath(int32_t uid) {
    if (!instance(uid)) return;
    callback(uid, "instance", 44, {}); // 0x66C327 -> 0x4B0850 -> 0x799390. Only final death, never a regeneration.
    // 0x4B0850 then walks the dispatcher list (0x4AF950..0x4AF980). 0x797260 calls the
    // dispatcher prototype 4 (0x7B3EB4) with the instance, including for a breakable.
    std::vector<int32_t> listeners;
    for (const auto& o : objects_) {
        if (o.dead || !o.script || !o.script->program) continue;
        for (const auto* t = o.script->program->type(o.script->typeId); t; t = o.script->program->type(t->superId))
            if (t->nativeName == "dispatcherbase") {
                listeners.push_back(o.uid);
                break;
            }
    }
    const auto arg = vm::Value::object(uid);
    for (const int32_t listener : listeners) callback(listener, "dispatcherbase", 4, std::span(&arg, 1));
}

void Runtime::contactDamage(int32_t attacker) {
    if (!playerScript_) return;
    const std::array args{vm::Value::object(attacker), vm::Value::object(playerScript_->uid), vm::Value::scalar(0), vm::Value::scalar(0)};
    callback(attacker, "instance", 34, args);
}

void Runtime::weaponHit(int32_t victim, float damage, int damageClass) {
    if (!playerScript_) return;
    const std::array args{vm::Value::object(playerScript_->uid), vm::Value::object(victim),
                          vm::Value::scalar(std::bit_cast<uint32_t>(damage)), vm::Value::scalar(uint32_t(damageClass))};
    callback(victim, "instance", 35, args);
}

bool Runtime::takesHits(int32_t uid) const {
    const auto self = instance(uid);
    if (!self || !self->program) return false;
    for (const ScriptType* t = self->program->type(self->typeId); t; t = self->program->type(t->superId))
        if (t->nativeName == "instance") {
            if (t->prototypes.size() <= 35 || t->prototypes[35] < 0) return false;
            const Function* f = self->program->method(self->typeId, t->prototypes[35]);
            return f && !f->native && f->wordCount > 1;
        }
    return false;
}

void Runtime::run(int32_t uid, int16_t vt, std::span<const vm::Value> args) {
    const auto self = instance(uid);
    if (!self || !self->program) return;
    const Function* f = self->program->method(self->typeId, vt);
    if (!f || f->native || f->wordCount <= 1) return; // not overridden: the base slot does nothing
    Object* o = findMut(uid);
    if (!o) return startThread(*self, *f, args);
    const auto machine = makeMachine(uid);
    if (o->machine && o->machine->active()) o->fibers.push_back(std::move(o->machine));
    o->machine = machine;
    execute(uid, machine, [&] { return machine->start(*self, *f, args); });
}

void Runtime::setPlayerUnit(uint32_t unit, std::optional<uint32_t> previous) {
    playerUnit_ = {unit, previous};
    for (const auto& [name, key] : unitScripts_)
        if (const auto a = auxiliary_.find(key); a != auxiliary_.end()) notifyPlayerUnit(a->second->uid);
}

void Runtime::notifyPlayerUnit(int32_t uid) {
    if (!playerUnit_) return;
    const auto& [unit, previous] = *playerUnit_;
    // gamebase prototypes 17 / 18 / 19 = vt 11 / 12 / 13 (bind 0x7B44A0 NsGameBase_ScriptType::BindNatives -> 0x798370 GameBase_NotifyScriptFn17 / 0x7983B0 GameBase_NotifyScriptFn18 / 0x7983F0 GameBase_NotifyScriptFn19).
    if (previous) {
        const auto now = vm::Value::scalar(unit), before = vm::Value::scalar(*previous);
        callback(uid, "gamebase", 17, std::span(&now, 1));
        callback(uid, "gamebase", 18, std::span(&before, 1));
    } else {
        const auto now = vm::Value::scalar(unit);
        callback(uid, "gamebase", 19, std::span(&now, 1));
    }
}

void Runtime::sendMessage(uint32_t channel, uint32_t id, std::string payload) {
    messages_.push_back({channel, id, std::move(payload), 0});
}

void Runtime::deliverMessage(Message msg) {
    std::vector<int32_t> uids;
    // 0x5D06B5..E2 compares referrer pointers, not owner pointers. A sibling on the
    // same channel is a different listener. Snapshot before any handler can change the world.
    auto collect = [&](const vm::Instance& in) {
        if (!in.program) return;
        for (const ScriptType* t = in.program->type(in.typeId); t; t = in.program->type(t->superId))
            for (const Member& m : t->members) {
                if (std::strcmp(in.program->nativeName(m.typeId), "messagechannel")) continue;
                const auto it = in.fields.find(m.offset);
                if (it == in.fields.end() || it->second != msg.channel) continue;
                // A derived declaration replaces the base slot; it doesn't create a second reference.
                if (t->id != in.typeId && in.program->member(in.typeId, m.offset) != &m) continue;
                const bool self = in.uid == msg.sender && (!msg.member || *msg.member == m.offset);
                const uint32_t mode = m.init.value_or(2);
                if (self ? mode == 3 : mode == 1 || mode == 2) uids.push_back(in.uid);
            }
    };
    for (const Object& o : objects_) if (o.script) collect(*o.script);
    const size_t firstAux = uids.size();
    for (const auto& [key, in] : auxiliary_) collect(*in);
    // 0x5D0700 appends subscribers, 0x5D0670 visits them from the head. Auxiliary UIDs count down
    // in creation order and survive saves. The program addresses in auxiliary_ change each run.
    std::sort(uids.begin() + firstAux, uids.end(), std::greater<>{});
    if (playerScript_) collect(*playerScript_);
    vm::Value args[3] = {vm::Value::scalar(msg.channel), vm::Value::scalar(msg.id), {}};
    args[2].kind = vm::Value::Kind::Constant, args[2].text = &*payloads_.insert(std::move(msg.payload)).first;
    for (const int32_t uid : uids) run(uid, 0, args);
}

void Runtime::openPda() {
    pdaMarkers_.clear();
    // The menu suspends ticks. Do not drain other messages or advance clocks to answer this query.
    deliverMessage({channelId("channel_PDA_status"), 0, "open", 0});
}

void Runtime::cinematicEvent(int32_t uid, uint32_t id) {
    const vm::Value arg = vm::Value::scalar(id);
    run(uid, 45, std::span(&arg, 1));
}

void Runtime::cameraSplineDone(uint32_t value) {
    std::vector<int32_t> uids;
    for (const Object& o : objects_) uids.push_back(o.uid);
    const vm::Value arg = vm::Value::scalar(value);
    for (const int32_t uid : uids) callback(uid, "dispatcherbase", 7, std::span(&arg, 1));
}

// Runs the intro's real handler. If an unsupported opcode/binding stops it, the older static-link path is
// retained; any activation already produced by the VM suppresses that fallback to avoid duplicate effects.
void Runtime::fire(EventKind k, Object& o, bool announce) {
    if (announce && k != EventKind::Start && k != EventKind::Main) recordEvent({k, o.uid, o.uid, tick_});
    int16_t vt = -1;
    switch (k) {
    case EventKind::FirstIn: vt = kVtOnFirstIn; break;
    case EventKind::In: vt = kVtOnIn; break;
    case EventKind::Out: vt = kVtOnOut; break;
    case EventKind::Cross: vt = kVtPlaneCross; break;
    case EventKind::Use: {
        const SwitchUse use = o.kind == Kind::Switch ? switchUsed(o) : SwitchUse{};
        if (use.stayed) {
            // A use that leaves the switch in its state (the locked state 2 of the one-way switches, transition 2 back
            // into it) is a failed try: the exe starts the transition (vt 19 with its id; the l7_arctic_sea drawbridge
            // wheel 9103's vt 19 (2) posts "reaction=interactFail") and the state is not entered anew. The switch
            // stays free for another try.
            o.state = 0, o.t = 0;
            const vm::Value arg = vm::Value::scalar(uint32_t(use.transition));
            run(o.uid, 19, std::span(&arg, 1));
            return;
        }
        // [I] vt 20 keeps running with a zero argument (the "on" id) whatever state id the use arrived at: ours has no
        // return transitions (the shadow pillars' switches are pulled again and again and each pull must read "on"),
        // so the id the exe would pass (type 3637 vt 20: 0 -> vt 55, 1 -> vt 54) is not passed on yet.
        vt = kVtSwitchUsed;
        // Switch bases (e.g. 3637) receive the state change in vt 20 and dispatch the used state to vt 55; a script that
        // overrides vt 20 below the vt 55 definer handles the use there with state 0 (l2 elevator switch 10112: vt20(0)
        // -> STATE 1 -> the elevator) [I: the state value; our machines start with zeroed arguments].
        if (vt == kVtSwitchUsed && o.script && o.script->program)
            for (const ScriptType* t = o.script->program->type(o.script->typeId); t; t = o.script->program->type(t->superId)) {
                const auto has = [&](int16_t slot) { return std::ranges::any_of(t->functions, [&](const auto& f) { return f.vtIndex == slot; }); };
                if (has(kVtSwitchUsed)) break;
                if (has(20)) { vt = 20; break; }
            }
        break;
    }
    case EventKind::Start: vt = -2; break; // StartObject enters state 0 (Program::startup)
    case EventKind::Main: vt = -3; break;  // function 2 is the object's main/polling script
    default: return;
    }
    const int32_t source = o.uid;
    const size_t eventCount = events_.size();
    bool completed = false;
    if (o.script) {
        if (o.machine && o.machine->active() && k == EventKind::Main) {
            completed = true; // function 2 waits until the constructor's thread finishes (retried in tick)
        } else {
            // Each event runs as its own thread in the exe; a sleeping earlier handler keeps running beside it.
            if (o.machine && o.machine->active()) o.fibers.push_back(std::move(o.machine));
            const auto machine = makeMachine(source);
            o.machine = machine;
            completed = execute(source, machine, [&] { return machine->call(*o.script, vt); });
            if (k == EventKind::Main) o.mainPending = false;
        }
    }
    if (events_.size() != eventCount || completed) return;
    const auto it = o.links.find(vt);
    if (it == o.links.end() || fallbackDepth_ >= 8) return; // static links can form cycles (survey found l2 plane loops)
    ++fallbackDepth_;
    for (const int32_t target : std::vector<int32_t>(it->second)) { // copy: activation may not invalidate
        recordEvent({EventKind::Activate, source, target, tick_});
        Object* t = findMut(target);
        if (t) fire(EventKind::Use, *t, false);
        if (t && t->kind == Kind::Door && t->state == 0) t->state = t->clips ? 1 : 2, t->t = 0; // [I] doors only open
    }
    --fallbackDepth_;
}

// Unit/global script instances (unitref/globalsref Get), one per (program, type).
std::shared_ptr<vm::Instance> Runtime::auxiliaryInstance(const std::shared_ptr<vm::Program>& program, uint32_t typeId) {
    auto& slot = auxiliary_[std::make_pair(program.get(), typeId)];
    if (slot) return slot;
    const auto saved = savedAux_.find({program->unit, typeId}); // a load: the saved uid, then the saved state below
    const int32_t uid = saved != savedAux_.end() ? saved->second.at(0).get<int32_t>() : nextAuxiliaryUid_--;
    const auto instance = slot = program->instantiate(uid, typeId);
    // The globals (gameglobalsbase) hold engine-created script objects in SCRIPT members that have no initial value
    // (type 5 +4/+8/+12/+272/+356/+432/+436 -> types 76/75/74/72/73/60/77; l5 soundvolumes call `globals.member12`
    // vt 20 of type 74) [O bytecode]; ours are auxiliary instances like the globals [I: the engine's construction].
    for (const ScriptType* t = program->type(typeId); t; t = program->type(t->superId))
        if (t->nativeName == "gameglobalsbase") {
            for (const Member& m : program->type(typeId)->members)
                if ((m.type & 0x8F) == 11 && m.typeId && !m.init && m.typeId != typeId)
                    instance->fields[m.offset] = instance->initial[m.offset] = uint32_t(auxiliaryInstance(program, m.typeId)->uid);
            break;
        }
    if (const auto again = savedAux_.find({program->unit, typeId}); again != savedAux_.end()) {
        const auto& a = again->second;
        instance->fields = a.at(1).get<std::map<uint32_t, uint32_t>>();
        instance->strings = a.at(2).get<std::map<uint32_t, std::string>>();
        instance->properties = a.at(3).get<std::map<uint64_t, uint32_t>>();
        bindBoolProperties(*instance);
        savedAux_.erase(again);
    }
    if (typeId == kGameGlobals)
        for (const auto& [off, value] : globalStickies_) instance->fields[off] = value;
    return instance;
}

// 0xA13EC8 is shared by CoreBase's random natives, independently of the animation graph RNG.
// Seed as 0x5976F0 does, with 0x598550's default seed. 0x4A2C1C reseeds from RDTSC in the
// original. Keep the default for repeatable input replays and resume the exact stream on load.
uint32_t Runtime::ScriptRandom::next() {
    if (!target) {
        uint32_t seed = 12345;
        source = seed % 55 + 1;
        target = seed % 18 + 1;
        for (auto it = values.rbegin(); it != values.rend(); ++it) {
            *it = seed;
            seed = uint32_t((uint64_t(seed) * 16807) % 0x7FFFFFFF);
        }
    }
    // 0x597780: add with 32-bit wrap, then walk both cursors backwards.
    const uint32_t result = (values[target - 1] += values[source - 1]);
    if (!--target) target = 55;
    if (!--source) source = 55;
    return result;
}

// A VM thread whose natives act for `source` (the intro uid that owns the thread).
std::shared_ptr<vm::Machine> Runtime::makeMachine(int32_t source) {
    {
        auto resolve = [this](int32_t uid) { return instance(uid); };
        auto auxiliary = [this](const std::shared_ptr<vm::Program>& program, uint32_t typeId) {
            return auxiliaryInstance(program, typeId);
        };
        auto native = [this, source, resolve, auxiliary](vm::NativeContext& nc) -> bool {
            const char* name = nc.name;
            // CoreBase 8 / 9 (0x795E50 / 0x795E70): inclusive integer and float ranges.
            // l4_traprooms 5923 waits a random 1..7 seconds. Returning zero spins its ambient loop.
            if (!std::strcmp(name, "corebase") && nc.args.size() == 2 && (nc.function == 8 || nc.function == 9)) {
                const uint32_t lo = nc.args[0].bits, hi = nc.args[1].bits, draw = scriptRandom_.next();
                if (nc.function == 8) { // 0x4A2CA0: unsigned remainder, including when the lower bound is negative
                    const uint32_t count = hi - lo + 1;
                    nc.result = vm::Value::scalar(lo + (count ? draw % count : draw));
                } else { // 0x4A2CD0: the low 23 bits, rounded to float before scaling
                    const float t = float(draw & 0x7FFFFF) / 8388607.0f;
                    const double a = std::bit_cast<float>(lo), b = std::bit_cast<float>(hi);
                    nc.result = vm::Value::scalar(std::bit_cast<uint32_t>(float(a + (b - a) * t)));
                }
                return true;
            }
            // Tutorial popups (takePopups): uilocalstrproperty 1 Get (0x7A1D70 UiLocalStrProperty_Get) yields the property's locals.bin id (the
            // exe's string object; ours keeps the id), uipopupmgr 0 Show(text, condition, seconds) and 8 Hide.
            if (!std::strcmp(name, "uilocalstrproperty") && nc.function == 1) {
                uint32_t id = 0;
                if (nc.receiver.kind == vm::Value::Kind::Member)
                    if (const auto holder = resolve(nc.receiver.uid))
                        if (const Member* m = holder->program->member(holder->typeId, nc.receiver.offset); m && m->init) id = *m->init;
                nc.result = vm::Value::scalar(id);
                return true;
            }
            if (!std::strcmp(name, "uipopupmgr") && (nc.function == 0 || nc.function == 8)) {
                if (nc.function == 8) popups_.push_back({});
                else if (nc.args.size() == 3) popups_.push_back({int(nc.args[0].bits), std::bit_cast<float>(nc.args[2].bits)});
                return true;
            }
            // Natives with no per-object state (tru.exe thunks that ignore the receiver value).
            if (!std::strcmp(name, "globaleffect") && (nc.function == 5 || nc.function == 6) && nc.args.size() == 1) {
                // FadeOut / FadeIn over N frames (0x4A4EB0 NtGlobalEffect_FadeOut / 0x4A4EF0 NtGlobalEffect_FadeIn: GAMELOOP_SetScreenWipe(10, 100 | 0, max(N, 1))).
                // 0x52E8B0 GAMELOOP_SetScreenWipe [O decomp]: step = (target - current) / N, N < 2 jumps to the target at once; each frame moves
                // it by step x timeMult (0x5DA230 GAMELOOP_UpdateTime: timeMult = frame time / 33 333 us), so N counts 30 fps frames.
                screenWipe(nc.function == 5, int32_t(nc.args[0].bits));
                return true;
            }
            // globaleffect 8 Snow(%) (0x4A4F90 GlobalEffect_SetSnow -> 0x52E130 Weather_SetSnow) and 11 Rain(%) (0x4A4FC0 GlobalEffect_SetRain -> 0x53AB30 Weather_SetRain): the weather amounts
            // (one clears the other); 12 Lightning(min s, max s) (0x4A4FD0 GlobalEffect_SetLightning -> 0x52E080 Weather_SetLightningInterval). fx::Precipitation runs them.
            if (!std::strcmp(name, "globaleffect") && (nc.function == 8 || nc.function == 11) && nc.args.size() == 1) {
                const int32_t p = int32_t(nc.args[0].bits);
                (nc.function == 8 ? weather_.snow : weather_.rain) = p;
                if (p) (nc.function == 8 ? weather_.rain : weather_.snow) = 0;
                return true;
            }
            if (!std::strcmp(name, "globaleffect") && nc.function == 12 && nc.args.size() == 2) {
                weather_.lightningMin = int32_t(nc.args[0].bits), weather_.lightningMax = int32_t(nc.args[1].bits);
                return true;
            }
            if (!std::strcmp(name, "larabase") && (nc.function == 58 || nc.function == 59 || nc.function == 60) && nc.args.empty()) {
                // INSTANCE_Post(player, 0x1D4..0x1D6, 0) (0x778000/20/40). Valgrind's steam sends 0x1D4
                // before taking 250 health. tickHazards handles the grip reaction; 0x1D5 and 0x1D6 remain unclassified.
                recordEvent({EventKind::PlayerMessage, source, int32_t(0x1D4 + nc.function - 58), tick_});
                return true;
            }
            // larabase 52 (thunk 0x79A4B0 -> 0x777DD0 LaraBase_MountBike): INSTANCE_Post 0x85 to the bike in the instanceref argument and to
            // Lara, who is on it at once (the chapter-start intros' event-1 handlers: l4 5484 -> 5482, l5 7530 -> 7229).
            if (!std::strcmp(name, "larabase") && nc.function == 52 && nc.args.size() == 1) {
                const vm::Value& a = nc.args[0];
                int32_t bike = a.kind == vm::Value::Kind::Object ? a.uid : int32_t(a.bits);
                if (a.kind == vm::Value::Kind::Member)
                    if (const auto holder = resolve(a.uid)) bike = int32_t(holder->fields[a.offset]);
                if (bike) mounts_.push_back(bike), lastBike_ = bike;
                return true;
            }
            // larabase 53 (0x79A4D0 -> 0x777E10 LaraBase_RemountVehicle): post 0x85 again to the bike 52 last named (Lara +0xF00 vehicle), if any:
            // l4_ballcourt's 190_mex end handler (6389 vt 58) puts her back on bike 5482 for the ride out.
            if (!std::strcmp(name, "larabase") && nc.function == 53 && nc.args.empty()) {
                if (lastBike_) mounts_.push_back(lastBike_);
                return true;
            }
            // larabase 54 (0x79A4E0 -> 0x777E40 LaraBase_IsHerVehicle): true when the instance in the instanceref argument is her vehicle
            // (Lara +0xF00, non-null): the bike 52 last named here, else the one the world says she rides (the world
            // binding below; one binding answered alone before, so l4_trailstart's reveal 6677 never set her down beside
            // bike 5482). l5_valgrind's 240_val_gate (7464 vt 58) remembers with it that she rode in on bike 7229, to put
            // her back on it afterwards.
            if (!std::strcmp(name, "larabase") && nc.function == 54 && nc.args.size() == 1) {
                const vm::Value& a = nc.args[0];
                int32_t bike = a.kind == vm::Value::Kind::Object ? a.uid : int32_t(a.bits);
                if (a.kind == vm::Value::Kind::Member)
                    if (const auto holder = resolve(a.uid)) bike = int32_t(holder->fields[a.offset]);
                if (!water_ || (bike != 0 && bike == lastBike_)) {
                    nc.result = vm::Value::scalar(bike != 0 && bike == lastBike_);
                    return true;
                }
            }
            // larabase 19 / 20 (0x79A0E0 / 0x79A100 -> 0x777A30 LaraBase_SetGauntletCharged / 0x777A40 Lara_GetGauntletCharged -> 0x698850 Gauntlet_SetCharged / 0x698860 Lara_GetGauntletCharged): set / get the global
            // byte 0xECFC88 g_GauntletCharged, "gauntlet charged" (l5_valgrind volume 7511: charged outside the gate's area, not charged
            // inside it until the gate is open). 0x6A6530 Instance_SetMaterialShaderConstants passes it (1 / 0) in the instance's shader constant 6 (the
            // gear's glow); the player save holds it (0x6F5910 +0xD4). Ours keeps and saves it (Runtime::gauntletCharged);
            // nothing draws by it yet.
            if (!std::strcmp(name, "larabase") && nc.function == 19 && nc.args.size() == 1) {
                gauntletCharged_ = (nc.args[0].bits & 0xFF) != 0;
                return true;
            }
            if (!std::strcmp(name, "larabase") && nc.function == 20 && nc.args.empty()) {
                nc.result = vm::Value::scalar(gauntletCharged_);
                return true;
            }
            // anchor (type 54; NtAnchor {anchor object*}: vtable +8 position, +0xC rotation; a null anchor reads zeros,
            // 0x4A3CB0 NtAnchor_GetPosition / 0x4A3D20 NtAnchor_GetRotation). Results are 16-byte vectors (NativeContext::words). 0 Position (0x7966B0 ScriptNative_Anchor_Position); 1 VectorTo
            // (0x7966F0 Anchor_NativeVectorTo -> 0x4AB870 Anchor_VectorTo: position(args[0]) - position(receiver), w = 0; a null argument skips the call);
            // 3 / 4 / 5 rows 0 / 1 / 2 of the rotation's matrix (0x4A3D20 NtAnchor_GetRotation then 0x4A3840 Rotation_GetAxisX / 0x4A3870 Rotation_GetAxisY / 0x4A38A0 Rotation_GetAxisZ over
            // 0x49D500 cdc_Matrix_Build_XYZOrder), i.e. its local x / y / z axis. Anchors here are object values (`instance` 4 / 6 / 8 results,
            // marker anchors with kAnchorBit): Lara's script = her root (TickInput) and rotation (0, 0, yaw + pi/2);
            // another object = its origin or HInfo marker (setAnchorAt) and intro rotation. Anchor 2 (0x4AB8F0 ScriptAnchor_GetOffset2) is not
            // called by any shipped script.
            if (!std::strcmp(name, "anchor") && (nc.function <= 1 || (nc.function >= 3 && nc.function <= 5))) {
                // The anchor as an object value; one stored in a member (l1_seafloor's planes keep Lara's, `instance` 6,
                // in +48) holds the object's uid (a marker id is not kept there [I]). uid 0 = a null anchor.
                const auto anchor = [&](const vm::Value& a) -> std::optional<vm::Value> {
                    if (a.kind == vm::Value::Kind::Object) return a;
                    if (a.kind == vm::Value::Kind::Member) {
                        const auto holder = resolve(a.uid);
                        if (!holder) return std::nullopt;
                        const auto it = holder->fields.find(a.offset);
                        return vm::Value::object(it == holder->fields.end() ? 0 : int32_t(it->second));
                    }
                    if (a.kind == vm::Value::Kind::Scalar && a.bits == 0 && !a.text) return vm::Value::object(0);
                    return std::nullopt;
                };
                const auto position = [&](const vm::Value& v) -> std::optional<vec3> {
                    const auto a = anchor(v);
                    if (!a) return std::nullopt;
                    if (!a->uid) return vec3(0);
                    if (playerScript_ && a->uid == playerScript_->uid) return playerPos_;
                    const int32_t marker = a->bits & kAnchorBit ? int32_t(a->bits & 0xFFFF) : -1;
                    if (anchorAt_) return anchorAt_(a->uid, marker);
                    const Object* o = find(a->uid);
                    return o && marker < 0 ? std::optional(o->pos) : std::nullopt;
                };
                const auto vector = [&](vec3 v) {
                    nc.wordCount = 4;
                    nc.words = {std::bit_cast<uint32_t>(v.x), std::bit_cast<uint32_t>(v.y), std::bit_cast<uint32_t>(v.z), 0u};
                    return true;
                };
                if (nc.function == 0 && nc.args.empty()) {
                    const auto p = position(nc.receiver);
                    return p && vector(*p);
                }
                if (nc.function == 1 && nc.args.size() == 1) {
                    const auto other = anchor(nc.args[0]);
                    if (other && !other->uid) return true; // a null argument: no call, the result untouched
                    const auto from = position(nc.receiver), to = position(nc.args[0]);
                    return from && to && vector(*to - *from);
                }
                if (nc.function >= 3 && nc.args.empty()) {
                    const auto a = anchor(nc.receiver);
                    if (!a) return false;
                    vec3 euler(0);
                    if (!a->uid) {
                    } else if (playerScript_ && a->uid == playerScript_->uid) {
                        euler.z = playerYaw_ + std::numbers::pi_v<float> / 2;
                    } else if (const Object* o = find(a->uid)) {
                        euler = o->rot; // [I] a marker anchor's own frame is not modelled: the object's
                    } else {
                        return false;
                    }
                    const glm::mat4 r = glm::rotate(glm::mat4(1), euler.x, vec3(1, 0, 0)) * glm::rotate(glm::mat4(1), euler.y, vec3(0, 1, 0)) *
                                        glm::rotate(glm::mat4(1), euler.z, vec3(0, 0, 1));
                    return vector(vec3(r[int(nc.function) - 3]));
                }
            }
            // larabase 21 / 22 (playerAnimPosts): the argument is the address of an `animation` member, {u16 object,
            // u16 1, u32 pattern} (0x4A4800 ScriptAnimation_GetPattern reads the record word +2 behind value +4: the pattern); a null one skips it.
            if (!std::strcmp(name, "larabase") && (nc.function == 21 || nc.function == 22) && nc.args.size() == 1) {
                const vm::Value& a = nc.args[0];
                if (a.kind == vm::Value::Kind::Scalar && a.bits == 0) return true;
                const auto holder = a.kind == vm::Value::Kind::Member ? resolve(a.uid) : nullptr;
                const Member* m = holder ? holder->program->member(holder->typeId, a.offset) : nullptr;
                if (!m || !m->init || std::strcmp(holder->program->nativeName(m->typeId), "animation")) return false;
                playerAnimPosts_.push_back({nc.function == 21 ? 0x1DAu : 0x1DBu, m->initWords[0]});
                return true;
            }
            // gamebase 50 (0x7B2BB0 -> 0x779C60) passes a DTP id and cameraanchor. 0x5E1180 sets
            // the unit and record on camera 4 before the tower's gamebase 53 selects it.
            if (!std::strcmp(name, "gamebase") && nc.function == 50 && !nc.args.empty()) {
                const vm::Value& a = nc.args[0];
                uint32_t id = a.bits;
                if (a.kind == vm::Value::Kind::Member)
                    if (const auto holder = resolve(a.uid)) id = holder->fields[a.offset];
                if (camera_ && id != 0xFFFFFFFFu) camera_(CameraRequest::SetPushData, {}, id, 0);
                return true;
            }
            // Thor's gear objects (g_gauntletleft / g_gauntletright / g_belt) Lara carries in her object slots, set by
            // the type 205 equip helpers vt 59-61 that unit/chapter scripts call: larabase 38 (0x777E90 Lara_HasObjectNamed: an object of
            // that name is in one of her 15 slots), 37 (0x7161F0 LaraBase_AttachObjectByName: attach it), 42 (0x6F5A10 Lara_DropSlotObject: drop a slot's object). The
            // show helpers vt 62-64 only unhide a draw group while its object is carried. [I] our 42 drops every gear
            // object (its slot argument is not tracked; the equip helpers call it together) but not Mjolnir
            // ("wp_thorhammer", given by 37 at the end of 250_val_hammer; no script drops it [O string survey]). 14
            // (0x7793F0 LaraBase_PostSlotMessage: post 0x19B/0x146 to a slot) has nothing to stow.
            if (!std::strcmp(name, "larabase") && (nc.function == 14 || nc.function == 37 || nc.function == 38 || nc.function == 42)) {
                const auto text = std::find_if(nc.args.begin(), nc.args.end(), [](const vm::Value& a) { return a.text; });
                if (nc.function == 37 && text != nc.args.end()) playerObjects_.insert(*text->text);
                if (nc.function == 42) std::erase_if(playerObjects_, [](const std::string& o) { return o.starts_with("g_"); });
                nc.result = vm::Value::scalar(nc.function == 38 && text != nc.args.end() && playerObjects_.contains(*text->text));
                return true;
            }
            // cinematic 8..10 (0x797010 / 0x797020 / 0x797040 -> 0x4A4C20 / 0x4A4C70 / 0x4A4CC0): a latent NtCineSequence on the
            // receiver's stream; its update 0x4ADAA0 first waits until that stream is the one playing, then until the
            // player's time passes zero (8), the float given (9) or FLT_MAX (10, constant 0x845884 kFltMax) [O].
            // Ours plays (or skips) a cutscene at the end of the tick that activated it (World::checkLevelEnd), so
            // the call blocks through the tick of an activation and returns from the next on [I: a time inside the
            // stream (9) is not told apart from its end]; a receiver not activated this tick does not block (ours
            // has nothing later to wait for: l4_trailstart's reveal 6677 calls it on a stream that is never ended
            // here, and waiting stopped it before it set her down). l2_maproom volume 2636 waits so for cinematic
            // 2624 before it hands the left gauntlet over. 10 takes any receiver (0x4A4CC0 starts the sequence on whatever
            // stream value it is given): a value held in a local (unit scripts' handlers stopped on it in user logs) names
            // the cinematic intro by its uid [I].
            if (!std::strcmp(name, "cinematic") && ((nc.function == 9 && nc.args.size() == 1 &&
                                                     (nc.receiver.kind == vm::Value::Kind::Member || nc.receiver.kind == vm::Value::Kind::Object)) ||
                                                    ((nc.function == 8 || nc.function == 10) && nc.args.empty()))) {
                const int32_t uid = nc.receiver.kind == vm::Value::Kind::Member || nc.receiver.kind == vm::Value::Kind::Object
                    ? nc.receiver.uid : int32_t(nc.receiver.bits);
                nc.wait = std::any_of(events_.begin(), events_.end(), [&](const Event& e) {
                    return e.kind == EventKind::Activate && e.target == uid && e.tick == tick_;
                });
                return true;
            }
            // microphone (bind 0x7AC8A0 NtMicrophone_ScriptType::Bind): the audio listener's placement between camera and Lara (1/2 two floats ->
            // 0x5852F0 Microphone_SetBlendA / 0x585320 Microphone_SetBlendB, 3-5 one float, 6 attach to an instance, 7 detach -> 0x585350 Microphone_AttachInstance). Ours: the listener
            // stays on the camera [U: the blend].
            if (!std::strcmp(name, "microphone") && nc.function >= 1 && nc.function <= 7) return true;
            // Receiver-independent bindings whose side effects other engine systems own (sound: below, once bound).
            // reverb 1 (0x4AA750 ScriptNative_Reverb -> 0x582B70 SOUND_SetReverbEnvironment) copies the 13 SFX-reverb settings its value points to into the audio
            // environment (globalsoundinfo +0x2C reverbEnvironment; AUDIO.md §9.15). The value is a member of a unit's globals script
            // (soundvolumes pass e.g. globals +16 [O]); its initial value lives in that unit's DRM. A null receiver is skipped.
            if (!std::strcmp(name, "reverb") && nc.function == 1 && reverb_ && nc.receiver.kind == vm::Value::Kind::Member)
                if (const auto owner = resolve(nc.receiver.uid); owner && owner->program)
                    if (const Member* m = owner->program->member(owner->typeId, nc.receiver.offset); m && m->initAt) {
                        const auto o = std::find_if(objects_.begin(), objects_.end(),
                                                    [&](const Object& x) { return x.script && x.script->program == owner->program; });
                        if (o != objects_.end()) audio_.reverbUnit = o->unit, audio_.reverbAt = *m->initAt, reverb_(o->unit, *m->initAt);
                        nc.result = vm::Value::scalar(0);
                        return true;
                    }
            // soundgroup (Runtime::soundCategories): the value is the category, a local's initial value (Machine::push) or a member's.
            if (!std::strcmp(name, "soundgroup")) {
                std::optional<uint32_t> category;
                if (nc.receiver.kind == vm::Value::Kind::Scalar) category = nc.receiver.bits;
                else if (nc.receiver.kind == vm::Value::Kind::Member)
                    if (const auto owner = resolve(nc.receiver.uid); owner && owner->program)
                        if (const Member* m = owner->program->member(owner->typeId, nc.receiver.offset); m && m->init) category = *m->init;
                if (category && (nc.function == 1 || nc.function == 3) && nc.args.size() == 2) {
                    SoundCategoryFade& f = soundCategories_[*category];
                    const float value = std::bit_cast<float>(nc.args[0].bits), seconds = std::bit_cast<float>(nc.args[1].bits);
                    f.target = nc.function == 1 ? value : f.volume + value;
                    f.secondsLeft = seconds;
                    if (seconds <= 0) f.volume = f.target, f.secondsLeft = 0, soundCategoriesChanged(0); // [I] at once, not at the next update
                }
                nc.result = vm::Value::scalar(0);
                return true;
            }
            // cinematic (bind 0x7AC050 NtCinematic_ScriptType::Bind): 0 Create (0x4ABD30 Cinematic_CreateStream -> 0x4A4D10 Cinematic_CreateUnitStream) and 2 IsCreated (0x4ABD40 CinematicScript_IsStreamCreated) the member's stream,
            // which the cinematic base's preload state (3523 fn 13) polls; 1 Play(create) (0x796F90 -> 0x4ADB50 Cinematic_Play: plays the
            // stream, creating it first when asked; 1) from the play state 3523 fn 12 after its fade. Ours loads a cutscene
            // when it plays and plays it at the vt 57 activation (World::checkLevelEnd), so it is always ready [I].
            if (!std::strcmp(name, "cinematic") && (nc.function == 0 || nc.function == 2 || (nc.function == 1 && nc.args.size() == 1))) {
                nc.result = vm::Value::scalar(1);
                return true;
            }
            // unlockable (bind 0x7AD470 NtUnlockable_ScriptType::BindNatives): 1 IsUnlocked (0x5DB8A0 Unlockable_IsUnlocked), 2 Unlock (0x5D6600 Unlockable_Unlock) the extras item; ours has no extras.
            for (const char* passive : {"corebase", "uipopupmgr", "uilocalstrproperty", "globaleffect", "reverb",
                                        "unlockable"})
                if (!std::strcmp(name, passive)) { nc.result = vm::Value::scalar(0); return true; }
            // gamebase 32 (0x797E50 -> 0x714DE0 GlobalEffect_FreeList) frees a global effect list at a cinematic's start (cinematic_object base
            // vt 45 event 0); no effect on play.
            if (!std::strcmp(name, "gamebase") && nc.function == 32 && nc.args.empty()) return true;
            // gamebase 25 (0x797D30 -> 0x6E37B0) adds or replaces a named marker, 26 (0x797D70
            // -> 0x6DF010) marks it for removal. Type 9746 uses its anchor and a model-specific
            // vertical offset when the PDA opens. Rebuild these world positions each time it opens.
            if (!std::strcmp(name, "gamebase") && (nc.function == 25 || nc.function == 26) &&
                nc.args.size() == (nc.function == 25 ? 5u : 1u)) {
                const auto* key = nc.args[0].text;
                if (!key || key->empty()) return true;
                if (nc.function == 26) {
                    pdaMarkers_.erase(*key);
                    return true;
                }
                const auto& at = nc.args[1];
                if (at.kind == vm::Value::Kind::Scalar && !at.bits) return true; // null position
                const auto owner = at.kind == vm::Value::Kind::Member ? resolve(at.uid) : nullptr;
                if (!owner) return false;
                PdaMarker marker;
                for (int i = 0; i < 3; ++i) {
                    const auto it = owner->fields.find(at.offset + 4u * uint32_t(i));
                    marker.position[i] = it == owner->fields.end() ? 0.0f : std::bit_cast<float>(it->second);
                    marker.color[i] = std::bit_cast<float>(nc.args[size_t(i) + 2].bits);
                }
                pdaMarkers_[*key] = marker;
                return true;
            }
            // gamebase 27 SetColourRamp(slot, r, g, b, seconds) (0x797D90 -> 0x776130 GameBase_SetColourRamp -> 0x773290 ColourRamp_SetTarget): colourRamps(); the
            // yacht scripts (ms_uo_yacht 7651, co_yacht 7714) call it. Runtime::tick moves the current colours.
            if (!std::strcmp(name, "gamebase") && nc.function == 27 && nc.args.size() == 5) {
                const uint32_t slot = nc.args[0].bits;
                if (slot < colourRamps_.size()) {
                    ColourRamp& c = colourRamps_[slot];
                    c.target = {std::bit_cast<float>(nc.args[1].bits), std::bit_cast<float>(nc.args[2].bits),
                                std::bit_cast<float>(nc.args[3].bits), 1.0f};
                    c.seconds = std::bit_cast<float>(nc.args[4].bits);
                }
                if (!std::exchange(colourRampLogged_, true)) {
                    const auto f = [&](size_t i) { return double(std::bit_cast<float>(nc.args[i].bits)); };
                    std::fprintf(stderr, "script: gamebase 27 SetColourRamp(%u, %.3f %.3f %.3f, %.2f s) stored; no renderer reads "
                                 "the colour ramps yet (tru.exe render constants 8 / 9 [U])\n", slot, f(1), f(2), f(3), f(4));
                }
                return true;
            }
            // uberobjectevent 0 (CALLU: receiver = the event vt 54 got, its index; argument = the member {object, index}):
            // does the event name this member's event?
            // A local event member arrives as its index (vm::Machine::push).
            if (!std::strcmp(name, "uberobjectevent") && nc.function == 0 && nc.args.size() == 1) {
                uint32_t index = nc.args[0].bits;
                if (nc.args[0].kind == vm::Value::Kind::Member) {
                    const auto holder = resolve(nc.args[0].uid);
                    const auto f = holder ? holder->fields.find(nc.args[0].offset + 4) : decltype(holder->fields.end()){};
                    index = holder && f != holder->fields.end() ? f->second : 0xFFFFFFFFu;
                }
                nc.result = vm::Value::scalar(index == nc.receiver.bits);
                return true;
            }
            // uberobjectbase 3 (0x79D0D0 -> 0x4A4490 UberObject_AttachTo): AttachTo(anchor): the receiver's uber instance (0x4D12D0 UberObject_GetInstanceByIndex) goes to the
            // anchor's vtable slot 6 (ModelMarkerAnchor 0x4D3180 UberObjectSection::ModelMarkerAnchor::AttachInstance / cdc 0x5BE250 cdc::ModelMarkerAnchor::AttachInstance -> INSTANCE link 0x5B4DE0 INSTANCE_AttachToParent at the anchor's
            // marker); a null anchor does nothing. l1 ship props and l7's endgame gun 8401 (a section onto marker 33) run it
            // in their constructors. Ours draws an uber object as one model, its sections in place [I: no visible change].
            if (!std::strcmp(name, "uberobjectbase") && nc.function == 3 && nc.args.size() == 2) return true; // the anchor value: two words
            // uberobjectbase 1 on a command held in a local (its index, vm::Machine::push), as the receiver or the argument
            // of the object (l7_arctic_sea 9115's constructor: `PUSHLA 0; CALL1`).
            if (!std::strcmp(name, "uberobjectbase") && nc.function == 1 && uber_) {
                const bool local = nc.receiver.kind == vm::Value::Kind::Scalar && nc.args.empty();
                const bool argument = nc.args.size() == 1 && nc.args[0].kind == vm::Value::Kind::Scalar;
                const int32_t uid = nc.receiver.kind == vm::Value::Kind::Object ? nc.receiver.uid : source;
                if ((local || argument) && find(uid)) {
                    uint32_t result = 0;
                    if (!uber_(uid, 1, local ? nc.receiver.bits : nc.args[0].bits, 0, nc.args, result)) return false;
                    nc.result = vm::Value::scalar(result);
                    return true;
                }
            }
            // Receivers: a member address (object uid + offset), an object, or a native value held in a local.
            auto self = resolve(nc.receiver.uid);
            // An instanceref held in a local may also be an object value (instance 14/15 GetInstanceRef results).
            const bool refObject = nc.receiver.kind == vm::Value::Kind::Object && !std::strcmp(name, "instanceref");
            const bool inLocal = nc.receiver.kind == vm::Value::Kind::Scalar || refObject;
            uint32_t localValue = refObject ? uint32_t(nc.receiver.uid) : nc.receiver.bits;
            if (inLocal && !std::strcmp(name, "instanceref")) {
                auto target = resolve(int32_t(localValue));
                if (nc.function == 7 && nc.args.empty()) { // Get: null when unbound (0x4AC070 InstanceRef_Get)
                    nc.result = target ? vm::Value::object(target->uid) : vm::Value::scalar(0);
                    return true;
                }
                if (nc.function == 3 && nc.args.empty()) { birth(int32_t(localValue)); return true; } // Birth (0x4AC0D0)
                if (nc.function == 6 && nc.args.empty()) { nc.wait = !target; return true; }
            }
            // A native value given as receiver / argument: an object's uid, a member's assigned (else declared) value, or a
            // local's value.
            const auto nativeValue = [&](const vm::Value& v) -> uint32_t {
                if (v.kind == vm::Value::Kind::Object) return uint32_t(v.uid);
                if (v.kind != vm::Value::Kind::Member) return v.bits;
                const auto holder = resolve(v.uid);
                if (!holder || !holder->program) return 0;
                if (const auto f = holder->fields.find(v.offset); f != holder->fields.end()) return f->second;
                const Member* m = holder->program->member(holder->typeId, v.offset);
                return m && m->init ? *m->init : 0;
            };
            // marker 1 (0x79A890 -> 0x4A5600) constructs a MarkerAnchor around an intro UID. The
            // constructor at 0x4A4D60 reads a u16, distinct from the intro's flow marker at +0x52.
            // Keep the UID even for a marker with no script. 0x5BE060 resolves it at playback.
            if (!std::strcmp(name, "marker") && nc.function == 1 && nc.args.empty()) {
                nc.result = vm::Value::object(int32_t(nativeValue(nc.receiver) & 0xFFFF));
                return true;
            }
            // 0x7787C0 resolves the obstacle in its owner's unit, including on a unit
            // script. The index is a u32. Zero is the first record.
            if (enemy_ && self && self->program && !std::strcmp(name, "plannerobstacle") && nc.function <= 1 && nc.args.empty()) {
                vm::Value record = vm::Value::scalar(nativeValue(nc.receiver));
                record.text = &self->program->unit;
                uint32_t result = 0;
                return enemy_(self->uid, name, nc.function, {&record, 1}, result);
            }
            // jumphelper 1 (0x799E30 -> 0x4A5440). 0x4A5400 resolves its packed pair of
            // u16s at construction to a stream unit and a record in unitData +0x48.
            if (enemy_ && !std::strcmp(name, "jumphelper") && nc.function == 1 && nc.args.size() == 1) {
                const std::array args{vm::Value::scalar(nativeValue(nc.receiver)), nc.args[0]};
                uint32_t result = 0;
                return enemy_(nc.receiver.uid, name, nc.function, args, result);
            }
            // instanceref 9 / 12 / 15 (0x4B0900 / 0x4B08A0). A symbol can name an unloaded
            // dispatcher, e.g. the return trip from Baldr's tomb. Notify live owners as 0x4AF6D0 does.
            if (!std::strcmp(name, "instanceref") && ((nc.function == 9 && nc.args.size() == 2) ||
                                                      ((nc.function == 12 || nc.function == 15) && nc.args.size() == 1))) {
                const int32_t target = int32_t(nativeValue(nc.receiver));
                const uint16_t symbol = uint16_t(nativeValue(nc.args[0]));
                const auto key = std::pair{target, symbol};
                if (nc.function == 9) {
                    if (nc.args[0].kind == vm::Value::Kind::Scalar && !symbol) return true;
                    const bool value = (nc.args[1].bits & 0xFF) != 0;
                    boolProperties_[key] = value;
                    if (const auto owner = resolve(target))
                        forBoolSymbols(*owner, [&](uint16_t id, uint32_t offset) {
                            if (id != symbol) return;
                            owner->fields[offset] = value;
                            if (!stickyNotifying_.contains({target, offset}))
                                stickyChanges_.push_back({target, offset, 6, value});
                        });
                } else {
                    const auto it = boolProperties_.find(key);
                    nc.result = vm::Value::scalar(it != boolProperties_.end() && it->second);
                }
                return true;
            }
            // instanceref 10 SetFloatProperty(symbol, float) (thunk 0x799B30 -> 0x4B1870 InstanceRef_SetFloatProperty): args[0] the address of the
            // 2-byte property symbol (null: no call), args[1] the float; 0x4B1700 PropertyStore_FindOrCreateFloatSlot finds / creates the (instance, symbol)
            // slot in the dynamic property store's (*0xA13F18 g_ScriptDynamicPropertyStore) float block and stores it. 13 / 16 GetFloatProperty(symbol)
            // (0x799B70 -> 0x4B1700 PropertyStore_FindOrCreateFloatSlot) read it, 0 when unset. The owner notification 0x4AF7B0 PropertyStore_NotifyOwner is not modelled [U: who listens;
            // l7_arctic_sea's constructor and vt 13 pass the god-ray strength 0.8 to dispatcher 9089 so].
            if (!std::strcmp(name, "instanceref") && ((nc.function == 10 && nc.args.size() == 2) ||
                                                      ((nc.function == 13 || nc.function == 16) && nc.args.size() == 1))) {
                const int32_t target = int32_t(nativeValue(nc.receiver));
                const uint32_t symbol = nativeValue(nc.args[0]) & 0xFFFF;
                const bool null = nc.args[0].kind == vm::Value::Kind::Scalar && nc.args[0].bits == 0;
                if (nc.function == 10) {
                    if (!null) floatProperties_[{target, symbol}] = nc.args[1].bits;
                    nc.result = vm::Value::scalar(0);
                } else {
                    const auto it = floatProperties_.find({target, symbol});
                    nc.result = vm::Value::scalar(it != floatProperties_.end() ? it->second : 0);
                }
                return true;
            }
            // Both 0x4AAEC0 (IsLoaded) and 0x4AD310 (Get) use 0x5C1B50. Match the
            // full stream ID copied from Level +0x4C at 0x5D231A, not an incoming
            // portal. setUnits excludes cinematic-only registrations from unitRefs_.
            if (!std::strcmp(name, "unitref") && (nc.function == 1 || nc.function == 3) && nc.args.empty()) {
                const uint32_t id = nativeValue(nc.receiver);
                const auto loaded = std::ranges::find_if(unitRefs_, [&](const auto& entry) {
                    const auto& drm = entry.second.drm;
                    if (!drm || drm->sections.empty() || drm->sections.front().data.size() < 0x50) return false;
                    uint32_t stream;
                    std::memcpy(&stream, drm->sections.front().data.data() + 0x4C, sizeof stream);
                    return stream == id;
                });
                if (nc.function == 1) {
                    nc.result = vm::Value::scalar(loaded != unitRefs_.end());
                    return true;
                }
                nc.result = vm::Value::scalar(0);
                if (loaded == unitRefs_.end()) return true;
                // Get returns that stream's own script (+0xC8). Its intro constructors
                // may need the instance before the unit's main thread starts.
                const auto target = unitScripts_.find(loaded->first);
                if (target == unitScripts_.end()) return true;
                const auto& key = target->second;
                if (self && self->program.get() == key.first)
                    nc.result = vm::Value::object(auxiliaryInstance(self->program, key.second)->uid);
                else if (const int32_t uid = unitScriptUid(loaded->first))
                    nc.result = vm::Value::object(uid);
                return true;
            }
            // instanceref 0 (0x79A940 -> 0x4A52E0 InstanceRef_Equals, as unitref 0): receiver and argument name the same instance; either may
            // be a member, a local's value or an object (instance 14 GetInstanceRef results; l1_seafloor 978, l7_arctic_sea
            // 9280 compare the entering instance with their refs).
            if (!std::strcmp(name, "instanceref") && nc.function == 0 && nc.args.size() == 1) {
                const auto ref = [&](const vm::Value& v) -> uint32_t {
                    if (v.kind == vm::Value::Kind::Object) return uint32_t(v.uid);
                    if (v.kind != vm::Value::Kind::Member) return v.bits;
                    const auto holder = resolve(v.uid);
                    if (!holder || !holder->program) return 0;
                    if (const auto f = holder->fields.find(v.offset); f != holder->fields.end()) return f->second;
                    const Member* m = holder->program->member(holder->typeId, v.offset);
                    return m && m->init ? *m->init : 0;
                };
                const uint32_t a = refObject ? localValue : ref(nc.receiver), b = ref(nc.args[0]);
                nc.result = vm::Value::scalar(a != 0 && a == b);
                return true;
            }
            // unitref 0 (0x4A52E0 InstanceRef_Equals): receiver and argument name the same unit. Values are stream unit ids: a unitref member's
            // initial value, or the unit a gamebase callback passes (l1_cine_ship_sinking unit script vt 11: the player's
            // new unit == its own 41).
            if (!std::strcmp(name, "unitref") && nc.function == 0 && nc.args.size() == 1) {
                const auto unit = [&](const vm::Value& v) -> uint32_t {
                    if (v.kind != vm::Value::Kind::Member) return v.bits;
                    const auto holder = resolve(v.uid);
                    if (!holder || !holder->program) return 0;
                    if (const auto f = holder->fields.find(v.offset); f != holder->fields.end()) return f->second;
                    const Member* m = holder->program->member(holder->typeId, v.offset);
                    return m && m->init ? *m->init : 0;
                };
                const uint32_t a = unit(nc.receiver), b = unit(nc.args[0]);
                nc.result = vm::Value::scalar(a != 0 && (a & 0xFFFF) == (b & 0xFFFF));
                return true;
            }
            // Equality whose receiver is an argument held in a local (OnMessage's channel: `channel == this.channel`,
            // 0x4A2E90 MessageChannel_Equals compares the channels) against a member.
            if (inLocal && !std::strcmp(name, "messagechannel") && nc.function == 3 && nc.args.size() == 1) {
                const auto& a = nc.args[0];
                const auto other = a.kind == vm::Value::Kind::Member ? resolve(a.uid) : nullptr;
                nc.result = vm::Value::scalar(localValue == (other ? other->fields[a.offset] : a.bits));
                return true;
            }
            if (!std::strcmp(name, "music") && nc.function >= 1 && nc.function <= 3) {
                MusicRequest r{self ? self->uid : 0, nc.function, {}, -1, nc.args.empty() ? 0.0f : std::bit_cast<float>(nc.args[0].bits),
                               nc.function == 2 && nc.args.size() > 1 ? std::bit_cast<float>(nc.args[1].bits) : 0.0f};
                if (self && self->program && nc.receiver.kind == vm::Value::Kind::Member) {
                    if (const Member* m = self->program->member(self->typeId, nc.receiver.offset)) {
                        if (nc.function != 3) r.track = m->initText;
                        if (m->init2) r.slot = int32_t(*m->init2);
                    }
                } else if (nc.receiver.kind == vm::Value::Kind::Scalar && nc.receiver.text) { // a music local (Machine::call)
                    if (nc.function != 3) r.track = *nc.receiver.text;
                    r.slot = int32_t(nc.receiver.bits);
                }
                if (nc.function == 3 || !r.track.empty()) audio_.apply(r), musicRequests_.push_back(std::move(r));
                nc.result = vm::Value::scalar(0);
                return true;
            }
            // NtInput 1 (0x798B20 -> 0x4A5290): flags & 4 in the selected player's 48-byte
            // action record. This includes a held stick, not just a new edge (0x482C20).
            if (!std::strcmp(name, "input") && nc.function == 1 && nc.args.size() == 2) {
                const uint32_t action = nativeValue(nc.args[0]);
                if (action >= 64 || nativeValue(nc.args[1]) != 0) return false;
                nc.result = vm::Value::scalar((heldActions_ >> action) & 1);
                return true;
            }
            // These types bind the same 4-byte comparison (0x796FD0 -> 0x4AA4D0).
            if (nc.args.size() == 1 && ((nc.function == 0 && (!std::strcmp(name, "damagetype") || !std::strcmp(name, "inputaction"))) ||
                                       (!std::strcmp(name, "cinematic") && nc.function == 4))) {
                nc.result = vm::Value::scalar(nativeValue(nc.receiver) == nativeValue(nc.args[0]));
                return true;
            }
            if ((!self || !self->program) && !std::strcmp(name, "animated")) { nc.result = vm::Value::scalar(0); return true; }
            // NtCamera 16 (0x7ABE60 -> 0x796C40): 0x4A4930 converts both floats to integers
            // for 0x6457A0 (a bare ret on PC). The Valhalla bridge trigger continues after it.
            if (!std::strcmp(name, "camera") && nc.function == 16 && nc.args.size() == 2) return true;
            // NtCamera slots bound by 0x7ABE60 through 0x796C20 and 0x796BB0.
            // Both wrappers call 0x79D8E0 (ret 4) on PC. Let the caller continue.
            if (!std::strcmp(name, "camera") && nc.args.size() == 1) {
                switch (nc.function) {
                case 1: case 2: case 3: case 8: case 9: case 11: case 12: case 14: case 15: return true;
                }
            }
            if (!self || !self->program) return false;
            const auto program = self->program;
            const uint32_t off = nc.receiver.offset;
            auto field = [&]() -> uint32_t& { return self->fields[off]; };
            // modifiable (bind 0x7AC970 NtModifiable_ScriptType::BindNatives) / animated on an object with an anim graph: the member is its owner's anim
            // component (Instance +0x294 animComponent_294; docs/formats/ANIMGRAPH.md). 0 same component (0x4A52E0 InstanceRef_Equals), 1 post 0x30 (two
            // floats, not modelled), 2 the state's flag 0x40 (query 0xED), 3 stimulus(stimulus, value) (0x4AC390 Modifiable_PostStimulus:
            // message 0x33, value < 0 = any), 4 start transition by id (0x32), 5 / 6 running transition id or -1 (0xE9),
            // 7 enter state by id (0x2E), 8 state id (0xE8). animated 0/1 play a clip by {object, list index}.
            if (Object* owner = (!std::strcmp(name, "modifiable") || !std::strcmp(name, "animated")) ? findMut(self->uid) : nullptr;
                owner && owner->graph && (owner->graph->set->graph || name[0] == 'a')) {
                auto& g = *owner->graph;
                const auto memberValue = [&](const vm::Value& v, bool second) -> std::optional<uint32_t> {
                    if (v.kind != vm::Value::Kind::Member) return v.bits;
                    const auto holder = resolve(v.uid);
                    if (!holder || !holder->program) return std::nullopt;
                    if (const auto f = holder->fields.find(v.offset + (second ? 4 : 0)); f != holder->fields.end()) return f->second;
                    const Member* m = holder->program->member(holder->typeId, v.offset);
                    return m ? (second ? m->init2 : m->init) : std::nullopt;
                };
                if (name[0] == 'a') {
                    // 0x796910 → 0x4A4730 (fn 3) creates the same wait as 0x4ADA50 (fn 0),
                    // without playing a clip. The bling scripts loop over play (1) then wait (3).
                    // Both poll channel 0's finished bit (0x4A46C0 → 0x5B1FE0), even after a takeover.
                    if ((nc.function == 3 && nc.args.empty()) || nc.resuming) {
                        nc.wait = g.clip >= 0 && size_t(g.clip) < g.set->clips.size() &&
                                  (g.loop || g.t < g.set->clips[size_t(g.clip)].durationSeconds());
                        return true;
                    }
                    if (nc.function > 1 || nc.args.size() != 1) return false;
                    const auto index = memberValue(nc.args[0], true);
                    if (index && *index < g.set->clips.size()) {
                        g.clip = int(*index), g.t = 0, g.loop = false;
                        nc.wait = nc.function == 0;
                    }
                    return true;
                }
                const auto& G = *g.set->graph;
                switch (nc.function) {
                case 0:
                    if (nc.args.size() != 1) return false;
                    nc.result = vm::Value::scalar(nc.args[0].kind == vm::Value::Kind::Member && nc.args[0].uid == self->uid);
                    return true;
                case 1: return true;
                case 2: nc.result = vm::Value::scalar((G.states[size_t(g.state)].flags & 0x40) != 0); return true;
                case 3: {
                    if (nc.args.size() != 2) return false;
                    const auto mask = memberValue(nc.args[0], false);
                    if (!mask) return false;
                    const int32_t value = int32_t(nc.args[1].bits);
                    graphStimulus(owner->uid, *mask, value < 0 ? -1.0f : float(value));
                    return true;
                }
                case 4: case 7: {
                    if (nc.args.size() != 1) return false;
                    const int i = nc.function == 4 ? G.transitionById(int32_t(nc.args[0].bits)) : G.stateById(int32_t(nc.args[0].bits));
                    if (i >= 0) nc.function == 4 ? graphBegin(owner->uid, i) : graphEnter(owner->uid, i);
                    return true;
                }
                case 5: case 6:
                    nc.result = vm::Value::scalar(uint32_t(g.transition >= 0 ? int32_t(G.transitions[size_t(g.transition)].index) : -1));
                    return true;
                case 8: { // [I] a running transition reports its target (the exe: the state it left, query 0xE8 = comp
                    // +4); l3_chapel's plate lights fire 4818 and checks it in the same handler (vt 55 -> pillars vt 60)
                    const int t = g.transition >= 0 ? G.transitions[size_t(g.transition)].target : -1;
                    nc.result = vm::Value::scalar(uint32_t(int32_t(G.states[size_t(t >= 0 ? t : g.state)].index)));
                    return true;
                }
                default: return false;
                }
            }
            // animated on an object without clips (no skeleton) plays nothing.
            if (!std::strcmp(name, "animated")) { nc.result = vm::Value::scalar(0); return true; }
            if (!std::strcmp(name, "clock") && nc.receiver.kind == vm::Value::Kind::Member) {
                // tru.exe 0x4A3450..0x4A34F0, update 0x4A3960. A clock's alarm (+0x14) starts as its member's second
                // init value [I: the adrenaline trackers' time-out clock {0, 6.0} is started without a SetAlarm and
                // must not fire at once; the first value would be the repeat flag +0x19, 0 in every clock seen].
                const uint64_t clockKey = (uint64_t(uint32_t(self->uid)) << 32) | off;
                if (!clocks_.contains(clockKey))
                    if (const Member* m = program->member(self->typeId, off); m && m->init2) clocks_[clockKey].alarm = std::bit_cast<float>(uint32_t(*m->init2));
                Clock& c = clocks_[clockKey];
                switch (nc.function) {
                case 0: if (c.state != 2) c = {2, 0, c.alarm, false}; return true;  // Start
                case 1: c.state = 0; return true;                                    // Stop
                case 2: if (c.state == 2) c.state = 1; return true;                  // Pause
                case 3: if (c.state == 1) c.state = 2; return true;                  // Resume
                case 4: nc.result = vm::Value::scalar(c.state == 2); return true;     // IsRunning
                case 5: case 7: nc.result = vm::Value::scalar(std::bit_cast<uint32_t>(c.elapsed)); return true;
                case 6: case 8: nc.result = vm::Value::scalar(std::bit_cast<uint32_t>(c.alarm)); return true;
                case 9:                                                                // SetAlarm
                    if (nc.args.size() != 1) return false;
                    c.alarm = std::bit_cast<float>(nc.args[0].bits), c.fired = false;
                    return true;
                case 10:                                                               // same clock
                    if (nc.args.size() != 1) return false;
                    nc.result = vm::Value::scalar(nc.args[0].kind == vm::Value::Kind::Member && nc.args[0].uid == self->uid &&
                                                  nc.args[0].offset == off);
                    return true;
                default: return false;
                }
            }
            if (!std::strcmp(name, "terraingroup") && (nc.function == 2 || nc.function == 3)) {
                const Member* m = program->member(self->typeId, off);
                if (!m || !m->init || !m->init2 || !terrain_ || (nc.function == 2 ? nc.args.size() != 1 : !nc.args.empty()))
                    return false;
                // Natural enabled semantics: tru.exe 0x5C2480 TerrainGroup_IsEnabled reports the disabled flag pair instead.
                uint32_t result = 0;
                if (!terrain_(self->uid, uint16_t(*m->init), *m->init2, nc.function, nc.args, result)) return false;
                nc.result = vm::Value::scalar(result);
                return true;
            }
            if (!std::strcmp(name, "light") && (nc.function == 1 || nc.function == 2) && light_) {
                const Member* m = program->member(self->typeId, off);
                if (!m || !m->init || (nc.function == 1 ? nc.args.size() != 1 : !nc.args.empty())) return false;
                uint32_t result = 0;
                if (!light_(self->uid, *m->init, nc.function, nc.args, result)) return false;
                nc.result = vm::Value::scalar(result);
                return true;
            }
            // health on Lara's script: 8 percent, 9 current value, 5 enters the death
            // state, 1 / 2 hit her (death volumes and planes).
            // Without an enemy binding an isolated Runtime may supply its own health getter.
            // 3 heals her (0x4A5180 ScriptHealth_Heal: INSTANCE_Post(5, amount) = the health pack message, l3_main_hall 4129 passes 400).
            if (!std::strcmp(name, "health") && health_ &&
                ((nc.function == 9 && (!enemy_ || self == playerScript_)) ||
                 ((nc.function == 1 || nc.function == 2 || nc.function == 3 || nc.function == 5 || nc.function == 8) &&
                  playerScript_ && self == playerScript_))) {
                uint32_t result = 0;
                if (!health_(nc.function, nc.args, result)) return false;
                nc.result = vm::Value::scalar(result);
                return true;
            }
            if (!std::strcmp(name, "triggerplanebase") && (nc.function == 0 || nc.function == 1)) return true; // 0x79D8E0 Stub_EmptyStdcall: empty
            if (!std::strcmp(name, "triggervolumebase") && (nc.function == 0 || nc.function == 1) && nc.args.size() == 1) {
                // Add (0x4A43E0 TriggerVolume_AddInstance) / Remove (0x4A4410 TriggerVolume_RemoveInstance) an instance the volume tests: Lara (Object::tracksLara) or another
                // instance (Object::added, tickTrackedInstances; l4_ballcourt 6519 adds push block 6504). Null: nothing.
                const vm::Value& a = nc.args[0];
                int32_t uid = a.kind == vm::Value::Kind::Object ? a.uid : int32_t(a.bits);
                if (a.kind == vm::Value::Kind::Member) {
                    const auto holder = resolve(a.uid);
                    uid = holder ? int32_t(holder->fields[a.offset]) : 0;
                }
                Object* o = uid ? findMut(self->uid) : nullptr;
                if (!o) return true;
                if (playerScript_ && uid == playerScript_->uid) o->tracksLara = nc.function == 0;
                else if (nc.function == 1) std::erase(o->added, uid), o->holds.erase(uid);
                else if (std::ranges::find(o->added, uid) == o->added.end()) o->added.push_back(uid);
                return true;
            }
            if (!std::strcmp(name, "markup") && (nc.function == 0 || nc.function == 1) && markup_) {
                const Member* m = program->member(self->typeId, off);
                if (!m || !m->init || nc.args.size() != (nc.function == 0 ? 1u : 0u)) return false;
                // 0x4A5640 / 0x4A56B0: markup belongs to the receiver, not an arbitrary live intro
                // in the caller's DRM.
                const std::string* unit = &program->unit;
                if (self->uid >= 0) {
                    const Object* owner = find(self->uid);
                    if (!owner) return false;
                    unit = &owner->unit;
                }
                uint32_t result = 0;
                if (!markup_(*unit, *m->init, nc.function, nc.args, result)) return false;
                nc.result = vm::Value::scalar(result);
                return true;
            }
            if (!std::strcmp(name, "gamebase") && nc.function >= 4 && nc.function <= 7) {
                const size_t expected = nc.function == 4 ? 1 : 2;
                if (nc.args.size() != expected || nc.args[0].bits >= 256) return false;
                auto& value = gameValues_[nc.args[0].bits];
                if (nc.function == 4) nc.result = vm::Value::scalar(value);
                else if (nc.function == 5) value = uint8_t(nc.args[1].bits);
                else if (nc.function == 6) value = uint8_t(value + nc.args[1].bits);
                else value = uint8_t(value - nc.args[1].bits);
                return true;
            }
            if (!std::strcmp(name, "playerref")) {
                if (!playerScript_) return false;
                if (nc.function == 0) { nc.result = vm::Value::object(playerScript_->uid); return true; } // Get
                if (nc.function == 2) { nc.result = vm::Value::scalar(0); return true; } // WaitUntilLoaded: already loaded
                return false;
            }
            if (!std::strcmp(name, "messagechannel") && (nc.function == 0 || nc.function == 1)) return true; // debug stubs
            // Send (0x4A2E70 -> 0x5D0670): the subscriber loop calls each listener at
            // 0x5D06E0 before returning to the sending CALLU. Only engine posts queue.
            if (!std::strcmp(name, "messagechannel") && nc.function == 2 && nc.args.size() == 2) {
                // NtMessageChannel +8 is the first init word (0x4A36A4, accessor 0x5247C0).
                // 0x5D0681..93 rejects receive-only and unknown modes before visiting any listener.
                const Member* ref = program->member(self->typeId, off);
                const uint32_t mode = ref ? ref->init.value_or(2) : 2;
                if (mode != 0 && mode != 2 && mode != 3) return true;
                const auto channel = field();
                const std::string* text = nc.args[1].text;
                if (message_ && !message_(channel, nc.args[0].bits, text ? std::string_view(*text) : std::string_view{})) return false;
                deliverMessage({channel, nc.args[0].bits, text ? *text : std::string(), self->uid, off});
                return true;
            }
            if (!std::strcmp(name, "modifiable") && nc.function == 3 && nc.args.size() == 2) {
                const auto value = resolve(nc.args[0].uid);
                if (!value) return false;
                field() = nc.args[0].kind == vm::Value::Kind::Member ? value->fields[nc.args[0].offset] : nc.args[0].bits;
                return true;
            }
            // Sticky equality (0x7B3390 -> 0x7B2940 Sticky_Equals) compares identity (owner key, sticky id), not values.
            if ((!std::strcmp(name, "stickybool") || !std::strcmp(name, "stickyint") || !std::strcmp(name, "stickyfloat")) &&
                nc.function == 3 && nc.args.size() == 1) {
                nc.result = vm::Value::scalar(nc.args[0].kind == vm::Value::Kind::Member && nc.args[0].uid == self->uid &&
                                              nc.args[0].offset == off);
                return true;
            }
            if (!std::strcmp(name, "messagechannel") && nc.function == 3 && nc.args.size() == 1) {
                const auto other = resolve(nc.args[0].uid);
                if (!other) return false;
                nc.result = vm::Value::scalar(field() == other->fields[nc.args[0].offset]);
                return true;
            }
            // cinematicevent 0: equality with the event id a cinematic_object's vt 45 receives; the members hold the ids
            // as their initial value (0, 1, 2, 5-8, 10-24).
            if (!std::strcmp(name, "cinematicevent") && nc.function == 0 && nc.args.size() == 1 && nc.receiver.kind == vm::Value::Kind::Member) {
                const Member* m = program->member(self->typeId, off);
                const auto it = self->fields.find(off);
                const uint32_t mine = it != self->fields.end() ? it->second : m && m->init ? *m->init : 0;
                nc.result = vm::Value::scalar(mine == nc.args[0].bits);
                return true;
            }
            // modifiable 4 (message 0x32: start the transition with that id) on a switch, whose graph ours keeps as the
            // state id in its modifiable member (switchUsed): the id moves to the transition's target; when that state
            // can be used again (it leaves by the use stimulus) the switch is free for another pull. The one-way wall
            // switches' "off reaction" (type 3637 vt 58: modifiable 4 (1)) after a jammed try: l1_kraken_room switch 55,
            // reset by gear 36's event 1 [O bytecode]. [I] the reaction's clip is not played.
            if (!std::strcmp(name, "modifiable") && nc.function == 4 && nc.args.size() == 1)
                if (Object* o = findMut(self->uid); o && o->kind == Kind::Switch && !o->graph) {
                    const auto set = graphSet(o->name);
                    if (set && set->graph) {
                        const auto& G = *set->graph;
                        if (const int ti = G.transitionById(int32_t(nc.args[0].bits)); ti >= 0 && G.transitions[size_t(ti)].target >= 0) {
                            const int target = G.transitions[size_t(ti)].target;
                            field() = uint32_t(int32_t(G.states[size_t(target)].index));
                            if (G.pickUse(target, formats::kStimulusUse, 0, graphSeed_) >= 0 && o->state == 2) o->state = 0, o->t = 0;
                        }
                    }
                    return true;
                }
            // modifiable 7 (0x4A5A90 ScriptTarget_PostSetState) posts message 0x2E with the value to the instance: an anim-graph object (handler
            // 0x6B4440 AnimGraph_HandleMessage) enters the state with that id at once (state list query 0xE6, 0x6A5660 AnimGraph_EnterState); other receivers [U].
            if (!std::strcmp(name, "modifiable") && nc.function == 7 && nc.args.size() == 1) {
                // A switch keeps its graph state as the id in this member (switchUsed): scripts lock and free their
                // switches with it. l7_arctic_sea's constructor: 9103 vt 63 -> 7 (2), free again by vt 62 -> 7 (1) once four
                // stones and four swords are counted; l4_ballcourt exit switch 5469's constructor: 7 (2) until keyhole 6501
                // (vt 62 -> vt 60 -> 7 (1)); l1_kraken_room 498: 7 (2) until the "Kraken dead" broadcast (vt 0 -> 7 (1)).
                // In the locked state 2 a use is a failed try (Runtime::fire). A switch whose new state can be used is free.
                // [O tru.exe] thunk 0x79ABA0 -> 0x4A5A90 ScriptTarget_PostSetState posts 0x2E for every receiver; anim-graph handler 0x6B4440 AnimGraph_HandleMessage ->
                // 0x6B453B enters the state by id (no class check).
                if (Object* o = findMut(self->uid); o && o->kind == Kind::Switch && !o->graph) {
                    if (const auto set = graphSet(o->name); set && set->graph)
                        if (const int state = set->graph->stateById(int32_t(nc.args[0].bits)); state >= 0) {
                            // (its own member, whichever of the chain's `modifiable` members the caller reached it by)
                            self->fields[modifiableMember(*self).value_or(off)] = nc.args[0].bits;
                            if (o->state == 2 && set->graph->pickUse(state, formats::kStimulusUse, 0, graphSeed_) >= 0) o->state = 0, o->t = 0;
                        }
                    return true;
                }
                // A door keeps its own open / close flow (Object::state, the opening and open clips; modifiable 4 below): the state's
                // animation says where it goes, at once. Ship hall doors (graph: id 1 idle_open, 2 / 3 idle_close, 4 no animation):
                // l1_ship_natla_room door 1291's constructor (type 6571) enters 1, so it stands open from the load (tru.exe: open
                // at 060_med_natla, Wine segment matrices of 1291 = 1290's after modifiable 4 (1)); 060's start enters 4 on it, which keeps its pose.
                if (Object* o = findMut(self->uid); o && o->kind == Kind::Door && !o->graph) {
                    if (const auto set = graphSet(o->name); set && set->graph && o->clipNames && o->clipNames->size() == 2)
                        if (const int state = set->graph->stateById(int32_t(nc.args[0].bits)); state >= 0) {
                            const int anim = set->graph->states[size_t(state)].anim;
                            const std::string clip = anim >= 0 && size_t(anim) < set->names.size() ? set->names[size_t(anim)] : std::string();
                            if (clip == (*o->clipNames)[1]) o->state = 2, o->t = 0;                     // its open idle
                            else if (contains(clip, "close") && contains(clip, "idle")) o->state = 0, o->t = 0; // closed
                        }
                    return true;
                }
                if (const Object* o = find(self->uid); o && o->graph && o->graph->set->graph)
                    if (const int state = o->graph->set->graph->stateById(int32_t(nc.args[0].bits)); state >= 0) graphEnter(self->uid, state);
                return true;
            }
            // uigamedata 1 (0x60D630 Stub_ReturnFalse) always returns 0; 14 (0x77BBF0 UIGameData_SetGlobalByte) sets a global UI byte no gameplay reads [U].
            if (!std::strcmp(name, "uigamedata") && nc.function == 1 && nc.args.empty()) {
                nc.result = vm::Value::scalar(0);
                return true;
            }
            if (!std::strcmp(name, "uigamedata") && nc.function == 14 && nc.args.size() == 1) return true;
            // 0x7A0D40 -> 0x77E170 -> 0x5DFB20. The seven chapter endings pass a start unit, a UI
            // flag and two zeroes. The separate front-end path that clears the save isn't a level end.
            if (!std::strcmp(name, "uigamedata") && nc.function == 27 && nc.args.size() == 4 &&
                nc.args[0].text && !nc.args[2].bits && !nc.args[3].bits) {
                auto& unit = levelRequest_.emplace();
                unit = *nc.args[0].text;
                std::ranges::transform(unit, unit.begin(), [](unsigned char c) { return char(std::tolower(c)); });
                return true;
            }
            // 0x797C90 -> 0x775FE0 -> 0x528DF0 initializes a null camera reference (two words).
            if (!std::strcmp(name, "gamebase") && nc.function == 20 && nc.args.empty()) {
                nc.wordCount = 2;
                return true;
            }
            // padshock (NtPadshock: gamepad rumble) and camerashake -> feedback_ (game/Feedback.hpp); 0 = same member
            // (0x4AE670 ScriptSound_IsSameHandle compares the instances). Anything unmodelled returns 0 and runs on (l5_valaskjalf_entryb lever
            // 7188's vt 55 continues past them to its sound and WAIT).
            if (!std::strcmp(name, "padshock") || !std::strcmp(name, "camerashake")) {
                const bool shake = name[0] == 'c';
                nc.result = vm::Value::scalar(0);
                if (!shake && nc.function == 0 && nc.args.size() == 1) {
                    nc.result = vm::Value::scalar(nc.args[0].kind == vm::Value::Kind::Member && nc.args[0].uid == self->uid &&
                                                  nc.args[0].offset == off);
                    return true;
                }
                uint32_t result = 0;
                const Member* m = program->member(self->typeId, off);
                const auto it = self->fields.find(off); // an assigned value, else the initial one (no field inserted)
                const uint32_t value = it != self->fields.end() ? it->second : m && m->init ? *m->init : 0;
                if (m && feedback_ && feedback_(shake, (uint64_t(uint32_t(self->uid)) << 32) | off, *m, value, nc.function, nc.args, result))
                    nc.result = vm::Value::scalar(result);
                return true;
            }
            if (!std::strcmp(name, "instance") && (nc.function == 0 || nc.function == 1)) return true; // debug print
            if (!std::strcmp(name, "instanceref") && nc.function == 4) {
                nc.result = vm::Value::scalar(resolve(int32_t(field())) ? 1u : 0u); // target-present guard
                return true;
            }
            // Birth (thunk 0x799AB0 -> 0x4AC0D0): introduces the intro if it is in a loaded unit and neither alive nor dead
            // (0x555A10 GameTracker_IsInstanceDead dead bits, 0x5B3950 INSTANCE_Find alive -> 0x5B38F0 STREAM_FindLoadedUnitForIntro -> 0x5BD080 INSTANCE_IntroduceIntro); else it prints "InstanceRef::Birth FAILED" and
            // returns. Not latent. Ours: dormant intros only (every other one is alive while its unit is loaded).
            if (!std::strcmp(name, "instanceref") && nc.function == 3) {
                birth(int32_t(field()));
                return true;
            }
            if (!std::strcmp(name, "instanceref") && nc.function == 6) { // birthed wait (latent, 0x4A53B0)
                nc.wait = !resolve(int32_t(field())); // blocks until the target exists
                nc.result = vm::Value::scalar(0);
                return true;
            }
            if (!std::strcmp(name, "instanceref") && nc.function == 7) { // Get: null when unbound (0x4AC070 InstanceRef_Get)
                auto target = resolve(int32_t(field()));
                nc.result = target ? vm::Value::object(target->uid) : vm::Value::scalar(0);
                return true;
            }
            if (!std::strcmp(name, "globalsref") && nc.function == 0) { // Get
                const Member* m = program->member(self->typeId, off);
                if (!m || !m->argTypeId) return false;
                nc.result = vm::Value::object(auxiliary(program, m->argTypeId)->uid);
                return true;
            }
            // Experience-adjustment settings (registration 0x7AEDE0 NtUIExperienceAdjustmentMenu_ScriptType::RegisterNatives, thunks 0x7A06B0..0x7A07F0 -> 0x77BA80..0x77BB60) [O]:
            // 4 SetTrainingText (+0x3EFB1 trainingText), 5 set +0x3EFB0 experienceSet, 6 EnemyHP (+0x3EF98 enemyHPAdj), 7 AmmoAdj (+0x3EF9C), 8 PlayerHP
            // (+0x3EFA4 playerHPAdj), 9 SavingGrabAdj (+0x3EFA8), 10 the fifth (+0x3EFAC fifthAdj); 11..17 read them in that order, 18 the
            // preset (+0x3EF94 experiencePreset). Levels above 2 are refused (0x6E75A0..). Unit Run() scripts compare 17 with 2.
            // 0..3 [U] (the menu's own entries; ours is src/ui) read 0.
            if (!std::strcmp(name, "uiexperienceadjustmentmenu")) {
                Experience& e = experience_;
                const uint32_t fn = nc.function, arg = nc.args.empty() ? 0 : nc.args[0].bits;
                uint32_t result = 0;
                if (fn == 4 || fn == 5) (fn == 4 ? e.trainingText : e.metaIcons) = arg != 0, experienceSet_ = true;
                else if (fn >= 6 && fn <= 10 && !nc.args.empty() && arg < 3) e.levels[fn - 6] = int(arg), experienceSet_ = true;
                else if (fn == 11) result = e.trainingText;
                else if (fn == 12) result = e.metaIcons;
                else if (fn >= 13 && fn <= 17) result = uint32_t(e.levels[fn - 13]);
                else if (fn == 18) result = uint32_t(e.preset);
                nc.result = vm::Value::scalar(result);
                return true;
            }
            if (!std::strcmp(name, "checkpointbase") && nc.function == 3 && nc.args.empty()) {
                recordEvent({EventKind::Checkpoint, self->uid, self->uid, tick_});
                if (saveRequest_) saveRequest_(EventKind::Checkpoint, self->uid, 0);
                return true;
            }
            // watervolumebase (thunks 0x79E080..0x79E130, bind 0x7B6930 NsWaterVolumeBase_ScriptType::BindNatives): 0 SetFlow(source, sink, strength), 1 SetLevel(depth,
            // speed), 2 SetLevelToMarker(instance, speed), 3 SetFlowStrength(strength), 4 GetDepth. The volume is the
            // receiver (its own script) or the calling object. larabase 3 (0x777780 LaraBaseNative_IsInWaterVolume): Lara's water volume (+0x8DC waterVolume) is the
            // argument and its surface is over her floor (+0x914 waterSurfaceDepth < 0); World answers both as type "larabase". larabase 26
            // 0x777C30 compares the parent serial of the attached section (query 0x17C, +0x4C -> +0x44)
            // with the argument's serial. World tracks the owning intro directly.
            const auto uidOf = [&](const vm::Value& a) -> int32_t {
                if (a.kind == vm::Value::Kind::Object) return a.uid;
                if (a.kind != vm::Value::Kind::Member) return int32_t(a.bits);
                const auto holder = resolve(a.uid);
                if (!holder) return 0;
                if (const auto f = holder->fields.find(a.offset); f != holder->fields.end()) return int32_t(f->second);
                const Member* m = holder->program ? holder->program->member(holder->typeId, a.offset) : nullptr;
                return m && m->init ? int32_t(*m->init) : 0;
            };
            if (water_ && !std::strcmp(name, "larabase") && (nc.function == 3 || nc.function == 6 || nc.function == 26 || nc.function == 54) &&
                nc.args.size() == 1) {
                const int32_t target = uidOf(nc.args[0]); // 3: a water volume, 6: an instance (contact force), 26: a rope target, 54: a bike
                uint32_t result = 0;
                if (target && !water_(target, name, nc.function, {}, result)) return false;
                nc.result = vm::Value::scalar(result);
                return true;
            }
            if (water_ && !std::strcmp(name, "watervolumebase") && nc.function <= 4) {
                static constexpr uint8_t kInstanceArgs[] = {2 | 1, 0, 1, 0, 0}; // per function: argument bits holding instances
                std::array<int32_t, 3> args{};
                for (size_t i = 0; i < nc.args.size() && i < args.size(); ++i)
                    args[i] = kInstanceArgs[nc.function] >> i & 1 ? uidOf(nc.args[i]) : int32_t(nc.args[i].bits);
                const int32_t volume = nc.receiver.kind == vm::Value::Kind::Object ? nc.receiver.uid : self->uid;
                uint32_t result = 0;
                const size_t n = std::min(nc.args.size(), args.size());
                if (!water_(volume, name, nc.function, std::span<const int32_t>(args.data(), n), result)) return false;
                nc.result = vm::Value::scalar(result);
                return true;
            }
            if (!std::strcmp(name, "playersensor") && nc.receiver.kind == vm::Value::Kind::Member) {
                // bind 0x7ACDD0.. [O]: 0 SetEnabled / 1 IsEnabled (byte +0xF enabled, thunks 0x7ACE40 / 0x7ACE60), 2 attach to an
                // anchor (0x4A3420 RefPtr_Release_4A3420 -> sensor +0x18: an instance or a uberobjectbase 2 marker anchor), 3 the same sensor.
                // The enable byte starts as the member's init (word 1 byte 3); a sensor that was never attached never
                // fires (0x7799F0 NtPlayerSensorInst_TestPlayerInside tests +0x18).
                const Member* m = program->member(self->typeId, off);
                const uint64_t key = (uint64_t(uint32_t(self->uid)) << 32) | off;
                const bool initial = !m || !m->init2 || (*m->init2 >> 24 & 0xFF) != 0;
                const auto it = sensors_.find(key);
                switch (nc.function) {
                case 0:
                    if (nc.args.size() != 1) return false;
                    field() = nc.args[0].bits & 0xFF;
                    if (it != sensors_.end()) it->second.enabled = nc.args[0].bits & 0xFF;
                    else if (bool(nc.args[0].bits & 0xFF) != initial) sensors_[key].enabled = nc.args[0].bits & 0xFF;
                    return true;
                case 1:
                    if (!nc.args.empty()) return false;
                    nc.result = vm::Value::scalar(it != sensors_.end() ? it->second.enabled : initial);
                    return true;
                case 2: {
                    if (nc.args.size() != 1) return true; // no anchor argument: nothing to attach
                    Sensor& sn = sensors_.try_emplace(key, Sensor{0, -1, initial, false}).first->second;
                    const vm::Value& a = nc.args[0];
                    sn.anchor = a.kind == vm::Value::Kind::Object ? a.uid : uidOf(a);
                    sn.marker = a.kind == vm::Value::Kind::Object && (a.bits & kAnchorBit) ? int32_t(a.bits & 0xFFFF) : -1;
                    return true;
                }
                case 3:
                    if (nc.args.size() != 1) return false;
                    nc.result = vm::Value::scalar(nc.args[0].kind == vm::Value::Kind::Member && nc.args[0].uid == self->uid &&
                                                  nc.args[0].offset == off);
                    return true;
                default: return false;
                }
            }
            if (!std::strcmp(name, "spline")) {
                Object* object = findMut(self->uid);
                if (!object || !object->spline) { // every thunk null-checks instance +0x284 multiSpline (0x4AA8B0..)
                    nc.result = vm::Value::scalar(nc.function == 3 ? 0xFFFFFFFFu : 0u);
                    return true;
                }
                uint32_t result = 0;
                if (!splineNative(*object, nc.function, nc.args, result)) return false;
                nc.result = vm::Value::scalar(result);
                return true;
            }
            // instance 21 (bool, 0x4A3FD0 InstanceScript_SetFlag100: clears/sets instance +0x1C flags_1C flag 0x100), 18 (bool, 0x4A3F50 InstanceScript_ToggleComponent2D8: toggles the
            // instance's +0x2D8 markupBoxes component via 0x5B5A60 InstanceComponent_ClearHiddenFlagRecursive / 0x5B5AB0 InstanceComponent_SetHiddenFlagRecursive): no modelled system reads them [U: their effect].
            // 23 (0x4A41D0 ScriptInstance_AttachToAnchor) calls vt +0x18 of its native object argument with the instance: given a `uberobjectbase` 2
            // marker anchor (0x4D3110 UberObjectSection_ModelMarkerAnchor_ctor ModelMarkerAnchor) the instance rides that marker from then on (anchor()); other
            // arguments [U].
            if (!std::strcmp(name, "instance") && nc.function == 23 && nc.args.size() == 1 && nc.args[0].kind == vm::Value::Kind::Object &&
                (nc.args[0].bits & kAnchorBit) && find(nc.args[0].uid))
                anchors_[self->uid] = {nc.args[0].uid, int32_t(nc.args[0].bits & 0xFFFF)};
            if (!std::strcmp(name, "instance") && (nc.function == 18 || nc.function == 21 || nc.function == 23) &&
                nc.args.size() == 1)
                return true;
            // modifiable 1 (two floats, 0x4A59F0 Modifiable_PostMessage30) posts message 0x30 {short, short} to the instance like 7 does with 0x2E.
            // A water volume takes it as its damage (0x6AC340 WaterVolume_HandleMessage case 0x30: water record +0xBA damageAmount amount, +0xBC damageTimeLeft time left;
            // World::waterNative "modifiable"): the eitr of l7_helheim01 8937 and the l7_yggdrasil halls' pit 8742,
            // whose scripts send (6000, 30) once a second. [U] other receivers.
            if (!std::strcmp(name, "modifiable") && nc.function == 1 && nc.args.size() == 2) {
                if (const Object* volume = find(self->uid); water_ && volume && volume->name == "watervolume") {
                    const std::array<int32_t, 2> args{int32_t(std::lround(std::bit_cast<float>(uint32_t(nc.args[0].bits)))),
                                                      int32_t(std::lround(std::bit_cast<float>(uint32_t(nc.args[1].bits))))};
                    uint32_t result = 0;
                    water_(self->uid, name, 1, args, result);
                }
                return true;
            }
            if (!std::strcmp(name, "unitref") && nc.function == 2 && nc.args.empty()) return true; // 0x79C670 Stub_ReturnZero: returns 0
            if (!std::strcmp(name, "larabase") && (nc.function == 55 || nc.function == 56 || nc.function == 29) &&
                nc.args.size() == 1) {
                // 56 SetControlEnabled (0x777FC0 LaraBase_SetControlEnabledForReveal: input flag 0x8AB4E6 g_PlayerControlEnabled that zeroes the move axes, "Lara.
                // SetControlEnabledForReveal"); World applies it only while a spline camera plays [I: safety]. 55
                // weapons (0x777F70 LaraBase_SetWeaponsEnabled holsters when false), 29 a global byte (0x698890 Flashlight_SetSpotEnabled) [U].
                if (nc.function == 56) playerControl_ = (nc.args[0].bits & 0xFF) != 0;
                return true;
            }
            if (!std::strcmp(name, "autosplinecamera") && nc.function == 0 && nc.args.size() == 1 && camera_) {
                const uint32_t value = cameraSplineValue(nc.args[0]);
                return value != 0xFFFFFFFFu && camera_(CameraRequest::StartSpline, cameraUnits_[value >> 16], value & 0xFFFF, value);
            }
            // 0x7767A0 calls camera manager slot 20 (cut), 0x7767C0 calls slot 21 (blended).
            if (!std::strcmp(name, "gamebase") && (nc.function == 52 || nc.function == 53 || nc.function == 43) &&
                nc.args.size() == 1 && camera_) {
                const auto request = nc.function == 43 ? CameraRequest::IsCurrent
                                     : nc.function == 52 ? CameraRequest::Cut : CameraRequest::Blend;
                const bool r = camera_(request, {}, nc.args[0].bits, 0);
                nc.result = vm::Value::scalar(r);
                return nc.function == 43 || r;
            }
            // gamebase 30 (0x7761B0 GameBase_SetGameFlag4000Native -> 0x60F5B0 GAME_SetFlag4000AndUiElement): bool clears/sets game flag 0x4000 of 0xE7F0B4 g_GameFlags and UI element 0xC
            // (0x655280 Message_Broadcast). The flag puts the enemies in their puppet behaviour (monsterControl()); the cinematic base clears it for a stream,
            // reveal scripts set it again after their camera.
            if (!std::strcmp(name, "gamebase") && nc.function == 30 && nc.args.size() == 1) {
                monsterControl_ = (nc.args[0].bits & 0xFF) != 0;
                return true;
            }
            // gamebase 2 / 24 set / ramp (target, seconds) the global time scale 0xE7F1D4 g_GlobalTimeScale, 1 / 23 the second one 0xE7F1A0 g_WorldTimeScale
            // (0x4A3DD0 Script_SetGlobalTimeScale / 0x776090 Script_RampGlobalTimeScale, 0x4A3DC0 Script_SetWorldTimeScale [I: 1 by its pairing with 2 in every script that restores both] /
            // 0x776030 Script_RampWorldTimeScale -> ramp records read by 0x78C4E0 TimeRamp_Step); the game loop multiplies timeMult by both and Lara's update
            // divides the second back out. The adrenaline trackers ramp both (situational adrenaline) and set them
            // back to 1; World applies them (CombatState::timeScale / worldScale).
            if (!std::strcmp(name, "gamebase") && (((nc.function == 1 || nc.function == 2) && nc.args.size() == 1) ||
                                                   ((nc.function == 23 || nc.function == 24) && nc.args.size() == 2))) {
                const auto f = [](const vm::Value& v) { return std::bit_cast<float>(v.bits); };
                if (time_) time_(nc.function == 1 || nc.function == 23, f(nc.args[0]), nc.args.size() == 2 ? std::max(0.0f, f(nc.args[1])) : -1.0f);
                return true;
            }
            if (!std::strcmp(name, "cameraspline") && nc.function == 0 && nc.args.size() == 1) { // equal (0x775790 CameraSpline_Equal)
                nc.result = vm::Value::scalar(cameraSplineValue(nc.receiver) == cameraSplineValue(nc.args[0]));
                return true;
            }
            if (!std::strcmp(name, "larabase") && (nc.function == 25 || nc.function == 27 || nc.function == 28) && nc.args.empty()) {
                // 27 posts 0x10D (8) to Lara (0x777C90 LaraBase_PostMessage10D), 28 posts 0x106 (8) (0x777CB0 LaraBase_PostCinematicEnd, a cinematic's end); 25 posts 0x156
                // to a global instance (0x777C10 LaraBase_PostMessage156ToGlobal) [U].
                if (nc.function != 25) recordEvent({EventKind::PlayerMessage, source, nc.function == 27 ? 0x10D : 0x106, tick_});
                return true;
            }
            // 16 (0x79A090 -> 0x779480 Lara_SetWeaponSlotVisible): hide (false) / show the two models of a weapon slot (flag 0x800); cinematics hide
            // some at their start and show them at their end (cinematic base 3523 fn 10 / its end; 030's 997 also slot 0). Ours keeps the hidden
            // slots for the cutscene's carried items (Runtime::playerHiddenSlots); play draws weapons from the combat state.
            if (!std::strcmp(name, "larabase") && nc.function == 16 && nc.args.size() == 2) {
                if (const uint32_t slot = nc.args[0].bits & 0xFF; slot < 15)
                    playerHiddenSlots_ = nc.args[1].bits & 0xFF ? playerHiddenSlots_ & ~(1u << slot) : playerHiddenSlots_ | 1u << slot;
                return true;
            }
            // 30 (0x777CE0 LaraBase_PostMessage146ToSlot6) posts 0x146 to the slot-6 object [U: no effect on ours]. 67 (0x778140 LaraBase_Native67_SoakWetness -> 0x6ED510 Wetness_SoakAll) soaks Lara:
            // every wetness region at its maximum, dirt 0; 68 (0x778150 LaraBase_Native68_ResetWetness -> 0x6ED460 Wetness_Reset) resets wetness and dirt (they run
            // around a cinematic; docs/GAMEPLAY.md "Wetness").
            if (!std::strcmp(name, "larabase") && (nc.function == 30 || nc.function == 67 || nc.function == 68) && nc.args.empty()) {
                if (nc.function != 30) recordEvent({EventKind::Wetness, source, nc.function == 67, tick_});
                return true;
            }
            // 0x79A6C0 -> 0x778160 -> 0x6ED5B0 sets Wetness +0x48, checked before rain in 0x709D10.
            if (!std::strcmp(name, "larabase") && nc.function == 69 && nc.args.size() == 1) {
                weather_.suppressRainSoak = nc.args[0].bits != 0;
                return true;
            }
            // 0x777A50 calls 0x6E6630 on boarding the ship. 0x778060 rebases +0x6DC on Lara's
            // current Z and clears the extra offset during the endgame warps (340 / 342).
            if (!std::strcmp(name, "larabase") && (nc.function == 17 || nc.function == 61) && nc.args.empty()) {
                if (!onPlayerAction) return false;
                onPlayerAction(nc.function == 17 ? PlayerAction::FillAdrenaline : PlayerAction::ResetFallOrigin);
                return true;
            }
            // 0x777D10 / 0x777D50 / 0x777D70 set, add or clear a variation bit tested at 0x6F0890.
            if (!std::strcmp(name, "larabase") && nc.function >= 32 && nc.function <= 34 && nc.args.size() == 1) {
                const uint32_t selector = nc.args[0].bits;
                const uint32_t bit = 1u << ((selector - 1u) & 31);
                if (nc.function == 32) playerVariationMask_ = selector ? bit : 0;
                else if (nc.function == 34) playerVariationMask_ = selector ? playerVariationMask_ & ~bit : 0;
                else if (int32_t(selector) > 0) playerVariationMask_ |= bit;
                return true;
            }
            // 35 (0x79A270 -> 0x777DA0 LaraBase_SetPullStrength -> 0x6EE920 Lara_SetPullStrength) stores its float in player +0x1240 pullStrength, her pull strength (0x74AC00 PushPull_StateUpdate /
            // 0x73F390 PushPull_ApplyProxyImpulse read it): the calendars' vt 54 and the Thor mechanisms' vt 49 / 50 run it.
            if (!std::strcmp(name, "larabase") && nc.function == 35 && nc.args.size() == 1) { // her pull strength (Script.hpp)
                pullStrength_ = std::bit_cast<float>(nc.args[0].bits);
                return true;
            }
            // 31 (0x776EF0 LaraBase_PostMessage0xC) posts INSTANCE message 0xC (!arg) to Lara.
            if (!std::strcmp(name, "larabase") && nc.function == 31 && nc.args.size() == 1)
                return true;
            // uitext 57 (0x7A6D10 -> 0x4C32E0 UIText_GetWidgetString210): returns member +0x210 of the text's lazily created widget (a localized
            // string handle) [U]; we have no widget, so null. uigamedata 106 (0x7A14F0 -> 0x77C8B0 UIGameData_SetLevelDescription) stores that string as
            // the level description when it is non-null (globals vt 20, "Setting level description text...") [U: unused].
            // uitext 54 (0x7A6C80 -> 0x4C31F0 UIText_GetWidgetString34) is the same kind of getter; uitext 4 is UIText vtable slot 1 [U].
            if (!std::strcmp(name, "uitext") && (nc.function == 54 || nc.function == 57) && nc.args.empty()) {
                nc.result = vm::Value::scalar(0);
                return true;
            }
            if (!std::strcmp(name, "uitext") && nc.function == 4) return true;
            if (!std::strcmp(name, "uigamedata") && nc.function == 106) return true;
            // uigamedata 17 / 18 (0x7A0C90 / 0x7A0CB0 -> 0x77BB70 UIGameData_SetFadeWhiteFlag / 0x77BB90 UIGameData_GetFadeWhiteFlag): set / get byte 0xFAE8DB g_FadeToWhiteFlag; while set, level
            // changes keep the world sounds and the music (fadeToWhite(); 0x5DF760 GAMELOOP_LevelChange / 0x5DF8C0 GAMELOOP_RequestLevelChangeByName skip SOUND_StopAllWorldSounds) and
            // 0x5DAB40 GAMELOOP_ProcessModeChange fogs white instead of black [U: ours draws no white].
            if (!std::strcmp(name, "uigamedata") && nc.function == 17 && nc.args.size() == 1) {
                uiFlag_ = (nc.args[0].bits & 0xFF) != 0;
                return true;
            }
            if (!std::strcmp(name, "uigamedata") && nc.function == 18 && nc.args.empty()) {
                nc.result = vm::Value::scalar(uiFlag_);
                return true;
            }
            // uisavemenu 5 (0x7A4620 -> 0x77D880 UiSaveMenu_RequestAutosave -> 0x788A70 SaveMenu_RequestAutosave(arg, 0, 1, -1)): copies the save header, stores the byte
            // argument at +0x1F8 autosaveByte and requests the autosave (0x789E40 SaveFile_SetAutosaveRequest(1)); returns 0. Cinematic bases call it after
            // their cutscene.
            if (!std::strcmp(name, "uisavemenu") && nc.function == 5 && nc.args.size() == 1) {
                recordEvent({EventKind::Autosave, source, source, tick_});
                if (saveRequest_) saveRequest_(EventKind::Autosave, source, 0);
                nc.result = vm::Value::scalar(0);
                return true;
            }
            // uisavemenu 6 (0x7A4640 -> 0x77D8A0 UiSaveMenu_RequestUnitSave -> 0x788A70 SaveMenu_RequestAutosave(arg, 0, 1, unit)): the same request with the unitref argument
            // as the save's unit (0x4AA530 UnitRef_GetHandle), when that is set: the endgame cinematics' "end game save" (l7_monastery 8138
            // vt 60) passes the unitref at +700. Preserve the target even when this dispatch queues the credits.
            if (!std::strcmp(name, "uisavemenu") && nc.function == 6 && nc.args.size() == 2) {
                recordEvent({EventKind::Autosave, source, source, tick_});
                if (saveRequest_) saveRequest_(EventKind::Autosave, source, uint16_t(nativeValue(nc.args[1])));
                nc.result = vm::Value::scalar(0);
                return true;
            }
            // unlockablemovie 3 (0x79DE20 -> 0x778F50 UnlockableMovie_Play -> 0x5D6A80 MOVIE_QueueAndLeaveGame): queues Movies\<name>.bik (global 0xE7ECE0 g_ExtrasMovieName) and leaves
            // the game for the frontend movie state (0x77BBC0 FrontEnd_SetScreenState(5)); the endgame plays "credits" so [O bytecode].
            if (!std::strcmp(name, "unlockablemovie") && nc.function == 3 && nc.args.size() == 1 && nc.args[0].text) {
                movies_.push_back(*nc.args[0].text);
                return true;
            }
            // hudscreenmgr 4 (0x79E3E0 -> 0x77DAF0 HudScreenMgr_CallVtable10): HUD manager vtable slot 0x10 [U: ours has no script HUD]; uigamedata 43
            // (0x7A0EF0 -> 0x77C160 UIGameData_DebugPrint) is a debug print; uisavemenu 9 (0x7A4680 -> 0x788D10 UISaveMenu_SetSaveHeaderByte1F9) stores its byte at save header
            // +0x1F9 saveHeaderByte [U: no field of ours].
            if ((!std::strcmp(name, "hudscreenmgr") && nc.function == 4) || (!std::strcmp(name, "uigamedata") && nc.function == 43) ||
                (!std::strcmp(name, "uisavemenu") && nc.function == 9 && nc.args.size() == 1))
                return true;
            // Screen presentation the cinematic base and its letterbox / saving screens run (uiscreen 6/7 = UIScreen vtable
            // slots 0x24/0x28 show/hide, 22 colour, 90/92 = 0x4B2030 UIScreen_Script90/0x4B2050 UIScreen_Script92; uicolortimeline 0/10 set, 12/13 =
            // 0x4BF370 UIColorTimeline_Play/0x4BF3C0 UIColorTimeline_Stop play/stop; uigamedata 3 = 0x77BC00 UIGameData_SetFlag flag). Ours draws no script UI screens [U].
            if ((!std::strcmp(name, "uiscreen") && (nc.function == 6 || nc.function == 7 || nc.function == 22 ||
                                                    nc.function == 90 || nc.function == 92)) ||
                (!std::strcmp(name, "uicolortimeline") && (nc.function == 0 || nc.function == 10 || nc.function == 12 ||
                                                           nc.function == 13)) ||
                (!std::strcmp(name, "uigamedata") && nc.function == 3) ||
                (!std::strcmp(name, "uivec3timeline") && nc.function == 15)) // 0x4C49E0 UIVec3Timeline_Play play (chapter title animation)
                return true;
            // cinematic 7 (0x79EB10 -> 0x60D630 Stub_ReturnFalse) always returns 0.
            if (!std::strcmp(name, "cinematic") && nc.function == 7 && nc.args.empty()) { nc.result = vm::Value::scalar(0); return true; }
            if (!std::strcmp(name, "stickybool") || !std::strcmp(name, "stickyint") || !std::strcmp(name, "stickyfloat")) {
                if (nc.function == 0 && nc.args.size() == 1) { // Set (a bool keeps one bit); the owner hears of it
                    const bool flag = !std::strcmp(name, "stickybool");
                    field() = flag ? uint32_t((nc.args[0].bits & 0xFF) != 0) : nc.args[0].bits;
                    if (flag && self->uid > 0 && nc.receiver.kind == vm::Value::Kind::Member)
                        if (const Member* m = self->program->member(self->typeId, off); m && m->init)
                            boolProperties_[{self->uid, uint16_t(*m->init)}] = field() != 0;
                    // The final cinematic (l7_monastery 8138 vt 60) sets ReachedLevel to 8. Other programs,
                    // including the Xibalba ramp script (type 15417 vt 54), consult that same global on revisits.
                    if (self->typeId == kGameGlobals) {
                        globalStickies_[off] = field();
                        for (const auto& [key, in] : auxiliary_)
                            if (key.second == kGameGlobals) in->fields[off] = field();
                    }
                    if (nc.receiver.kind == vm::Value::Kind::Member && !stickyNotifying_.contains({self->uid, off}))
                        stickyChanges_.push_back({self->uid, off, int16_t(flag ? 6 : name[6] == 'i' ? 7 : 5), field()});
                    return true;
                }
                if ((nc.function == 1 || nc.function == 2) && nc.args.empty()) {
                    nc.result = vm::Value::scalar(field());
                    return true;
                } // Get
                return false;
            }
            if (!std::strcmp(name, "modifiable")) {
                if (nc.function == 8 && nc.args.empty()) { nc.result = vm::Value::scalar(field()); return true; } // Get
                if (nc.function != 4 || nc.args.size() != 1) return false;
                const uint32_t value = nc.args[0].bits;
                field() = value;
                // [I] A switch's member holds its graph state id (Runtime::addUnit): the transition's target replaces it.
                if (const Object* sw = findMut(self->uid); sw && sw->kind == Kind::Switch)
                    if (const auto set = graphSet(sw->name); set && set->graph)
                        if (const int ti = set->graph->transitionById(int32_t(value)); ti >= 0 && set->graph->transitions[size_t(ti)].target >= 0)
                            field() = uint32_t(int32_t(set->graph->states[size_t(set->graph->transitions[size_t(ti)].target)].index));
                if (Object* target = findMut(self->uid); target && target->kind == Kind::Door) {
                    // [I] Values per door family: the house door (clips 0_idle, 10_opening, …) opens on 0 and closes on 1
                    // (literals in its type 12171). Ship hall doors (clips open, idle_open, close, idle_close; type 6519
                    // vt 54/55/56 = member defaults 1/2/3) open on 1 and close on 2/3.
                    const bool ship = target->clipNames && std::ranges::find(*target->clipNames, "idle_open") != target->clipNames->end();
                    const bool opens = ship ? value == 1 : value == 0, changes = opens ? target->state == 0 : target->state != 0;
                    if (changes) {
                        recordEvent({EventKind::Activate, source, target->uid, tick_});
                        target->state = opens ? (target->clips ? 1 : 2) : 0;
                        target->t = 0;
                    }
                }
                return true;
            }
            if (!std::strcmp(name, "instance") && nc.function == 27 && nc.args.empty()) {
                // GetUnit (thunk 0x7B2C20 -> 0x4B06F0 Instance_GetUnitRef): a 12-byte unitref of the instance's unit (+0x20 position -> +0xE0), which
                // unitref 0 compares by stream unit id (l2_cliffclimb's unit script: Lara's unit == its own, then the god
                // rays go off). Ours: that stream unit id (setStreamUnitId), 0 when unknown. Receivers: a World object (its
                // unit), Lara's script (the unit she is in, setPlayerUnit; l7_arctic_sea's constructor asks whether she came
                // from the unit before), a unit / global script (the unit whose DRM holds it). Mercs pass it to enemybase 27
                // GuardNode, whose unit ours does not need.
                const Object* object = findMut(self->uid);
                if (!object && self == playerScript_) {
                    nc.result = vm::Value::scalar(playerUnit_ ? playerUnit_->first : 0);
                    return true;
                }
                const std::string& unit = object ? object->unit : self->program->unit;
                if (unit.empty()) return false;
                nc.result = vm::Value::scalar(streamUnitId_ ? streamUnitId_(unit) & 0xFFFF : 0);
                return true;
            }
            if (!std::strcmp(name, "instance") && nc.function == 11 && nc.args.empty()) {
                Object* object = findMut(self->uid);
                if (!object) return false;
                resetIntro(*object);
                return true;
            }
            if (!std::strcmp(name, "instance") && nc.function == 25 && nc.args.empty()) {
                if (Object* object = findMut(self->uid)) {
                    self->fields = self->initial;
                    self->strings = self->initialStrings;
                    self->properties = self->initialProperties;
                    bindBoolProperties(*self);
                    object->state = 0, object->t = 0, object->offset = vec3(0), object->body = glm::mat4(1);
                    object->hidden = object->interactionDisabled = false, object->engagement = -1, object->mainPending = true;
                    object->hiddenGroups = 0;
                    ++visibilityVersion_;
                    return true;
                }
                return false;
            }
            // 0x798D80 -> 0x4A3F10 posts 0x31 / 0x2F. A multibody (0x6B8799 / 0x6B87AE) clears / sets
            // the component's flag 0x2000 and the instance's +0x18 bit 1. This does not hide the mesh.
            if (!std::strcmp(name, "instance") && nc.function == 16 && nc.args.size() == 1) {
                if (Object* object = findMut(self->uid)) object->interactionDisabled = !(nc.args[0].bits & 0xFF);
                return true;
            }
            if (!std::strcmp(name, "instance") && nc.function == 59 && nc.args.size() == 1) {
                if (Object* object = findMut(self->uid)) { object->engagement = int32_t(nc.args[0].bits); return true; }
                return false;
            }
            // 60 hides / shows; 12 (0x798D30 -> 0x4A4000 ScriptInstance_SetHidden) also sets the hide flag 0x800 with its collision and update
            // flags (230_val_intro's event 1 hides the startsnow bike 7528 when Lara rides on in the tunnel).
            if (!std::strcmp(name, "instance") && (nc.function == 60 || nc.function == 12) && nc.args.size() == 1) {
                const bool hidden = (nc.args[0].bits & 0xFF) != 0;
                // Lara has a script but no entry in objects_. Ragnarok reveal 5681 shows
                // her even on foot, before restoring input and enemies in its end handler.
                if (self == playerScript_) {
                    playerHidden_ = hidden;
                    return true;
                }
                if (Object* object = findMut(self->uid)) {
                    if (object->hidden != hidden) { object->hidden = hidden; ++visibilityVersion_; }
                    return true;
                }
                return false;
            }
            if (!std::strcmp(name, "instance") && nc.function == 10 && nc.args.empty()) {
                // Kill (0x4A3EC0 ScriptInstance_Kill -> 0x5B5740 INSTANCE_Kill sets the dead flag 0x20): the object leaves the scene for good.
                Object* object = findMut(self->uid);
                if (!object) return false;
                if (!object->hidden) object->hidden = true, ++visibilityVersion_;
                object->dead = true;
                return true;
            }
            // 0x798F50 -> 0x7769A0 uses the receiver's unit and the second word of
            // the waypointnode. A null argument or an unloaded receiver has no effect.
            if (enemy_ && !std::strcmp(name, "instance") && nc.function == 63 && nc.args.size() == 1) {
                const auto* obj = find(self->uid);
                if (!obj) return true;
                const auto& ref = nc.args.front();
                uint32_t index = 0;
                if (ref.kind == vm::Value::Kind::Member) {
                    const auto owner = resolve(ref.uid);
                    const auto* m = owner ? owner->program->member(owner->typeId, ref.offset) : nullptr;
                    if (!m || !m->init2 || std::strcmp(owner->program->nativeName(m->typeId), "waypointnode")) return false;
                    index = *m->init2;
                } else if (ref.kind == vm::Value::Kind::Scalar) {
                    index = ref.bits & 0xFFFF; // packed local, vm::Machine::push
                } else return false;
                vm::Value node = vm::Value::scalar(index);
                node.text = &obj->unit;
                uint32_t unused = 0;
                return enemy_(self->uid, name, nc.function, {&node, 1}, unused);
            }
            if (!std::strcmp(name, "instance") && nc.function == 61 && nc.args.size() == 2) {
                // HideUnhideDrawGroup(bit, show) (0x798F10 -> 0x5B3DD0 INSTANCE_HideUnhideDrawGroup): bit = draw group - 1 of the instance mask
                // +0x23C. The eye wheels share geometry, but each instance selects different glyphs.
                Object* object = self == playerScript_ ? nullptr : findMut(self->uid);
                if (!object && self != playerScript_) return false;
                auto& hidden = object ? object->hiddenGroups : playerHiddenGroups_;
                const uint32_t bit = 1u << (nc.args[0].bits & 31);
                const uint32_t mask = nc.args[1].bits & 0xFF ? hidden & ~bit : hidden | bit;
                if (mask != hidden) hidden = mask, ++visibilityVersion_;
                return true;
            }
            // instance 26 (0x4A4140 InstanceScript_SetTransformFrom): place the receiver at the transform its argument holds; an `instance` 4 result
            // (0x4AB2A0 Instance_GetTransformResult: the target's transform, ours the object) or a `uberobjectbase` 2 marker anchor. l1_ship_sinking_hall
            // plane 1074 moves Lara onto cinematic_object 1005 in l1_cine_ship_sinking, whose unit script then plays it
            // (World::tick); 030_med_yacht's end (997 fn 5) puts her on ms_uo_yacht's stern marker 13.
            if (!std::strcmp(name, "instance") && nc.function == 26 && nc.args.size() == 1 && self == playerScript_ &&
                nc.args[0].kind == vm::Value::Kind::Object && find(nc.args[0].uid)) {
                const uint32_t b = nc.args[0].bits;
                teleport_ = {nc.args[0].uid, b & kAnchorBit ? int32_t(b & 0xFFFF) : -1};
                return true;
            }
            // The same call on another instance is queued for the World (takePlacements), which places what it simulates
            // itself: l5_valgrind's 235_val_shaft end handler (7403 vt 60) stands bike 7229 on marker object 7404 when she
            // rode through the plane [O bytecode]. The receiver's script result stays the generic one below.
            if (!std::strcmp(name, "instance") && nc.function == 26 && nc.args.size() == 1 && self != playerScript_ &&
                nc.args[0].kind == vm::Value::Kind::Object &&
                (find(nc.args[0].uid) || (anchorAt_ && anchorAt_(nc.args[0].uid, -1)))) {
                const uint32_t b = nc.args[0].bits;
                placements_.push_back({self->uid, nc.args[0].uid, b & kAnchorBit ? int32_t(b & 0xFFFF) : -1});
            }
            // uberobjectbase 2 (0x79D090 -> 0x4AB800 UberObject_CreateModelMarkerAnchor): a ModelMarkerAnchor (0x4D3110 UberObjectSection_ModelMarkerAnchor_ctor) on section `args[0]` at HInfo
            // marker id `args[1]` (0x4D4820 UberObjectSection::ModelMarkerAnchor::GetMatrix -> 0x46DF20 HInfo_GetMarkerMatrix); instance 26 / 23 take it. Ours: the object, tagged with the
            // marker id [I: section 0 = the object itself; every caller passes an unset section id].
            if (!std::strcmp(name, "uberobjectbase") && nc.function == 2 && nc.args.size() == 2) {
                nc.result = vm::Value::object(self->uid);
                nc.result.bits = kAnchorBit | (nc.args[1].bits & 0xFFFF);
                return true;
            }
            // instance 8 (thunk 0x798CA0 ScriptInstance_GetMarkerAnchor_Thunk -> 0x4AB320 Instance_NewModelMarkerAnchor -> 0x5BE1A0 ModelMarkerAnchor::ModelMarkerAnchor): a marker anchor on this instance's HInfo marker `args[0]`,
            // as uberobjectbase 2 makes for a section; instance 23 / 26 and playersensor 2 take it (l7_yggdrasil_end:
            // each natla_end hangs its fireball weapon on its marker 13).
            if (!std::strcmp(name, "instance") && nc.function == 8 && nc.args.size() == 1) {
                nc.result = vm::Value::object(self->uid);
                nc.result.bits = kAnchorBit | (nc.args[0].bits & 0xFFFF);
                return true;
            }
            // weaponbase 0 (setWeaponNative): Fire at an instance; a null target is skipped (thunk 0x79E2E0).
            if (!std::strcmp(name, "weaponbase") && nc.function == 0 && nc.args.size() == 1 && weapon_) {
                const vm::Value& t = nc.args[0];
                if (t.kind != vm::Value::Kind::Object || !t.uid) return true;
                weapon_(self->uid, playerScript_ && t.uid == playerScript_->uid ? 0 : t.uid);
                return true;
            }
            if (!std::strcmp(name, "instance") &&
                (nc.function == 4 || nc.function == 5 || nc.function == 6 || nc.function == 7 || nc.function == 8 ||
                 nc.function == 9 || nc.function == 14 || nc.function == 15 || nc.function == 16 || nc.function == 26 || nc.function == 28)) {
                nc.result = vm::Value::object(self->uid); // native interface of this instance (multibody etc.)
                return true;
            }
            if (!std::strcmp(name, "uberobjectbase") && (nc.function == 0 || nc.function == 1 || nc.function == 5) && uber_) {
                const Object* object = findMut(self->uid);
                if (!object) return false;
                const bool knownObject = std::any_of(objectNames_.begin(), objectNames_.end(), [&](const auto& entry) {
                    return entry.second == object->name;
                });
                if (!knownObject || (nc.function == 5 && !nc.args.empty())) return false; // native "object mismatch" path
                // fn 1 is invoked on the command member itself, or on the object with the command member as argument.
                const uint32_t commandOff = nc.args.size() == 1 && nc.args[0].kind == vm::Value::Kind::Member &&
                                                    nc.args[0].uid == self->uid ? nc.args[0].offset : off;
                // fn 0 (0x79D040 -> 0x4AB6A0 UberObject_Query) queries the same way: {object, query index} member, receiver or argument.
                const uint32_t command = nc.function <= 1 ? self->fields[commandOff + 4] : 0;
                uint32_t commandIndex = 0;
                if (nc.function == 1)
                    for (const ScriptType* type = self->program->type(self->typeId); type; type = self->program->type(type->superId))
                        for (const auto& member : type->members)
                            if (!std::strcmp(self->program->nativeName(member.typeId), "uberobjectcommand")) {
                                if (member.offset == commandOff) goto commandIndexFound;
                                ++commandIndex;
                            }
            commandIndexFound:
                uint32_t result = 0;
                if (!uber_(object->uid, nc.function, command, commandIndex, nc.args, result)) return false;
                nc.result = vm::Value::scalar(result);
                return true;
            }
            // Pressure-plate joints (Object::Joint): multibody 1 (with the joint member and the body index), joint 17,
            // limit 3 (1, lo, hi, id) and multibody 79 (joint 0, 1, lo, hi, id) record the plate's ranges.
            if (Object* jo = findMut(self->uid); jo && ((!std::strcmp(name, "multibody") && (nc.function == 1 || nc.function == 79)) ||
                                                        (!std::strcmp(name, "joint") && nc.function == 17) ||
                                                        (!std::strcmp(name, "limit") && nc.function == 3))) {
                if (!jo->joint) jo->joint.emplace(Object::Joint{});
                auto& j = *jo->joint;
                const auto range = [&](uint32_t joint, uint32_t axis, const vm::Value& lo, const vm::Value& hi, const vm::Value& id) {
                    if (axis - 1u >= 3u) return;
                    const float a = std::bit_cast<float>(lo.bits), b = std::bit_cast<float>(hi.bits);
                    j.ranges.push_back({a, b, int32_t(id.bits), true, axis, joint}); // 0x49A5C0 PhysJoint_AddRangeWatch: a new watch starts inside
                };
                if (!std::strcmp(name, "joint")) j.prismatic = true;
                if (!std::strcmp(name, "limit") && nc.args.size() == 4) range(0, nc.args[0].bits, nc.args[1], nc.args[2], nc.args[3]);
                const bool plateLimit = !std::strcmp(name, "multibody") && nc.function == 79 && nc.args.size() == 5;
                if (plateLimit) range(nc.args[0].bits, nc.args[1].bits, nc.args[2], nc.args[3], nc.args[4]);
                nc.result = vm::Value::scalar(0);
                if (!plateLimit || !multibody_) return true;
            }
            // multibody 80 (0x4A9D90 Multibody_RemoveJointRangeWatches -> 0x493A80 RangeWatch_Remove): drops the range watches of joint args[0], limit args[1] (1..3) with id
            // args[2] (-1: all) — l5_valaskjalf jammed gear 6985 stops its 45..180 watch (id 3) once it ran vt 34.
            if (!std::strcmp(name, "multibody") && nc.function == 80 && nc.args.size() == 3) {
                nc.result = vm::Value::scalar(0);
                if (nc.args[1].bits - 1u >= 3u) return true;
                if (Object* jo = findMut(self->uid); jo && jo->joint)
                    std::erase_if(jo->joint->ranges, [&](const auto& r) {
                        return r.joint == nc.args[0].bits && r.axis == nc.args[1].bits &&
                               (int32_t(nc.args[2].bits) == -1 || r.id == int32_t(nc.args[2].bits));
                    });
                return true;
            }
            if (!std::strcmp(name, "multibody") && multibody_) {
                if (nc.function == 2) self->fields[1] = 1; // Enable sets the script object's state byte
                uint32_t result = 0;
                if (multibody_(self->uid, nc.function, nc.args, result)) {
                    nc.result = vm::Value::scalar(result);
                    return true;
                }
            }
            // 0x4AE500 cues the sound and notifies its owning gamebase (0x7980D0, prototype 8).
            // No voice yet: 5234 arms its broken-floor monitor here; only the break plays sound.3.
            // The callback receives the member handle itself, even when there is no audio device.
            if (!std::strcmp(name, "sound") && nc.receiver.kind == vm::Value::Kind::Member) {
                if (nc.function == 8) {
                    if (soundBusy_ && soundBusy_(self->uid, off)) return true;
                    if (const Member* m = program->member(self->typeId, off); sound_ && m && m->initAt)
                        sound_(self->uid, off, *m->initAt, nc.function, 0);
                    soundCues_.emplace_back(self->uid, off);
                    return true;
                }
                if (nc.function == 0 && nc.args.size() == 1) {
                    const auto& handle = nc.args.front(); // 0x4AE670: compare handles, not the plex they reference
                    nc.result = vm::Value::scalar(handle.kind == vm::Value::Kind::Member && handle.uid == self->uid && handle.offset == off);
                    return true;
                }
            }
            if (!std::strcmp(name, "sound") && nc.function >= 1 && nc.function <= 5 && nc.receiver.kind == vm::Value::Kind::Member) {
                // 1 / 2 return a SoundSequence latent (0x4AF230 ScriptSound_Play3DAndWait / 0x4AF290 ScriptSound_PlayAndWait allocate it whether or not the sound started) and
                // SSEQU on a latent always suspends the thread (0x57CE50 ScriptExec_Interpret case 0x6A: 0x574960 ScriptVM_StartLatentNative, then 0x576A30 ScriptThread_QueueLatent queues it and the
                // interpreter returns). The thread update 0x57E970 runs the thread again only once IsActive (0x4ACC30: the
                // handle's sound instance lives) is false, checked from the next update on. So the call costs at least one
                // tick; the retries (one a tick, stack untouched) only ask whether the sound still plays.
                const bool waits = nc.function == 1 || nc.function == 2;
                const auto key = std::make_pair(self->uid, uint32_t(off));
                const auto w = soundWaits_.find(key);
                if (waits && w != soundWaits_.end() && w->second + 1 >= tick_) {
                    nc.result = vm::Value::scalar(0);
                    if (soundBusy_ && soundBusy_(self->uid, off)) w->second = tick_, nc.wait = true;
                    else soundWaits_.erase(w);
                    return true;
                }
                int32_t anchor = 0;
                if ((nc.function == 1 || nc.function == 3) && !nc.args.empty()) { // 3D: an instance(ref) argument
                    const auto& a = nc.args[0];
                    if (a.kind == vm::Value::Kind::Object) anchor = a.uid;
                    else if (a.kind == vm::Value::Kind::Member)
                        if (const auto holder = resolve(a.uid)) anchor = int32_t(holder->fields[a.offset]);
                }
                if (const Member* m = program->member(self->typeId, off); sound_ && m && m->initAt)
                    sound_(self->uid, off, *m->initAt, nc.function, anchor);
                nc.result = vm::Value::scalar(0);
                if (waits) soundWaits_[key] = tick_, nc.wait = true;
                return true;
            }
            // Existing engine systems already handle (or intentionally do not yet expose) these side effects.
            // Their return values are zero; unknown gameplay bindings remain unsupported instead of being ignored.
            for (const char* passive : {"sound", "music", "corebase", "uipopupmgr",
                                        "uilocalstrproperty", "globaleffect"})
                if (!std::strcmp(name, passive)) { nc.result = vm::Value::scalar(0); return true; }
            // 0x79D410 -> 0x776C50 sets stream unit +5. 0x5C5B80 rejects terrain in overlay
            // units. Only the receiver's loaded unit is affected.
            if (!std::strcmp(name, "unit") && nc.function == 14 && nc.args.size() == 1) {
                const auto& unit = program->unit;
                if (unitRefs_.contains(unit)) {
                    const bool changed = nc.args[0].bits ? overlayUnits_.insert(unit).second : overlayUnits_.erase(unit) != 0;
                    if (changed) ++overlayVersion_;
                }
                return true;
            }
            if (!std::strcmp(name, "unit") && nc.function == 15 && nc.args.size() == 1) {
                unitEffect_ = nc.args[0].bits; // tru.exe 0x6D6F20 Script_SetPostEffectScalar writes the global post-effect scalar
                return true;
            }
            // unit 12 (0x776BA0 Unit_AddMarkersToLara): the instance's model markers flagged 4 join Lara's marker list (0x7164D0 LaraMarkers_AddInstance, her grapple
            // attach points); 13 (0x776C30 Unit_RemoveMarkersFromLara -> 0x71DB90 LaraMarkers_RemoveInstance) drops them. l4_pool volume 5625 turns invisible ceiling grapple
            // 5511 off while its instance is in, on again 3 s after. Ours: World::grappleTarget skips grappleOff().
            if (!std::strcmp(name, "unit") && (nc.function == 12 || nc.function == 13) && nc.args.size() == 1) {
                const int32_t target = uidOf(nc.args[0]);
                if (nc.function == 12) grappleOff_.erase(target);
                else grappleOff_.insert(target);
                nc.result = vm::Value::scalar(0);
                return true;
            }
            // NtBark_Start (0x4ABC80) associates this member with its owning instance.
            // 0x797660 -> 0x595050 resolves its first word as a DTP and asks its sound
            // component to play it. The shipped caller l4_pool 5645 has zero timer fields.
            if (!std::strcmp(name, "enemybase") && nc.function == 19 && nc.args.size() == 1) {
                const auto& a = nc.args[0];
                if (a.kind != vm::Value::Kind::Member) return false;
                const auto owner = resolve(a.uid);
                const Member* m = owner ? owner->program->member(owner->typeId, a.offset) : nullptr;
                if (!m || m->typeId != 5820 || !m->init) return false;
                nc.result = vm::Value::scalar(0);
                const auto* o = find(a.uid);
                if (!o || o->dead || !sound_ || (soundBusy_ && soundBusy_(a.uid, a.offset))) return true;
                const auto unit = unitRefs_.find(o->unit);
                if (unit == unitRefs_.end() || !unit->second.drm) return true;
                const auto& sections = unit->second.drm->sections;
                for (uint32_t i = 0; i < sections.size(); ++i)
                    if (sections[i].type == cdc::SectionType::DtpData && sections[i].id == *m->init) {
                        nc.result = vm::Value::scalar(sound_(a.uid, a.offset, {i, 0}, 1, a.uid));
                        break;
                    }
                return true;
            }
            if (enemy_ && (!std::strcmp(name, "enemybase") || !std::strcmp(name, "generatorbase") ||
                           (!std::strcmp(name, "health") && self != playerScript_))) {
                uint32_t result = 0;
                std::vector<vm::Value> args(nc.args.begin(), nc.args.end());
                // MoveToNode and GuardNode use {planner record, node} pairs. The waypointnode
                // can belong to the caller (l5_valaskjalf 7110), or be a local (Machine::push).
                if (!std::strcmp(name, "enemybase") && ((nc.function == 24 && args.size() == 2) ||
                    (nc.function == 25 && args.size() == 3) || (nc.function == 27 && args.size() == 4))) {
                    if (nc.function != 24) args[0] = vm::Value::scalar(nativeValue(args[0]));
                    auto& point = args[nc.function == 24 ? 0 : 1];
                    if (point.kind == vm::Value::Kind::Member) {
                        const auto owner = resolve(point.uid);
                        const Member* m = owner ? owner->program->member(owner->typeId, point.offset) : nullptr;
                        if (!m || !m->init || !m->init2) return false;
                        point = vm::Value::scalar((*m->init << 16) | (*m->init2 & 0xFFFF));
                    }
                }
                if (!std::strcmp(name, "enemybase") && nc.function == 20 && args.size() == 2)
                    args[0] = vm::Value::scalar(nativeValue(args[0]));
                if (!enemy_(self->uid, name, nc.function, args, result)) return false;
                if (!std::strcmp(name, "generatorbase") && nc.function == 7) {
                    // 0x7B2BF0 -> 0x7793B0 returns the instance's script at +0x60.
                    const auto* child = result ? find(int32_t(result)) : nullptr;
                    nc.result = child && child->script ? vm::Value::object(child->uid) : vm::Value::scalar(0);
                } else nc.result = vm::Value::scalar(result);
                return true;
            }
            return false;
        };
        auto cinematic = [this, source](vm::Instance& target, int16_t vt) {
            if (onCall) onCall(source, target.uid, vt);
            // vt 57 plays (cinematic base 3523 fn 0 -> STATE 1); vt 63 only preloads (STATE 2 = fn 13 creates the stream
            // and waits) [O bytecode], so it is not an activation (l3_main_hall 4137 OnIn preloads 4108, 4128 plays it).
            if (vt != 57) return false;
            const auto* object = findMut(target.uid);
            if (!object || object->name != "cinematic_object") return false;
            recordEvent({EventKind::Activate, source, object->uid, tick_});
            return true;
        };
        auto machine = std::make_shared<vm::Machine>(resolve, native, cinematic);
        machine->attach(tick_, dispatchSteps_, [this](int32_t uid, const vm::Machine* keep, const Function* start) {
            endOtherThreads(uid, keep);
            if (start)
                if (auto self = instance(uid)) startThread(*self, *start);
        });
        return machine;
    }
}

// Anim state graph and clips of an object (Object::GraphSet), parsed once per object name. Null without a skeleton.
std::shared_ptr<const Object::GraphSet> Runtime::graphSet(const std::string& name, bool graphOnly) {
    if (const auto it = graphSets_.find(name); it != graphSets_.end() && (it->second || !graphOnly)) return it->second;
    if (graphOnly)
        if (const auto it = graphSets_.find(name + "#graph"); it != graphSets_.end()) return it->second;
    auto& slot = graphSets_[graphOnly ? name + "#graph" : name];
    const auto resource = bigfile_ ? bigfile_->objectDrm(name) : nullptr;
    if (!resource) return slot;
    const auto& drm = *resource;
    auto set = std::make_shared<Object::GraphSet>();
    try { set->graph = formats::loadAnimGraph(drm); } catch (const FormatError& e) {
        std::fprintf(stderr, "script: %s anim graph: %s\n", name.c_str(), e.what());
    }
    if (graphOnly && !set->graph) return slot;
    uint32_t model = 0;
    for (const uint32_t id : formats::objectRenderModels(drm))
        if ((model = id)) break;
    std::vector<std::string> warnings;
    for (auto& sk : anim::decodeSkeletons(drm, warnings))
        if (model && sk.renderModelId == model) set->skeleton = std::make_shared<scene::Skeleton>(std::move(sk));
    if (!set->skeleton) {
        if (graphOnly && set->graph) slot = std::move(set); // a graph without clips (states and transitions only)
        return slot;
    }
    const auto animations = anim::animList(drm);
    for (const auto& e : animations) {
        auto& clip = set->clips.emplace_back();
        set->names.push_back(e.name);
        if (e.name == "lara_engage") set->laraClip = e.animId;
        for (const auto& s : drm.sections)
            if (s.type == cdc::SectionType::Animation && s.id == e.animId) {
                try { clip = anim::decodeClip(s.data); } catch (const FormatError&) {}
                break;
            }
    }
    if (set->graph && std::ranges::any_of(set->graph->transitions, [](const auto& t) { return t.swimPattern != UINT16_MAX; })) {
        const auto patterns = anim::animPatterns(drm);
        for (const auto& t : set->graph->transitions) {
            if (t.swimPattern >= patterns.size()) continue;
            const auto& pattern = patterns[t.swimPattern];
            if (pattern.anims.size() != 1 || pattern.anims.front() >= animations.size()) continue;
            const auto id = animations[pattern.anims.front()].animId;
            set->swimUses.emplace(t.swimPattern, Object::GraphSet::SwimUse{id, int(pattern.start) - int(pattern.blend)});
        }
    }
    return slot = std::move(set);
}

// Receptacles: objects whose anim graph takes the insert stimulus 0x20 (pole holes and levers, keyholes, the l1 eye
// pieces, Kali's crown, the l4 traproom seal, portable_key_preinsert holders; docs/GAMEPLAY.md "Inserting a portable").
std::shared_ptr<const Object::GraphSet> Runtime::receptacleGraph(const std::string& name) {
    auto g = graphSet(name, true);
    if (!g || !g->graph || g->graph->portable ||
        std::ranges::none_of(g->graph->transitions, [](const auto& t) { return t.mask & formats::kStimulusInsert; }))
        return nullptr;
    return g;
}

uint32_t Runtime::objectFlags(const std::string& name) {
    if (const auto it = objectFlags_.find(name); it != objectFlags_.end()) return it->second;
    uint32_t flags = 0;
    try {
        if (const auto drm = bigfile_ ? bigfile_->objectDrm(name) : nullptr) flags = formats::objectFlags(*drm);
    } catch (const FormatError&) {}
    return objectFlags_[name] = flags;
}

// Instances besides Lara on the triggers (0x5CD520 TriggerVolume_TestInstancesInside, after Lara's tests): a volume tests the instances it added
// (triggervolumebase Add) and every mover (oflags 0x100); one entering / leaving runs its prototype 8 / 9 (vt 56 / 57,
// 0x79CD00 ScriptObject_CallOnEnter / 0x79CD40 ScriptObject_CallOnLeave) with the instance, an added one then prototype 16 / 17 (0x5C8A40 TriggerVolume_UpdateInstanceInside -> 0x79CEC0 ScriptObject_CallOnAdded / 0x79CF10 ScriptObject_CallOnRemoved_guess) with
// reason 1 [I: as Lara's] and the instance. A plane runs prototype 7 (vt 55, 0x79CB60 ScriptObject_CallOnPlaneCrossed) with each mover crossing it
// (l4_temple 5247: the falling statue head 5236 breaks floor 5234). [I] An instance's point is its origin as it is
// drawn: displaced (Object::offset) and moved by its body (Object::body: a joint, a pushed block); enemies' AI
// positions are not mirrored here.
void Runtime::tickTrackedInstances() {
    const auto origin = [](const Object& o) { return o.pos + o.offset + rotation(o.rot) * vec3(o.body[3]); };
    const auto at = [&](int32_t uid) -> std::optional<vec3> {
        const Object* o = find(uid);
        return o && !o->dead ? std::optional(origin(*o)) : std::nullopt;
    };
    std::vector<int32_t> movers;
    for (const auto& o : objects_)
        if (o.mover && !o.dead) movers.push_back(o.uid);
    for (size_t i = 0; i < objects_.size(); ++i) {
        if (objects_[i].dead || (objects_[i].kind != Kind::Volume && objects_[i].kind != Kind::Plane)) continue;
        const int32_t uid = objects_[i].uid;
        std::vector<int32_t> tested = objects_[i].kind == Kind::Volume ? objects_[i].added : std::vector<int32_t>{};
        for (const int32_t m : movers)
            if (std::ranges::find(tested, m) == tested.end()) tested.push_back(m);
        for (const int32_t id : tested) {
            const auto p = at(id);
            Object* t = findMut(uid);
            if (!p || !t) continue;
            const std::array arg{vm::Value::object(id)};
            if (t->kind == Kind::Plane) {
                if (const Object* m = find(id); m && m->lastAt && crosses(t->shape, t->pos, t->rot, *m->lastAt, *p))
                    callback(uid, "triggerplanebase", 7, arg);
                continue;
            }
            const bool now = inside(t->shape, t->pos, t->rot, *p);
            if (now == t->holds.contains(id)) continue;
            now ? (void)t->holds.insert(id) : (void)t->holds.erase(id);
            const bool added = std::ranges::find(t->added, id) != t->added.end();
            callback(uid, "triggervolumebase", now ? 8 : 9, arg);
            if (added) callback(uid, "triggervolumebase", now ? 16 : 17, std::array{vm::Value::scalar(1), vm::Value::object(id)});
        }
    }
    for (const int32_t id : movers)
        if (Object* m = findMut(id)) m->lastAt = origin(*m);
}

// 0x6A5660 AnimGraph_EnterState: the state's clip starts (once, or looping with flag 2; none keeps the pose), its timer and stimulus totals
// restart, then the script's vt 20 (instance prototype 33, 0x799060 ScriptInstance_CallStateEntered) gets the state id. Not modelled: the entry posts
// INSTANCE message 0x1E2 (state +8, kept in the anim record +0x80; no reader found) and, for state flags 0x800 / 0x400
// / 0x200 / 0x100 / 0x80, message 0x138 (1 / 3 / 5 / 0 / -1) to the burn component (0x6B0C00 BurnComponent_HandleMessage; ma_ei_ignitable only).
void Runtime::graphEnter(int32_t uid, int state) {
    Object* o = findMut(uid);
    if (!o || !o->graph || !o->graph->set->graph) return;
    auto& g = *o->graph;
    const auto& s = g.set->graph->states[size_t(state)];
    g.state = state, g.transition = -1, g.frames = 0, g.sums = {}, g.total = 0;
    if (portableMeshRetired(g)) setHidden(uid, true); // 0x6A5660 marks the instance for removal
    if (s.anim >= 0) g.clip = s.anim, g.t = 0, g.loop = s.flags & 2;
    const auto arg = vm::Value::scalar(uint32_t(int32_t(s.index)));
    callback(uid, "instance", 33, std::span(&arg, 1));
}

// 0x6A5C50 AnimGraph_StartTransition / 0x6B3DD0 AnimGraph_StartTransition_6B3DD0: the transition's clip plays once (its end enters the target, World ticks: tickGraph); vt 19
// (instance prototype 32, 0x799020 ScriptInstance_CallTransitionStarted) gets its id. Without a clip the target is entered at once.
void Runtime::graphBegin(int32_t uid, int transition) {
    Object* o = findMut(uid);
    if (!o || !o->graph || !o->graph->set->graph) return;
    auto& g = *o->graph;
    const auto& t = g.set->graph->transitions[size_t(transition)];
    g.transition = transition;
    if (portableMeshRetired(g)) setHidden(uid, true);
    if (t.anim >= 0) g.clip = t.anim, g.t = 0, g.loop = false;
    const auto arg = vm::Value::scalar(uint32_t(int32_t(t.index)));
    callback(uid, "instance", 32, std::span(&arg, 1));
    o = findMut(uid);
    if (o && o->graph && o->graph->transition == transition && t.anim < 0) graphEnter(uid, t.target < 0 ? o->graph->state : t.target);
}

// 0x6B3DD0 AnimGraph_StartTransition_6B3DD0 / 0x6B3BD0 AnimGraph_PickAnyTransition: a value >= 0 is accepted only between transitions (the accepted mask is cleared while one
// runs) and starts AnimGraph::pick's draw among the reached transitions; a value < 0 (scripts' "any") starts
// pickAny's, also while one runs (then among the running transition's target state's).
bool Runtime::graphStimulus(int32_t uid, uint32_t mask, float value) {
    const Object* o = find(uid);
    if (!o || !o->graph || !o->graph->set->graph) return false;
    const auto& g = *o->graph;
    const auto& G = *g.set->graph;
    int ti = -1;
    if (value < 0) {
        const int target = g.transition >= 0 ? G.transitions[size_t(g.transition)].target : -1;
        ti = G.pickAny(target >= 0 ? target : g.state, mask, graphSeed_);
    } else if (g.transition < 0) {
        ti = G.pick(g.state, mask, value, g.total, graphSeed_);
    }
    if (ti < 0) return false;
    graphBegin(uid, ti);
    return true;
}

// 0x699D60 AnimGraph_AddStimulusTotal then 0x6B3DD0 AnimGraph_StartTransition_6B3DD0: an engine stimulus adds `amount` to its lowest bit's total (also while a transition runs),
// which becomes the last posted total, then `value` is offered.
bool Runtime::graphPost(int32_t uid, uint32_t mask, float amount, float value) {
    Object* o = findMut(uid);
    if (!o || !o->graph || !mask) return false;
    auto& g = *o->graph;
    g.total = g.sums[size_t(std::countr_zero(mask))] += amount;
    return graphStimulus(uid, mask, value);
}

void Runtime::portableEvent(int32_t uid, uint32_t mask) {
    const auto* o = find(uid);
    if (!o || !o->graph || !o->graph->set->graph) return;
    // Class 6 reward hosts receive 0x17B and 0x1A9 through 0x6C2530. Keep
    // insert/remove on class 50, separate from the receptacle's own event.
    if (o->graph->set->graph->portable || mask == formats::kStimulusPickup || mask == formats::kStimulusStow)
        graphStimulus(uid, mask, -1.0f);
}

bool Runtime::insertPortable(int32_t portable, int32_t receptacle, int32_t segment) {
    portableEvent(portable, formats::kStimulusInsert);
    const vm::Value args[] = {vm::Value::scalar(uint32_t(segment)), vm::Value::scalar(5)};
    callback(receptacle, "instance", 67, args);
    return graphStimulus(receptacle, formats::kStimulusInsert, -1.0f);
}

bool Runtime::removePortable(int32_t portable, int32_t receptacle, int32_t segment) {
    const vm::Value args[] = {vm::Value::scalar(uint32_t(segment)), vm::Value::scalar(5)};
    callback(receptacle, "instance", 67, args);
    const bool started = graphStimulus(receptacle, formats::kStimulusRemove, -1.0f);
    portableEvent(portable, formats::kStimulusRemove);
    return started;
}

void Runtime::engage(int32_t uid, int32_t segment, int32_t kind, bool on) {
    const vm::Value args[] = {vm::Value::scalar(uint32_t(segment)), vm::Value::scalar(uint32_t(kind))};
    callback(uid, "instance", on ? 67 : 68, args);
}

bool Runtime::graphAccepts(int32_t uid, uint32_t mask) const {
    const Object* o = find(uid);
    if (!o || !o->graph || !o->graph->set->graph || o->graph->transition >= 0) return false;
    const auto& G = *o->graph->set->graph;
    return std::ranges::any_of(G.states[size_t(o->graph->state)].out, [&](uint32_t ti) { return G.transitions[ti].mask & mask; });
}

// 0x6B4090 AnimGraph_PickUseTransition (messages 0x166 / 0x168): mask 1 [U: 2 while Lara's +0x68 flags flag 0x40000 is set], AnimGraph::pickUse.
bool Runtime::graphUse(int32_t uid, float value) {
    Object* o = findMut(uid);
    if (!o || !o->graph || !o->graph->set->graph || o->graph->transition >= 0) return false;
    const int ti = o->graph->set->graph->pickUse(o->graph->state, formats::kStimulusUse, value, graphSeed_);
    if (ti < 0) return false;
    o->graph->usedSwimPattern = o->graph->set->graph->transitions[size_t(ti)].swimPattern;
    graphBegin(uid, ti);
    return true;
}

// A switch's use moves the state id its modifiable member holds (Runtime::addUnit) along that state's use transition
// (0x6B4090 AnimGraph_PickUseTransition, AnimGraph::pickUse); a null target stays. No callbacks: the Use event dispatches the switch's handlers
// with what this returns: the state id now held, and whether the transition taken led back into the same state.
Runtime::SwitchUse Runtime::switchUsed(Object& o) {
    const auto off = o.script ? modifiableMember(*o.script) : std::nullopt;
    const auto set = off ? graphSet(o.name) : nullptr;
    if (!set || !set->graph) return {};
    const auto& G = *set->graph;
    uint32_t& id = o.script->fields[*off];
    const int state = G.stateById(int32_t(id));
    const int ti = state >= 0 ? G.pickUse(state, formats::kStimulusUse, 0, graphSeed_) : -1;
    if (ti < 0) return {};
    const int target = G.transitions[size_t(ti)].target;
    if (target >= 0) id = uint32_t(int32_t(G.states[size_t(target)].index));
    return {int32_t(id), G.transitions[size_t(ti)].index, target < 0 || target == state};
}

// 0x6B4440 AnimGraph_HandleMessage message 0x11C: the event mask (+0xA8 eventMask, the state's transitions' damage classes; cleared while one runs)
// gates 0x6A52E0 AnimGraph_PickHitTransition. [I] A transition without a clip enters its target at once (the exe flags the clip done, 0x100000).
bool Runtime::graphHit(int32_t uid, uint32_t damageClass, float damage) {
    Object* o = findMut(uid);
    if (!o || !o->graph || !o->graph->set->graph) return false;
    o->graph->damage += damage;
    if (o->graph->transition >= 0) return true;
    const int ti = o->graph->set->graph->pickHit(o->graph->state, damageClass, damage, o->graph->total, graphSeed_);
    if (ti >= 0) graphBegin(uid, ti);
    return true;
}

// Per tick: the clip advances; the hits' damage is posted as stimulus 0x800 (0x6B4390 AnimGraph_PostUpdateStimuli); a transition ends with its
// clip; else the timer stimulus (0x8000) carries the frames spent in the state.
void Runtime::tickGraph(int32_t uid) {
    Object* o = findMut(uid);
    if (!o || !o->graph) return;
    if (o->graph->clip >= 0) o->graph->t += dt_;
    if (!o->graph->set->graph) return;
    if (const float d = std::exchange(o->graph->damage, 0.0f); d > 0) {
        graphPost(uid, formats::kStimulusEvent, d, d);
        if (!(o = findMut(uid)) || !o->graph) return;
    }
    auto& g = *o->graph;
    const auto& clips = g.set->clips;
    if (g.transition >= 0) {
        const bool done = g.clip < 0 || size_t(g.clip) >= clips.size() || g.t >= clips[size_t(g.clip)].durationSeconds();
        const int target = g.set->graph->transitions[size_t(g.transition)].target;
        if (done) graphEnter(uid, target < 0 ? g.state : target);
        return;
    }
    const float step = float(dt_ * 30);
    g.frames += step;
    graphPost(uid, formats::kStimulusTimer, step, g.frames);
}

// 0x5CF260 SplineMover_Update at 60 Hz: time advances dir * 30 frames/s (timeMult); a key target (flag 1) stops there, the clip range
// (flag 2, else the whole path) ends per mode: once stops, loop wraps, loop-count wraps `count` times, ping-pong
// turns. Then 0x5CC8F0 SplineMover_ReportKeyRanges calls vt 40 (entered) / vt 41 (left) for each range of fn 19 the time crossed, with the
// arguments (spline handle, range id, direction). [O] callback slots: functions 53/54 of script type 3 (0x7120B0
// reads their vt indices). Mode (vt 42), direction (vt 43) and wrap (vt 44) callbacks are not sent.
void Runtime::tickSpline(Object& o) {
    auto& s = *o.spline;
    if (!s.playing) return;
    const float end = s.path->end(), prev = s.t;
    float t = prev + float(s.dir) * float(dt_) * 30.0f;
    if (s.toKey && (s.dir > 0 ? prev <= s.target && s.target <= t : t <= s.target && s.target <= prev)) {
        t = s.target, s.playing = s.toKey = false;
    } else {
        const float lo = s.clip ? std::clamp<float>(s.from, 0, end) : 0, hi = s.clip ? std::clamp<float>(s.to, lo, end) : end;
        if (t > hi || t < lo) {
            const bool high = t > hi;
            if ((s.mode == 2 || (s.mode == 3 && s.count > 0)) && hi > lo) {
                if (s.mode == 3) --s.count;
                t = high ? lo + std::fmod(t - hi, hi - lo) : hi - std::fmod(lo - t, hi - lo);
            } else if (s.mode == 4) {
                t = high ? hi : lo, s.dir = -s.dir;
            } else {
                t = high ? hi : lo, s.playing = false;
            }
        }
    }
    s.t = t;
    placeSpline(o);
    for (const auto range : std::vector(s.ranges)) { // copy: a callback may remove ranges
        const auto in = [&](float x) { return range[0] <= x && x <= range[1]; };
        if (in(prev) == in(t) || !o.script) continue;
        const vm::Value args[] = {vm::Value::scalar(0), vm::Value::scalar(uint32_t(range[2])), vm::Value::scalar(uint32_t(s.dir))};
        if (o.machine && o.machine->active()) o.fibers.push_back(std::move(o.machine));
        const auto machine = makeMachine(o.uid);
        o.machine = machine;
        execute(o.uid, machine, [&] { return machine->call(*o.script, in(t) ? 40 : 41, args); });
    }
}

// `spline` natives (bind 0x7AD0D0 NtSpline_ScriptType::BindNatives, thunks 0x79C750..0x79C970) on the object's own path (instance +0x284 multiSpline).
bool Runtime::splineNative(Object& o, uint32_t function, std::span<const vm::Value> args, uint32_t& result) {
    auto& s = *o.spline;
    const int32_t end = int32_t(std::lround(s.path->end())), now = int32_t(std::lround(s.t));
    const auto arg = [&](size_t i) { return int32_t(args[i].bits); };
    const auto need = [&](size_t n) { return args.size() == n; };
    const auto playMode = [&](uint8_t mode, int32_t from, int32_t to) { // 0x4AA930 Spline_PlayMode
        s.mode = mode;
        if (from == 0 && to == -1) return;
        s.clip = true, s.from = int16_t(from), s.to = int16_t(to == -1 ? end : to);
    };
    switch (function) {
    case 0: result = uint32_t(end); return need(0);                                   // KeyCount (last key)
    case 1: result = uint32_t(now); return need(0);                                   // CurrentKey
    case 2:                                                                           // GoToKey (0x5C6F60 ScriptSpline_GoToKey)
        if (!need(1)) return false;
        s.t = arg(0) < 0 || arg(0) > end ? float(end) : float(arg(0));
        placeSpline(o);
        return true;
    case 3: result = s.mode; return need(0);                                          // PlayMode
    case 4: if (!need(3)) return false; playMode(uint8_t(std::clamp(arg(0), 0, 4)), arg(1), arg(2)); return true;
    case 5: s.playing = true; return need(0);                                         // Play (0x5C0950 Spline_Play)
    case 6: s.playing = false; return need(0);                                        // Stop (0x5C0960 Spline_Stop)
    case 7: result = s.playing; return need(0);                                       // IsPlaying
    case 8: {                                                                         // PlayToKey(key, direction)
        if (!need(2)) return false;
        const int32_t key = arg(0), dir = arg(1);
        if (now == key) { s.t = float(key), s.playing = false; placeSpline(o); return true; } // 0x5CC760 Spline_PlayToKey / 0x5CC830 Spline_PlayToKeyWithDirection
        s.toKey = s.playing = true, s.target = int16_t(key);
        if (!dir) s.dir = key < now ? -1 : 1;
        else if (s.dir = dir < 1 ? -1 : 1; (s.dir == 1) == (key < now)) s.mode = 2; // passes the end: loop round
        return true;
    }
    case 9: result = uint32_t(s.dir); return need(0);                                 // Direction
    case 10: if (!need(1)) return false; s.dir = arg(0) < 1 ? -1 : 1; return true;    // SetDirection (0x5C7080 Spline_SetDirection)
    case 11: result = uint32_t(int32_t(s.count)); return need(0);                     // LoopCount
    case 12: if (!need(1)) return false; s.count = int16_t(arg(0)); return true;
    case 13: if (!need(2)) return false; playMode(2, arg(0), arg(1)); return true;     // Loop(from, to)
    case 14: if (!need(3)) return false; playMode(3, arg(1), arg(2)); s.count = int16_t(arg(0)); return true;
    case 15: s.mode = 1; return need(0);                                              // Once
    case 16: if (!need(2)) return false; playMode(4, arg(0), arg(1)); return true;     // PingPong(from, to)
    case 17: result = s.clip; return need(0);
    case 18: s.clip = false; return need(0);
    case 19: {                                                                        // AddRange(from, to, id) 0x5D12D0 Spline_AddRange
        if (!need(3)) return false;
        const auto it = std::ranges::find_if(s.ranges, [&](const auto& r) { return r[2] == arg(2); });
        if (it != s.ranges.end()) (*it)[0] = arg(0), (*it)[1] = arg(1);
        else s.ranges.push_back({arg(0), arg(1), arg(2)});
        return true;
    }
    case 20:                                                                          // HasRange(id) 0x5D1350 Spline_HasRange
        if (!need(1)) return false;
        result = std::ranges::any_of(s.ranges, [&](const auto& r) { return r[2] == arg(0); });
        return true;
    case 21:                                                                          // RemoveRange(id) 0x5D1390 Spline_RemoveRange
        if (!need(1)) return false;
        std::erase_if(s.ranges, [&](const auto& r) { return r[2] == arg(0); });
        return true;
    default: return false; // 22/23 create NtSplineSequence objects [U]
    }
}

std::string Runtime::scriptLabel(int32_t uid) const {
    if (uid < -1) {
        for (const auto& [key, instance] : auxiliary_)
            if (instance->uid == uid) return key.first->unit + "/" + std::to_string(key.second);
    }
    return std::to_string(uid);
}

int32_t Runtime::unitScriptUid(const std::string& unit) const {
    const auto it = unitScripts_.find(unit);
    const auto a = it == unitScripts_.end() ? auxiliary_.end() : auxiliary_.find(it->second);
    return a == auxiliary_.end() ? 0 : a->second->uid;
}

std::string Runtime::helpCondition() const {
    for (const auto& [key, instance] : auxiliary_)
        for (const auto& [offset, text] : instance->strings)
            if (text.size() == 7 && text.starts_with("hint_")) return text;
    return {};
}

// NtPlayerSensor update (0x77A020 NtPlayerSensor_UpdateAll): each enabled sensor tests Lara's root against its anchor (0x7799F0 NtPlayerSensorInst_TestPlayerInside: distance^2 <=
// radius^2, the radius straight from the member's init, in world units) and calls the owner's vt 14 (0x798430 ScriptObject_CallSensorCallback: sensor,
// inside) on entering when its onEnter byte is set and on leaving when onExit is; a oneShot sensor disables itself as
// it fires (0x779950 NtPlayerSensorInst_Fire). [I] tru.exe tests a sensor every other frame; ours every tick.
void Runtime::tickSensors(vec3 lara) {
    if (!anchorAt_ || sensors_.empty()) return;
    std::vector<std::pair<uint64_t, bool>> fired;
    for (auto& [key, sn] : sensors_) {
        const int32_t uid = int32_t(uint32_t(key >> 32));
        const auto self = instance(uid);
        if (!self || !self->program || !sn.enabled || !sn.anchor) continue;
        const Member* m = self->program->member(self->typeId, uint32_t(key));
        if (!m || m->init.value_or(0) != 0) continue;
        const auto at = anchorAt_(sn.anchor, sn.marker);
        if (!at) continue;
        const float r = std::bit_cast<float>(m->initWords[1]);
        const vec3 d = lara - *at;
        const bool now = glm::dot(d, d) <= r * r;
        const uint32_t flags = m->init2.value_or(0);
        if (now != sn.inside && (now ? flags & 0xFF : flags >> 8 & 0xFF)) {
            if (flags >> 16 & 0xFF) sn.enabled = false;
            fired.emplace_back(key, now);
        }
        sn.inside = now;
    }
    for (const auto& [key, now] : fired) {
        vm::Value args[2] = {{}, vm::Value::scalar(now)};
        args[0].kind = vm::Value::Kind::Member, args[0].uid = int32_t(uint32_t(key >> 32)), args[0].offset = uint32_t(key);
        run(args[0].uid, 14, args);
    }
}

float Runtime::Weather::rainSoak() const {
    // 0x52E180: a nonzero rain amount always contributes at least one percent during fade-in.
    if (suppressRainSoak || rain <= 0) return 0;
    const int32_t amount = std::min(100, rain) * 1024 / 100;
    return float(std::max(1, (rainRamp * amount * 100) >> 22)) * 0.01f;
}

void Runtime::tick(const TickInput& in) {
    weather_.rainRamp = weather_.rain > 0 ? std::min(4096, weather_.rainRamp + 16) : 0;
    events_.clear();
    playerAnimPosts_.clear();
    ++tick_;
    savedOrder_.clear(); // a load's object order is put back by now (restore, setUnits)
    playerPos_ = in.pos, playerYaw_ = in.yaw;
    heldActions_ = in.heldActions;
    for (const auto& c : std::exchange(calls_, {})) {
        std::vector<vm::Value> args;
        for (const uint32_t a : c.args) args.push_back(vm::Value::scalar(a));
        run(c.uid, c.vt, args);
    }
    // Engine posts and pending Sends from older saves. A listener's own Send runs inline.
    for (auto& msg : std::exchange(messages_, {})) deliverMessage(std::move(msg));
    // Clocks (NtClockThread update 0x4A3960): a running clock reaching its alarm fires once (Start and SetAlarm re-arm
    // it) and calls its owner's corebase prototype-25 slot with the clock (0x7961A0 CoreBase_CallClockAlarm; NsCoreBase bind 0x7B3920 NsCoreBase_ScriptType::BindNatives).
    std::vector<uint64_t> alarms;
    for (auto& [key, c] : clocks_)
        if (c.state == 2 && (c.elapsed += float(dt_)) >= c.alarm && !c.fired) c.fired = true, alarms.push_back(key);
    for (const uint64_t key : alarms) {
        vm::Value clock;
        clock.kind = vm::Value::Kind::Member, clock.uid = int32_t(key >> 32), clock.offset = uint32_t(key);
        callback(clock.uid, "corebase", 25, std::span(&clock, 1));
    }
    tickSensors(in.pos);
    stepFade(dt_);
    stepSoundCategories(dt_);
    // Colour ramps (0x773BF0 ColourRamp_Update): the current colour covers dt / remaining of the way to the target each update.
    for (ColourRamp& c : colourRamps_) {
        const float dt = float(dt_);
        if (c.seconds > dt) c.current += (c.target - c.current) * (dt / c.seconds), c.seconds -= dt;
        else c.current = c.target, c.seconds = 0;
    }
    for (size_t i = 0; i < threads_.size(); ++i) { // copy: a listener can grow the vector
        const auto [uid, thread] = threads_[i];
        if (!thread->ready(tick_) || !instance(uid)) continue;
        execute(uid, thread, [&] { return thread->tick(float(dt_)); });
    }
    std::erase_if(threads_, [&](const auto& t) { return !t.second->active() || !instance(t.first); });
    for (auto& o : objects_) {
        if (o.spline) tickSpline(o);
        if (o.graph) tickGraph(o.uid);
        for (size_t i = 0; i < o.fibers.size(); ++i) { // copy: a STATE may end the object's threads
            const auto fiber = o.fibers[i];
            if (fiber->ready(tick_)) execute(o.uid, fiber, [&] { return fiber->tick(float(dt_)); });
        }
        std::erase_if(o.fibers, [](const auto& m) { return !m->active(); });
        if (o.machine && o.machine->ready(tick_)) {
            const auto machine = o.machine;
            execute(o.uid, machine, [&] { return machine->tick(float(dt_)); });
        }
        if (o.mainPending && (!o.machine || !o.machine->active())) fire(EventKind::Main, o);
    }
    used_ = 0;
    const vec3 up(0, 0, kTestPointHeight), p = in.pos + up, prev = (hasLast_ ? lastPos_ : in.pos) + up;
    const vec3 probe = in.volumeOrigin.value_or(in.pos) + up;
    // a use World names comes on her press or when her walk-up to the switch ends (Player::approach; the press itself
    // started the walk-up, S1390 -> S1411)
    const bool pressed = (in.interact && !interactHeld_) || in.engagedUse > 0;

    Object* useSwitch = nullptr;
    float best = kReach;
    for (auto& o : objects_) {
        if (!playerTriggerActive(o)) continue;
        switch (o.kind) {
        case Kind::Volume: {
            // tru.exe tests the instance's transform now (0x5CD1B0 TriggerVolume_TestPlayer): a volume anchored to a moving host rides it (World::
            // poseAnchored gives it the body; Wine: l2_cliffclimb's deck volume 3852 at its intro + the yacht's motion).
            const bool moved = o.body != glm::mat4(1) || o.offset != vec3(0);
            const bool now = !moved ? inside(o.shape, o.pos, o.rot, probe)
                                    : inside(o.shape, vec3(0), vec3(0),
                                             vec3(glm::inverse(glm::translate(glm::mat4(1), o.pos + o.offset) * glm::mat4(rotation(o.rot)) * o.body) *
                                                  glm::vec4(probe, 1)));
            if (now && !o.inside) { // Enter (vt 54): OnFirstIn once, then OnIn
                fire(EventKind::Enter, o);
                if (!o.firstIn) o.firstIn = true, fire(EventKind::FirstIn, o);
                o.inside = true;
                fire(EventKind::In, o);
                // A tracked instance entering (0x5CD520 TriggerVolume_TestInstancesInside -> 0x5C8A40 TriggerVolume_UpdateInstanceInside): Lara calls prototype 10 (vt 58) with reason 1
                // [I: 2/3 = the first update / teleport cases, not distinguished]; soundvolumes set music variable 0x7D.
                if (o.tracksLara) callback(o.uid, "triggervolumebase", 10, std::array{vm::Value::scalar(1)});
            } else if (now && spawnFrame_ == 2) {
                // 0x5CD6B6..CB: TriggerVolume_TestPlayer result 1 (still inside) and gameTracker+0x24
                // equal to 2 call 0x79CE80. 0x7B6509 binds prototype 14 (vt 62 OnSpawned). This is
                // separate from Enter and registered-instance Add, e.g. Mexico's revisit bike spawner.
                callback(o.uid, "triggervolumebase", 14, {});
            } else if (!now && o.inside) { // Exit (vt 55)
                o.inside = false;
                fire(EventKind::Out, o);
                if (o.tracksLara) callback(o.uid, "triggervolumebase", 11, std::array{vm::Value::scalar(1)});
            }
            break;
        }
        case Kind::Plane:
            if (hasLast_ && crosses(o.shape, o.pos, o.rot, prev, p)) fire(EventKind::Cross, o);
            break;
        case Kind::Switch:
        case Kind::Door:
            if (o.state == 1 && (o.t += dt_) >= (*o.clips)[0].durationSeconds()) {
                o.state = 2, o.t = 0;
                if (o.kind == Kind::Switch) fire(EventKind::Use, o);
            } else if (o.state == 2) {
                o.t += dt_;
                // A resetting switch returns to idle after its delay (resetAfter) and can be used again.
                if (o.kind == Kind::Switch && o.resetAfter >= 0 && o.t >= o.resetAfter)
                    o.state = 0, o.t = 0;
            }
            // Receptacles have no use engagement (only kind-5 insert records): l4_ballcourt pole lever 6502 waits for its pole.
            if (o.kind == Kind::Switch && o.state == 0 && pressed && !receptacleGraph(o.name)) {
                // By the "use" record she engages [O 0x719520 Lara_FindEngagementRecord / 0x6F3C60 Engagement_TestRecord: the record's cylinder and facing cone, three
                // points of hers; World::engagedUse], whatever is nearer. The reach below is the rule of a Runtime
                // without a World (TickInput::engagedUse -1) and of switches without a record [I].
                if (o.useRecords && in.engagedUse >= 0) {
                    if (in.engagedUse == o.uid) best = -1.0f, useSwitch = &o;
                    break;
                }
                // Reach is measured from the switch or from where she stands to use it (useDistance along its local
                // horizontal axes, World::useSwitchClip), whichever is nearer [I]: a wall switch's own collision
                // keeps her farther from its origin than kReach (l1_kraken_room 30: 217 with her back to the hall).
                float d = glm::length(vec2(o.pos - in.pos));
                const float stand = o.useDistance > 20 && o.useDistance < 500 ? o.useDistance : 135.0f;
                const vec2 lx(std::cos(o.rot.z), std::sin(o.rot.z)), ly(-lx.y, lx.x);
                for (const vec2 at : {lx * stand, -lx * stand, ly * stand, -ly * stand}) d = std::min(d, glm::length(vec2(o.pos) + at - vec2(in.pos)));
                if (d < best && std::abs(o.pos.z - in.pos.z) < kReachHeight) best = d, useSwitch = &o;
            }
            break;
        case Kind::Scripted:
            // Lara uses an anim-graph object whose state leaves by the use stimulus (buttress mounts; tru.exe messages
            // 0x166 / 0x168 -> 0x6B4090 AnimGraph_PickUseTransition mask 1) [I: reach as switches', measured from any bone's bind position].
            if (pressed && o.graph && o.graph->set->graph && o.graph->transition < 0 && !o.hidden) {
                const auto& G = *o.graph->set->graph;
                const bool usable = std::ranges::any_of(G.states[size_t(o.graph->state)].out,
                                                        [&](uint32_t ti) { return G.transitions[ti].mask & formats::kStimulusUse; });
                if (o.useRecords && in.engagedUse >= 0) { // by the record she engages [O 0x719520], whatever is nearer
                    if (usable && in.engagedUse == o.uid) best = -1.0f, useSwitch = &o;
                    break;
                }
                for (const vec3 q : usable ? usePoints(o) : std::vector<vec3>{})
                    if (const float d = glm::length(vec2(q - in.pos)); d < best && std::abs(q.z - in.pos.z) < kReachHeight)
                        best = d, useSwitch = &o;
            }
            break;
        }
    }
    if (useSwitch && useSwitch->graph) {
        const int32_t uid = useSwitch->uid;
        const bool wheel = useSwitch->kind == Kind::Switch && !useSwitch->graph->set->swimUses.empty();
        if (graphUse(uid, 0)) {
            used_ = uid; // only an accepted transition starts the paired player action
            // graphBegin and graphEnter already invoke 19 and 20. Do not dispatch
            // the legacy switch handlers again to publish the interaction.
            if (wheel) recordEvent({EventKind::Use, uid, uid, tick_});
        }
    } else if (useSwitch) {
        useSwitch->state = useSwitch->clips ? 1 : 2, useSwitch->t = 0;
        used_ = useSwitch->uid;
        if (useSwitch->state == 2) fire(EventKind::Use, *useSwitch);
    }
    tickTrackedInstances();
    // Births (instanceref Birth): the objects exist from now on, their constructors run (which may birth more).
    while (!births_.empty()) {
        const int32_t uid = births_.front();
        births_.erase(births_.begin());
        const auto d = dormant_.find(uid);
        if (d == dormant_.end() || born(uid)) continue; // its unit streamed out meanwhile
        born_.push_back(uid);
        if (onBirth && !d->second.pending) onBirth(uid);
        introduce(d->second.unit, d->second.program, d->second.intro, true);
        ++visibilityVersion_;
    }
    hasLast_ = true, lastPos_ = in.pos, interactHeld_ = in.interact;
    if (spawnFrame_ < 3) ++spawnFrame_; // 0x5E003F increments after the game loop frame
}

std::vector<vec3> Runtime::usePoints(const Object& o) {
    std::vector<vec3> out;
    if (!o.graph || !o.graph->set->skeleton) return out;
    std::vector<vec3> bind;
    for (const auto& b : o.graph->set->skeleton->bones) {
        bind.push_back(vec3(b.pivot[0], b.pivot[1], b.pivot[2]) + (b.parent >= 0 ? bind[size_t(b.parent)] : vec3(0)));
        out.push_back(o.pos + rotation(o.rot) * bind.back());
    }
    return out;
}

std::optional<std::vector<glm::mat4>> Runtime::pose(const Object& o) const {
    glm::mat4 rigid = o.body;
    if (o.offset != vec3(0)) // a fallen or carried body: world displacement in model space, as a block
        rigid = glm::translate(glm::mat4(1), glm::transpose(rotation(o.rot)) * o.offset) * o.body;
    if (!o.animPose.empty()) { // an uber section's clip under its rigid motion
        auto out = o.animPose;
        for (auto& m : out) m = rigid * m;
        return out;
    }
    // A rider (instance 23: its body is its host's marker frame, World::poseAnchored) still plays its own clip under
    // that frame: l1_ship_sinking_hall door 1167 opens on the rolling hallway 1056. Other rigid motions replace the clip.
    const bool rider = anchors_.contains(o.uid);
    if (rigid != glm::mat4(1) && !rider) return std::vector<glm::mat4>{rigid};
    const auto under = [&](std::optional<std::vector<glm::mat4>> clip) -> std::optional<std::vector<glm::mat4>> {
        if (rigid == glm::mat4(1)) return clip;
        if (!clip) return std::vector<glm::mat4>{rigid};
        for (auto& m : *clip) m = rigid * m;
        return clip;
    };
    if (o.graph) {
        const auto& g = *o.graph;
        if (g.turnClip >= 0) {
            // 0x6A5C50 -> 0x69A900 restarts the next clip at frame zero. Its root is relative to the
            // completed turns. A held last frame already contributes one; the opening clip unwinds from there.
            const int turns = int(memberBits(o.uid, g.turnField)) - (g.clip == g.turnClip && g.transition < 0);
            const auto& r = g.set->clips[size_t(g.turnClip)].alignRot;
            if (turns) rigid *= glm::mat4(anim::rotationFromVector(vec3(r[0], r[1], r[2]) * float(turns)));
        }
        if (g.clip < 0 || size_t(g.clip) >= g.set->clips.size() || !g.set->clips[size_t(g.clip)].keyCount) return under(std::nullopt);
        const auto& sk = *g.set->skeleton;
        return under(anim::skinPalette(sk, anim::worldMatrices(sk, anim::sample(g.set->clips[size_t(g.clip)], sk, g.t, g.loop))));
    }
    const anim::Clip* clip = o.state == 0 ? o.rest.get() : o.clips ? &(*o.clips)[o.state == 1 ? 0 : 1] : nullptr;
    if (!clip || !o.skeleton) return under(std::nullopt);
    const auto world = anim::worldMatrices(*o.skeleton, anim::sample(*clip, *o.skeleton, o.state == 0 ? 0.0 : o.t, o.state == 2));
    return under(anim::skinPalette(*o.skeleton, world));
}

void Runtime::setBody(int32_t uid, const glm::mat4& model) {
    if (Object* o = findMut(uid)) o->body = model;
}

void Runtime::setAnimPose(int32_t uid, std::vector<glm::mat4> palette) {
    if (Object* o = findMut(uid)) o->animPose = std::move(palette);
}

void Runtime::setJointPosition(int32_t uid, float position, uint32_t axis, uint32_t joint) {
    Object* o = findMut(uid);
    if (!o || !o->joint) return;
    if (joint == 0 && axis == 1) o->joint->position = position;
    std::vector<std::pair<int32_t, bool>> changed; // {range id, entered}
    for (auto& r : o->joint->ranges) {
        if (r.axis != axis || r.joint != joint) continue;
        const bool in = r.lo <= position && position <= r.hi;
        if (in != r.inside) changed.push_back({r.id, in});
        r.inside = in;
    }
    // instance prototypes 47 / 50 = vt 34 / 37 (type 3's prototype table); args (multibody, joint, range id) [I: the
    // first two].
    for (const auto& [id, entered] : changed)
        callback(uid, "instance", entered ? 47 : 50,
                 std::array{vm::Value::scalar(0), vm::Value::scalar(joint), vm::Value::scalar(uint32_t(id))});
}

std::vector<std::pair<std::pair<vec3, vec3>, uint32_t>> Runtime::debugLines() const {
    std::vector<std::pair<std::pair<vec3, vec3>, uint32_t>> out;
    for (const auto& o : objects_) {
        if (o.kind != Kind::Volume && o.kind != Kind::Plane) continue;
        const glm::mat3 r = rotation(o.rot);
        const uint32_t c = o.kind == Kind::Plane ? 0xFFFF00FF : o.inside ? 0xFF00FF00 : 0xFF00C0FF;
        auto line = [&](vec3 a, vec3 b) { out.push_back({{o.pos + r * a, o.pos + r * b}, c}); };
        const vec3 h = o.shape.half;
        if (o.shape.kind == ShapeKind::Sphere) {
            for (int axis = 0; axis < 3; ++axis)
                for (int k = 0; k < 24; ++k) {
                    auto pt = [&](int i) {
                        const float a = float(i) * 6.2831853f / 24;
                        vec3 v(0);
                        v[(axis + 1) % 3] = std::cos(a) * o.shape.radius, v[(axis + 2) % 3] = std::sin(a) * o.shape.radius;
                        return v;
                    };
                    line(pt(k), pt(k + 1));
                }
        } else if (o.shape.kind == ShapeKind::Plane) {
            const vec3 q[4] = {{-h.x, 0, -h.z}, {h.x, 0, -h.z}, {h.x, 0, h.z}, {-h.x, 0, h.z}};
            for (int k = 0; k < 4; ++k) line(q[k], q[(k + 1) % 4]);
            line(q[0], q[2]);
        } else {
            auto corner = [&](int i) { return vec3((i & 1) ? h.x : -h.x, (i & 2) ? h.y : -h.y, (i & 4) ? h.z : -h.z); };
            for (int i = 0; i < 8; ++i)
                for (const int bit : {1, 2, 4})
                    if (!(i & bit)) line(corner(i), corner(i | bit));
        }
    }
    return out;
}

void Runtime::stopAudio() {
    musicRequests_.clear(), audio_ = {};
    if (!soundCategories_.empty()) soundCategories_.clear(), soundCategoriesChanged(0);
}

// 0x589880 SoundCategories_UpdateFades: volume += (target - volume) * dt / secondsLeft, secondsLeft -= dt; the last step lands on the target.
void Runtime::stepSoundCategories(double seconds) {
    bool moved = false;
    for (auto& [category, f] : soundCategories_) {
        if (f.secondsLeft <= 0) continue;
        const float dt = float(seconds);
        if (f.secondsLeft > dt) f.volume += (f.target - f.volume) * (dt / f.secondsLeft), f.secondsLeft -= dt;
        else f.volume = f.target, f.secondsLeft = 0;
        moved = true;
    }
    if (moved) soundCategoriesChanged(float(seconds));
}

void Runtime::soundCategoriesChanged(float rampSeconds) {
    if (!soundCategoryHook_) return;
    std::map<uint32_t, float> volumes;
    for (const auto& [category, f] : soundCategories_) volumes[category] = f.volume;
    soundCategoryHook_(volumes, rampSeconds);
}

void Runtime::AudioState::apply(const MusicRequest& r) {
    if (r.function == 3) {
        if (r.slot < 0) slots.fill({});
        else if (size_t(r.slot) < slots.size()) slots[size_t(r.slot)] = {};
        return;
    }
    if (r.track.empty() || r.slot >= int32_t(slots.size())) return;
    Slot& s = slots[size_t(std::max(0, r.slot))];
    if (r.function == 2) s = {r.track, true};
    else if (!std::equal(s.track.begin(), s.track.end(), r.track.begin(), r.track.end(),
                         [](char a, char b) { return std::tolower(uint8_t(a)) == std::tolower(uint8_t(b)); }))
        s = {r.track, false}; // a Load of the slot's own track leaves it as it is (0x593EB0 MusicSlot_RequestTrack)
}

nlohmann::json Runtime::serialize() const {
    nlohmann::json j = stash_;
    j["gameValues"] = gameValues_;
    if (!globalStickies_.empty()) j["globalStickies"] = globalStickies_;
    if (!boolProperties_.empty()) j["boolProperties"] = boolProperties_;
    j["graphSeed"] = graphSeed_;
    if (scriptRandom_.target) j["scriptRandom"] = {scriptRandom_.source, scriptRandom_.target, scriptRandom_.values};
    nlohmann::json music = nlohmann::json::array();
    for (size_t i = 0; i < audio_.slots.size(); ++i)
        if (!audio_.slots[i].track.empty())
            music.push_back({{"slot", i}, {"track", audio_.slots[i].track}, {"playing", audio_.slots[i].playing}});
    j["audio"] = {{"music", std::move(music)}, {"reverbUnit", audio_.reverbUnit},
                  {"reverbAt", {audio_.reverbAt.section, audio_.reverbAt.offset}}};
    for (const auto& o : objects_) {
        if (auto s = stateOf(o); !s.is_null()) j[std::to_string(o.uid)] = std::move(s);
        else j.erase(std::to_string(o.uid));
    }
    // Lara's script (gear stickybools +52/+80/+108) and hidden draw groups.
    nlohmann::json fields = nlohmann::json::object();
    if (playerScript_)
        for (const auto& [offset, value] : playerScript_->fields)
            if (const auto it = playerScript_->initial.find(offset); it == playerScript_->initial.end() || it->second != value)
                fields[std::to_string(offset)] = value;
    j["player"] = {{"hiddenGroups", playerHiddenGroups_}, {"objects", playerObjects_}, {"scriptFields", std::move(fields)}, {"lastBike", lastBike_}};
    if (playerHidden_) j["player"]["hidden"] = true;
    if (gauntletCharged_) j["player"]["gauntletCharged"] = true; // larabase 19 (absent: not charged, as in saves before it)
    if (playerVariationMask_) j["player"]["variationMask"] = playerVariationMask_;
    // The running script itself (version 1): sleeping threads, unit / global script instances (by unit and type: their
    // uids depend on load order, so a load gives them the saved ones), the objects then alive (a load resumes them rather
    // than constructing them again), clocks, queued messages, the fade. A load's entries still waiting for their unit
    // are kept. Older saves: objects and unit scripts start afresh when their unit loads.
    std::map<std::pair<std::string, uint32_t>, nlohmann::json> auxOf = savedAux_;
    for (const auto& [key, in] : auxiliary_)
        if (!key.first->unit.empty()) auxOf[{key.first->unit, key.second}] = {in->uid, in->fields, in->strings, in->properties};
    nlohmann::json aux = nlohmann::json::array(), threads = nlohmann::json::array();
    nlohmann::json clocks = nlohmann::json::array(), messages = nlohmann::json::array();
    for (const auto& [key, a] : auxOf) aux.push_back({key.first, key.second, a.at(0), a.at(1), a.at(2), a.at(3)});
    std::set<int32_t> live = savedLive_;
    std::map<int32_t, nlohmann::json> machinesOf = savedMachines_;
    for (const auto& o : objects_) {
        live.insert(o.uid);
        nlohmann::json fibers = nlohmann::json::array();
        for (const auto& f : o.fibers)
            if (f->active()) fibers.push_back(f->save());
        const bool running = o.machine && o.machine->active();
        // What its constructor set up that a resumed object does not build again: joint ranges, Lara tracking, spline
        // ranges (natives multibody 1 / 79, joint 17, limit 3; triggervolumebase Add; spline AddRange).
        nlohmann::json setup = nlohmann::json::object();
        if (o.joint) {
            nlohmann::json ranges = nlohmann::json::array();
            for (const auto& r : o.joint->ranges) {
                ranges.push_back({r.lo, r.hi, r.id, r.inside});
                if (r.axis != 1 || r.joint != 0) ranges.back().push_back(r.axis), ranges.back().push_back(r.joint);
            }
            setup["joint"] = {o.joint->prismatic, std::move(ranges), o.joint->speed};
        }
        if (o.tracksLara) setup["tracksLara"] = true;
        if (!o.added.empty()) setup["added"] = o.added;
        if (o.spline && !o.spline->ranges.empty()) setup["splineRanges"] = o.spline->ranges;
        if (running || !fibers.empty() || o.mainPending || !setup.empty())
            machinesOf[o.uid] = {running ? o.machine->save() : nlohmann::json(nullptr), std::move(fibers), o.mainPending, std::move(setup)};
    }
    nlohmann::json machines = nlohmann::json::object();
    for (auto& [uid, m] : machinesOf) machines[std::to_string(uid)] = std::move(m);
    for (const auto& [uid, m] : threads_)
        if (m->active()) threads.push_back({uid, m->save()});
    for (const auto& [uid, m] : savedThreads_) threads.push_back({uid, m});
    for (const auto& [key, c] : clocks_) clocks.push_back({int32_t(uint32_t(key >> 32)), uint32_t(key), c.state, c.elapsed, c.alarm, c.fired});
    for (const auto& m : messages_) {
        messages.push_back({m.channel, m.id, m.payload, m.sender});
        if (m.member) messages.back().push_back(*m.member);
    }
    nlohmann::json sensors = nlohmann::json::array();
    for (const auto& [key, sn] : sensors_)
        sensors.push_back({int32_t(uint32_t(key >> 32)), uint32_t(key), sn.anchor, sn.marker, sn.enabled, sn.inside});
    nlohmann::json playerUnit = nullptr;
    if (playerUnit_) playerUnit = {playerUnit_->first, playerUnit_->second ? nlohmann::json(*playerUnit_->second) : nlohmann::json(nullptr)};
    j["runtime"] = {{"version", 1}, {"aux", std::move(aux)}, {"player", playerScript_ ? playerScript_->uid : 0},
                    {"nextAux", nextAuxiliaryUid_}, {"live", live}, {"machines", std::move(machines)}, {"threads", std::move(threads)},
                    {"clocks", std::move(clocks)}, {"sensors", std::move(sensors)}, {"messages", std::move(messages)}, {"tick", tick_}, {"playerUnit", playerUnit},
                    {"fade", {fade_, fadeTarget_, fadeStep_}}, {"control", playerControl_}, {"uiFlag", uiFlag_},
                    {"unitEffect", unitEffect_}, {"last", {lastPos_.x, lastPos_.y, lastPos_.z, hasLast_}}, {"interactHeld", interactHeld_},
                    {"weather", {weather_.snow, weather_.rain, weather_.lightningMin, weather_.lightningMax}},
                    {"rainRamp", weather_.rainRamp}, {"suppressRainSoak", weather_.suppressRainSoak}, {"overlayUnits", overlayUnits_},
                    {"deferredUnits", deferredUnits_}, {"grappleOff", grappleOff_}, {"born", born_}, {"anchors", anchors_},
                    {"floatProperties", floatProperties_}};
    // Engine posts can arrive after the script tick, e.g. a grapple attachment (instance vt 46).
    // Save the ordered next-tick work along with the attachment and the VM that will receive it.
    for (const auto& c : calls_) j["runtime"]["calls"].push_back({c.uid, c.vt, c.args});
    if (!monsterControl_) j["runtime"]["monsterControl"] = false; // a stream's or reveal's hold on the enemies
    if (spawnFrame_ < 3) j["runtime"]["spawnFrame"] = spawnFrame_;
    if (!away_.empty()) { // instances away from their birth unit; the loaded ones where they are now
        nlohmann::json away = nlohmann::json::array();
        for (const auto& [uid, a] : away_) {
            vec3 at = a.at;
            if (const Object* o = find(uid)) {
                if (const auto home = unitRefs_.find(o->unit); home != unitRefs_.end()) at = o->pos + o->offset - home->second.offset;
                j[std::to_string(uid)]["awayOrigin"] = {o->pos.x, o->pos.y, o->pos.z};
            }
            away.push_back({uid, a.birth, a.unit, at.x, at.y, at.z});
        }
        j["runtime"]["away"] = std::move(away);
    }
    // The object list's order (update and hash order): a load makes the units' own objects first, then born dormant
    // intros, then away instances, which need not be the running world's order (the summoned bike's instance before
    // poachers born later); restore puts them back in this order. Saved again before the first tick after a load (its
    // objects may not be made yet): the loaded order, then the objects it does not name.
    std::vector<int32_t> order = savedOrder_;
    order.reserve(order.size() + objects_.size());
    for (const auto& o : objects_)
        if (savedOrder_.empty() || std::ranges::find(savedOrder_, o.uid) == savedOrder_.end()) order.push_back(o.uid);
    j["runtime"]["order"] = std::move(order);
    return j;
}

void Runtime::restore(const nlohmann::json& j) {
    // Restored generator children are introduced from the saved enemy list. Returning to an
    // earlier slot must remove any child's script for a birth that has yet to happen.
    std::erase_if(objects_, [](const Object& o) { return generatedEnemy(o.uid); });
    gameValues_.fill(0);
    messages_.clear(), mounts_.clear(); // a load replaces a chapter start still being announced
    levelRequest_.reset();
    if (!overlayUnits_.empty()) overlayUnits_.clear(), ++overlayVersion_;
    // A load or New Game cannot consume a checkpoint, movie or deferred action from the game it replaces.
    events_.clear(), movies_.clear(), popups_.clear(), calls_.clear(), placements_.clear(), teleport_.reset();
    clocks_.clear(), sensors_.clear(), grappleOff_.clear(), anchors_.clear(), floatProperties_.clear();
    playerControl_ = monsterControl_ = true, uiFlag_ = false, unitEffect_ = 0;
    fade_ = fadeTarget_ = fadeStep_ = 0;
    playerUnit_.reset();
    for (auto& [key, in] : auxiliary_)
        if (key.second == kGameGlobals) in->fields = in->initial;
    savedAux_.clear(), savedMachines_.clear(), savedLive_.clear(), savedThreads_.clear();
    if (j.is_object() && j.contains("gameValues") && j["gameValues"].is_array())
        for (size_t i = 0; i < gameValues_.size() && i < j["gameValues"].size(); ++i)
            gameValues_[i] = j["gameValues"][i].get<uint8_t>();
    stash_ = j.is_object() ? j : nlohmann::json::object();
    for (const auto& [name, key] : unitScripts_)
        if (const auto a = auxiliary_.find(key); a != auxiliary_.end())
            restoreUnitStickies(*a->second, stash_); // a saved live instance replaces these fields below
    stash_.erase("gameValues");
    globalStickies_ = stash_.value("globalStickies", decltype(globalStickies_){});
    stash_.erase("globalStickies");
    boolProperties_ = stash_.value("boolProperties", decltype(boolProperties_){});
    stash_.erase("boolProperties");
    graphSeed_ = stash_.value("graphSeed", 0u);
    stash_.erase("graphSeed");
    scriptRandom_ = {};
    if (const auto it = stash_.find("scriptRandom"); it != stash_.end()) {
        const auto a = it->at(0).get<uint32_t>(), b = it->at(1).get<uint32_t>();
        if (!a || a > 55 || !b || b > 55 || it->at(2).size() != 55) throw std::runtime_error("invalid script random state");
        scriptRandom_ = {it->at(2).get<decltype(scriptRandom_.values)>(), a, b};
        stash_.erase(it);
    }
    audio_ = {};
    if (const auto a = stash_.find("audio"); a != stash_.end() && a->is_object()) {
        audio_.slots.fill({});
        if (const auto m = a->find("music"); m != a->end() && m->is_array()) {
            for (const auto& e : *m)
                if (const int slot = e.value("slot", -1); slot >= 0 && size_t(slot) < audio_.slots.size())
                    audio_.slots[size_t(slot)] = {e.value("track", std::string()), e.value("playing", true)};
        } else if (const int slot = a->value("slot", 0); slot >= 0 && size_t(slot) < audio_.slots.size()) {
            audio_.slots[size_t(slot)] = {a->value("track", std::string()), true}; // older saves: one playing track
        }
        audio_.reverbUnit = a->value("reverbUnit", std::string());
        if (const auto at = a->value("reverbAt", std::array<uint32_t, 2>{}); !audio_.reverbUnit.empty())
            audio_.reverbAt = {at[0], at[1]};
    }
    stash_.erase("audio");
    const nlohmann::json player = stash_.value("player", nlohmann::json::object());
    stash_.erase("player");
    const nlohmann::json runtime = stash_.value("runtime", nlohmann::json::object());
    stash_.erase("runtime");
    playerHidden_ = player.value("hidden", false);
    if (const uint32_t mask = player.value("hiddenGroups", playerGearGroups_); mask != playerHiddenGroups_)
        playerHiddenGroups_ = mask, ++visibilityVersion_;
    playerObjects_ = player.value("objects", std::set<std::string>{});
    lastBike_ = player.value("lastBike", 0);
    gauntletCharged_ = player.value("gauntletCharged", false);
    playerVariationMask_ = player.value("variationMask", 0u);
    if (playerScript_) {
        playerScript_->fields = playerScript_->initial;
        if (const auto f = player.find("scriptFields"); f != player.end() && f->is_object())
            for (const auto& [key, value] : f->items())
                if (value.is_number_unsigned() || value.is_number_integer())
                    playerScript_->fields[uint32_t(std::stoul(key))] = value.get<uint32_t>();
    }
    // Born dormant intros as saved (older saves: none): their objects follow the others, created after the state below.
    for (const int32_t uid : births_)
        if (const auto d = dormant_.find(uid); d != dormant_.end()) d->second.pending.reset();
    births_.clear();
    if (auto born = runtime.value("born", std::vector<int32_t>{}); born != born_) {
        std::erase_if(objects_, [&](const Object& o) { return dormant_.contains(o.uid); });
        born_ = std::move(born), ++visibilityVersion_;
    }
    // Instances away from their birth unit as saved: the ones living in a loaded unit are made after the runtime
    // block (resumed there), the others wait for their unit.
    {
        std::map<int32_t, Away> away;
        if (const auto a = runtime.find("away"); a != runtime.end() && a->is_array())
            for (const auto& e : *a)
                if (e.is_array() && e.size() == 6 && e[0].is_number_integer() && e[1].is_string() && e[2].is_string() && e[3].is_number() &&
                    e[4].is_number() && e[5].is_number())
                    away[e[0].get<int32_t>()] = {e[1].get<std::string>(), e[2].get<std::string>(), vec3(e[3].get<float>(), e[4].get<float>(), e[5].get<float>())};
        // objects that were away in the world being replaced and are not in the save: back at their birth
        std::vector<int32_t> home;
        for (const auto& [uid, a] : away_)
            if (!away.contains(uid)) home.push_back(uid);
        const size_t before = objects_.size();
        std::erase_if(objects_, [&](const Object& o) {
            if (const auto a = away.find(o.uid); a != away.end()) return true; // made again below, where the save has it
            return std::ranges::find(home, o.uid) != home.end();
        });
        if (objects_.size() != before) ++visibilityVersion_;
        away_ = std::move(away);
        for (const int32_t uid : home) // their birth unit's intro again (its saved state follows in the loop below)
            for (const auto& [name, u] : unitRefs_) {
                if (find(uid)) break;
                if (!u.drm) continue;
                const auto unit = formats::parseUnit(*u.drm);
                const auto in = std::ranges::find_if(unit.intros, [&](const formats::Intro& i) { return i.uniqueId == uid; });
                if (in == unit.intros.end()) continue;
                std::shared_ptr<vm::Program> program;
                for (const auto& o : objects_)
                    if (o.unit == name && o.script && o.script->program && o.script->program->unit == name) {
                        program = o.script->program;
                        break;
                    }
                if (!program) continue;
                const auto key = std::to_string(uid); // addObject takes the stashed state: the loop below applies it
                const nlohmann::json kept = stash_.contains(key) ? stash_[key] : nlohmann::json(nullptr);
                introduce(u, program, *in, false);
                if (!kept.is_null()) stash_[key] = kept;
            }
    }
    for (auto& o : objects_) {
        const auto key = std::to_string(o.uid);
        const auto wasHidden = o.hidden;
        const auto groups = o.hiddenGroups;
        applyState(o, stash_.contains(key) ? &stash_[key] : nullptr);
        if (o.script) bindBoolProperties(*o.script);
        if (wasHidden != o.hidden || groups != o.hiddenGroups) ++visibilityVersion_;
        stash_.erase(key);
    }
    introduceBorn(false); // resumed below (live)
    threads_.clear();
    hasLast_ = false; // older saves: no plane crossings across the jump
    spawnFrame_ = 3;
    if (runtime.value("version", 0) == 1) {
        try {
            restoreRuntime(runtime);
        } catch (const std::exception& e) { // a bad block: threads start afresh, as for older saves
            savedAux_.clear(), savedMachines_.clear(), savedLive_.clear(), savedThreads_.clear();
            threads_.clear(), clocks_.clear(), sensors_.clear(), messages_.clear(), calls_.clear();
            for (auto& o : objects_) o.machine.reset(), o.fibers.clear();
            std::fprintf(stderr, "script: saved runtime state not restored: %s\n", e.what());
        }
    }
    for (const auto& [uid, a] : std::map<int32_t, Away>(away_))
        if (!find(uid)) materialize(uid, a);
    savedOrder_ = runtime.value("order", std::vector<int32_t>{});
    applySavedOrder(); // and again after the next setUnits, which makes the loaded units' objects
}

void Runtime::applySavedOrder() {
    if (savedOrder_.empty()) return;
    std::unordered_map<int32_t, size_t> rank; // objects the save does not name keep their order, last
    for (size_t i = 0; i < savedOrder_.size(); ++i) rank.try_emplace(savedOrder_[i], i);
    const auto at = [&](const Object& o) {
        const auto it = rank.find(o.uid);
        return it == rank.end() ? savedOrder_.size() : it->second;
    };
    if (!std::ranges::is_sorted(objects_, {}, at)) std::ranges::stable_sort(objects_, {}, at), ++visibilityVersion_;
}

void Runtime::restoreRuntime(const nlohmann::json& r) {
    // Validate first: what waits for later units is read without checks.
    const auto machineShape = [](const nlohmann::json& m) {
        if (!m.is_null()) (void)m.at("frames").get<std::vector<nlohmann::json>>(), (void)m.at("steps").get<size_t>(), (void)m.at("wait").get<float>();
    };
    for (const auto& a : r.at("aux")) {
        (void)a.at(0).get<std::string>(), (void)a.at(1).get<uint32_t>(), (void)a.at(2).get<int32_t>();
        (void)a.at(3).get<std::map<uint32_t, uint32_t>>(), (void)a.at(4).get<std::map<uint32_t, std::string>>();
        (void)a.at(5).get<std::map<uint64_t, uint32_t>>();
    }
    for (const auto& [key, m] : r.at("machines").items()) {
        (void)std::stoi(key), machineShape(m.at(0)), (void)m.at(2).get<bool>();
        if (!m.at(3).is_object()) throw std::runtime_error("object setup of " + key);
        for (const auto& f : m.at(1)) machineShape(f);
    }
    for (const auto& t : r.at("threads")) (void)t.at(0).get<int32_t>(), machineShape(t.at(1));
    // Unit / global script instances and Lara's take their saved uids, the ones not in the save go below them all.
    int32_t lowest = std::min(r.at("nextAux").get<int32_t>(), r.at("player").get<int32_t>() - 1);
    const bool legacyGlobals = !globalStickies_.contains(kReachedLevel);
    for (const auto& a : r.at("aux")) {
        // Older saves carried independent copies. Only the furthest chapter reached is unambiguous.
        if (legacyGlobals && a.at(1) == kGameGlobals) {
            const auto fields = a.at(3).get<std::map<uint32_t, uint32_t>>();
            if (const auto it = fields.find(kReachedLevel); it != fields.end() && it->second > 0 && it->second <= 8)
                globalStickies_[kReachedLevel] = std::max(globalStickies_[kReachedLevel], it->second);
        }
        savedAux_[{a.at(0).get<std::string>(), a.at(1).get<uint32_t>()}] = {a.at(2), a.at(3), a.at(4), a.at(5)};
        lowest = std::min(lowest, a.at(2).get<int32_t>() - 1);
    }
    savedLive_ = r.at("live").get<std::set<int32_t>>();
    for (const auto& [key, m] : r.at("machines").items()) savedMachines_[std::stoi(key)] = m;
    for (const auto& t : r.at("threads")) savedThreads_.emplace_back(t.at(0).get<int32_t>(), t.at(1));
    for (const auto& [name, key] : unitScripts_) discardUnitProxies(*key.first, key.second);
    if (playerScript_ && r.at("player").get<int32_t>() < 0) playerScript_->uid = r.at("player");
    for (auto& [key, in] : auxiliary_) { // alive already (a load into a running World)
        const auto a = savedAux_.find({key.first->unit, key.second});
        if (a == savedAux_.end()) {
            in->uid = lowest--;
            continue;
        }
        in->uid = a->second.at(0);
        in->fields = a->second.at(1).get<std::map<uint32_t, uint32_t>>();
        in->strings = a->second.at(2).get<std::map<uint32_t, std::string>>();
        in->properties = a->second.at(3).get<std::map<uint64_t, uint32_t>>();
        bindBoolProperties(*in);
        savedAux_.erase(a);
    }
    for (const auto& [key, in] : auxiliary_)
        if (key.second == kGameGlobals)
            for (const auto& [off, value] : globalStickies_) in->fields[off] = value;
    nextAuxiliaryUid_ = lowest;
    for (auto& o : objects_) resume(o);
    attachSavedThreads();
    clocks_.clear();
    for (const auto& c : r.at("clocks"))
        clocks_[uint64_t(uint32_t(c.at(0).get<int32_t>())) << 32 | c.at(1).get<uint32_t>()] =
            Clock{c.at(2).get<int>(), c.at(3).get<float>(), c.at(4).get<float>(), c.at(5).get<bool>()};
    sensors_.clear();
    if (const auto sn = r.find("sensors"); sn != r.end())
        for (const auto& c : *sn)
            sensors_[uint64_t(uint32_t(c.at(0).get<int32_t>())) << 32 | c.at(1).get<uint32_t>()] =
                Sensor{c.at(2).get<int32_t>(), c.at(3).get<int32_t>(), c.at(4).get<bool>(), c.at(5).get<bool>()};
    if (const auto q = r.find("calls"); q != r.end())
        for (const auto& c : *q)
            calls_.push_back({c.at(0).get<int32_t>(), c.at(1).get<int16_t>(), c.at(2).get<std::vector<uint32_t>>()});
    for (const auto& m : r.at("messages")) {
        messages_.push_back({m.at(0).get<uint32_t>(), m.at(1).get<uint32_t>(), m.at(2).get<std::string>(), m.at(3).get<int32_t>()});
        if (m.size() > 4) messages_.back().member = m.at(4).get<uint32_t>();
    }
    tick_ = r.at("tick");
    spawnFrame_ = r.value("spawnFrame", uint8_t(3));
    if (const auto& p = r.at("playerUnit"); p.is_array())
        playerUnit_ = {p.at(0).get<uint32_t>(), p.at(1).is_null() ? std::nullopt : std::optional<uint32_t>(p.at(1).get<uint32_t>())};
    else
        playerUnit_.reset();
    fade_ = r.at("fade").at(0), fadeTarget_ = r.at("fade").at(1), fadeStep_ = r.at("fade").at(2);
    playerControl_ = r.at("control"), uiFlag_ = r.at("uiFlag"), unitEffect_ = r.at("unitEffect");
    monsterControl_ = r.value("monsterControl", true);
    const auto& last = r.at("last");
    lastPos_ = vec3(last.at(0).get<float>(), last.at(1).get<float>(), last.at(2).get<float>()), hasLast_ = last.at(3);
    interactHeld_ = r.at("interactHeld");
    weather_ = {};
    if (const auto it = r.find("weather"); it != r.end()) // saves from before 0.30 have none
        weather_ = {it->at(0).get<int32_t>(), it->at(1).get<int32_t>(), it->at(2).get<int32_t>(), it->at(3).get<int32_t>()};
    weather_.rainRamp = std::clamp(r.value("rainRamp", 0), 0, 4096);
    weather_.suppressRainSoak = r.value("suppressRainSoak", false);
    overlayUnits_ = r.value("overlayUnits", std::set<std::string>{});
    if (!overlayUnits_.empty()) ++overlayVersion_;
    deferredUnits_ = r.value("deferredUnits", std::set<std::string>{});
    grappleOff_ = r.value("grappleOff", std::set<int32_t>{}); // older saves have none
    anchors_ = r.value("anchors", std::map<int32_t, std::pair<int32_t, int32_t>>{});
    floatProperties_ = r.value("floatProperties", std::map<std::pair<int32_t, uint32_t>, uint32_t>{}); // older saves: none
}

} // namespace ou::script
