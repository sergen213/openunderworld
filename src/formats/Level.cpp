// Unit (level) DRM structures: intros, stream groups, IMF placements; object model lists.
// Evidence and offsets: docs/formats/LEVELS.md.
#include "formats/Formats.hpp"

#include "anim/Anim.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <utility>

namespace ou::formats {
namespace {

using cdc::FormatError;

// One section's bytes plus its relocated pointers.
struct View {
    const cdc::Drm& drm;
    uint32_t index;
    std::unordered_map<uint32_t, cdc::Pointer> ptrs;
    View(const cdc::Drm& d, uint32_t i) : drm(d), index(i), ptrs(cdc::sectionPointers(d, i)) {}

    template <class T>
    T at(size_t off) const {
        const auto d = drm.sections[index].data;
        if (off > d.size() || d.size() - off < sizeof(T))
            throw FormatError("section " + std::to_string(index) + ": read past end at " + std::to_string(off));
        T v;
        std::memcpy(&v, d.data() + off, sizeof v);
        return v;
    }
    cdc::Pointer ptr(uint32_t off, const char* what) const {
        const auto it = ptrs.find(off);
        if (it == ptrs.end()) throw FormatError(std::string("no relocated pointer for ") + what);
        return it->second;
    }
    std::string str(const cdc::Pointer& p) const {
        const auto d = drm.sections.at(p.section).data;
        if (p.offset >= d.size()) throw FormatError("string pointer out of section");
        const auto* s = reinterpret_cast<const char*>(d.data() + p.offset);
        return {s, strnlen(s, d.size() - p.offset)};
    }
};

// Type-3/type-5 resource relocation for patch offset `off`: section type of the referenced resource (last entry wins),
// or ~0u. The id itself stays in the data at the patch offset (as in materialTextures()). A linear scan: building a
// map per lookup was a third of a level load.
uint32_t resourceRef(const cdc::Section& s, uint32_t off) {
    const auto r = s.relocations;
    uint32_t type = ~0u;
    if (r.size() < 20) return type;
    uint32_t c[5];
    std::memcpy(c, r.data(), sizeof c);
    const size_t t3 = 20 + 8 * size_t(c[0]) + 8 * size_t(c[1]), t5 = t3 + 4 * (size_t(c[2]) + c[3]);
    for (const auto& [p0, n] : {std::pair{t3, c[2]}, std::pair{t5, c[4]}})
        for (uint32_t k = 0; k < n; ++k) {
            if (p0 + 4 * (k + 1ull) > r.size()) throw FormatError("resource relocation table truncated");
            uint32_t v;
            std::memcpy(&v, r.data() + p0 + 4 * size_t(k), 4);
            if ((v & 0x1FFFFFF) * 4 == off) type = v >> 25;
        }
    return type;
}

const cdc::Section* findSection(const cdc::Drm& d, cdc::SectionType t, uint32_t id, uint32_t* index = nullptr) {
    for (uint32_t i = 0; i < d.sections.size(); ++i)
        if (d.sections[i].type == t && d.sections[i].id == id) {
            if (index) *index = i;
            return &d.sections[i];
        }
    return nullptr;
}

// u32 resource id at `off` of `s` if a relocation marks it as a reference to section type `t`.
uint32_t resourceId(const cdc::Section& s, uint32_t off, cdc::SectionType t) {
    if (resourceRef(s, off) != uint32_t(t) || off + 4 > s.data.size()) return 0;
    uint32_t id;
    std::memcpy(&id, s.data.data() + off, 4);
    return id;
}

std::shared_ptr<const MultiSpline> parseMultiSpline(const cdc::Drm& d, cdc::Pointer p) {
    const View v(d, p.section);
    auto out = std::make_shared<MultiSpline>();
    const View level(d, 0);
    for (int c = 0; c < 3; ++c) out->origin[c] = level.at<float>(0x80 + 4 * c);
    for (const auto& [off, rotation] : {std::pair{0x40u, false}, std::pair{0x44u, true}}) {
        const auto it = v.ptrs.find(p.offset + off);
        if (it == v.ptrs.end()) continue;
        const View t(d, it->second.section);
        const uint32_t base = it->second.offset;
        SplineTrack track;
        const uint16_t count = t.at<uint16_t>(base);
        track.flags = t.at<uint8_t>(base + 3);
        track.end = t.at<float>(base + 4);
        const size_t stride = rotation ? 8 : 16;
        if (!count) throw FormatError("spline track without keys");
        track.keys.resize(stride * count);
        for (size_t k = 0; k < track.keys.size(); ++k) track.keys[k] = t.at<float>(base + 0x10 + 4 * k);
        (rotation ? out->rotation : out->position) = std::move(track);
    }
    return out;
}

} // namespace

// Cursor 0x47D320 Spline_FindSegmentRotation / 0x47D3B0 Spline_FindSegmentPosition (segment = first key whose end time t1 >= t) and evaluation 0x47CD40 Spline_EvalPosition / 0x47D180 Spline_EvalRotation.
std::array<float, 4> evalSpline(const SplineTrack& track, float t, bool rotation) {
    const size_t stride = rotation ? 8 : 16, count = track.keys.size() / stride;
    t = std::clamp(t, 0.0f, track.end);
    size_t i = 0;
    while (i + 1 < count && t > track.keys[stride * i + (rotation ? 5 : 13)]) ++i;
    const float* k = &track.keys[stride * i];
    std::array<float, 4> out{k[0], k[1], k[2], k[3]};
    if (i + 1 >= count) return out;
    const float* n = k + stride;
    const float u = (t - k[rotation ? 4 : 12]) * k[rotation ? 7 : 15];
    if (u == 0) return out;
    if (u == 1) return {n[0], n[1], n[2], n[3]};
    if (rotation) { // slerp (0x49D860 Quat_Slerp), shortest arc
        float dot = k[0] * n[0] + k[1] * n[1] + k[2] * n[2] + k[3] * n[3];
        const float sign = dot < 0 ? -1.0f : 1.0f;
        dot *= sign;
        float a = 1 - u, b = u * sign;
        if (dot < 0.9995f) {
            const float th = std::acos(dot), s = std::sin(th);
            a = std::sin((1 - u) * th) / s, b = std::sin(u * th) / s * sign;
        }
        float len = 0;
        for (int c = 0; c < 4; ++c) out[c] = a * k[c] + b * n[c], len += out[c] * out[c];
        for (auto& c : out) c /= std::sqrt(len);
        return out;
    }
    const float u2 = u * u, u3 = u2 * u;
    if (track.flags & 8) { // Bezier: key, its control [8..11], the next key's control [4..7], next key
        const float v = 1 - u;
        for (int c = 0; c < 4; ++c) out[c] = v * v * v * k[c] + 3 * u * v * v * k[8 + c] + 3 * v * u2 * n[4 + c] + u3 * n[c];
    } else { // Hermite: out-tangent [4..7], the next key's in-tangent [8..11]
        for (int c = 0; c < 4; ++c)
            out[c] = (2 * u3 - 3 * u2 + 1) * k[c] + (u3 - 2 * u2 + u) * k[4 + c] + (3 * u2 - 2 * u3) * n[c] + (u3 - u2) * n[8 + c];
    }
    return out;
}

int32_t Unit::RainMap::height(float x, float y) const { // tru.exe 0x5C30E0 Unit_GetRainMapHeight in its frame (unit frame - origin)
    const uint32_t ux = uint32_t(int32_t(x - origin.x) + 0x40000), uy = uint32_t(int32_t(y - origin.y) + 0x40000);
    if (ux >= 0x80000 || uy >= 0x80000) return kNone;
    const int32_t c = cells[(uy >> 15) * 16 + (ux >> 15)];
    if (c < 0 || size_t(c) >= tables.size()) return kNone;
    const uint32_t sx = (ux >> 8) & 127, sy = (uy >> 8) & 127;
    const int32_t leaf = tables[size_t(c)][(sy >> 3) * 16 + (sx >> 3)];
    const int32_t h = leaf < 0 ? kNone : leaves[size_t(leaf)][(sy & 7) * 8 + (sx & 7)];
    return h == kNone ? h : h + int32_t(origin.z);
}

Unit parseUnit(const cdc::Drm& d) {
    if (d.sections.empty() || d.sections[0].type != cdc::SectionType::General)
        throw FormatError("unit DRM: section 0 is not a general (level) section");
    const View level(d, 0);
    Unit u;

    // Level+0x74 unitData -> unit data; two intro arrays {u32 count @+0x0C numIntros, Intro* @+0x10 introList} and
    // {count @+0x1C numIntros2, Intro* @+0x20 introList2}, 0x90 bytes each (searched by 0x5B3860 Level_FindIntroByUniqueId).
    const auto up = level.ptr(0x74, "Level.unitData");
    const View ud(d, up.section);
    // Enemy intro data (LEVELS.md "Enemy intro data"): its +0x34 plannerRecord planner record is named by pointer; the records
    // array is unit data +0x11C plannerRecords (0x60 bytes each).
    std::optional<cdc::Pointer> records;
    if (const auto it = ud.ptrs.find(up.offset + 0x11C); it != ud.ptrs.end()) records = it->second;
    std::map<uint32_t, View> views; // intro data sections (most intros share one)
    const auto view = [&](uint32_t s) -> const View& { return views.try_emplace(s, d, s).first->second; };
    const auto patrol = [&](Intro& in) {
        auto data = *in.data;
        const auto& intro = view(data.section);
        if (intro.at<uint32_t>(data.offset) == 0x400) {
            // The generator passes the selected object's intro data into the birth (0x781237,
            // 0x780AAF..0x780ABB). All PC campaign spawn tables contain one 0x1C-byte entry.
            const auto table = intro.ptrs.find(data.offset + 0x64);
            if (table == intro.ptrs.end()) return;
            const auto& entries = view(table->second.section);
            if (entries.at<uint32_t>(table->second.offset) != 1) return;
            const auto child = entries.ptrs.find(table->second.offset + 0x1C);
            if (child == entries.ptrs.end()) return;
            data = child->second;
        }
        const View& dv = view(data.section);
        const uint32_t o = data.offset;
        if (dv.at<uint32_t>(o) != 13) return; // 13: enemy (0x63C7A0 Enemy_IntroBirth)
        const auto rec = dv.ptrs.find(o + 0x34);
        if (rec == dv.ptrs.end() || !records || rec->second.section != records->section || rec->second.offset < records->offset ||
            (rec->second.offset - records->offset) % 0x60)
            return;
        in.patrolRecord = int32_t((rec->second.offset - records->offset) / 0x60);
        in.patrolMode = dv.at<uint32_t>(o + 0x88);
        const auto path = [&](cdc::Pointer p) { // 0x62F520 EnemyPatrolPath_BuildFromPath: {?, ?, byte speed, ?, u32 count, -> u32 nodes}, at most 16
            const View& pv = view(p.section);
            Intro::PatrolPath r;
            r.pointMode = pv.at<uint8_t>(p.offset + 2);
            const auto list = pv.ptrs.find(p.offset + 8);
            if (list == pv.ptrs.end()) return r;
            const View& lv = view(list->second.section);
            for (uint32_t k = 0, n = std::min(pv.at<uint32_t>(p.offset + 4), 16u); k < n; ++k)
                r.nodes.push_back(lv.at<uint32_t>(list->second.offset + 4 * k));
            return r;
        };
        if (const auto p = dv.ptrs.find(o + 0x38); p != dv.ptrs.end()) {
            in.patrolPaths.push_back(path(p->second));
        } else if (dv.at<uint32_t>(o + 0x6C) & 0x80000000u) { // 0x62F2C0 EnemyPatrolPath_BuildFromRecordNodes: the record's nodes in order, at most 16
            const View& rv = view(records->section);
            auto& r = in.patrolPaths.emplace_back();
            for (uint32_t k = 0, n = std::min(rv.at<uint32_t>(rec->second.offset + 0x4C), 16u); k < n; ++k) r.nodes.push_back(k);
        } else {
            in.patrolPaths.emplace_back();
        }
        for (uint32_t k = 1, n = dv.at<uint8_t>(o + 0x3C); k <= n; ++k)
            if (const auto p = dv.ptrs.find(o + 0x3C + 4 * k); p != dv.ptrs.end()) in.patrolPaths.push_back(path(p->second));
            else in.patrolPaths.emplace_back();
    };
    for (const auto& [countOff, listOff] : {std::pair{0x0Cu, 0x10u}, std::pair{0x1Cu, 0x20u}}) {
        const auto n = ud.at<uint32_t>(up.offset + countOff);
        if (n == 0) continue;
        const auto lp = ud.ptr(up.offset + listOff, "unit intro list");
        const View il(d, lp.section);
        for (uint32_t k = 0; k < n; ++k) {
            const size_t b = lp.offset + 0x90 * size_t(k);
            Intro in{};
            for (int i = 0; i < 3; ++i) {
                in.rotation[i] = il.at<float>(b + 4 * i);
                in.position[i] = il.at<float>(b + 0x10 + 4 * i);
                in.scale[i] = il.at<float>(b + 0x40 + 4 * i);
            }
            in.objectId = il.at<uint16_t>(b + 0x50);
            in.uniqueId = il.at<int32_t>(b + 0x58);
            in.marker = il.at<uint16_t>(b + 0x52);
            in.animation = il.at<int16_t>(b + 0x60);
            for (int i = 0; i < 4; ++i) in.flags[i] = il.at<uint8_t>(b + 0x70 + i);
            if (const auto it = il.ptrs.find(uint32_t(b + 0x78)); it != il.ptrs.end()) in.data = it->second;
            in.scriptId = il.at<uint32_t>(b + 0x7C);
            if (const auto it = il.ptrs.find(uint32_t(b + 0x68)); it != il.ptrs.end()) {
                in.spline = parseMultiSpline(d, it->second);
                in.splineFlags = il.at<uint16_t>(b + 0x62);
                in.splineMode = il.at<uint32_t>(b + 0x64);
                in.splineFrom = il.at<int16_t>(b + 0x6C);
                in.splineTo = il.at<int16_t>(b + 0x6E);
            }
            if (in.data) patrol(in);
            if (in.data && view(in.data->section).at<uint32_t>(in.data->offset) == 18) { // monitor / mirror (Intro::Monitor)
                const View& dv = view(in.data->section);
                const uint32_t p = in.data->offset + 4;
                auto& mon = in.monitor.emplace();
                mon.mirrorMode = ud.at<uint32_t>(up.offset + 0x130) == 0;
                mon.useAuthoredMirrorCamera = dv.at<uint8_t>(p + 0x2C) != 0;
                mon.mirrorRigIntro = dv.at<uint16_t>(p + 0x2E);
                mon.mirrorSurfaceIntro = dv.at<uint16_t>(p + 0x30);
                mon.cameraRecord = dv.at<int16_t>(p + 0x34);
                mon.maxOpacity = dv.at<float>(p + 0x3C);
                mon.fadeNearDistance = dv.at<float>(p + 0x40);
                mon.fadeFarDistance = dv.at<float>(p + 0x44);
                mon.fieldOfViewDegrees = dv.at<float>(p + 0x48);
            }
            u.intros.push_back(in);
        }
    }

    if (const uint32_t n = ud.at<uint32_t>(up.offset + 0x130); n) // camera records (Unit::cameraRecords)
        if (const auto it = ud.ptrs.find(up.offset + 0x134); it != ud.ptrs.end()) {
            const View& cv = view(it->second.section);
            for (uint32_t k = 0; k < n; ++k) {
                auto& rec = u.cameraRecords.emplace_back();
                for (uint32_t j = 0; j < 16; ++j) rec[j] = cv.at<float>(it->second.offset + 0x60 * k + 4 * j);
            }
        }

    // Planner nodes (0x5C8EA0 Unit_GetPlannerNodePoint / 0x669D00 Planner_BuildNodeCoverFlags): +0x118 plannerRecordCount count, +0x11C plannerRecords -> 0x60-byte records {matrix, +0x4C nodeCount node count,
    // +0x50 -> 0x60-byte nodes {matrix, +0x40 pointMode u8 mode, +0x44 angle, +0x48 depth, +0x4C height, +0x50 flags}}
    // (PlannerNode). Scripts name one as a noderef {record, node} (enemybase 27 GuardNode).
    const auto matrix = [](const View& v, size_t b) {
        glm::mat4 m;
        for (int i = 0; i < 16; ++i) m[i / 4][i % 4] = v.at<float>(b + 4 * i);
        return m;
    };
    if (const auto n = ud.at<uint32_t>(up.offset + 0x118); n && ud.ptrs.count(up.offset + 0x11C)) {
        const auto rp = ud.ptr(up.offset + 0x11C, "unit planner records");
        const View rv(d, rp.section);
        for (uint32_t r = 0; r < n; ++r) {
            const size_t b = rp.offset + 0x60 * size_t(r);
            const glm::mat4 rm = matrix(rv, b);
            auto& nodes = u.plannerNodes.emplace_back();
            const auto np = rv.ptrs.find(uint32_t(b + 0x50));
            if (np == rv.ptrs.end()) continue;
            const View nv(d, np->second.section);
            for (uint32_t k = 0, nk = rv.at<uint32_t>(b + 0x4C); k < nk; ++k) {
                const size_t q = np->second.offset + 0x60 * size_t(k);
                nodes.push_back({rm * matrix(nv, q), std::min(std::abs(nv.at<float>(q + 0x44)), 85.0f), std::abs(nv.at<float>(q + 0x48)),
                                 std::abs(nv.at<float>(q + 0x4C)), nv.at<int8_t>(q + 0x40), nv.at<uint32_t>(q + 0x50)});
            }
        }
    }

    // 0x48C3F0 registers each 0x60-byte obstacle. Flag 2 enables it at load.
    // 0x48C220 constructs the local box from minus and plus these half extents.
    if (const auto n = ud.at<uint32_t>(up.offset + 0x140); n && ud.ptrs.count(up.offset + 0x144)) {
        const auto p = ud.ptr(up.offset + 0x144, "planner obstacles");
        const View v(d, p.section);
        for (uint32_t i = 0; i < n; ++i) {
            const size_t b = p.offset + 0x60 * size_t(i);
            const glm::vec3 half(v.at<float>(b + 0x40), v.at<float>(b + 0x44), v.at<float>(b + 0x48));
            u.navObstacles.push_back({matrix(v, b), half, (v.at<uint8_t>(b + 0x50) & 2) != 0});
        }
    }

    // Nav graphs (NavGraph; tru.exe NavPower AddResource 0x41C8C0 bfx_NavGraph_AddResource / AddNavGraph 0x41C7D0 bfx_AddNavGraph): Level +0x60 -> the
    // section holding the resource at +0x1C after a {-1, 0, 1, size, ...} header; other units point it elsewhere.
    if (const auto np = level.ptrs.find(0x60); np != level.ptrs.end() && np->second.offset == 0 &&
                                               d.sections[np->second.section].data.size() >= 0x28 &&
                                               View(d, np->second.section).at<uint32_t>(0) == 0xFFFFFFFFu) {
        const View nv(d, np->second.section);
        const size_t res = 0x1C;
        if (nv.at<uint8_t>(res) != 0 || nv.at<uint32_t>(res + 4) != 8) throw FormatError("nav graph: not a little-endian version 8 resource");
        size_t g = res + 0xC;
        for (uint32_t i = 0, count = nv.at<uint32_t>(res + 8); i < count; ++i) {
            auto& graph = u.navGraphs.emplace_back();
            graph.layer = nv.at<uint32_t>(g + 4);
            graph.radius = nv.at<float>(g + 0x14), graph.height = nv.at<float>(g + 0x1C);
            const size_t end = g + 0x138 + nv.at<uint32_t>(g + 8);
            std::map<uint32_t, int32_t> index; // graph offset -> area
            std::vector<std::vector<uint32_t>> links;
            for (size_t a = g + 0x138; a < end;) {
                const uint32_t edges = nv.at<uint32_t>(a + 0x30) & 0x7F;
                index[uint32_t(a - g)] = int32_t(graph.areas.size());
                auto& area = graph.areas.emplace_back();
                const auto v3 = [&](size_t o) { return glm::vec3(nv.at<float>(o), nv.at<float>(o + 4), nv.at<float>(o + 8)); };
                area.centre = v3(a), area.normal = v3(a + 0xC);
                auto& l = links.emplace_back();
                for (uint32_t e = 0; e < edges; ++e) {
                    const size_t q = a + 0x38 + 0x14 * e;
                    area.verts.push_back(v3(q));
                    l.push_back(nv.at<uint32_t>(q + 0xC));
                }
                a += 0x38 + 0x14 * edges;
            }
            for (size_t a = 0; a < links.size(); ++a)
                for (const uint32_t off : links[a]) {
                    const auto it = off ? index.find(off) : index.end();
                    graph.areas[a].adj.push_back(it == index.end() ? -1 : it->second);
                }
            g += nv.at<uint32_t>(g + 0xC);
        }
    }

    // Nav links (NavLink; tru.exe 0x48BAB0 NavLinks_CreateForUnit -> 0x48B770 NavLink_Create): unit data +0x44 navLinkCount count, +0x48 navLinks -> record pointers. Two
    // points: a link from point 0 when its +0x20 flag is set (bidirectional when point 1's is), else from point 1
    // one way. Four points: a strip from points 0-1 (either flag) to 2-3, bidirectional when 2 or 3 is flagged.
    if (const auto n = ud.at<uint32_t>(up.offset + 0x44); n && ud.ptrs.count(up.offset + 0x48)) {
        const auto lp = ud.ptr(up.offset + 0x48, "unit nav links");
        const View lv(d, lp.section);
        for (uint32_t k = 0; k < n; ++k) {
            const auto rp = lv.ptr(lp.offset + 4 * k, "unit nav link");
            const View rv(d, rp.section);
            const size_t b = rp.offset;
            glm::mat4 m;
            for (int i = 0; i < 16; ++i) m[i / 4][i % 4] = rv.at<float>(b + 4 * i);
            const uint32_t count = rv.at<uint32_t>(b + 0x6C);
            if (count != 2 && count != 4) throw FormatError("nav link: " + std::to_string(count) + " points");
            NavLink l;
            std::array<glm::vec3, 4> p{};
            std::array<bool, 4> start{};
            for (uint32_t i = 0; i < count; ++i) {
                const size_t q = b + 0x70 + 0x24 * i;
                p[i] = glm::vec3(m * glm::vec4(rv.at<float>(q), rv.at<float>(q + 4), rv.at<float>(q + 8), 1));
                start[i] = rv.at<uint8_t>(q + 0x20) != 0;
            }
            l.type = rv.at<uint8_t>(b + 0x40);
            for (int i = 0; i < 16; ++i)
                if (rv.at<uint8_t>(b + 0x41 + size_t(i))) l.usage |= uint16_t(1u << i);
            l.maxSnap = rv.at<float>(b + 0x58), l.mayUse = rv.at<float>(b + 0x5C), l.mustUse = rv.at<float>(b + 0x60);
            l.penalty = rv.at<float>(b + 0x64);
            if (count == 2) {
                l.a = {p[0], p[0]}, l.b = {p[1], p[1]};
                l.fromA = start[0], l.fromB = start[1];
            } else {
                l.strip = true;
                l.a = {p[0], p[1]}, l.b = {p[3], p[2]}; // 0x48B770 NavLink_Create hands bfx {0, 1} -> {2, 3}; 3 faces 0
                l.fromA = start[0] || start[1] || start[2] || start[3];
                l.fromB = (start[0] || start[1]) && (start[2] || start[3]);
            }
            u.navLinks.push_back(l);
        }
    }

    // Camera splines (LEVELS.md "Camera splines"): record +0x30 offset, +0x44 timeMode time mode, +0x48 duration, +0x4C FOV,
    // +0x50 cameraKeyCount count / +0x54 cameraKeys -> 0xC0-byte camera keys, +0x58 targetTrack -> target track, +0x5C hasTarget has target, +0x5D targetFitted target fits.
    // Camera key: +0x00 position, +0x10 rotation quaternion, +0x20 tangent, +0x30 time, +0x34 ease_34 u16[64] ease, +0xB4 eventCount event
    // count, +0xB8 events_B8 -> 8-byte {type, arg}. Target track: +0x44 mode, +0x48 duration, +0x4C keyCount count / +0x50 keys -> 0xB0-byte
    // keys {+0x00 position, +0x10 tangent, +0x20 time, +0x24 ease, +0xA4 followLara follow Lara, +0xA8 eventCount count, +0xAC events -> 12-byte
    // {type, arg, arg2}}. Time modes map to the player's (0x60AC00 CameraSpline_SetupCameraTrack: 0 -> 1, 2 -> 2, 3 -> 3; 0x60ADA0 CameraSpline_SetupTargetTrack: 0 -> 2,
    // 1 -> 1, 2 -> 3).
    if (const auto n = ud.at<uint32_t>(up.offset + 0x68); n && ud.ptrs.count(up.offset + 0x6C)) {
        const auto lp = ud.ptr(up.offset + 0x6C, "unit camera splines");
        const View cl(d, lp.section);
        auto events = [&](const View& kv, uint32_t countOff, uint32_t listOff, uint32_t stride) {
            std::vector<CameraSplineEvent> out;
            const auto it = kv.ptrs.find(listOff);
            if (it == kv.ptrs.end()) return out;
            const View ev(d, it->second.section);
            for (uint32_t e = 0, ne = kv.at<uint32_t>(countOff); e < ne; ++e) {
                const uint32_t b = it->second.offset + stride * e;
                CameraSplineEvent x;
                x.type = ev.at<int32_t>(b);
                x.arg = ev.at<uint32_t>(b + 4);
                x.value = ev.at<float>(b + 4);
                if (stride == 12) x.value2 = ev.at<float>(b + 8);
                out.push_back(x);
            }
            return out;
        };
        for (uint32_t k = 0; k < n; ++k) {
            const uint32_t r = lp.offset + 0x60 * k;
            CameraSpline s;
            for (int c = 0; c < 3; ++c) s.offset[c] = cl.at<float>(r + 0x30 + 4 * c);
            const uint32_t mode = cl.at<uint32_t>(r + 0x44);
            s.camera.mode = mode == 2 ? 2 : mode == 3 ? 3 : 1;
            s.camera.duration = cl.at<float>(r + 0x48);
            s.fovDeg = cl.at<float>(r + 0x4C);
            if (const auto it = cl.ptrs.find(r + 0x54); it != cl.ptrs.end()) {
                const View kv(d, it->second.section);
                for (uint32_t i = 0, nk = cl.at<uint32_t>(r + 0x50); i < nk; ++i) {
                    const uint32_t b = it->second.offset + 0xC0 * i;
                    CameraSplineKey key;
                    for (int c = 0; c < 3; ++c) key.pos[c] = kv.at<float>(b + 4 * c), key.tangent[c] = kv.at<float>(b + 0x20 + 4 * c);
                    for (int c = 0; c < 4; ++c) key.rotation[c] = kv.at<float>(b + 0x10 + 4 * c);
                    key.time = kv.at<float>(b + 0x30);
                    for (int c = 0; c < 64; ++c) key.ease[c] = kv.at<uint16_t>(b + 0x34 + 2 * c);
                    key.events = events(kv, b + 0xB4, b + 0xB8, 8);
                    s.camera.keys.push_back(std::move(key));
                }
            }
            const auto tp = cl.ptrs.find(r + 0x58);
            if (cl.at<uint8_t>(r + 0x5C) && tp != cl.ptrs.end()) {
                const View tv(d, tp->second.section);
                const uint32_t t = tp->second.offset;
                CameraSplineTrack track;
                const uint32_t tmode = tv.at<uint32_t>(t + 0x44);
                track.mode = tmode == 0 ? 2 : tmode == 2 ? 3 : 1;
                track.duration = tv.at<float>(t + 0x48);
                if (const auto it = tv.ptrs.find(t + 0x50); it != tv.ptrs.end()) {
                    const View kv(d, it->second.section);
                    for (uint32_t i = 0, nk = tv.at<uint32_t>(t + 0x4C); i < nk; ++i) {
                        const uint32_t b = it->second.offset + 0xB0 * i;
                        CameraSplineKey key;
                        for (int c = 0; c < 3; ++c) key.pos[c] = kv.at<float>(b + 4 * c), key.tangent[c] = kv.at<float>(b + 0x10 + 4 * c);
                        key.time = kv.at<float>(b + 0x20);
                        for (int c = 0; c < 64; ++c) key.ease[c] = kv.at<uint16_t>(b + 0x24 + 2 * c);
                        key.followPlayer = kv.at<uint8_t>(b + 0xA4) != 0;
                        key.events = events(kv, b + 0xA8, b + 0xAC, 12);
                        track.keys.push_back(std::move(key));
                    }
                }
                if (!track.keys.empty()) s.target = std::move(track);
                s.targetFitsCamera = cl.at<uint8_t>(r + 0x5D) != 0;
            }
            u.cameraSplines.push_back(std::move(s));
        }
    }

    // Unit data +0x00 numLights, +0x04 lights -> pointers to 0xE0-byte light records {+0x00 matrix rows X, Y, Z = direction,
    // pos; +0x48 lightDtp light DTP; +0x4C intensity (if +0x50 intensityOverride); +0x51..+0x53 colour (if +0x54 colourOverride); +0x58 radius_58 radius (if +0x5C radiusOverride)}.
    // The light DTP is copied to PCLightResource +0x42C (0x50A000 cdc::PCLightResource::CopyData): +0x00 u32 type (0 point, 1 spot, 2 sun),
    // +0x04 radius, +0x08 intensity, +0x0C spotConeInner/+0x10 spotConeOuter spot cone angles, +0x14 spotNearWidth spot near width, +0x18 u8 rgb,
    // +0x1C falloffCurve f32[255] falloff curve, +0x41C flicker flag, +0x420 flicker rate (cycles per second), +0x424 flickerCurve f32[256] flicker curve,
    // +0x824 cookieFlag cookie flag, +0x828 cookieTexture cookie texture, +0x82C cookieScale scale, +0x830 cookieRotation rotation, +0x834 cookieScroll scroll, +0x144C shadows
    // (tru.exe 0x5CEC60 STREAM_PreStreamIn, 0x5C6530 Light_ApplyRecordOverrides, 0x50A3C0 cdc::PCRenderLight::ApplyResourceDefaults, 0x50AFB0 cdc::PCLightResource::Init, 0x50B910 PCRenderLight_BuildRegisters; LEVELS.md "Lights").
    if (const auto n = ud.at<uint32_t>(up.offset); n && ud.ptrs.count(up.offset + 4)) {
        const auto lp = ud.ptr(up.offset + 4, "unit light list");
        const View ll(d, lp.section);
        for (uint32_t k = 0; k < n; ++k) {
            const auto rp = ll.ptrs.find(uint32_t(lp.offset + 4 * k));
            if (rp == ll.ptrs.end()) continue;
            const View rec(d, rp->second.section);
            const uint32_t r = rp->second.offset;
            // +0x48 is a type-7 resource reference (id in the data), resolved within the unit DRM.
            uint32_t dtpIndex = 0;
            const uint32_t dtpId = resourceId(d.sections[rp->second.section], r + 0x48, cdc::SectionType::DtpData);
            if (!dtpId || !findSection(d, cdc::SectionType::DtpData, dtpId, &dtpIndex)) continue;
            const View dtp(d, dtpIndex);
            const uint32_t type = dtp.at<uint32_t>(0);
            const float intensity = rec.at<uint8_t>(r + 0x50) ? rec.at<float>(r + 0x4C) : dtp.at<float>(0x08);
            const bool colourOverride = rec.at<uint8_t>(r + 0x54) != 0;
            float color[3];
            for (int c = 0; c < 3; ++c)
                color[c] = intensity * (colourOverride ? rec.at<uint8_t>(r + 0x51 + c) : dtp.at<uint8_t>(0x18 + c)) / 255.0f;
            auto& e = u.environment;
            // Light mask, one record byte per bit (0x5C6530 Light_ApplyRecordOverrides -> SceneLight vfunc 0x6C; the shadow mask, bytes +0xA9..+0xB7,
            // is built the same way through vfunc 0x74).
            auto recordMask = [](const View& rec, uint32_t r) {
                static constexpr std::pair<uint32_t, uint32_t> kMaskBytes[] = {
                    {0x97, 1}, {0x96, 2}, {0x95, 4}, {0x94, 8}, {0x9C, 0x10}, {0x9D, 0x20}, {0x9E, 0x40}, {0x9F, 0x80}, {0xA0, 0x100}, {0xA1, 0x200},
                    {0xA2, 0x400}, {0xA3, 0x800}, {0x98, 0x1000}, {0x99, 0x2000}, {0x9A, 0x4000}, {0x9B, 0x8000}, {0x8C, 0x1000000}, {0x8D, 0x2000000},
                    {0x8E, 0x80000000u}};
                uint32_t mask = 0;
                for (const auto& [byte, bit] : kMaskBytes)
                    if (rec.at<uint8_t>(r + byte)) mask |= bit;
                return mask;
            };
            if (type == 2) {
                if (e.sun) continue; // first sun wins
                e.sunRecordMask = recordMask(rec, r);
                for (int c = 0; c < 3; ++c) {
                    e.sunDirection[c] = rec.at<float>(r + 0x20 + 4 * c);
                    e.sunColor[c] = color[c];
                    e.sunAxes[0][c] = rec.at<float>(r + 4 * c);
                    e.sunAxes[1][c] = rec.at<float>(r + 0x10 + 4 * c);
                    e.sunOrigin[c] = level.at<float>(0x80 + 4 * c); // tru.exe's frame origin (Assets.hpp)
                }
                e.sun = true;
                if (dtp.at<uint8_t>(0x824))
                    e.sunCookie = resourceId(d.sections[dtpIndex], 0x828, cdc::SectionType::Texture);
                e.cookieScale = dtp.at<float>(0x82C);
                e.cookieRotation = dtp.at<float>(0x830);
                e.cookieScroll[0] = dtp.at<float>(0x834), e.cookieScroll[1] = dtp.at<float>(0x838);
                if (rec.at<uint8_t>(r + 0x5D)) e.shadowBias[0] = rec.at<float>(r + 0x60), e.shadowBias[1] = rec.at<float>(r + 0x64);
                continue;
            }
            auto l = lightFromDtp(d, dtpIndex);
            if (!l) continue;
            for (int c = 0; c < 3; ++c) {
                l->position[c] = rec.at<float>(r + 0x30 + 4 * c);
                l->axes[0][c] = rec.at<float>(r + 4 * c), l->axes[1][c] = rec.at<float>(r + 0x10 + 4 * c);
                l->direction[c] = rec.at<float>(r + 0x20 + 4 * c);
                l->color[c] = color[c];
            }
            if (rec.at<uint8_t>(r + 0x5C) && rec.at<float>(r + 0x58) > 0) l->radius = rec.at<float>(r + 0x58);
            l->lit = rec.at<uint8_t>(r + 0x8A) != 0, l->litInCinematic = rec.at<uint8_t>(r + 0x8B) != 0;
            l->recordMask = recordMask(rec, r);
            if (rec.at<uint8_t>(r + 0x80))
                l->fadeDistance = rec.at<float>(r + 0x7C), l->fadeRange = rec.at<float>(r + 0x84), l->fadeRadius = dtp.at<float>(0x04);
            e.lights.push_back(std::move(*l));
        }
    }

    // Level+0x54 precipitationHeightMap precipitation height map (tru.exe 0x5C30E0 Unit_GetRainMapHeight): 16 x 16 cell pointers -> 16 x 16 leaf pointers -> leaf
    // {i32 header, s16[64]}: header low byte != 0 = one height header >> 8, else header >> 8 + s16 (-0x7FFF none).
    u.rainMap.cells.fill(-1);
    u.flags = level.at<uint32_t>(0x2C);
    u.rainMap.origin = {level.at<float>(0x80), level.at<float>(0x84), level.at<float>(0x88)};
    if (const auto it = level.ptrs.find(0x54); it != level.ptrs.end()) {
        std::map<std::pair<uint32_t, uint32_t>, int32_t> leafIndex; // leaves may be shared
        const View cv(d, it->second.section);
        for (uint32_t c = 0; c < 256; ++c) {
            const auto cp = cv.ptrs.find(it->second.offset + 4 * c);
            if (cp == cv.ptrs.end()) continue;
            const View bv(d, cp->second.section);
            auto& table = u.rainMap.tables.emplace_back();
            table.fill(-1);
            u.rainMap.cells[c] = int32_t(u.rainMap.tables.size() - 1);
            for (uint32_t b = 0; b < 256; ++b) {
                const auto lp = bv.ptrs.find(cp->second.offset + 4 * b);
                if (lp == bv.ptrs.end()) continue;
                const auto [li, fresh] = leafIndex.try_emplace({lp->second.section, lp->second.offset}, int32_t(u.rainMap.leaves.size()));
                table[b] = li->second;
                if (!fresh) continue;
                const View lv(d, lp->second.section);
                const int32_t header = lv.at<int32_t>(lp->second.offset);
                auto& leaf = u.rainMap.leaves.emplace_back();
                for (uint32_t k = 0; k < 64; ++k) {
                    const int16_t h = (header & 0xFF) ? 0 : lv.at<int16_t>(lp->second.offset + 4 + 2 * k);
                    leaf[k] = h == -0x7FFF ? Unit::RainMap::kNone : (header >> 8) + h;
                }
            }
        }
    }

    // Level+0x70 renderSettings -> render-settings DTP: fog colour u8[3] +0x18 fogColor, far plane +0x38 farPlane, fog far +0x3C fogFar (0 = far plane),
    // fog near +0x40 fogNear, ambient u8[3] +0x1E4 ambientColor x f32 +0x1E8 ambientScale (tru.exe 0x5C7CA0 Unit_BlendNeighbourLooks, 0x5CAFF0 Render_SetupViewFogAmbient; SHADERS.md).
    if (const auto it = level.ptrs.find(0x70); it != level.ptrs.end()) {
        const View rs(d, it->second.section);
        const uint32_t o = it->second.offset;
        auto& e = u.environment;
        for (int k = 0; k < 3; ++k) {
            e.fogColor[k] = rs.at<uint8_t>(o + 0x18 + k) / 255.0f;
            e.ambient[k] = rs.at<uint8_t>(o + 0x1E4 + k) * rs.at<float>(o + 0x1E8) / 255.0f;
        }
        e.fogFar = rs.at<float>(o + 0x3C);
        e.farPlane = rs.at<float>(o + 0x38);
        if (e.fogFar == 0) e.fogFar = rs.at<float>(o + 0x38);
        e.fogNear = std::min(rs.at<float>(o + 0x40), e.fogFar - 1); // near >= far -> far - 1 (0x5C1F50 Unit_GetFogSet)
        // PSSM split fractions +0x28..+0x34, kept ordered and the last <= 1 as device vfunc 0x80 (0x508350 cdc::PCRenderDevice::SetPssmSplits) stores them.
        float split = 0;
        for (int k = 0; k < 4; ++k)
            e.pssmSplits[k] = split = std::max(split, k == 3 ? std::min(rs.at<float>(o + 0x34), 1.0f) : rs.at<float>(o + 0x28 + 4 * k));
        e.valid = true;
        u.playerObjectId = rs.at<uint16_t>(o + 0x294);
        u.scriptId = rs.at<uint32_t>(o + 0x1C0);
        u.weatherObjectId = rs.at<uint16_t>(o + 0x290);
        if (const auto f = rs.ptrs.find(o + 0x2B4); f != rs.ptrs.end()) {
            const View sv(d, f->second.section);
            const uint32_t s = f->second.offset;
            u.flashlightSpot = sv.at<uint8_t>(s + 0x0A) != 0;
            u.startIntroIndex = sv.at<uint16_t>(s + 0x08);
            // Sky dome (0x6D4480 SkyDome_OnUnitEnter): the unit's own override, else the shared sky DTP (resource id S+0) in this DRM.
            const cdc::Section* sky = findSection(d, cdc::SectionType::DtpData, sv.at<uint32_t>(s));
            if (sky && sky->data.size() < 0x28) sky = nullptr;
            if (sv.at<uint8_t>(s + 0x0C)) u.skyObject = sv.at<uint16_t>(s + 0x0E), u.skyOffsetZ = sv.at<float>(s + 0x14);
            else if (sky) std::memcpy(&u.skyObject, sky->data.data() + 0x18, 2), std::memcpy(&u.skyOffsetZ, sky->data.data() + 0x20, 4);
            u.skyClears = u.skyObject == 0 && sky && sky->data[0x24] != 0;
        }
        if (const auto w = rs.ptrs.find(o + 0x2B0); w != rs.ptrs.end() && rs.at<uint32_t>(o + 0x2AC) < 32) {
            const View wv(d, w->second.section);
            for (uint32_t k = 0; k < rs.at<uint32_t>(o + 0x2AC); ++k) {
                const uint32_t r = w->second.offset + 100 * k;
                Unit::Wind x;
                x.enabled = wv.at<uint8_t>(r) != 0;
                for (int i = 0; i < 2; ++i) {
                    x.retarget[i] = wv.at<float>(r + 0x04 + 4 * i), x.strength[i] = wv.at<float>(r + 0x0C + 4 * i);
                    x.heading[i] = wv.at<float>(r + 0x14 + 4 * i), x.wavelength[i] = wv.at<float>(r + 0x1C + 4 * i);
                }
                x.frequency = wv.at<float>(r + 0x24);
                u.wind.push_back(x);
            }
        }
        // Under water (RENDERING.md "Under water"): fog set +0x1C / +0x4C / +0x48 (0 -> far plane; near >= far ->
        // far - 1, 0x5C1F50 Unit_GetFogSet), screen filters +0x84 / +0x88 over +0x90 / +0x8C (0x5C78A0 Unit_ApplyOwnScreenFilter), event lists +0x68 / +0x6C.
        for (int k = 0; k < 3; ++k) e.waterFogColor[k] = rs.at<uint8_t>(o + 0x1C + k) / 255.0f;
        e.waterFogFar = rs.at<float>(o + 0x48);
        if (e.waterFogFar == 0) e.waterFogFar = rs.at<float>(o + 0x38);
        e.waterFogNear = std::min(rs.at<float>(o + 0x4C), e.waterFogFar - 1);
        e.waterFilter[0] = rs.at<uint32_t>(o + 0x84), e.waterFilter[1] = rs.at<uint32_t>(o + 0x88);
        e.waterFilterRange[0] = rs.at<float>(o + 0x90), e.waterFilterRange[1] = rs.at<float>(o + 0x8C);
        e.waterList[0] = rs.at<uint32_t>(o + 0x68), e.waterList[1] = rs.at<uint32_t>(o + 0x6C);
        if (const auto f = rs.ptrs.find(o + 0x0C); f != rs.ptrs.end() && rs.at<uint32_t>(o + 0x08)) {
            const View fv(d, f->second.section);
            if (fv.at<uint8_t>(f->second.offset + 8)) e.filter = fv.at<uint32_t>(f->second.offset);
        }
    }
    // Full-screen water pass (tru.exe 0x5D4AB0 TRGameNotifier::OnUnitLoaded_guess -> 0x6DA130 UnderWaterRay_RegisterUnitRecords registers unit data +0x160 waterRecords count / +0x164 underwaterRecords 0x100-byte
    // records; 0x6D9DA0 Underwater_UpdateState draws those with +0x84 flags bit 0 through 0x6D8C20 Water_DrawUnderwaterPass while the camera is under water): the +0x74
    // material's MaterialParams, and the record's light rays (scene::Environment::WaterRays; markers index the unit
    // data +0x20 intro list). The +0x80 flashlightBeam flashlight beam is not drawn [U]. The bit-0-clear records are the
    // interior light shafts (scene::Environment::InteriorRays, drawn by 0x6D9660 UnderwaterRays_DrawInterior).
    if (const auto n = d.sections[up.section].data.size() >= up.offset + 0x168 ? ud.at<uint32_t>(up.offset + 0x160) : 0;
        n && n < 64 && ud.ptrs.count(up.offset + 0x164)) {
        const auto rp = ud.ptr(up.offset + 0x164, "unit water records");
        const View rv(d, rp.section);
        for (uint32_t k = 0; k < n; ++k) {
            const uint32_t r = rp.offset + 0x100 * k;
            if (!(rv.at<uint32_t>(r + 0x84) & 1)) {
                uint32_t gi = 0, ci = 0;
                if (!findSection(d, cdc::SectionType::DtpData, rv.at<uint32_t>(r + 0xC8), &gi) ||
                    !findSection(d, cdc::SectionType::Material, rv.at<uint32_t>(r + 0x6C), &ci))
                    continue;
                const View g(d, gi);
                const int side = g.at<int32_t>(0);
                const auto cm = decodeMaterial(d.sections[ci]);
                if (side < 1 || side > 32 || cm.psParams.empty()) continue;
                scene::Environment::InteriorRays x;
                x.follow = rv.at<uint16_t>(r + 0x00), x.ownUnitOnly = rv.at<uint8_t>(r + 0xB9) != 0;
                for (int c = 0; c < 3; ++c) {
                    x.origin[c] = rv.at<float>(r + 0x40 + 4 * c);
                    for (int a = 0; a < 3; ++a) x.axes[a][c] = rv.at<float>(r + 0x10 + 0x10 * a + 4 * c);
                }
                for (int c = 0; c < 4; ++c) x.size[c] = rv.at<float>(r + 0x54 + 4 * c);
                x.lengthBase = rv.at<float>(r + 0x50), x.length = rv.at<float>(r + 0x98) * 1000.0f + x.lengthBase;
                const float div = rv.at<float>(r + 0xB0) * 100000.0f;
                if (!(div > 0)) continue;
                x.alpha[0] = rv.at<float>(r + 0x50) / div, x.alpha[1] = rv.at<float>(r + 0xB4) * -1000.0f / div;
                x.fade[0] = rv.at<float>(r + 0xBC), x.fade[1] = rv.at<float>(r + 0xC0);
                const uint32_t argb = rv.at<uint32_t>(r + 0xC4);
                for (int c = 0; c < 3; ++c) x.colour[c] = float((argb >> (16 - 8 * c)) & 0xFF) / 255.0f * cm.psParams[0];
                x.grid = side;
                x.mask.resize(size_t(side) * size_t(side));
                for (size_t i = 0; i < x.mask.size(); ++i) x.mask[i] = g.at<uint8_t>(0x12 + 4 * i);
                for (const auto& in : u.intros) // the followed instance, at its intro position [I: a moving one is not followed]
                    if (x.follow && in.uniqueId == x.follow) std::copy(in.position, in.position + 3, x.origin);
                u.environment.interiorRays.push_back(std::move(x));
                continue;
            }
            if (cdc::resourceRefType(d.sections[rp.section], r + 0x74) != int(cdc::SectionType::Material))
                continue;
            uint32_t mi = 0;
            if (!findSection(d, cdc::SectionType::Material, rv.at<uint32_t>(r + 0x74), &mi)) continue;
            const auto m = decodeMaterial(d.sections[mi]);
            if (m.psParams.size() < 8) continue;
            for (int i = 0; i < 8; ++i) u.environment.waterPass[i / 4][i % 4] = m.psParams[size_t(i)];
            if (rv.at<uint8_t>(r + 0xDC) && rv.at<float>(r + 0xE4) > 0) {
                const uint32_t argb = rv.at<uint32_t>(r + 0xE0);
                for (int c = 0; c < 3; ++c) u.environment.waterPassFar[c] = float((argb >> (16 - 8 * c)) & 0xFF) / 255.0f;
                u.environment.waterPassFar[3] = rv.at<float>(r + 0xE4);
            }
            auto& wr = u.environment.waterRays;
            const auto marker = [&](uint32_t at, float* out, int cnt) { // position (cnt 3) or z (cnt 1)
                const auto idx = rv.at<int32_t>(at);
                if (idx < 0 || idx >= int32_t(ud.at<uint32_t>(up.offset + 0x1C)) || !ud.ptrs.count(up.offset + 0x20)) return false;
                const auto lp = ud.ptr(up.offset + 0x20, "unit intro list");
                for (int c = 0; c < cnt; ++c) out[c] = View(d, lp.section).at<float>(lp.offset + 0x90 * uint32_t(idx) + 0x10 + 4 * uint32_t(3 - cnt + c));
                return true;
            };
            uint32_t gi = 0, ri = 0;
            if (rv.at<uint8_t>(r + 0xB8) == 0 && marker(r + 0x88, wr.sun, 3) && marker(r + 0xD0, &wr.depthZ[0], 1) &&
                marker(r + 0xD4, &wr.depthZ[1], 1) && findSection(d, cdc::SectionType::DtpData, rv.at<uint32_t>(r + 0xC8), &gi) &&
                findSection(d, cdc::SectionType::Material, rv.at<uint32_t>(r + 0x68), &ri)) {
                const View g(d, gi);
                const auto rm = decodeMaterial(d.sections[ri]);
                const int side = g.at<int32_t>(0);
                if (side >= 2 && side <= 64 && !rm.vsParams.empty()) {
                    wr.mask.resize(size_t(side) * side);
                    for (size_t i = 0; i < wr.mask.size(); ++i) wr.mask[i] = g.at<uint8_t>(0x12 + 4 * i);
                    for (int c = 0; c < 3; ++c) wr.origin[c] = rv.at<float>(r + 0x40 + 4 * c);
                    wr.length = rv.at<float>(r + 0x50), wr.halfSize = rv.at<float>(r + 0x8C);
                    wr.life[0] = rv.at<float>(r + 0x90), wr.life[1] = rv.at<float>(r + 0x94);
                    wr.dark[0] = rv.at<float>(r + 0xA0), wr.dark[1] = rv.at<float>(r + 0xA4);
                    wr.extinction[0] = rv.at<float>(r + 0xA8), wr.extinction[1] = rv.at<float>(r + 0xAC);
                    wr.vsExtinction = rm.vsParams[0];
                    wr.follow = rv.at<uint8_t>(r + 0xF0) != 0;
                    wr.grid = side;
                }
            }
            break;
        }
    }

    // Level+0x90 cellGroupData -> cell group data {header*, ?, streamGroups*, symbols*, cells*, ?, imfs*}.
    const auto cp = level.ptr(0x90, "Level.cellGroupData");
    const View cg(d, cp.section);
    const auto hp = cg.ptr(cp.offset, "cell group header");
    const View hdr(d, hp.section);
    const auto numStreamGroups = hdr.at<uint32_t>(hp.offset + 0x0C), numImfs = hdr.at<uint32_t>(hp.offset + 0x1C);
    if (numStreamGroups) {
        // 20 bytes {name*, numCells, cells*, streamFileName* (null = no DRM), resolveObject}.
        const auto sp = cg.ptr(cp.offset + 0x08, "stream group list");
        const View sg(d, sp.section);
        for (uint32_t k = 0; k < numStreamGroups; ++k) {
            const auto it = sg.ptrs.find(sp.offset + 20 * k + 12);
            sg.at<uint32_t>(sp.offset + 20 * k + 16); // bounds check of the whole record
            if (it != sg.ptrs.end()) u.streamGroups.push_back(sg.str(it->second));
        }
    }
    // +0x14 exteriorTerrains -> {count, CellTerrainData[count] {terrain ref, flags, light mask, user data}}: the unit's exterior
    // terrains (panorama cylinders / sky domes), added to the scene's "Exterior Cellgroup" (tru.exe 0x572BD0 SceneCellGroup_InitCells ->
    // 0x56DE80 SceneCellGroup_AddTerrain) and drawn in the far 2 % of the depth range (PCRenderTerrain +0xC8 farDepthRange, 0x51D0A0 PCRenderTerrain_SetExteriorViewport; LEVELS.md).
    if (const auto it = cg.ptrs.find(cp.offset + 0x14); it != cg.ptrs.end()) {
        const View ev(d, it->second.section);
        const auto n = ev.at<uint32_t>(it->second.offset);
        for (uint32_t k = 0; k < n; ++k)
            if (const auto id = resourceId(d.sections[it->second.section], it->second.offset + 4 + 16 * k,
                                           cdc::SectionType::RenderResource))
                u.exteriorTerrains.push_back(id);
    }
    // Cells -> render terrain -> terrain group (the group the unit's scripts switch with `terraingroup` SetEnabled). CellData +0x04 terrainData
    // is an array of {render terrain ref, 0, 1, TerrainGroup*} (16 bytes) ended by the cell's name string: l3_main_bedroom's third cell holds
    // the corridor terrain 12028 (group 0) and the rubble terrain 12029 (group 1).
    if (level.ptrs.count(0)) {
        const auto tp = level.ptr(0, "Level.terrain");
        const View tv(d, tp.section);
        const auto numCells = hdr.at<uint32_t>(hp.offset);
        const auto groups = tv.ptrs.find(tp.offset + 12);
        const auto cells = cg.ptrs.find(cp.offset + 0x10);
        if (groups != tv.ptrs.end() && cells != cg.ptrs.end()) {
            const View cv(d, cells->second.section);
            for (uint32_t k = 0; k < numCells; ++k) {
                const auto cell = cv.ptrs.find(cells->second.offset + 4 * k);
                if (cell == cv.ptrs.end()) continue;
                const View cd(d, cell->second.section);
                const auto td = cd.ptrs.find(cell->second.offset + 4);
                if (td == cd.ptrs.end()) continue;
                const View tdv(d, td->second.section);
                for (uint32_t e = 0;; ++e) {
                    const uint32_t at = td->second.offset + 16 * e;
                    const auto grp = tdv.ptrs.find(at + 0x0C);
                    const auto id = resourceId(d.sections[td->second.section], at, cdc::SectionType::RenderResource);
                    if (!id || grp == tdv.ptrs.end()) break;
                    if (grp->second.section == groups->second.section && grp->second.offset >= groups->second.offset)
                        u.terrainGroupOf.emplace_back(id, (grp->second.offset - groups->second.offset) / 0x50);
                }
            }
        }
    }
    if (numImfs) {
        // 0x70 bytes: D3D row-major matrix, +0x44 name*, +0x48 dtpId DTP id (resource relocation).
        const auto ip = cg.ptr(cp.offset + 0x18, "IMF list");
        const View im(d, ip.section);
        for (uint32_t k = 0; k < numImfs; ++k) {
            const size_t b = ip.offset + 0x70 * size_t(k);
            ImfPlacement p{};
            for (int i = 0; i < 16; ++i) p.matrix[i] = im.at<float>(b + 4 * i);
            p.dtpId = im.at<uint32_t>(b + 0x48);
            // +0x4C..+0x58: instance textures (classes 1-4, light map in +0x4C) for every primgroup (IMFObjectDrawable 0x5B5160 IMFObjectDrawable_ctor).
            for (int t = 0; t < 4; ++t)
                p.textures[t] = resourceId(d.sections[ip.section], uint32_t(b + 0x4C + 4 * t), cdc::SectionType::Texture);
            if (const auto it = im.ptrs.find(uint32_t(b + 0x44)); it != im.ptrs.end()) p.name = im.str(it->second);
            u.imfs.push_back(std::move(p));
        }
    }
    u.environment.irradiance = parseIrradianceVolume(d);
    // Level+0 -> Terrain {i16 ?, i16 numPortals, StreamUnitPortal*, ...}; portals are 0x100 bytes, stored like
    // the collision meshes relative to the Level+0x80 origin offset, which we add (LEVELS.md "Streaming").
    if (!level.ptrs.count(0)) return u; // no Terrain (synthetic levels): no portals
    const auto tp = level.ptr(0, "Level.terrain");
    const View tv(d, tp.section);
    const float frame[3] = {level.at<float>(0x80), level.at<float>(0x84), level.at<float>(0x88)};
    if (const auto n = tv.at<int16_t>(tp.offset + 2); n > 0) {
        const auto pp = tv.ptr(tp.offset + 4, "stream unit portals");
        const View pv(d, pp.section);
        for (int16_t k = 0; k < n; ++k) {
            const size_t b = pp.offset + 0x100 * size_t(k);
            Portal p{};
            pv.at<float>(b + 0xFC); // bounds check of the whole record
            p.toUnit = pv.str({pp.section, uint32_t(b)});
            if (p.toUnit.size() >= 128) throw FormatError("portal unit name not terminated");
            p.toSignal = pv.at<int16_t>(b + 0x80), p.signal = pv.at<int16_t>(b + 0x82), p.toStreamId = pv.at<int16_t>(b + 0x84);
            p.radius = pv.at<float>(b + 0x88);
            for (int i = 0; i < 3; ++i) {
                p.min[i] = pv.at<float>(b + 0x90 + 4 * i) + frame[i], p.max[i] = pv.at<float>(b + 0xA0 + 4 * i) + frame[i];
                p.normal[i] = pv.at<float>(b + 0xF0 + 4 * i);
                for (int c = 0; c < 4; ++c) p.quad[c][i] = pv.at<float>(b + 0xB0 + 16 * c + 4 * i) + frame[i];
            }
            u.portals.push_back(std::move(p));
        }
    }
    return u;
}

scene::IrradianceVolume parseIrradianceVolume(const cdc::Drm& d) {
    // DTP {u32 regions, root*, region*[regions]}; region {f32[6] ?, settings* @+0x18, u32 tint slot @+0x1C tintSlot (tru.exe
    // 0xAD7C90 g_IrradianceTintTable table, set by 0x773BF0 ColourRamp_Update, 1 in l1_kraken_entrance), u32 probes @+0x20 numProbes, probe*[] @+0x24}; probe {pos, f32
    // sh[27] @+0x0C, u32 neighbours @+0x78 numNeighbours, probe*[] @+0x7C}. The root is a sphere tree over the probes (node {centre,
    // radius, region*, probe index or -1, child*[] null-ended}) that tru.exe searches for the nearest probe
    // (0x529B00 IrradianceVolume_FindNearestProbe); we take the probes from the regions instead.
    scene::IrradianceVolume out;
    const View level(d, 0);
    const auto lit = level.ptrs.find(0x90);
    if (lit == level.ptrs.end()) return out;
    uint32_t dtp = 0;
    const uint32_t id = resourceId(d.sections[lit->second.section], lit->second.offset + 0x1C, cdc::SectionType::DtpData);
    if (!id || !findSection(d, cdc::SectionType::DtpData, id, &dtp)) return out;
    const View v(d, dtp);
    std::map<uint32_t, uint32_t> index; // probe offset -> probe index
    std::vector<uint32_t> offsets;
    const uint32_t regions = v.at<uint32_t>(0);
    for (uint32_t r = 0; r < regions; ++r) {
        const auto rp = v.ptr(8 + 4 * r, "irradiance region");
        if (rp.section != dtp) throw FormatError("irradiance region outside its DTP");
        auto& reg = out.regions.emplace_back();
        if (const auto s = v.ptrs.find(rp.offset + 0x18); s != v.ptrs.end()) {
            const View sv(d, s->second.section);
            for (int c = 0; c < 3; ++c) reg.color[c] = float(sv.at<uint8_t>(s->second.offset + 0x4A + c)) / 255.0f;
            reg.scale = sv.at<float>(s->second.offset + 0x50), reg.add = sv.at<float>(s->second.offset + 0x54);
        }
        const uint32_t n = v.at<uint32_t>(rp.offset + 0x20);
        for (uint32_t k = 0; k < n; ++k) {
            const auto pp = v.ptr(rp.offset + 0x24 + 4 * k, "irradiance probe");
            if (pp.section != dtp) throw FormatError("irradiance probe outside its DTP");
            if (!index.try_emplace(pp.offset, uint32_t(offsets.size())).second) continue;
            offsets.push_back(pp.offset);
            auto& p = out.probes.emplace_back();
            p.region = r;
            for (int c = 0; c < 3; ++c) p.pos[c] = v.at<float>(pp.offset + 4 * c);
            for (int i = 0; i < 27; ++i) p.sh[i / 3][i % 3] = v.at<float>(pp.offset + 0x0C + 4 * i);
        }
    }
    for (size_t i = 0; i < offsets.size(); ++i) {
        const uint32_t n = v.at<uint32_t>(offsets[i] + 0x78);
        for (uint32_t k = 0; k < n; ++k) {
            const auto np = v.ptr(offsets[i] + 0x7C + 4 * k, "irradiance neighbour");
            if (const auto it = index.find(np.offset); np.section == dtp && it != index.end())
                out.probes[i].neighbours.push_back(it->second);
        }
    }
    return out;
}

namespace {
using Probe = scene::IrradianceVolume::Probe;
glm::vec3 posOf(const Probe& p) { return {p.pos[0], p.pos[1], p.pos[2]}; }
// tru.exe 0x529D40 Irradiance_BlendProbeNeighbours: weight of neighbour n along `axis` = projection of (pos - from) on (n - from), over |n - from|^2.
float axisWeight(const Probe& from, const Probe& n, glm::vec3 pos, int axis) {
    const glm::vec3 e = posOf(n) - posOf(from);
    const float l = glm::dot(e, e);
    return l > 0 ? e[axis] * (pos[axis] - from.pos[axis]) / l : 0.0f;
}
// tru.exe 0x529D40 Irradiance_BlendProbeNeighbours: the probe's SH offset toward `pos` from its best x neighbour (weight wx) and, through its best y
// neighbour, that one's best x neighbour (weight wy); the best z neighbour is returned for the caller's z blend.
const Probe* blendNeighbours(const scene::IrradianceVolume& v, const Probe& p, glm::vec3 pos, float out[27], bool wantZ) {
    const Probe *nx = nullptr, *ny = nullptr, *nz = nullptr;
    float wx = 0, wy = 0, wz = 0;
    for (const uint32_t i : p.neighbours)
        if (const float f = axisWeight(p, v.probes[i], pos, 0); f > wx) wx = f, nx = &v.probes[i];
    for (const uint32_t i : p.neighbours)
        if (const float f = axisWeight(p, v.probes[i], pos, 1); f > wy && &v.probes[i] != nx) wy = f, ny = &v.probes[i];
    if (wantZ)
        for (const uint32_t i : p.neighbours)
            if (const float f = axisWeight(p, v.probes[i], pos, 2); f > wz && &v.probes[i] != nx && &v.probes[i] != ny)
                wz = f, nz = &v.probes[i];
    if (nx)
        for (int i = 0; i < 27; ++i) out[i] = (nx->sh[i / 3][i % 3] - p.sh[i / 3][i % 3]) * wx;
    if (!ny) return nz;
    const Probe* m = nullptr;
    float wm = 0;
    for (const uint32_t i : ny->neighbours)
        if (const float f = axisWeight(*ny, v.probes[i], pos, 0); f > wm && &v.probes[i] != nx && &v.probes[i] != nz)
            wm = f, m = &v.probes[i];
    if (m) // no x neighbour of the y neighbour: the y step adds nothing (as tru.exe)
        for (int i = 0; i < 27; ++i) {
            const float py = ny->sh[i / 3][i % 3];
            out[i] = out[i] * (1 - wy) + ((m->sh[i / 3][i % 3] - py) * wm + py - p.sh[i / 3][i % 3]) * wy;
        }
    return nz;
}
} // namespace

bool sampleIrradiance(const scene::IrradianceVolume& v, glm::vec3 pos, float sh[9][3], float* l00Add) {
    if (v.probes.empty()) return false;
    // ponytail: brute-force nearest probe (tru.exe walks its sphere tree, same result); tree walk if units grow past ~1k probes
    const Probe* p = &v.probes[0];
    float best = INFINITY;
    for (const auto& q : v.probes)
        if (const glm::vec3 e = posOf(q) - pos; glm::dot(e, e) < best) best = glm::dot(e, e), p = &q;
    float a[27] = {}, b[27] = {}, t = 0;
    const Probe* z = blendNeighbours(v, *p, pos, a, true);
    if (z) {
        const glm::vec3 e = posOf(*z) - posOf(*p);
        t = e.z * (pos.z - p->pos[2]) / glm::dot(e, e); // not clamped (0x52A450 IrradianceVolume_SampleProbes)
        blendNeighbours(v, *z, pos, b, false);
    }
    // 0x52ABF0 Irradiance_ApplyRegionTintScaleOffset: x region tint x scale (the tint table / global multipliers are 1 [O l1_kraken_entrance]), + L00 offset.
    const auto& r = v.regions.at(p->region);
    for (int i = 0; i < 27; ++i) {
        const float s = p->sh[i / 3][i % 3];
        const float raw = (z ? b[i] + z->sh[i / 3][i % 3] - s : 0.0f) * t + a[i] * (1 - t) + s;
        sh[i / 3][i % 3] = raw * r.color[i % 3] * r.scale + (i < 3 ? r.add : 0.0f);
    }
    if (l00Add) *l00Add = r.add;
    return true;
}

std::map<uint16_t, std::string> parseObjectList(std::string_view text) {
    std::map<uint16_t, std::string> out;
    bool first = true;
    while (!text.empty()) {
        auto nl = text.find('\n');
        auto line = text.substr(0, nl);
        text = nl == text.npos ? std::string_view{} : text.substr(nl + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        if (std::exchange(first, false)) continue; // object count
        const auto comma = line.find(',');
        if (comma == line.npos) continue;
        std::string name(line.substr(comma + 1));
        for (auto& ch : name) ch = char(std::tolower(uint8_t(ch)));
        out[uint16_t(std::strtoul(std::string(line.substr(0, comma)).c_str(), nullptr, 10))] = std::move(name);
    }
    return out;
}

std::vector<uint32_t> objectRenderModels(const cdc::Drm& d) {
    const cdc::Section* object = nullptr;
    for (const auto& s : d.sections)
        if (s.type == cdc::SectionType::Object) { object = &s; break; }
    if (!object) return {};
    uint32_t rootIndex = 0;
    const uint32_t rootId = resourceId(*object, 0, cdc::SectionType::DtpData);
    if (!rootId || !findSection(d, cdc::SectionType::DtpData, rootId, &rootIndex))
        throw FormatError("object section without its ObjectBase DTP");
    // ObjectSection construct (0x54E200): Object.numModels = base+0xA0 numModels_A0 (u16), Object.modelList = base+0xA4 models.
    const View root(d, rootIndex);
    const auto n = root.at<uint16_t>(0xA0);
    if (n == 0) return {};
    const auto lp = root.ptr(0xA4, "Object model list");
    const auto& list = d.sections[lp.section];
    std::vector<uint32_t> out;
    for (uint32_t k = 0; k < n; ++k) {
        const uint32_t modelDtp = resourceId(list, lp.offset + 4 * k, cdc::SectionType::DtpData);
        const auto* model = modelDtp ? findSection(d, cdc::SectionType::DtpData, modelDtp) : nullptr;
        out.push_back(model ? resourceId(*model, 0x64, cdc::SectionType::RenderResource) : 0);
    }
    return out;
}

std::vector<uint32_t> rigidBodyModelsOnBody(const cdc::Drm& d, bool includeBaseHinges) {
    const auto base = objectBaseSection(d);
    if (!base) return {};
    const View ob(d, *base);
    const auto& obData = d.sections[*base].data;
    // ObjectBase +0xC8 -> physical data {+2 class, +4 magic 0xB00B} (physics::loadObjectPhysics)
    const auto phys = ob.ptrs.find(0xC8);
    if (phys == ob.ptrs.end() || phys->second.section != *base || phys->second.offset + 6 > obData.size() ||
        ob.at<uint16_t>(phys->second.offset + 4) != 0xB00B || ob.at<uint16_t>(phys->second.offset + 2) != 34)
        return {};
    const uint16_t models = ob.at<uint16_t>(0xA0);
    const auto lp = ob.ptrs.find(0xA4);
    if (models < 2 || lp == ob.ptrs.end()) return {};
    uint32_t modelIndex = 0;
    const uint32_t model0 = resourceId(d.sections[lp->second.section], lp->second.offset, cdc::SectionType::DtpData);
    if (!model0 || !findSection(d, cdc::SectionType::DtpData, model0, &modelIndex)) return {};
    // dtp Model +0x38 marker count, +0x3C markers (0x30 each: kind +0x20, link +0x24)
    const View m(d, modelIndex);
    const auto mk = m.ptrs.find(0x3C);
    if (d.sections[modelIndex].data.size() < 0x40 || m.at<uint32_t>(0x38) != models || mk == m.ptrs.end()) return {};
    const View mv(d, mk->second.section);
    if (mk->second.offset + 0x30 * size_t(models) > d.sections[mk->second.section].data.size()) return {};
    std::vector<uint32_t> out;
    const auto baseKind = mv.at<uint32_t>(mk->second.offset + 0x20);
    const bool planar = includeBaseHinges && baseKind == 3;
    const bool fixed = includeBaseHinges && baseKind == 8;
    for (uint32_t k = 1; k < models; ++k) {
        const auto marker = mk->second.offset + 0x30 * k;
        const auto parent = mv.at<int32_t>(marker + 0x24);
        const auto kind = mv.at<uint32_t>(marker + 0x20);
        if ((kind == 0 && (parent == 0 || (planar && parent == -1))) ||
            (fixed && parent == -1 && (kind == 8 || kind == 0))) out.push_back(k);
    }
    return out;
}

std::optional<uint32_t> objectBaseSection(const cdc::Drm& d) {
    for (const auto& s : d.sections) {
        if (s.type != cdc::SectionType::Object) continue;
        uint32_t rootIndex = 0;
        const uint32_t rootId = resourceId(s, 0, cdc::SectionType::DtpData);
        if (!rootId || !findSection(d, cdc::SectionType::DtpData, rootId, &rootIndex))
            throw FormatError("object section without its ObjectBase DTP");
        return rootIndex;
    }
    return std::nullopt;
}

std::optional<scene::Light> lightFromDtp(const cdc::Drm& d, uint32_t dtpIndex) {
    const View dtp(d, dtpIndex);
    const uint32_t type = dtp.at<uint32_t>(0);
    if (type > 1) return std::nullopt;
    scene::Light l;
    l.type = uint8_t(type);
    l.shadow = dtp.at<uint8_t>(0x144C) != 0;
    l.shadowMapSize = dtp.at<uint32_t>(0x1454);
    for (int c = 0; c < 3; ++c) l.color[c] = dtp.at<float>(0x08) * dtp.at<uint8_t>(0x18 + c) / 255.0f;
    l.radius = dtp.at<float>(0x04);
    l.coneInner = dtp.at<float>(0x0C), l.coneOuter = dtp.at<float>(0x10);
    l.nearWidth = dtp.at<float>(0x14);
    // AttenuationSampler row: texel k = round(curve[k] * 255) in R for k < 255, texel 255 = 0 (0x50AFB0 cdc::PCLightResource::Init).
    l.falloff.assign(256, 0);
    for (int t = 0; t < 255; ++t)
        l.falloff[t] = uint8_t(std::lround(std::clamp(dtp.at<float>(0x1C + 4 * t), 0.0f, 1.0f) * 255.0f));
    if (dtp.at<uint8_t>(0x41C) && dtp.at<float>(0x420) > 0) {
        l.flickerRate = dtp.at<float>(0x420);
        l.flicker.resize(256);
        for (int t = 0; t < 256; ++t) l.flicker[t] = dtp.at<float>(0x424 + 4 * t);
    }
    // Spot cookie (0x50AFB0 cdc::PCLightResource::Init: texture when +0x824 cookieFlag and +0x828 cookieTexture; 0x50B910 PCRenderLight_BuildRegisters projects it): spots only (points take no slot 0/1).
    if (type == 1 && dtp.at<uint8_t>(0x824)) {
        l.cookie = resourceId(d.sections[dtpIndex], 0x828, cdc::SectionType::Texture);
        l.cookieScale = dtp.at<float>(0x82C), l.cookieRotation = dtp.at<float>(0x830);
        l.cookieScroll[0] = dtp.at<float>(0x834), l.cookieScroll[1] = dtp.at<float>(0x838);
    }
    return l;
}

std::vector<scene::Light> objectLights(const cdc::Drm& d) {
    // tru.exe 0x546710 FX_CreateEffectLight reads the effect list from *(Object +8): the object section's third DTP reference, not ObjectBase.
    const auto obj = std::find_if(d.sections.begin(), d.sections.end(), [](const cdc::Section& s) { return s.type == cdc::SectionType::Object; });
    if (obj == d.sections.end() || obj->data.size() < 12) return {};
    uint32_t fxIndex = 0;
    const uint32_t fxId = resourceId(*obj, 8, cdc::SectionType::DtpData);
    if (!fxId || !findSection(d, cdc::SectionType::DtpData, fxId, &fxIndex)) return {};
    const View root(d, fxIndex);
    const auto n = root.at<uint32_t>(0x3C);
    if (!n || !root.ptrs.count(0x40)) return {};
    const auto lp = root.ptr(0x40, "object effect list");
    const View list(d, lp.section);
    std::vector<scene::Light> out;
    std::set<uint32_t> seen;
    for (uint32_t k = 0; k < n; ++k) {
        const uint32_t id = list.at<uint32_t>(lp.offset + 0x24 * k + 0x20); // plain DTP id (no relocation)
        uint32_t index = 0;
        if (!id || !seen.insert(id).second || !findSection(d, cdc::SectionType::DtpData, id, &index)) continue;
        if (auto l = lightFromDtp(d, index)) out.push_back(std::move(*l));
    }
    return out;
}

uint32_t objectFlags(const cdc::Drm& d) {
    const auto base = objectBaseSection(d);
    return base ? View(d, *base).at<uint32_t>(0) : 0;
}

std::optional<uint32_t> birthAnimation(const cdc::Drm& object, const Intro& in) {
    const auto base = objectBaseSection(object);
    if (!base) return std::nullopt;
    const View ob(object, *base);
    if (ob.at<uint32_t>(4) & 0x400) return std::nullopt;                       // 0x5BAC5E
    if (ob.at<uint8_t>(0x74) == 0 && ob.at<uint32_t>(0x64) != 0) return std::nullopt; // 0x5BAA53: anim graph objects
    const int16_t fallback = ob.at<int16_t>(0xB8);                                 // 0x5BAD15
    const int32_t index = in.animation != -1 ? in.animation : fallback == -1 ? 0 : fallback;
    if (index < 0 || size_t(index) >= anim::animList(object).size()) return std::nullopt;
    return uint32_t(index);
}

void introMatrix(const Intro& in, float out[16]) {
    const float sx = std::sin(in.rotation[0]), cx = std::cos(in.rotation[0]), sy = std::sin(in.rotation[1]),
                cy = std::cos(in.rotation[1]), sz = std::sin(in.rotation[2]), cz = std::cos(in.rotation[2]);
    // R = Rx * Ry * Rz (column vectors), row-major r[row][col].
    const float r[3][3] = {
        {cy * cz, -cy * sz, sy},
        {sx * sy * cz + cx * sz, -sx * sy * sz + cx * cz, -sx * cy},
        {-cx * sy * cz + sx * sz, cx * sy * sz + sx * cz, cx * cy},
    };
    for (int c = 0; c < 3; ++c) {
        const float s = in.scaled() ? in.scale[c] : 1.0f;
        for (int row = 0; row < 3; ++row) out[c * 4 + row] = r[row][c] * s;
        out[c * 4 + 3] = 0;
    }
    for (int i = 0; i < 3; ++i) out[12 + i] = in.position[i];
    out[15] = 1;
}

} // namespace ou::formats
