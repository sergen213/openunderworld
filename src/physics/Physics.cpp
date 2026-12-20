// Object physics data (HInfo primitives, model markers, physical class) and the rigid-body scene on Jolt Physics.
// Evidence and the Havok -> Jolt mapping: docs/formats/PHYSICS.md.
#include "physics/Physics.hpp"

#include "formats/Formats.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/TransformedShape.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/StateRecorderImpl.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

namespace ou::physics {
namespace {

using cdc::FormatError;

template <class T> T at(const cdc::Section& s, size_t off) {
    if (off > s.data.size() || s.data.size() - off < sizeof(T)) throw FormatError("physics: read past section end");
    T v;
    std::memcpy(&v, s.data.data() + off, sizeof v);
    return v;
}
vec3 vec(const cdc::Section& s, size_t off) { return {at<float>(s, off), at<float>(s, off + 4), at<float>(s, off + 8)}; }
quat quatXyzw(const cdc::Section& s, size_t off) {
    return glm::normalize(quat(at<float>(s, off + 12), at<float>(s, off), at<float>(s, off + 4), at<float>(s, off + 8)));
}
mat3 diag(float a, float b, float c) { return mat3(a, 0, 0, 0, b, 0, 0, 0, c); }

// HInfo (segment +0x3C): {u32 count, ptr list} pairs; slot 0 spheres, 1 boxes, 2 markers, 3 capsules.
constexpr uint32_t kSphereStride = 0x24, kBoxStride = 0x50, kCapsuleStride = 0x40;

void readHInfo(const cdc::Section& m, uint32_t h, int segment, std::vector<Prim>& out, std::vector<HMarker>& markers) {
    auto list = [&](int slot, uint32_t stride, auto&& one) {
        const uint32_t n = at<uint32_t>(m, h + 8 * slot);
        const auto p = cdc::internalPointer(m, h + 8 * slot + 4);
        if (!n || !p) return;
        if (n > 4096) throw FormatError("physics: HInfo count " + std::to_string(n));
        for (uint32_t i = 0; i < n; ++i) {
            Prim pr;
            pr.segment = segment;
            one(*p + stride * i, pr);
            out.push_back(pr);
        }
    };
    auto head = [&](uint32_t off, Prim& p) { for (int k = 0; k < 4; ++k) p.head[k] = at<uint8_t>(m, off + k); };
    list(0, kSphereStride, [&](uint32_t o, Prim& p) { // tru.exe mass 0x48E330 PHYSICS_AddPrimitiveMass type 1
        p.kind = PrimKind::Sphere;
        head(o, p);
        p.id = at<uint16_t>(m, o + 4), p.radius = at<uint16_t>(m, o + 6);
        p.pos = {at<int16_t>(m, o + 8), at<int16_t>(m, o + 10), at<int16_t>(m, o + 12)};
        p.mass = at<uint16_t>(m, o + 0x14), p.damage = at<int16_t>(m, o + 0x1C), p.blast = at<int8_t>(m, o + 0x18);
        p.buoyancy = at<int8_t>(m, o + 0x16), p.flow = at<int8_t>(m, o + 0x17);
    });
    list(1, kBoxStride, [&](uint32_t o, Prim& p) { // type 5
        p.kind = PrimKind::Box;
        p.size = vec(m, o), p.pos = vec(m, o + 0x10), p.rot = quatXyzw(m, o + 0x20);
        head(o + 0x30, p);
        p.id = at<uint16_t>(m, o + 0x34), p.mass = at<uint16_t>(m, o + 0x36), p.damage = at<int16_t>(m, o + 0x3E);
        p.blast = at<int8_t>(m, o + 0x3A), p.buoyancy = at<int8_t>(m, o + 0x38), p.flow = at<int8_t>(m, o + 0x39);
    });
    list(3, kCapsuleStride, [&](uint32_t o, Prim& p) { // type 10
        p.kind = PrimKind::Capsule;
        p.pos = vec(m, o), p.rot = quatXyzw(m, o + 0x10);
        head(o + 0x20, p);
        p.id = at<uint16_t>(m, o + 0x24), p.radius = at<uint16_t>(m, o + 0x26), p.length = at<uint16_t>(m, o + 0x28);
        p.mass = at<uint16_t>(m, o + 0x2A), p.damage = at<int16_t>(m, o + 0x32), p.blast = at<int8_t>(m, o + 0x2E);
        p.buoyancy = at<int8_t>(m, o + 0x2C), p.flow = at<int8_t>(m, o + 0x2D);
    });
    // Slot 2 markers (tru.exe 0x46DA20 Instance_GetHInfoMarkerMatrix, HInfo primitive type 8): +4 u16 id, +8 float3 position, +0x14 rot float3 Euler.
    const uint32_t nm = at<uint32_t>(m, h + 16);
    if (const auto p = cdc::internalPointer(m, h + 20); nm && p && nm <= 4096)
        for (uint32_t i = 0; i < nm; ++i) {
            const uint32_t o = *p + 0x20 * i;
            markers.push_back({segment, at<uint16_t>(m, o + 4), vec(m, o + 8), vec(m, o + 0x14), at<uint16_t>(m, o + 6)});
        }
}

// Engagement set {id, -> 0x8C-byte records, count} at `set` in the object section; nullopt past its end.
std::optional<EngagementSet> engagementSetAt(const cdc::Section& ob, uint32_t set) {
    if (size_t(set) + 12 > ob.data.size()) return std::nullopt;
    const auto u32 = [&](uint32_t off) { return off + 4 <= ob.data.size() ? at<uint32_t>(ob, off) : 0u; };
    const auto f32 = [&](uint32_t off) { return off + 4 <= ob.data.size() ? at<float>(ob, off) : 0.0f; };
    constexpr float kCm = 3.1605f; // tru.exe's engagement units per centimetre
    EngagementSet out{int32_t(u32(set)), {}};
    const auto recs = cdc::internalPointer(ob, set + 4);
    for (uint32_t r = 0; recs && r < u32(set + 8) && r < 32; ++r) {
        const uint32_t q = *recs + 0x8C * r;
        if (q + 0x8C > ob.data.size()) break;
        Engagement g;
        g.kind = int32_t(u32(q)), g.segment = int32_t(u32(q + 4)), g.shape = int32_t(u32(q + 0x10));
        g.centre = vec3(f32(q + 0x14), f32(q + 0x18), f32(q + 0x1C)) * kCm;
        g.radius = f32(q + 0x20) * kCm, g.height = f32(q + 0x24) * kCm;
        g.heading = glm::radians(f32(q + 0x28)), g.half = glm::radians(f32(q + 0x2C));
        g.poseType = int32_t(u32(q + 0x30)), g.poseMarker = int32_t(u32(q + 0x34));
        g.poseOffset = vec3(f32(q + 0x38), f32(q + 0x3C), f32(q + 0x40)) * kCm;
        g.poseDistance = f32(q + 0x38);
        g.useDistance = f32(q + 0x44), g.facing = glm::radians(f32(q + 0x48));
        g.settleFrames = int32_t(u32(q + 0x4C)), g.noAlign = int32_t(u32(q + 0x50));
        g.iconObject = at<uint16_t>(ob, q + 0x54);
        g.iconOffset = vec3(f32(q + 0x58), f32(q + 0x5C), f32(q + 0x60)) * kCm, g.iconLocal = u32(q + 0x64) != 0;
        g.clearance = u32(q + 0x68) != 0;
        if (const auto ids = cdc::internalPointer(ob, q + 0x6C))
            for (uint32_t k = 0; k < u32(q + 0x70) && k < 16 && *ids + 2 * k + 2 <= ob.data.size(); ++k)
                g.needs.push_back(at<uint16_t>(ob, *ids + 2 * k));
        out.records.push_back(std::move(g));
    }
    return out;
}

} // namespace

std::optional<mat4> ObjectPhysics::frame(int field) const {
    const auto seg = [&](int s) { return s >= 0 && size_t(s) < segments.size() ? std::optional(segments[size_t(s)]) : std::nullopt; };
    if (field >= 0) return seg(field);
    for (const HMarker& m : hmarkers)
        if (m.id == -field)
            if (const auto s = seg(m.segment)) {
                const quat q = glm::angleAxis(m.rot.x, vec3(1, 0, 0)) * glm::angleAxis(m.rot.y, vec3(0, 1, 0)) * glm::angleAxis(m.rot.z, vec3(0, 0, 1));
                mat4 r = glm::mat4_cast(q);
                r[3] = glm::vec4(m.pos, 1);
                return *s * r;
            }
    return std::nullopt;
}

std::optional<EngagementSet> loadEngagementSet(const cdc::Drm& d, uint32_t offset) {
    const auto base = formats::objectBaseSection(d);
    if (!base) return std::nullopt;
    return engagementSetAt(d.sections[*base], offset);
}

std::vector<RigidJoint> loadRigidJoints(const cdc::Drm& d) {
    const auto base = formats::objectBaseSection(d);
    if (!base) return {};
    const auto& ob = d.sections[*base];
    const auto p = cdc::internalPointer(ob, 0xC8);
    if (!p || *p + 0x34 > ob.data.size() || at<uint16_t>(ob, *p + 4) != 0xB00B || at<uint16_t>(ob, *p + 2) != kClassRigidBody) return {};
    const auto records = cdc::internalPointer(ob, *p + 0x2C);
    const uint32_t count = at<uint32_t>(ob, *p + 0x30);
    if (!records || !count) return {};
    if (*records > ob.data.size() || count > (ob.data.size() - *records) / 0x68) throw FormatError("physics: bad rigid joint list");
    const auto ps = cdc::sectionPointers(d, uint32_t(*base));
    std::vector<RigidJoint> out(count);
    for (uint32_t i = 0; i < count; ++i) {
        const auto r = *records + 0x68 * i;
        auto& j = out[i];
        j.marker = at<uint32_t>(ob, r);
        // 0x6B6440 RigidObject_CreatePhysics: +0x34 bits 0..2 enable limits, 3..5 enable motors.
        const auto flags = at<uint32_t>(ob, r + 0x34);
        for (uint32_t a = 0; a < 3; ++a) {
            const auto k = r + a * 8;
            j.axes[a] = {at<float>(ob, k + 4), at<float>(ob, k + 8), (flags & (1u << a)) != 0,
                         {at<float>(ob, k + 0x1C), at<float>(ob, k + 0x20), (flags & (8u << a)) != 0}};
        }
        j.soundAt = at<uint8_t>(ob, r + 0x61);
        if (const auto s = ps.find(r + 0x64); s != ps.end()) j.sound = s->second;
    }
    return out;
}

ObjectPhysics loadObjectPhysics(const cdc::Drm& d, uint32_t model) {
    ObjectPhysics o;
    const auto base = formats::objectBaseSection(d);
    if (!base) return o;
    const auto& ob = d.sections[*base];
    o.oflags = at<uint32_t>(ob, 0);
    o.oflags2 = at<uint32_t>(ob, 4);
    std::optional<uint32_t> attachment;
    if (const auto p = cdc::internalPointer(ob, 0xC8); p && *p + 6 <= ob.data.size() && at<uint16_t>(ob, *p + 4) == 0xB00B) {
        o.physClass = at<uint16_t>(ob, *p + 2);
        // A class 34 assembly's models can have different stops, drives and SoundPlex nodes.
        if (o.physClass == kClassRigidBody)
            if (const auto joints = loadRigidJoints(d); model < joints.size()) {
                const auto& j = joints[model];
                o.jointLimit = ObjectPhysics::Limit{j.axes[0].lo, j.axes[0].hi};
                o.jointLimitOn = j.axes[0].limited;
                o.jointMotor = j.axes[0].motor;
                o.jointSoundAt = j.soundAt;
                o.jointSound = j.sound;
            }
        // Class 34 has its default engagement set at +0x20 (ca_rb_active_throne_b, id -1).
        if (o.physClass == kClassRigidBody && *p + 0x24 <= ob.data.size())
            if (const auto set = cdc::internalPointer(ob, *p + 0x20))
                if (auto parsed = engagementSetAt(ob, *set)) o.engagements.push_back(std::move(*parsed));
        // Engagement sets (tru.exe 0x6C2530 AnimGraphObject_MessageHandler / 0x6B5890 Portable_MessageHandler messages 0x23 / 0x1B1 pick one): {id, -> 0x8C-byte records,
        // count}, 12 bytes each, at +0x68 engagementSets / +0x6C on anim-graph objects (class 6) and +0xA8 portableEngagementSets / +0xAC on portables (50).
        const uint32_t lo = o.physClass == 50 ? 0xA8 : 0x68;
        if (const auto list = cdc::internalPointer(ob, *p + lo); o.physClass != kClassRigidBody && list && *p + lo + 8 <= ob.data.size() && at<uint32_t>(ob, *p + lo + 4) <= 32)
            for (uint32_t i = 0; i < at<uint32_t>(ob, *p + lo + 4); ++i)
                if (auto set = engagementSetAt(ob, *list + 12 * i)) o.engagements.push_back(std::move(*set));
        // Class 6 without a list (the switches: *_ei_switch_*, *_ei_wall_switch_*): the default set stored in the
        // record itself at +0x70 defaultEngagementSet {id -1, -> records, count} — one kind-8 "use" record each [O data, survey of the
        // switches].
        if (o.physClass == 6 && o.engagements.empty() && *p + 0x7C <= ob.data.size() && at<uint32_t>(ob, *p + 0x78) >= 1 &&
            at<uint32_t>(ob, *p + 0x78) <= 32 && cdc::internalPointer(ob, *p + 0x74))
            if (auto set = engagementSetAt(ob, *p + 0x70); set && !set->records.empty()) o.engagements.push_back(std::move(*set));
        if (o.physClass == 6) {
            attachment = cdc::internalPointer(ob, *p + 0x3C);
            if (attachment && *attachment < ob.data.size()) o.attachMarker = ob.data[*attachment];
        }
    }
    // Models: ObjectBase +0xA0 numModels_A0 u16 count, +0xA4 -> resource refs of the model DTPs (formats::objectRenderModels).
    const auto ptrs = cdc::sectionPointers(d, *base);
    const auto lp = ptrs.find(0xA4);
    if (at<uint16_t>(ob, 0xA0) <= model || lp == ptrs.end()) return o;
    const auto& list = d.sections[lp->second.section];
    if (cdc::resourceRefType(list, lp->second.offset + 4 * model) != int(cdc::SectionType::DtpData)) return o;
    const uint32_t modelId = at<uint32_t>(list, lp->second.offset + 4 * model);
    const auto m = std::find_if(d.sections.begin(), d.sections.end(), [&](const cdc::Section& s) {
        return s.type == cdc::SectionType::DtpData && s.id == modelId;
    });
    if (m == d.sections.end()) throw FormatError("physics: model DTP " + std::to_string(modelId) + " missing");
    // dtp Model: +4 segment count, +0xC segments (0x40: pivot +0x20, parent +0x38, HInfo +0x3C), +0x38/+0x3C markers.
    const uint32_t nseg = at<uint32_t>(*m, 4);
    const auto segs = cdc::internalPointer(*m, 0xC);
    if (nseg > 4096 || (nseg && !segs)) throw FormatError("physics: bad segment list");
    for (uint32_t k = 0; k < nseg; ++k) {
        const uint32_t s = *segs + 0x40 * k;
        const int32_t parent = at<int32_t>(*m, s + 0x38);
        if (parent >= int32_t(k)) throw FormatError("physics: segment parent out of order");
        o.segments.push_back((parent >= 0 ? o.segments[parent] : mat4(1)) * glm::translate(mat4(1), vec(*m, s + 0x20)));
        if (const auto h = cdc::internalPointer(*m, s + 0x3C)) readHInfo(*m, *h, int(k), o.prims, o.hmarkers);
    }
    if (nseg) o.boxMin = vec(*m, *segs), o.boxMax = vec(*m, *segs + 0x10);
    const uint32_t nm = at<uint32_t>(*m, 0x38);
    if (const auto mk = cdc::internalPointer(*m, 0x3C); mk && nm < 4096)
        for (uint32_t i = 0; i < nm; ++i) {
            const uint32_t q = *mk + 0x30 * i;
            o.markers.push_back({vec(*m, q), vec(*m, q + 0x10), at<uint32_t>(*m, q + 0x20), at<int32_t>(*m, q + 0x24)});
        }
    // 0x6C22A0 passes the class-6 attach record itself to 0x6B6440, not a class-34 joint array.
    // Only a sliding marker has linear stops and a drive along marker Z.
    if (attachment && size_t(o.attachMarker) < o.markers.size() && o.markers[size_t(o.attachMarker)].kind == 2) {
        const auto r = *attachment;
        if (size_t(r) + 0x68 > ob.data.size()) throw FormatError("physics: bad receptacle joint");
        const auto flags = at<uint32_t>(ob, r + 0x34);
        if (!(flags & 0x200)) {
            o.jointLimit = ObjectPhysics::Limit{at<float>(ob, r + 4), at<float>(ob, r + 8)};
            o.jointLimitOn = (flags & 1) != 0;
            o.jointMotor = {at<float>(ob, r + 0x1C), at<float>(ob, r + 0x20), (flags & 8) != 0};
            o.jointSoundAt = at<uint8_t>(ob, r + 0x61);
            if (const auto s = ptrs.find(r + 0x64); s != ptrs.end()) o.jointSound = s->second;
        }
    }
    const uint32_t nmu = m->data.size() >= 0x5C ? at<uint32_t>(*m, 0x54) : 0;
    if (const auto mu = nmu ? cdc::internalPointer(*m, 0x58) : std::nullopt; mu && nmu < 256)
        for (uint32_t i = 0; i < nmu; ++i) {
            const uint32_t q = *mu + 0x5C * i;
            const uint8_t type = at<uint8_t>(*m, q + 0x33);
            const uint32_t flags = at<uint32_t>(*m, q + 0x28);
            const auto pl = cdc::internalPointer(*m, q + 0x58);
            if (!type || !pl || (flags ? flags : collision::markupFlags(type)) & 0x80000000u) continue; // disabled [O 0x5CE4F0]
            const uint32_t n = at<uint32_t>(*m, *pl);
            if (n < 2 || n > 1024) continue;
            collision::Markup k;
            k.type = type, k.id = at<uint16_t>(*m, q + 0x2E), k.mud = flags; // 0: collision::mud derives them
            for (uint32_t j = 0; j < n; ++j) k.points.push_back(vec(*m, *pl + 0x10 + 0x10 * j));
            // the box (+0x34 centre, +0x40 boxMin / +0x4C boxMax min / max corner from it), in the segment's space like the points
            k.centre = vec(*m, q + 0x34), k.boxMin = vec(*m, q + 0x40), k.boxMax = vec(*m, q + 0x4C);
            o.markup.push_back(std::move(k));
            o.markupSegment.push_back(at<int16_t>(*m, q + 0x30));
        }
    const uint32_t nft = m->data.size() >= 0x64 ? at<uint32_t>(*m, 0x5C) : 0;
    if (const auto ft = nft ? cdc::internalPointer(*m, 0x60) : std::nullopt; ft && nft < 256 && *ft + 0x20 * size_t(nft) <= m->data.size())
        for (uint32_t i = 0; i < nft; ++i) {
            const uint32_t q = *ft + 0x20 * i;
            o.features.push_back({int(at<uint16_t>(*m, q)), at<uint16_t>(*m, q + 2), vec(*m, q + 4)});
        }
    return o;
}

// ObjectBase +0x78 hasRagdoll != 0: +0x7C ragdoll -> {+4 mass, +8 radius scale, +0x2C bones, +0x30 boneCount count (at most 24, 0x4F1920 Ragdoll_Build /
// 0x4F0B40 Ragdoll_CreateBoneBodyAndJoint)}, 0x78-byte bones read by 0x4F1390 Ragdoll_ReadBone (layout: RagdollBone).
std::optional<RagdollDef> loadRagdoll(const cdc::Drm& d) {
    const auto base = formats::objectBaseSection(d);
    if (!base || !at<uint32_t>(d.sections[*base], 0x78)) return std::nullopt;
    const auto ptrs = cdc::sectionPointers(d, *base);
    const auto rec = ptrs.find(0x7C);
    if (rec == ptrs.end()) return std::nullopt;
    const auto& s = d.sections[rec->second.section];
    const uint32_t r = rec->second.offset, n = at<uint32_t>(s, r + 0x30);
    if (n > 24) throw FormatError("physics: ragdoll of " + std::to_string(n) + " bones");
    const auto inner = cdc::sectionPointers(d, rec->second.section);
    const auto list = inner.find(r + 0x2C);
    if (!n || list == inner.end()) return std::nullopt;
    const auto& ls = d.sections[list->second.section];
    RagdollDef def{at<float>(s, r + 4), at<float>(s, r + 8), {}};
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t b = list->second.offset + 0x78 * i;
        RagdollBone o;
        const int16_t start = at<int16_t>(ls, b + 4), alt = at<int16_t>(ls, b + 6), end = at<int16_t>(ls, b + 0x14);
        o.segment = alt >= 0 ? alt : start;
        o.endSegment = end >= 0 ? end : start;
        o.startOffset = vec(ls, b + 8), o.endOffset = vec(ls, b + 0x18);
        o.parent = at<int32_t>(ls, b + 0x24);
        if (o.parent >= int(i)) throw FormatError("physics: ragdoll bone parent out of order");
        o.massShare = at<float>(ls, b + 0x28), o.radius = at<float>(ls, b + 0x2C) * def.radiusScale;
        o.joint = at<int32_t>(ls, b + 0x38);
        o.pivot = vec(ls, b + 0x3C), o.axis1 = vec(ls, b + 0x48), o.axis2 = vec(ls, b + 0x54);
        for (int k = 0; k < 5; ++k) o.limits[k] = at<float>(ls, b + 0x60 + 4 * k);
        o.friction = std::max(at<float>(ls, b + 0x74), 0.01f);
        def.bones.push_back(o);
    }
    return def;
}

std::shared_ptr<const collision::CollisionMesh> solidShape(const ObjectPhysics& o, int segment, bool instance) {
    auto shape = std::make_shared<collision::CollisionMesh>();
    const uint8_t mask = (instance ? (o.oflags & 0x10 ? kObjectMask : 0) : kObjectMask) | (o.oflags & 2 ? kCameraObjectMask : 0) |
                         (o.oflags & 8 ? kSightObjectMask : 0);
    if (!mask) return nullptr;
    for (const auto& p : o.prims) {
        if (p.segment != segment || !p.solid()) continue;
        if (instance && p.kind == PrimKind::Sphere && p.head[2] == 2) continue; // 0x496CB0 skips these spheres
        // ponytail: spheres/capsules as their bounding boxes; exact shapes when a curved prim must block precisely.
        const vec3 size = p.kind == PrimKind::Box      ? p.size
                          : p.kind == PrimKind::Sphere ? vec3(2 * p.radius)
                                                       : vec3(2 * p.radius, 2 * p.radius, p.length + 2 * p.radius);
        const size_t first = shape->faces.size();
        collision::addBox(*shape, glm::translate(mat4(1), p.pos) * glm::mat4_cast(p.rot), size, mask);
        // 0x5D3AF0: translate primitive flags into the equivalent terrain flags
        // for slide surfaces (0x5DD356) and the rappel exclusion (0x739488).
        const uint16_t flags = (p.head[1] & 2 ? 0x04 : 0) | (p.head[1] & 8 ? 0x40 : 0) | (p.head[0] & 0x40 ? 0x200 : 0);
        if (flags) for (size_t i = first; i < shape->faces.size(); ++i) shape->faces[i].clientFlags = flags;
    }
    if (shape->faces.empty()) return nullptr;
    shape->build();
    return shape;
}

MassProps massProps(const ObjectPhysics& o) {
    struct Part { float m; vec3 c; mat3 i; };
    std::vector<Part> parts;
    for (const auto& p : o.prims) {
        if (!p.mass) continue;
        const float m = p.mass;
        mat3 i;
        if (p.kind == PrimKind::Box) { // 0x4E9100 MassProps_SetBoxInertia: each side at least 0.2 x the longest
            const float lo = 0.2f * std::max({p.size.x, p.size.y, p.size.z});
            const vec3 s = glm::max(p.size, vec3(lo));
            i = diag(m * (s.y * s.y + s.z * s.z) / 12, m * (s.x * s.x + s.z * s.z) / 12, m * (s.x * s.x + s.y * s.y) / 12);
        } else if (p.kind == PrimKind::Sphere) { // 0x4DC770 MassProps_SetSphere
            i = diag(0.4f * m * p.radius * p.radius, 0.4f * m * p.radius * p.radius, 0.4f * m * p.radius * p.radius);
        } else { // 0x4E9230 MassProps_SetCapsuleInertia: cylinder + two hemispheres, radius at least 0.2 x length
            const float h = p.length, r = std::max(p.radius, 0.2f * h);
            const float cyl = r * 3.1415927f * r * h, hemi = r * 0.6666667f * r * r, vol = cyl + 2 * hemi;
            const float mc = m * cyl / vol, mh = m * hemi / vol, d = h * 0.5f + r * 0.375f;
            const float ixy = mh * 0.259375f * r * r * 2 + h * mc * h / 12 + mc * 0.25f * r * r + d * d * mh * 2;
            const float iz = 2 * (r * r * mh * 0.4f) + mc * 0.5f * r * r;
            i = diag(ixy, ixy, iz);
        }
        const mat4 seg = p.segment < int(o.segments.size()) ? o.segments[p.segment] : mat4(1);
        const mat3 r = mat3(seg) * glm::mat3_cast(p.rot);
        parts.push_back({m, vec3(seg * glm::vec4(p.pos, 1)), r * i * glm::transpose(r)});
    }
    MassProps out;
    for (const auto& p : parts) out.mass += p.m, out.com += p.m * p.c;
    if (out.mass <= 0) return out;
    out.com /= out.mass;
    out.inertia = mat3(0);
    for (const auto& p : parts) { // parallel axis theorem
        const vec3 d = p.c - out.com;
        out.inertia += p.i + p.m * (glm::dot(d, d) * mat3(1) - glm::outerProduct(d, d));
    }
    return out;
}

mat4 Body::model() const { return glm::translate(mat4(1), pos) * glm::mat4_cast(rot) * glm::translate(mat4(1), -com); }

// ---- Jolt scene -----------------------------------------------------------------------------------------------------
namespace {

constexpr float kM = 1.0f / kUnitsPerMetre;
constexpr float kFrame = 30.0f;  // tru.exe joint units are per 30 Hz frame
constexpr float kLooseDamping = 0.01f * kFrame;
// 0x4EFB20 damps the old velocity before applying forces. Jolt also damps
// this step's external impulse and gravity, so compensate both increments.
float multibodyForceScale(float dt) {
    const float retained = 1.0f - kLooseDamping * dt;
    return retained > 0 ? 1.0f / retained : 1.0f;
}
float multibodyGravityFactor(float dt) {
    return (3.0f / kJointGravity) * multibodyForceScale(dt); // 0x496360 sets -3 through 0x4E9BC0
}
constexpr float kJoint3Friction = 0.2f; // a three-axis joint body on the floor: Jolt's default, as it was made before
constexpr float kSolver = 60.0f; // [I] motor impulse bounds are per 1/60 s solver step (PHYSICS.md "Uber joints")
enum : JPH::ObjectLayer { kLayerJoint, kLayerSolid, kLayerLoose, kLayerVehicle, kLayerPlate, kLayerLara, kLayerHeavy, kLayerRope, kLayerRail,
                          kLayerNonVehicleTerrain, kLayerVehicleTerrain, kLayers };

JPH::Vec3 J(vec3 v) { return {v.x, v.y, v.z}; }
JPH::Vec3 Jm(vec3 p) { return J(p * kM); } // game units -> metres
JPH::Quat J(quat q) { return {q.x, q.y, q.z, q.w}; }
vec3 G(JPH::Vec3 v) { return {v.GetX(), v.GetY(), v.GetZ()}; }
quat G(JPH::Quat q) { return {q.GetW(), q.GetX(), q.GetY(), q.GetZ()}; }
vec3 perpendicular(vec3 a) { return glm::normalize(glm::cross(a, std::abs(a.x) < 0.9f ? vec3(1, 0, 0) : vec3(0, 1, 0))); }
float wrap(float a) { return a - 6.2831853f * std::floor((a + 3.14159265f) / 6.2831853f); } // [-pi, pi)

void initJolt() {
    static const bool once = [] {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
        return true;
    }();
    (void)once;
}

// A world-fixed one-degree-of-freedom Jolt constraint (hinge or slider) of one body. Jolt wants its limits around 0
// (hinge limits within ±π), so our coordinate q (rad / m) = Jolt's value + ref; Impl::limits moves ref (rebuilding the
// constraint) when the data's limits leave it, as a locked joint (lo == hi != 0) does.
struct Axis {
    bool hinge = false;
    vec3 pivot{0}, axis{0, 0, 1}; // world, game units
    JPH::BodyID body;
    JPH::BodyID carrier;
    JPH::RVec3 carrierZero = JPH::RVec3::sZero();
    JPH::Ref<JPH::TwoBodyConstraint> c;
    float ref = 0;
    JPH::RVec3 pos0;   // the body's pose at coordinate 0 (constraints are built from poses derived from it)
    JPH::Quat rot0;
    JPH::HingeConstraint* h() const { return static_cast<JPH::HingeConstraint*>(c.GetPtr()); }
    JPH::SliderConstraint* s() const { return static_cast<JPH::SliderConstraint*>(c.GetPtr()); }
    float q() const { return ref + (hinge ? h()->GetCurrentAngle() : s()->GetCurrentPosition()); }
};

// follower = ratio * driver + offset for a pair of 1-DOF joints (tru.exe 0x4E17B0 LinkJoint_Init, 0x4E1FF0): Jolt's gear and
// rack-and-pinion parts cover hinge-hinge and hinge-slider but not slider-slider (the l4 grapple post's 2 -> 2 link).
// Both bodies are dynamic and their axes fixed in the world (each sits on a world-fixed hinge or slider).
class LinkConstraint final : public JPH::TwoBodyConstraint {
public:
    struct Side { const Axis* joint; bool hinge; JPH::Vec3 axis; };
    struct Settings final : JPH::TwoBodyConstraintSettings {
        JPH::TwoBodyConstraint* Create(JPH::Body&, JPH::Body&) const override { return nullptr; }
    };
    LinkConstraint(JPH::Body& a, JPH::Body& b, Side da, Side db, float ratio, float offset)
        : TwoBodyConstraint(a, b, Settings{}), a_(da), b_(db), r_(ratio), offset_(offset) {}
    void setDriverAngle(float x) { driverAngle_ = x; }
    JPH::EConstraintSubType GetSubType() const override { return JPH::EConstraintSubType::User1; }
    void NotifyShapeChanged(const JPH::BodyID&, JPH::Vec3Arg) override {}
    void SetupVelocityConstraint(float) override {
        ka_ = response(*mBody1, a_), kb_ = response(*mBody2, b_);
        const float k = r_ * r_ * dot(a_, ka_) + dot(b_, kb_);
        mass_ = k > 0 ? 1 / k : 0;
    }
    void ResetWarmStart() override { total_ = 0; }
    void WarmStartVelocityConstraint(float ratio) override { total_ *= ratio, apply(total_, false); }
    bool SolveVelocityConstraint(float) override {
        if (mass_ == 0) return false;
        const float lambda = -mass_ * (r_ * speed(*mBody1, a_) - speed(*mBody2, b_));
        total_ += lambda;
        return apply(lambda, false);
    }
    bool SolvePositionConstraint(float, float baumgarte) override {
        // A hinge reports one revolution. Preserve the driver's turn count before
        // applying a non-integral ratio, otherwise crossing pi jumps the follower.
        float driver = position(a_);
        if (a_.hinge && std::abs(r_) != 1.0f)
            driver = driverAngle_ + wrap(driver - wrap(driverAngle_));
        float c = r_ * driver + offset_ - position(b_);
        if (b_.hinge) c = wrap(c);
        if (c == 0 || mass_ == 0) return false;
        return apply(-mass_ * baumgarte * c, true);
    }
    JPH::Ref<JPH::ConstraintSettings> GetConstraintSettings() const override { return new Settings; }
    JPH::Mat44 GetConstraintToBody1Matrix() const override { return JPH::Mat44::sIdentity(); }
    JPH::Mat44 GetConstraintToBody2Matrix() const override { return JPH::Mat44::sIdentity(); }
    void SaveState(JPH::StateRecorder& s) const override { TwoBodyConstraint::SaveState(s), s.Write(total_); }
    void RestoreState(JPH::StateRecorder& s) override { TwoBodyConstraint::RestoreState(s), s.Read(total_); }
#ifdef JPH_DEBUG_RENDERER
    void DrawConstraint(JPH::DebugRenderer*) const override {}
#endif

private:
    static JPH::Vec3 response(const JPH::Body& b, const Side& s) { // M^-1 J for the side's row
        return s.hinge ? b.GetMotionProperties()->MultiplyWorldSpaceInverseInertiaByVector(b.GetRotation(), s.axis)
                       : b.GetMotionProperties()->GetInverseMass() * s.axis;
    }
    static float dot(const Side& s, JPH::Vec3 k) { return s.axis.Dot(k); }
    static float speed(const JPH::Body& b, const Side& s) { return s.axis.Dot(s.hinge ? b.GetAngularVelocity() : b.GetLinearVelocity()); }
    static float position(const Side& s) { return s.joint->q(); }
    bool apply(float lambda, bool position) {
        if (lambda == 0) return false;
        const auto one = [&](JPH::Body& b, const Side& s, JPH::Vec3 k, float l) {
            if (position) s.hinge ? b.AddRotationStep(l * k) : b.AddPositionStep(l * k);
            else if (s.hinge) b.GetMotionProperties()->AddAngularVelocityStep(l * k);
            else b.GetMotionProperties()->AddLinearVelocityStep(l * k);
        };
        one(*mBody1, a_, ka_, r_ * lambda), one(*mBody2, b_, kb_, -lambda);
        return true;
    }
    Side a_, b_;
    float r_, offset_, driverAngle_ = 0, mass_ = 0, total_ = 0;
    JPH::Vec3 ka_ = JPH::Vec3::sZero(), kb_ = JPH::Vec3::sZero();
};

JPH::RefConst<JPH::Shape> made(const JPH::ShapeSettings& s) {
    auto r = s.Create();
    return r.IsValid() ? r.Get() : nullptr;
}

// Triangles of `mesh` (each vertex through `to`, then in metres) as a Jolt mesh shape; null without triangles.
// `faces`: each triangle keeps its face index as Jolt per-triangle user data (Scene::castSegments; kept apart from the
// bodies' shapes, whose sanitising would otherwise keep duplicate triangles that differ only in it).
// 0x462ED2/0x462ED7: a zero face mask or 0x40 adjacency flag excludes the triangle before
// narrow phase. Preserve class 11's separate group predicate for both chassis and wheel rays.
bool vehicleFace(const collision::Face& f) {
    return !(f.rays & collision::kSkipVehicle) && !(f.flags & 0x40) && (f.mask || (f.rays & collision::kVehicleOnly));
}

JPH::RefConst<JPH::Shape> meshShape(const collision::CollisionMesh& mesh, const mat4& to, bool faces = false, bool vehicle = false) {
    JPH::VertexList v;
    JPH::IndexedTriangleList t;
    v.reserve(mesh.vertices.size()), t.reserve(mesh.faces.size());
    for (const vec3& p : mesh.vertices) {
        const vec3 q = vec3(to * glm::vec4(p, 1)) * kM;
        v.push_back({q.x, q.y, q.z});
    }
    for (uint32_t i = 0; i < mesh.faces.size(); ++i) {
        const auto& f = mesh.faces[i];
        // TerrainGroup_SetEnabled (0x5C2440) also changes bit 8, tested for the bike at 0x69CEA3.
        if (!mesh.groupEnabledAt(f.group) || (vehicle && !vehicleFace(f))) continue;
        t.push_back({f.v[0], f.v[1], f.v[2], 0, faces ? i : 0u});
    }
    if (t.empty()) return nullptr;
    JPH::MeshShapeSettings s(std::move(v), std::move(t));
    s.mPerTriangleUserData = faces;
    return made(s);
}

// A loose body's collision: every primitive of its model, as tru.exe builds the rigid body from all of them (0x497270 Physics_BuildRigidBodyFromPrimitives;
// the flag bit we call solid gates Lara's collision only [I]), in its centre-of-mass frame; no primitives: a 20-unit
// ball resting on the model origin.
JPH::RefConst<JPH::Shape> looseShape(const ObjectPhysics& o, vec3 com) {
    // [O] tru.exe 0x48E710 Physics_CreatePrimShape makes a Havok shape of a primitive only with flag bit 0x100 (Prim::solid), and of a sphere
    // only when its third flag byte is not 2 (the motorcycle's wheel spheres). [I] Flag byte 0 bit 0x40 marks shapes that
    // do not rest on the world: ms_pt_weight_c's 0x40 sphere (r 104 round its 126-unit cube, flag 0x10) reaches 40 units
    // under the base its intros stand on [O data], so the weight lies on its cube and does not roll; the same byte is on
    // the poles' end sphere and the snake head's handle capsules. A body left without any shape keeps them all.
    const auto lands = [](const Prim& p) { return p.solid() && !(p.head[0] & 0x40) && !(p.kind == PrimKind::Sphere && p.head[2] == 2); };
    const bool any = std::ranges::any_of(o.prims, lands);
    JPH::StaticCompoundShapeSettings c;
    for (const Prim& p : o.prims) {
        if (any && !lands(p)) continue;
        const mat4 seg = p.segment < int(o.segments.size()) ? o.segments[size_t(p.segment)] : mat4(1);
        const mat4 f = seg * glm::translate(mat4(1), p.pos) * glm::mat4_cast(p.rot);
        quat r = glm::normalize(glm::quat_cast(mat3(f)));
        JPH::Ref<JPH::ShapeSettings> s;
        if (p.kind == PrimKind::Box) {
            const vec3 h = glm::max(p.size * (0.5f * kM), vec3(0.002f));
            s = new JPH::BoxShapeSettings(J(h), std::min(JPH::cDefaultConvexRadius, 0.5f * std::min({h.x, h.y, h.z})));
        } else if (p.kind == PrimKind::Capsule && p.length > 0) {
            s = new JPH::CapsuleShapeSettings(0.5f * p.length * kM, std::max(p.radius * kM, 0.002f));
            r = r * glm::angleAxis(1.5707964f, vec3(1, 0, 0)); // Jolt capsules run along Y, ours along Z [I]
        } else {
            s = new JPH::SphereShapeSettings(std::max(p.radius * kM, 0.002f));
        }
        s->mUserData = p.head[2]; // authored primitive category, also available on individual compound leaves
        c.AddShape(Jm(vec3(f[3]) - com), J(r), s);
    }
    if (c.mSubShapes.empty()) c.AddShape(Jm(vec3(0, 0, 20) - com), JPH::Quat::sIdentity(), new JPH::SphereShapeSettings(20 * kM));
    const auto shape = made(c);
    if (!shape) return new JPH::SphereShape(20 * kM);
    return made(JPH::OffsetCenterOfMassShapeSettings(-shape->GetCenterOfMass(), shape)); // the data's centre of mass
}

} // namespace

struct Scene::Impl {
    struct Init { Init() { initJolt(); } } init; // before any Jolt member allocates
    JPH::BroadPhaseLayerInterfaceTable layers{kLayers, 2};
    JPH::ObjectLayerPairFilterTable pairs{kLayers};
    std::optional<JPH::ObjectVsBroadPhaseLayerFilterTable> broad;
    JPH::TempAllocatorMalloc temp;
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    JPH::PhysicsSystem sys;
    JPH::BodyInterface* bi = nullptr;

    std::vector<JPH::BodyID> hingeBodies;             // Scene::bodies
    std::vector<std::unique_ptr<Axis>> hingeJoints;   // Scene::hinges

    struct JointE {
        uint64_t key;
        Joint1 j; // frame and body as created
        JPH::BodyID body;
        std::unique_ptr<Axis> ax;
        float x = 0, v = 0; // as last written back
        Joint1* live = nullptr;
        bool solid = false; // carries a rail-riding loose body's shape (Scene::Loose::rail)
        bool plate = false; // carries a pressure plate's collision (Scene::setPlates)
        bool plateChanged = false; // rebuild with its links in setJoints, not while constraints still refer to it
    };
    std::vector<JointE> joints;
    struct LinkE { JointLink l; JPH::Ref<LinkConstraint> c; };
    struct SwingE {
        uint64_t key, parent;
        Swing bind;
        JPH::BodyID body;
        vec3 com;
        JPH::Ref<JPH::TwoBodyConstraint> c;
        Swing* live = nullptr;
    };
    std::vector<SwingE> swings;
    SwingE makeSwing(const Suspension& s, const JointE& parent);
    // Three-axis joints (Scene::setJoints3): a translation-only body with the object's collision, key "f<key>".
    struct Joint3E {
        uint64_t key;
        const ObjectPhysics* physics;
        mat4 model;
        float mass;
        JPH::BodyID body;
        JPH::Ref<JPH::SixDOFConstraint> c;
        vec3 com0{0};       // world centre of mass at x = 0
        vec3 x{0}, v{0};    // as last written back
        Joint3* live = nullptr;
        float bodyMass = 1; // as the body was made
    };
    std::vector<Joint3E> joints3;
    Joint3E makeJoint3(uint64_t key, const Joint3& j);
    void placeJoint3(const Joint3E& e, vec3 x, vec3 v) {
        bi->SetPositionAndRotation(e.body, Jm(e.com0 + x), bi->GetRotation(e.body), JPH::EActivation::Activate);
        bi->SetLinearVelocity(e.body, Jm(v * kFrame));
    }
    void dropJoint3(Joint3E& e) { sys.RemoveConstraint(e.c), remove(e.body); }
    void driveJoint3(Joint3E& e, const Joint3& j);
    std::vector<LinkE> links;

    struct LooseE {
        int32_t id; JPH::BodyID body; vec3 com; const ObjectPhysics* physics = nullptr;
        vec3 knockedAt{0}; float clear = 0; // Scene::knock: where, and how far it must get before walls hold it again
        JPH::Ref<JPH::TwoBodyConstraint> hang; int32_t hangOn = 0; // Scene::Loose::hang, made
        bool settle = true; // made without a state (no velocity given, none restored): buoyancy starts it afloat
        bool offRail = false;
    };
    // A knocked body (Scene::knock; body user data 1) is held by the level's floors only (contact normal within 26
    // degrees of vertical [I]) until it is clear of where it was knocked: tru.exe's ring door leaf (494 wide in a
    // 485 .. 491 corridor, its foot 8 under the sill) yaws 0.6 rad within two frames of its squib and flies out of the
    // corridor [O runtime]; what lets its Havok body through the walls is not decoded [U]. Jolt holds the same leaf by
    // the corner it stands in (one contact 35 deep along (0, -0.54, 0.84)).
    struct Contacts final : JPH::ContactListener {
        JPH::ValidateResult OnContactValidate(const JPH::Body& a, const JPH::Body& b, JPH::RVec3Arg, const JPH::CollideShapeResult& r) override {
            // tru.exe 0x496360: class 11 vs terrain (0x69CE70) and rigid shapes (0x69CCF0) rejects category 9
            // (0x69CC90). The bike's two outboard capsules still contribute mass and meet actors (0x69CDF0).
            const bool bikeA = a.GetObjectLayer() == kLayerVehicle;
            if (bikeA || b.GetObjectLayer() == kLayerVehicle) {
                const auto layer = (bikeA ? b : a).GetObjectLayer();
                if (layer == kLayerVehicleTerrain || layer == kLayerSolid || layer == kLayerPlate || layer == kLayerHeavy || layer == kLayerRail) {
                    const auto& bike = bikeA ? a : b;
                    const auto id = bikeA ? r.mSubShapeID1 : r.mSubShapeID2;
                    // Accept only this leaf: a chassis contact must not enable its siblings for the body pair.
                    return bike.GetShape()->GetSubShapeUserData(id) == 9 ? JPH::ValidateResult::RejectContact : JPH::ValidateResult::AcceptContact;
                }
            }
            const auto solid = [](JPH::ObjectLayer l) { return l == kLayerSolid || l == kLayerNonVehicleTerrain; };
            const bool knockedA = a.GetUserData() == 1 && solid(b.GetObjectLayer());
            if (!knockedA && !(b.GetUserData() == 1 && solid(a.GetObjectLayer())))
                return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
            // The axis pushes B out of A. Keep support from below, not the underside of a lintel.
            const float z = r.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero()).GetZ();
            const bool floor = (knockedA ? -z : z) >= 0.9f;
            return floor ? JPH::ValidateResult::AcceptContact : JPH::ValidateResult::RejectContact;
        }
    } contacts;
    std::vector<LooseE> loose;
    struct VehicleE { int32_t id; const VehicleSpec* spec; JPH::BodyID body; vec3 com; JPH::Ref<JPH::VehicleConstraint> c; VehicleDrive drive; vec3 shift, kick; };
    std::vector<VehicleE> vehicles;
    // `query`: the face-indexed shape of castSegments (meshShape faces), built on its first query; `ok`: per face
    // whether it is collision::queryable with `okMask` (castSegments / SegmentCaster), built on the first query with it.
    struct QueryFaces { std::shared_ptr<const std::vector<uint8_t>> ok; int okMask = -1; };
    struct TerrainE {
        Terrain t;
        JPH::RefConst<JPH::Shape> shape;
        JPH::BodyID body;
        bool built = false;
        JPH::RefConst<JPH::Shape> query;
        QueryFaces faces{};
        const collision::Face* source = t.mesh ? t.mesh->faces.data() : nullptr;
        JPH::BodyID vehicleBody{};
        std::vector<bool> groups = t.mesh ? t.mesh->terrainGroupStates() : std::vector<bool>{};
    };
    std::vector<TerrainE> terrain;
    struct ProxyE { int32_t id; std::shared_ptr<const collision::CollisionMesh> shape; mat4 transform; JPH::BodyID body; JPH::RefConst<JPH::Shape> query; QueryFaces faces{}; };
    std::vector<ProxyE> proxies;
    std::vector<Weight> weights;          // Scene::setPlates, for the next step
    std::map<uint64_t, std::vector<collision::Dynamic>> plateMeshes; // Scene::setPlates: plate joint key -> collision
    std::optional<Character> character;   // Scene::setCharacter
    std::vector<Water> water;             // Scene::setWater
    void buoyancy(float dt);
    JPH::BodyID lara;                     // its proxy body (key "a")

    // Body IDs are ours, not Jolt's allocation order: the lowest free index (sequence 0), or the ID a restored state
    // gives the body's key (Scene::restore), so a loaded scene has the bodies, IDs and constraint order it was saved
    // with and Jolt's recorded state (velocities, contact cache, warm starts) applies bit for bit.
    std::vector<bool> used;
    std::map<std::string, JPH::BodyID> pendingIds; // restored key -> ID, until the body exists
    std::set<uint32_t> reserved;                   // their indices
    std::map<std::string, float> pendingRefs;      // restored constraint zeros (Axis::ref) by key
    std::map<int32_t, vec3> pendingKnocks;        // loose body origins for the temporary wall filter
    bool restored = false;
    std::unique_ptr<JPH::StateRecorderImpl> pending; // the recorded Jolt state, applied in the next step
    uint32_t pendingConstraints = 0;

    // Ragdolls (Scene::setRagdolls), by id: a body per bone (keys "r<id>.<bone>"), a joint per bone with a parent.
    struct RagdollE { int32_t id; std::vector<JPH::BodyID> bodies; std::vector<JPH::Ref<JPH::Constraint>> joints; std::vector<int> jointBones; };
    std::vector<RagdollE> ragdolls;
    void dropRagdoll(RagdollE& r) {
        for (auto& c : r.joints) sys.RemoveConstraint(c);
        for (auto& b : r.bodies) remove(b);
        r.joints.clear(), r.bodies.clear();
    }
    // Rope bends on loose bodies (Scene::setRopeBends), in order: a body each (keys "q<i>") pinned to its loose body.
    struct RopeE { int32_t on; JPH::BodyID body; JPH::Ref<JPH::TwoBodyConstraint> pin; vec3 force{0}; };
    std::vector<RopeE> rope;
    std::vector<LooseDrive> looseDrives; // Scene::setLooseDrives, for the next step
    void dropRope(RopeE& e) {
        if (e.pin) sys.RemoveConstraint(e.pin), e.pin = nullptr;
        remove(e.body);
    }

    JPH::BodyID add(const JPH::BodyCreationSettings& s, const std::string& key, JPH::EActivation act) {
        JPH::BodyID id;
        if (const auto it = pendingIds.find(key); it != pendingIds.end()) {
            id = it->second, reserved.erase(id.GetIndex()), pendingIds.erase(it);
        } else {
            uint32_t i = 0;
            // A fresh scene can have reservations beyond the end of used. A new body
            // must not take the ID of a saved collider that will be rebuilt later.
            while ((i < used.size() && used[i]) || reserved.contains(i)) ++i;
            id = JPH::BodyID(i, 0);
        }
        if (used.size() <= id.GetIndex()) used.resize(id.GetIndex() + 1);
        used[id.GetIndex()] = true;
        bi->CreateBodyWithID(id, s);
        bi->AddBody(id, act);
        return id;
    }

    Impl() {
        layers.MapObjectToBroadPhaseLayer(kLayerJoint, JPH::BroadPhaseLayer(1));
        layers.MapObjectToBroadPhaseLayer(kLayerRail, JPH::BroadPhaseLayer(1));
        layers.MapObjectToBroadPhaseLayer(kLayerSolid, JPH::BroadPhaseLayer(0));
        layers.MapObjectToBroadPhaseLayer(kLayerNonVehicleTerrain, JPH::BroadPhaseLayer(0));
        layers.MapObjectToBroadPhaseLayer(kLayerVehicleTerrain, JPH::BroadPhaseLayer(0));
        layers.MapObjectToBroadPhaseLayer(kLayerLoose, JPH::BroadPhaseLayer(1));
        layers.MapObjectToBroadPhaseLayer(kLayerVehicle, JPH::BroadPhaseLayer(1));
        layers.MapObjectToBroadPhaseLayer(kLayerPlate, JPH::BroadPhaseLayer(1));
        layers.MapObjectToBroadPhaseLayer(kLayerLara, JPH::BroadPhaseLayer(1));
        layers.MapObjectToBroadPhaseLayer(kLayerHeavy, JPH::BroadPhaseLayer(1));
        layers.MapObjectToBroadPhaseLayer(kLayerRope, JPH::BroadPhaseLayer(1)); // collides with nothing
        // three-axis joint bodies (the Thor pillars): on the terrain and the colliders, against loose bodies and each
        // other; not Lara's proxy (55 kg would shove a pillar she may not move without the gear)
        pairs.EnableCollision(kLayerSolid, kLayerHeavy), pairs.EnableCollision(kLayerLoose, kLayerHeavy);
        pairs.EnableCollision(kLayerHeavy, kLayerHeavy), pairs.EnableCollision(kLayerHeavy, kLayerVehicle);
        pairs.EnableCollision(kLayerSolid, kLayerLoose), pairs.EnableCollision(kLayerLoose, kLayerLoose);
        pairs.EnableCollision(kLayerRail, kLayerLoose); // the guide itself intersects its surrounding masonry
        pairs.EnableCollision(kLayerRail, kLayerVehicle);
        pairs.EnableCollision(kLayerSolid, kLayerVehicle), pairs.EnableCollision(kLayerLoose, kLayerVehicle);
        pairs.EnableCollision(kLayerNonVehicleTerrain, kLayerLoose), pairs.EnableCollision(kLayerNonVehicleTerrain, kLayerHeavy);
        pairs.EnableCollision(kLayerVehicleTerrain, kLayerVehicle);
        pairs.EnableCollision(kLayerPlate, kLayerLoose), pairs.EnableCollision(kLayerPlate, kLayerVehicle);
        pairs.EnableCollision(kLayerPlate, kLayerHeavy); // a push block weighs on a plate through its contacts
        pairs.EnableCollision(kLayerLara, kLayerLoose);
        broad.emplace(layers, 2, pairs, kLayers);
        sys.Init(4096, 0, 8192, 8192, layers, *broad, pairs);
        sys.SetContactListener(&contacts);
        sys.SetGravity(Jm(vec3(0, 0, -kJointGravity * kFrame * kFrame)));
        JPH::PhysicsSettings ps;
        ps.mPenetrationSlop = 1.0f * kM; // resting bodies sink at most a unit (Jolt's 2 cm = 5.6 units shows) [I]
        sys.SetPhysicsSettings(ps);
        bi = &sys.GetBodyInterfaceNoLock();
    }
    ~Impl() {
        for (auto& v : vehicles) dropVehicle(v);
        for (auto& l : links) sys.RemoveConstraint(l.c);
        for (auto& e : joints) sys.RemoveConstraint(e.ax->c);
        for (auto& e : joints3) sys.RemoveConstraint(e.c);
        for (auto& a : hingeJoints) sys.RemoveConstraint(a->c);
        for (auto& l : loose)
            if (l.hang) sys.RemoveConstraint(l.hang);
        for (auto& e : rope)
            if (e.pin) sys.RemoveConstraint(e.pin);
    }
    // The constraint of `a` with its zero at coordinate a.ref: built with the body posed there (derived from its pose at
    // 0, so the same everywhere), then the body is put back.
    JPH::Ref<JPH::TwoBodyConstraint> constraint(const Axis& a) {
        JPH::RVec3 p;
        JPH::Quat r;
        bi->GetPositionAndRotation(a.body, p, r);
        JPH::RVec3 at = a.pos0;
        JPH::Quat rot = a.rot0;
        if (a.ref != 0 && a.hinge) {
            const JPH::Quat t = JPH::Quat::sRotation(J(a.axis), a.ref);
            rot = (t * a.rot0).Normalized(), at = Jm(a.pivot) + t * (a.pos0 - Jm(a.pivot));
        } else if (a.ref != 0) {
            at = a.pos0 + J(a.axis) * a.ref;
        }
        bi->SetPositionAndRotation(a.body, at, rot, JPH::EActivation::DontActivate);
        JPH::Ref<JPH::TwoBodyConstraint> c;
        if (a.hinge) {
            JPH::HingeConstraintSettings s;
            s.mPoint1 = s.mPoint2 = Jm(a.pivot);
            s.mHingeAxis1 = s.mHingeAxis2 = J(a.axis);
            s.mNormalAxis1 = s.mNormalAxis2 = J(perpendicular(a.axis));
            if (!a.carrier.IsInvalid()) {
                // The carrier translates. Attach to its zero pose even if the slide has moved since a save.
                s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
                s.mPoint1 -= a.carrierZero;
                s.mPoint2 = rot.Conjugated() * (s.mPoint2 - at);
                s.mNormalAxis2 = rot.Conjugated() * s.mNormalAxis2;
            }
            c = bi->CreateConstraint(&s, a.carrier, a.body);
        } else {
            JPH::SliderConstraintSettings s;
            s.mPoint1 = s.mPoint2 = Jm(a.pivot);
            s.mSliderAxis1 = s.mSliderAxis2 = J(a.axis);
            s.mNormalAxis1 = s.mNormalAxis2 = J(perpendicular(a.axis));
            c = bi->CreateConstraint(&s, JPH::BodyID(), a.body);
        }
        bi->SetPositionAndRotation(a.body, p, r, JPH::EActivation::DontActivate);
        sys.AddConstraint(c);
        return c;
    }
    // The body is at coordinate 0 now; `key` finds a restored zero.
    std::unique_ptr<Axis> axis(JPH::BodyID body, bool hinge, vec3 pivot, vec3 dir, const std::string& key, const JointE* carrier = nullptr) {
        auto a = std::make_unique<Axis>();
        a->hinge = hinge, a->pivot = pivot, a->axis = glm::normalize(dir), a->body = body;
        bi->GetPositionAndRotation(body, a->pos0, a->rot0);
        if (carrier) a->carrier = carrier->body, a->carrierZero = carrier->ax->pos0;
        if (const auto it = pendingRefs.find(key); it != pendingRefs.end()) a->ref = it->second, pendingRefs.erase(it);
        a->c = constraint(*a);
        return a;
    }
    void rebase(Axis& a, float ref) {
        sys.RemoveConstraint(a.c);
        a.ref = ref;
        a.c = constraint(a);
    }
    // Limits of `a` (rad / m) for this step.
    void limits(Axis& a, bool on, float lo, float hi) {
        constexpr float pi = JPH::JPH_PI;
        if (!on) return a.hinge ? a.h()->SetLimits(-pi, pi) : a.s()->SetLimits(-FLT_MAX, FLT_MAX);
        if (lo > hi) std::swap(lo, hi);
        if (lo > a.ref || hi < a.ref || (a.hinge && (a.ref - lo > pi || hi - a.ref > pi))) rebase(a, 0.5f * (lo + hi));
        const float l = std::min(0.0f, lo - a.ref), u = std::max(0.0f, hi - a.ref);
        if (a.hinge) a.h()->SetLimits(std::max(l, -pi), std::min(u, pi));
        else a.s()->SetLimits(l, u);
    }
    void remove(JPH::BodyID& id) {
        if (id.IsInvalid()) return;
        bi->RemoveBody(id), bi->DestroyBody(id);
        used[id.GetIndex()] = false;
        id = JPH::BodyID();
    }
    // A dynamic body at world centre of mass `com` with the data's mass and inertia (about com, body axes, game units).
    JPH::BodyID body(JPH::RefConst<JPH::Shape> shape, vec3 com, quat rot, JPH::ObjectLayer layer, float mass, mat3 inertia,
                     const std::string& key, float angularDamping = 0, bool allowSleep = false, float linearDamping = 0) {
        JPH::BodyCreationSettings s(shape, Jm(com), J(rot), JPH::EMotionType::Dynamic, layer);
        s.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
        s.mMassPropertiesOverride.mMass = mass;
        const mat3 i = inertia * (kM * kM);
        s.mMassPropertiesOverride.mInertia = JPH::Mat44(JPH::Vec4(i[0][0], i[0][1], i[0][2], 0), JPH::Vec4(i[1][0], i[1][1], i[1][2], 0),
                                                        JPH::Vec4(i[2][0], i[2][1], i[2][2], 0), JPH::Vec4(0, 0, 0, 1));
        s.mAllowSleeping = layer == kLayerLoose || allowSleep;
        // Loose bodies: the physics record's damping, 0.01 per 30 Hz frame on both (tru.exe 0x48E690 PhysBody_ApplyPhysicsRecord -> body +0x154 linearDamping /
        // +0x158 angularDamping, v *= 1 - frames x damping in 0x4EFB20 PhysBody_Integrate; every record read in memory holds 0.01 / 0.01) = 0.3 / s,
        // Jolt's v *= 1 - dt x damping. Jolt's 0.05 / s default left the floating yachts' heave and roll ringing
        // longer than the original's after a splash-down. The step's dt is in 30 Hz frames (0x492B80 PHYSICS_StepWorld: clamped to 2,
        // -> 0x4F1900 PHYSICS_StepWorldThunk -> 0x4F0AB0 MultibodySystem_Step -> 0x4EFB20 PhysBody_Integrate; 1.1538 there is a lag threshold: a dt above it feeds the overrun
        // accumulator [0xA0381C], which past 90 halves the step). Bodies without a record get 0.01 / 0.01 too [I:
        // the template constructor 0x4DD820 PhysicsBodyTemplate_Init writes 0.01 to +0x100 templateLinearDamping / +0x104 templateAngularDamping, which no path copies to +0x154 / +0x158;
        // their tru.exe damping is unmeasured, BUGS OU-PHY-003]: the tomb's thrown weights land shorter than under
        // Jolt's default (replay baldrs_plates_gate re-recorded).
        if (layer == kLayerLoose) s.mMotionQuality = JPH::EMotionQuality::LinearCast, s.mLinearDamping = s.mAngularDamping = kLooseDamping;
        else s.mLinearDamping = linearDamping, s.mAngularDamping = angularDamping;
        return add(s, key, JPH::EActivation::Activate);
    }
    void placeJoint(const JointE& e, float x, float v) {
        const Joint1& j = e.j;
        const quat rot = j.hinge ? glm::angleAxis(x, j.axis) : quat(1, 0, 0, 0);
        const vec3 com = j.hinge ? j.pivot + rot * j.loadedArm() : j.pivot + j.arm + j.axis * x;
        const vec3 ang = j.hinge ? j.axis * (v * kFrame) : vec3(0);
        const vec3 lin = j.hinge ? glm::cross(ang, com - j.pivot) : j.axis * (v * kFrame);
        auto position = Jm(com), velocity = Jm(lin);
        if (!e.ax->carrier.IsInvalid()) {
            position += bi->GetCenterOfMassPosition(e.ax->carrier) - e.ax->carrierZero;
            velocity += bi->GetLinearVelocity(e.ax->carrier);
        }
        bi->SetPositionRotationAndVelocity(e.body, position, J(rot), velocity, J(ang));
    }
    JointE makeJoint(uint64_t key, const Joint1& j, const JointE* carrier) {
        JointE e{key, j, {}, {}, j.x, j.v, nullptr};
        const float mass = j.mass > 0 ? j.mass + j.payload : 1.0f; // massless: the motor sets the speed (unbounded below), no gravity
        float inertia = mass * kUnitsPerMetre * kUnitsPerMetre; // sliders lock rotation: any positive value
        if (j.hinge) {
            // A point mass at the contact changes both the hinge inertia and the centre of mass.
            const auto radial2 = [&](vec3 arm) { return glm::dot(arm, arm) - glm::dot(arm, j.axis) * glm::dot(arm, j.axis); };
            const float c = j.inertia + j.payload * radial2(j.hookArm) - mass * radial2(j.loadedArm());
            if (c > 0) inertia = c;
        }
        // A pressure plate's body has its collision from creation (a later SetShape would drop its contact cache, so a
        // restored scene would not continue alike).
        const auto mesh = plateShape(key, j.pivot + j.arm);
        e.plate = mesh != nullptr && !j.hinge; // a gear meets heavy bodies but never takes a plate's downward ray load
        e.body = body(mesh ? mesh : new JPH::SphereShape(0.05f), j.pivot + j.loadedArm(), quat(1, 0, 0, 0), mesh ? kLayerPlate : kLayerJoint, mass,
                      mat3(inertia), jointKey(key), carrier ? kLooseDamping : 0, j.allowSleep, j.multibodyGravity() ? kLooseDamping : 0);
        if (j.mass <= 0) bi->SetGravityFactor(e.body, 0);
        e.ax = axis(e.body, j.hinge, j.pivot, j.axis, jointKey(key), carrier);
        placeJoint(e, j.x, j.v);
        return e;
    }
    // The collision of plate `key` (Scene::setPlates) relative to its body's centre at coordinate 0; null: not a plate.
    JPH::RefConst<JPH::Shape> plateShape(uint64_t key, vec3 com0) const {
        const auto it = plateMeshes.find(key);
        if (it == plateMeshes.end()) return nullptr;
        JPH::VertexList v;
        JPH::IndexedTriangleList t;
        for (const auto& d : it->second) {
            if (!d.shape) continue;
            const uint32_t base = uint32_t(v.size());
            for (const vec3& q : d.shape->vertices) {
                const vec3 b = (vec3(d.transform * glm::vec4(q, 1)) - com0) * kM;
                v.push_back({b.x, b.y, b.z});
            }
            for (const auto& f : d.shape->faces) t.push_back({base + f.v[0], base + f.v[1], base + f.v[2]});
        }
        const auto mesh = t.empty() ? nullptr : made(JPH::MeshShapeSettings(std::move(v), std::move(t)));
        return mesh ? made(JPH::OffsetCenterOfMassShapeSettings(-mesh->GetCenterOfMass(), mesh)) : nullptr;
    }
    void dropJoint(JointE& e) { sys.RemoveConstraint(e.ax->c), remove(e.body); }
    // Limits and motor of a live joint for this step (Jolt units).
    void driveJoint(JointE& e, const Joint1& j, bool motorOff) {
        const float lin = j.hinge ? 1.0f : kM; // per-frame velocity -> rad/s or m/s
        const bool pushed = j.push != 0 || j.grip;
        auto state = pushed || (j.motor && !motorOff) ? JPH::EMotorState::Velocity : JPH::EMotorState::Off;
        float target = (pushed ? j.push : j.speed) * kFrame * lin;
        if (j.allowSleep && !bi->IsActive(e.body) &&
            (pushed || (j.motor && !motorOff && j.speed != 0) || (j.limited && (j.x < j.lo || j.x > j.hi))))
            bi->ActivateBody(e.body);
        // impulse per 1/60 s step (mass * units per frame) -> force (N) / torque (N m); unbounded: <= 0, massless, pushed
        const float impulse = pushed ? j.pushBound : j.force;
        // Linked sliders and inserted portables use a bound per game frame, including the brake at zero speed.
        const float rate = (j.linkedMotor || j.insertedSlider) && !pushed ? kFrame : kSolver;
        const float bound = impulse <= 0 || j.mass <= 0 ? FLT_MAX : impulse * kFrame * rate * kM * (j.hinge ? kM : 1.0f);
        float lower = -bound, upper = bound;
        // 0x4EEE50 passes 0.035 radians or world +0x20E0 (1 unit) to the unilateral
        // stop. Its velocity bias must never resist a stroke away from the stop.
        const bool linkedStop = j.linkedMotor && !motorOff && !pushed && j.limited && j.lo < j.hi;
        const bool freeStop = j.grappleLoaded && !j.motor && !pushed && j.limited && j.lo < j.hi;
        const float slop = linkedStop || freeStop ? (j.hinge ? 0.035f : 1.0f) : 0.0f;
        if (slop) {
            // 0x4E2590 uses one row for the motor and stop. Reduce the target
            // velocity on approach, then let the stop supply the reaction impulse.
            const float bias = 0.1f * kFrame * lin;
            const bool low = j.x <= j.lo && (!j.motor || j.speed <= 0);
            const bool high = j.x >= j.hi && (!j.motor || j.speed >= 0);
            if (low || high) {
                state = JPH::EMotorState::Velocity;
                target = ((low ? j.lo - slop : j.hi + slop) - j.x) * bias;
                if (!j.motor) lower = upper = 0;
                if (low) upper = FLT_MAX;
                else lower = -FLT_MAX;
            } else if (j.motor && j.speed > 0) target = std::min(target, (j.hi + slop - j.x) * bias);
            else if (j.motor && j.speed < 0) target = std::max(target, (j.lo - slop - j.x) * bias);
        }
        limits(*e.ax, j.limited && !linkedStop, (j.lo - slop) * lin, (j.hi + slop) * lin);
        if (j.hinge) {
            auto* h = e.ax->h();
            h->GetMotorSettings().SetTorqueLimits(lower, upper);
            h->SetMotorState(state), h->SetTargetAngularVelocity(target);
        } else {
            auto* s = e.ax->s();
            s->GetMotorSettings().SetForceLimits(lower, upper);
            s->SetMotorState(state), s->SetTargetVelocity(target);
        }
    }
    static std::string jointKey(uint64_t key) { return "j" + std::to_string(key); }
    JointE* findJoint(uint64_t key) {
        for (auto& e : joints)
            if (e.key == key) return &e;
        return nullptr;
    }
    // Terrain and object solids exist only while something can land on them.
    bool landing() const { return !loose.empty() || !vehicles.empty() || !ragdolls.empty() || std::ranges::any_of(joints, &JointE::solid) || !joints3.empty(); }
    void createSolids() {
        const bool active = landing();
        for (auto& t : terrain) {
            if (vehicles.empty()) remove(t.vehicleBody);
            if (!active) { remove(t.body); continue; }
            if (!t.built) {
                const auto to = glm::translate(mat4(1), t.t.offset);
                if (!t.query) t.query = meshShape(*t.t.mesh, to, true);
                t.shape = std::ranges::all_of(t.t.mesh->faces, vehicleFace) ? t.query : meshShape(*t.t.mesh, to, false, true);
                t.built = true;
            }
            const bool shared = t.shape == t.query;
            if (t.query && t.body.IsInvalid())
                t.body = add(JPH::BodyCreationSettings(t.query, JPH::RVec3::sZero(), JPH::Quat::sIdentity(), JPH::EMotionType::Static,
                                                       shared ? kLayerSolid : kLayerNonVehicleTerrain), "t" + t.t.name, JPH::EActivation::DontActivate);
            if (!shared && !vehicles.empty() && t.shape && t.vehicleBody.IsInvalid())
                t.vehicleBody = add(JPH::BodyCreationSettings(t.shape, JPH::RVec3::sZero(), JPH::Quat::sIdentity(), JPH::EMotionType::Static,
                                                              kLayerVehicleTerrain), "b" + t.t.name, JPH::EActivation::DontActivate);
        }
        for (size_t i = 0; i < proxies.size(); ++i) {
            auto& p = proxies[i];
            if (!active) { remove(p.body); continue; }
            if (!p.body.IsInvalid()) continue;
            if (const auto shape = meshShape(*p.shape, mat4(1))) {
                JPH::BodyCreationSettings s(shape, Jm(vec3(p.transform[3])), J(glm::normalize(glm::quat_cast(mat3(p.transform)))),
                                            JPH::EMotionType::Kinematic, kLayerSolid);
                s.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided; // meshes have no volume
                s.mMassPropertiesOverride.mMass = 1, s.mMassPropertiesOverride.mInertia = JPH::Mat44::sIdentity();
                p.body = add(s, "p" + std::to_string(i), JPH::EActivation::Activate);
            }
        }
        const bool proxied = character && (!loose.empty() || !ragdolls.empty() || std::ranges::any_of(joints, &JointE::solid));
        if (!proxied) remove(lara);
        else if (lara.IsInvalid()) {
            const Character& c = *character;
            const float r = std::max(c.radius, 1.0f), half = std::max(0.5f * c.height - r, 1.0f);
            JPH::BodyCreationSettings s(new JPH::CapsuleShape(half * kM, r * kM), Jm(c.feet + vec3(0, 0, half + r)),
                                        J(glm::angleAxis(1.5707964f, vec3(1, 0, 0))), JPH::EMotionType::Dynamic, kLayerLara);
            s.mAllowedDOFs = JPH::EAllowedDOFs::TranslationX | JPH::EAllowedDOFs::TranslationY | JPH::EAllowedDOFs::TranslationZ;
            s.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            s.mMassPropertiesOverride.mMass = std::max(c.mass, 1.0f);
            s.mGravityFactor = 0, s.mAllowSleeping = false, s.mLinearDamping = 0;
            lara = add(s, "a", JPH::EActivation::Activate);
        }
        if (!lara.IsInvalid()) { // not pushing: a sensor, contacts give no response
            JPH::BodyLockWrite lock(sys.GetBodyLockInterface(), lara);
            if (lock.Succeeded()) lock.GetBody().SetIsSensor(!character->pushes);
        }
    }
    // Lara's proxy heads for her capsule this step (a jump of more than 60 units, a spawn or a ledge snap, is a move),
    // at no more than 1000 units/s [I]; then the kinematic weights press on the plates under them.
    void driveCharacter(float dt) {
        if (!lara.IsInvalid()) {
            const Character& c = *character;
            const float r = std::max(c.radius, 1.0f), half = std::max(0.5f * c.height - r, 1.0f);
            const vec3 to = c.feet + vec3(0, 0, half + r), at = G(bi->GetCenterOfMassPosition(lara)) * kUnitsPerMetre;
            if (glm::length(to - at) > 60.0f) {
                bi->SetPositionRotationAndVelocity(lara, Jm(to), J(glm::angleAxis(1.5707964f, vec3(1, 0, 0))), JPH::Vec3::sZero(), JPH::Vec3::sZero());
            } else {
                vec3 v = (to - at) / dt;
                if (const float l = glm::length(v); l > 1000.0f) v *= 1000.0f / l;
                bi->SetLinearVelocity(lara, Jm(v));
            }
        }
        for (const Weight& w : weights) {
            if (w.joint) {
                if (const auto* e = findJoint(w.joint)) {
                    const float scale = e->j.insertedSlider ? multibodyGravityFactor(dt) : 1.0f;
                    bi->AddImpulse(e->body, sys.GetGravity() * (w.mass * dt * scale), Jm(w.at));
                }
                continue;
            }
            const JPH::RRayCast ray(Jm(w.at + vec3(0, 0, 40)), Jm(vec3(0, 0, -70)));
            JPH::RayCastSettings rs;
            rs.SetBackFaceMode(JPH::EBackFaceMode::CollideWithBackFaces);
            JPH::BodyID best;
            float fraction = FLT_MAX;
            const auto test = [&](JPH::BodyID id) {
                JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> hit;
                bi->GetTransformedShape(id).CastRay(ray, rs, hit);
                if (hit.HadHit() && hit.mHit.mFraction < fraction) fraction = hit.mHit.mFraction, best = id;
            };
            for (const auto& e : joints)
                if (e.plate) test(e.body);
            const JPH::BodyID plate = best;
            for (const auto& e : swings) test(e.body);
            const float mass = best != plate && w.suspendedMass > 0 ? w.suspendedMass : w.mass;
            if (!best.IsInvalid()) bi->AddImpulse(best, sys.GetGravity() * (mass * dt), ray.GetPointOnRay(fraction));
        }
    }
    void moveProxies(float dt) {
        for (auto& p : proxies)
            if (!p.body.IsInvalid())
                bi->MoveKinematic(p.body, Jm(vec3(p.transform[3])), J(glm::normalize(glm::quat_cast(mat3(p.transform)))), dt);
    }
    // Constraints in a fixed order (hinges, joints, links as listed): Jolt solves them by their index in its list,
    // which removals would otherwise shuffle by history.
    std::vector<JPH::Constraint*> ordered() const {
        std::vector<JPH::Constraint*> all;
        for (const auto& a : hingeJoints) all.push_back(a->c.GetPtr());
        for (const auto& e : joints) all.push_back(e.ax->c.GetPtr());
        for (const auto& e : swings) all.push_back(e.c.GetPtr());
        for (const auto& e : joints3) all.push_back(e.c.GetPtr());
        for (const auto& l : links) all.push_back(l.c.GetPtr());
        for (const auto& v : vehicles) all.push_back(v.c.GetPtr());
        for (const auto& r : ragdolls)
            for (const auto& c : r.joints) all.push_back(c.GetPtr());
        for (const auto& l : loose)
            if (l.hang) all.push_back(l.hang.GetPtr());
        for (const auto& e : rope)
            if (e.pin) all.push_back(e.pin.GetPtr());
        return all;
    }
    void reorder() {
        auto all = ordered();
        if (all.empty()) return;
        sys.RemoveConstraints(all.data(), int(all.size()));
        sys.AddConstraints(all.data(), int(all.size()));
    }
    void beginKnock(LooseE& l, vec3 origin) {
        bi->SetUserData(l.body, 1);
        l.knockedAt = origin;
        l.clear = bi->GetShape(l.body)->GetLocalBounds().GetExtent().Length() * kUnitsPerMetre;
    }
    // The recorded state of Scene::restore, once every saved body exists again; otherwise the rebuilt scene stands.
    void applyRestore() {
        if (pendingIds.empty() && sys.GetConstraints().size() == pendingConstraints) {
            reorder();
            restored = sys.RestoreState(*pending);
            if (!restored) std::fprintf(stderr, "physics: recorded state did not apply\n");
            if (restored && !pendingKnocks.empty())
                for (auto& l : loose)
                    if (const auto it = pendingKnocks.find(l.id); it != pendingKnocks.end()) beginKnock(l, it->second);
        } else {
            std::string missing;
            for (const auto& [key, id] : pendingIds) missing += " " + key;
            std::fprintf(stderr, "physics: saved scene not rebuilt alike (%zu bodies missing:%s, constraints %zu/%zu), state not restored\n",
                         pendingIds.size(), missing.c_str(), size_t(sys.GetConstraints().size()), size_t(pendingConstraints));
        }
        pending.reset(), pendingIds.clear(), reserved.clear(), pendingRefs.clear(), pendingKnocks.clear();
        for (auto& l : loose) l.settle = false; // as recorded (or, not rebuilt alike, as they were)
    }
    // ---- vehicles ----
    VehicleE makeVehicle(int32_t id, const VehicleSpec& spec, const mat4& model);
    void dropVehicle(VehicleE& v) { sys.RemoveStepListener(v.c), sys.RemoveConstraint(v.c), remove(v.body); }
    void driveVehicles();
    void drive(const VehicleE& v);
};

Scene::Scene() : impl_(std::make_unique<Impl>()) {}
Scene::~Scene() = default;
Scene::Scene(Scene&&) noexcept = default;
Scene& Scene::operator=(Scene&&) noexcept = default;
uint32_t Scene::bodyCount() const { return impl_->sys.GetNumBodies(); }
uint32_t Scene::activeBodyCount() const { return impl_->sys.GetNumActiveBodies(JPH::EBodyType::RigidBody); }

struct Scene::SegmentCaster::Part {
    JPH::RefConst<JPH::Shape> shape;                // face-indexed (meshShape faces)
    mat4 frame{1};
    std::shared_ptr<const std::vector<uint8_t>> ok; // per face: collision::queryable with the caster's mask
    const collision::CollisionMesh* col = nullptr;  // for castSegments' hits only (a snapshot's leave mesh null)
    bool dynamic = false;
};
Scene::SegmentCaster::SegmentCaster() = default;
Scene::SegmentCaster::~SegmentCaster() = default;

namespace {
// Closest ray hit on a face-indexed mesh shape (meshShape faces) whose face is queryable (`ok`).
struct QueryableHit final : JPH::CastRayCollector {
    const JPH::MeshShape* mesh = nullptr;
    const std::vector<uint8_t>* ok = nullptr;
    JPH::RayCastResult hit;
    bool had = false;
    void AddHit(const JPH::RayCastResult& r) override {
        if (r.mFraction >= GetEarlyOutFraction()) return;
        const uint32_t face = mesh->GetTriangleUserData(r.mSubShapeID2);
        if (face >= ok->size() || !(*ok)[face]) return;
        hit = r, had = true;
        UpdateEarlyOutFraction(r.mFraction);
    }
};

void castParts(std::span<const Scene::SegmentCaster::Part> parts, std::span<const Scene::Segment> segments,
               std::span<std::optional<Scene::SegmentHit>> hits) {
    JPH::RayCastSettings rs;
    rs.SetBackFaceMode(JPH::EBackFaceMode::CollideWithBackFaces);
    for (size_t i = 0; i < segments.size() && i < hits.size(); ++i) {
        const Scene::Segment& s = segments[i];
        const JPH::RRayCast ray(Jm(s.from), Jm(s.to - s.from));
        std::optional<Scene::SegmentHit> best;
        for (const auto& part : parts) {
            const JPH::TransformedShape ts(Jm(vec3(part.frame[3])), J(glm::normalize(glm::quat_cast(mat3(part.frame)))),
                                           part.shape.GetPtr(), JPH::BodyID());
            QueryableHit c;
            c.mesh = static_cast<const JPH::MeshShape*>(part.shape.GetPtr()), c.ok = part.ok.get();
            c.ResetEarlyOutFraction(best ? best->fraction : 1.0f + FLT_EPSILON);
            ts.CastRay(ray, rs, c);
            if (!c.had || (best && c.hit.mFraction >= best->fraction)) continue;
            const JPH::Vec3 p = ray.GetPointOnRay(c.hit.mFraction);
            vec3 n = G(ts.GetWorldSpaceSurfaceNormal(c.hit.mSubShapeID2, p));
            if (glm::dot(n, s.to - s.from) > 0) n = -n; // facing the query, as collision::Hit
            best = Scene::SegmentHit{G(p) * kUnitsPerMetre, n, c.hit.mFraction, part.col, c.mesh->GetTriangleUserData(c.hit.mSubShapeID2), part.dynamic};
        }
        hits[i] = best;
    }
}
} // namespace

std::shared_ptr<const Scene::SegmentCaster> Scene::segmentCaster(uint8_t mask) const {
    Impl& m = *impl_;
    const auto faces = [mask](Impl::QueryFaces& q, const collision::CollisionMesh& col) {
        if (!q.ok || q.okMask != mask) {
            auto ok = std::make_shared<std::vector<uint8_t>>(col.faces.size());
            for (size_t f = 0; f < col.faces.size(); ++f) (*ok)[f] = collision::queryable(col.faces[f], mask) ? 1 : 0;
            q.ok = std::move(ok), q.okMask = mask;
        }
        return q.ok;
    };
    auto c = std::make_shared<SegmentCaster>();
    c->parts_.reserve(m.terrain.size() + m.proxies.size());
    for (auto& t : m.terrain) {
        if (!t.t.mesh) continue;
        if (!t.query && !t.built) t.query = meshShape(*t.t.mesh, glm::translate(mat4(1), t.t.offset), true);
        if (t.query) c->parts_.push_back({t.query, mat4(1), faces(t.faces, *t.t.mesh), t.t.mesh, false});
    }
    for (auto& p : m.proxies) {
        if (!p.shape) continue;
        if (!p.query) p.query = meshShape(*p.shape, mat4(1), true);
        if (p.query) c->parts_.push_back({p.query, p.transform, faces(p.faces, *p.shape), p.shape.get(), true});
    }
    return c;
}

void Scene::SegmentCaster::cast(std::span<const Segment> segments, std::span<std::optional<SegmentHit>> hits) const {
    castParts(parts_, segments, hits);
    for (size_t i = 0; i < segments.size() && i < hits.size(); ++i)
        if (hits[i]) hits[i]->mesh = nullptr; // the mesh may be gone by now
}

void Scene::castSegments(std::span<const Segment> segments, std::span<std::optional<SegmentHit>> hits, uint8_t mask) const {
    castParts(segmentCaster(mask)->parts_, segments, hits);
}

int Scene::addBody(const MassProps& m, const mat4& model) {
    Body b;
    if (m.mass > 0) b.invMass = 1 / m.mass, b.invInertia = glm::inverse(m.inertia);
    b.com = m.com;
    b.rot = glm::normalize(glm::quat_cast(mat3(model)));
    b.pos = vec3(model * glm::vec4(m.com, 1));
    // angular damping 0.5 / s [I], as the hand-written solver before it
    const auto id = impl_->body(new JPH::SphereShape(0.05f), b.pos, b.rot, kLayerJoint, m.mass > 0 ? m.mass : 1.0f,
                                m.mass > 0 ? m.inertia : mat3(kUnitsPerMetre * kUnitsPerMetre), "h" + std::to_string(bodies.size()), 0.5f);
    if (m.mass <= 0) impl_->bi->SetMotionType(id, JPH::EMotionType::Static, JPH::EActivation::DontActivate);
    impl_->hingeBodies.push_back(id);
    bodies.push_back(b);
    return int(bodies.size()) - 1;
}

int Scene::addHinge(int body, vec3 anchor, vec3 axis, float lo, float hi) {
    const Body& b = bodies.at(size_t(body));
    Hinge h;
    h.body = body, h.lo = lo, h.hi = hi;
    h.localAnchor = anchor;
    h.localAxis = glm::normalize(axis);
    const mat4 m = b.model();
    h.worldAnchor = vec3(m * glm::vec4(anchor, 1));
    h.worldAxis = mat3(m) * h.localAxis;
    impl_->hingeJoints.push_back(impl_->axis(impl_->hingeBodies[size_t(body)], true, h.worldAnchor, h.worldAxis, "h" + std::to_string(hinges.size())));
    hinges.push_back(h);
    return int(hinges.size()) - 1;
}

float Scene::angle(int i) const { return impl_->hingeJoints.at(size_t(i))->q(); }

void Scene::setAngle(int i, float a) {
    const Hinge& h = hinges.at(size_t(i));
    Body& b = bodies[size_t(h.body)];
    b.rot = glm::normalize(glm::angleAxis(a - angle(i), h.worldAxis) * b.rot);
    b.pos = h.worldAnchor - glm::mat3_cast(b.rot) * (h.localAnchor - b.com);
    b.vel = b.angVel = vec3(0);
    impl_->bi->SetPositionRotationAndVelocity(impl_->hingeBodies[size_t(h.body)], Jm(b.pos), J(b.rot), JPH::Vec3::sZero(), JPH::Vec3::sZero());
}

void Scene::clearHinges() {
    for (auto& a : impl_->hingeJoints) impl_->sys.RemoveConstraint(a->c);
    for (auto& id : impl_->hingeBodies) impl_->remove(id);
    impl_->hingeJoints.clear(), impl_->hingeBodies.clear(), bodies.clear(), hinges.clear();
}

// Engine type 8 (0x4D439F -> 0x4E08A0) takes the marker's Z and Y axes. Each Bhogavati pan locks Z
// at zero and swings about Y. Use the two bodies' bind frames even when loading a tipped beam. The pan's
// own primitives take weight and collide with the cage. Neither the player nor a script sets the hinge angle.
Scene::Impl::SwingE Scene::Impl::makeSwing(const Suspension& s, const JointE& parent) {
    const Swing& j = *s.swing;
    const MassProps mp = massProps(*j.physics);
    const vec3 com = vec3(j.pose * glm::vec4(mp.com, 1));
    const quat rot = glm::normalize(glm::quat_cast(mat3(j.pose)));
    const auto id = body(looseShape(*j.physics, mp.com), com, rot, kLayerPlate, mp.mass, mp.inertia, "s" + std::to_string(s.key));
    JPH::SixDOFConstraintSettings settings;
    settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
    settings.mPosition1 = Jm(vec3(j.model * glm::vec4(j.pivot, 1)) - parent.j.pivot - parent.j.arm);
    settings.mPosition2 = Jm(j.pivot - mp.com);
    settings.mAxisX1 = J(mat3(j.model) * j.axis[0]), settings.mAxisX2 = J(j.axis[0]);
    settings.mAxisY1 = J(mat3(j.model) * j.axis[1]), settings.mAxisY2 = J(j.axis[1]);
    settings.mSwingType = JPH::ESwingType::Pyramid;
    using A = JPH::SixDOFConstraintSettings::EAxis;
    for (const A a : {A::TranslationX, A::TranslationY, A::TranslationZ, A::RotationZ}) settings.MakeFixedAxis(a);
    for (int k = 0; k < 2; ++k) {
        const auto a = k == 0 ? A::RotationX : A::RotationY;
        if (!j.limited[k]) continue;
        if (j.lo[k] == 0 && j.hi[k] == 0) settings.MakeFixedAxis(a);
        else settings.SetLimitedAxis(a, j.lo[k], j.hi[k]);
    }
    return {s.key, s.parent, j, id, mp.com, bi->CreateConstraint(&settings, parent.body, id), s.swing};
}

void Scene::setJoints(std::vector<std::pair<uint64_t, Joint1*>> joints, std::vector<JointLink> links, std::vector<Suspension> swings) {
    Impl& m = *impl_;
    for (auto& l : m.links) m.sys.RemoveConstraint(l.c); // before any of their bodies goes; re-added below
    for (auto& s : m.swings) m.sys.RemoveConstraint(s.c);
    std::vector<Impl::JointE> next;
    std::vector<uint64_t> made; // joints (re)created now: their links are new too
    next.reserve(joints.size());
    const auto matches = [](const Impl::JointE& e, const Joint1& b) {
        const auto& a = e.j;
        return !e.plateChanged && a.hinge == b.hinge && a.axis == b.axis && a.pivot == b.pivot && a.arm == b.arm &&
               a.mass == b.mass && a.inertia == b.inertia && a.allowSleep == b.allowSleep && a.rail == b.rail &&
               a.hookArm == b.hookArm && a.payload == b.payload && a.pairedSlider() == b.pairedSlider() && a.insertedSlider == b.insertedSlider;
    };
    // Detach a child before its rail goes away, even when both joints disappear on the same tick.
    for (auto& e : m.joints) {
        if (!e.j.onRail()) continue;
        const auto it = std::ranges::find_if(joints, [&](const auto& pair) { return pair.first == e.j.rail; });
        const auto* parent = m.findJoint(e.j.rail);
        if (!parent || it == joints.end() || !matches(*parent, *it->second)) m.dropJoint(e), e.key = ~uint64_t(0);
    }
    const auto independent = [](const auto& pair) { return !pair.second->onRail(); };
    if (!std::ranges::is_partitioned(joints, independent)) std::stable_partition(joints.begin(), joints.end(), independent);
    for (auto& [key, j] : joints) {
        const Impl::JointE* carrier = nullptr;
        if (j->onRail()) {
            auto it = std::ranges::find(next, j->rail, &Impl::JointE::key);
            if (it == next.end() || it->j.hinge) continue;
            carrier = &*it;
        }
        Impl::JointE* e = m.findJoint(key);
        if (e && !matches(*e, *j)) m.dropJoint(*e), e->key = ~uint64_t(0), e = nullptr;
        if (!e) made.push_back(key);
        Impl::JointE n = e ? std::move(*e) : m.makeJoint(key, *j, carrier);
        if (e) e->key = ~uint64_t(0); // moved
        if (n.x != j->x || n.v != j->v) m.placeJoint(n, j->x, j->v), n.x = j->x, n.v = j->v; // set from outside
        n.live = j;
        next.push_back(std::move(n));
    }
    for (auto& e : m.joints)
        if (e.key != ~uint64_t(0)) m.dropJoint(e);
    m.joints = std::move(next);
    std::vector<Impl::SwingE> suspended;
    for (const auto& s : swings) {
        const auto* parent = m.findJoint(s.parent);
        if (!parent || !s.swing || !s.swing->physics) continue;
        const auto old = std::ranges::find(m.swings, s.key, &Impl::SwingE::key);
        const auto& j = *s.swing;
        if (old != m.swings.end() && old->parent == s.parent && std::ranges::find(made, s.parent) == made.end() &&
            old->bind.physics == j.physics && old->bind.model == j.model && old->bind.pivot == j.pivot &&
            std::ranges::equal(old->bind.axis, j.axis) && std::ranges::equal(old->bind.limited, j.limited) &&
            std::ranges::equal(old->bind.lo, j.lo) && std::ranges::equal(old->bind.hi, j.hi)) {
            suspended.push_back(std::move(*old));
            old->key = ~uint64_t(0);
            suspended.back().live = s.swing;
        } else {
            suspended.push_back(m.makeSwing(s, *parent));
        }
        m.sys.AddConstraint(suspended.back().c);
    }
    for (auto& e : m.swings)
        if (e.key != ~uint64_t(0)) m.remove(e.body);
    m.swings = std::move(suspended);
    std::vector<Impl::LinkE> keep;
    for (const auto& l : links) {
        Impl::JointE* a = m.findJoint(l.driver);
        Impl::JointE* b = m.findJoint(l.follower);
        if (!a || !b || a == b || l.ratio == 0) continue;
        const auto old = std::ranges::find_if(m.links, [&](const Impl::LinkE& e) {
            return e.c && e.l.driver == l.driver && e.l.follower == l.follower && e.l.ratio == l.ratio && e.l.offset == l.offset;
        });
        JPH::Ref<LinkConstraint> c;
        if (old != m.links.end() && std::ranges::find(made, l.driver) == made.end() && std::ranges::find(made, l.follower) == made.end()) {
            c = old->c;
        } else {
            auto& lock = m.sys.GetBodyLockInterfaceNoLock();
            JPH::Body* ba = lock.TryGetBody(a->body);
            JPH::Body* bb = lock.TryGetBody(b->body);
            if (!ba || !bb) continue;
            // follower = ratio * driver in Jolt units (rad, m)
            const float r = l.ratio * (a->j.hinge ? 1.0f : kUnitsPerMetre) * (b->j.hinge ? 1.0f : kM);
            c = new LinkConstraint(*ba, *bb, {a->ax.get(), a->j.hinge, J(a->j.axis)}, {b->ax.get(), b->j.hinge, J(b->j.axis)}, r,
                                   l.offset * (b->j.hinge ? 1.0f : kM));
        }
        c->setDriverAngle(a->x);
        m.sys.AddConstraint(c);
        keep.push_back({l, c});
    }
    m.links = std::move(keep);
}

// The body: the object's solid primitives about their centre of mass, translation only (0x4E0F40 PhysJoint3Axis_Construct locks the rotation:
// three constrained rows), not sleeping. The constraint is built here, at x = 0: its coordinates are the joint's.
Scene::Impl::Joint3E Scene::Impl::makeJoint3(uint64_t key, const Joint3& j) {
    Joint3E e{key, j.physics, j.model, j.mass, {}, {}, vec3(0), j.x, j.v, nullptr};
    const MassProps mp = j.physics ? massProps(*j.physics) : MassProps{};
    const float mass = j.mass > 0 ? j.mass : mp.mass > 0 ? mp.mass : 666.0f; // tru.exe's fallback mass
    e.bodyMass = mass;
    e.com0 = vec3(j.model * glm::vec4(mp.com, 1));
    JPH::RefConst<JPH::Shape> shape = j.physics ? looseShape(*j.physics, mp.com) : nullptr;
    if (!shape) shape = new JPH::SphereShape(0.05f);
    JPH::BodyCreationSettings s(shape, Jm(e.com0), J(glm::normalize(glm::quat_cast(mat3(j.model)))), JPH::EMotionType::Dynamic, kLayerHeavy);
    s.mAllowedDOFs = JPH::EAllowedDOFs::TranslationX | JPH::EAllowedDOFs::TranslationY | JPH::EAllowedDOFs::TranslationZ;
    s.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
    s.mMassPropertiesOverride.mMass = mass, s.mMassPropertiesOverride.mInertia = JPH::Mat44::sIdentity();
    s.mAllowSleeping = true, s.mLinearDamping = 0, s.mAngularDamping = 0; // asleep once it rests; driveJoint3 wakes it
    s.mFriction = kJoint3Friction; // (driveJoint3: none while she pushes it)
    s.mMotionQuality = JPH::EMotionQuality::LinearCast;
    s.mEnhancedInternalEdgeRemoval = true; // a box sliding over the terrain's triangle seams must not catch on them
    e.body = add(s, "f" + std::to_string(key), JPH::EActivation::Activate);
    JPH::SixDOFConstraintSettings c;
    c.mSpace = JPH::EConstraintSpace::WorldSpace;
    c.mPosition1 = c.mPosition2 = Jm(e.com0);
    c.mAxisX1 = c.mAxisX2 = JPH::Vec3::sAxisX(), c.mAxisY1 = c.mAxisY2 = JPH::Vec3::sAxisY();
    e.c = static_cast<JPH::SixDOFConstraint*>(bi->CreateConstraint(&c, JPH::BodyID(), e.body));
    sys.AddConstraint(e.c);
    placeJoint3(e, j.x, j.v);
    // Its limits and motors now, not first in the step: Jolt clears the constraint's warm-start impulses whenever its
    // sets of free / fixed axes change (SixDOFConstraint::SetTranslationLimits), which in a restored scene came after
    // the recorded impulses were read back (Scene::restore applies in step, before the drives) and zeroed them.
    driveJoint3(e, j);
    return e;
}

// Limits, motors, friction and Lara's push of a live three-axis joint for this step (Jolt units; bounds as driveJoint).
// Her push [O 0x73F390]: an impulse toward the velocity asked, `pushGain` of the error, at most `pushBound` long (one
// bound for the vector, not one an axis: a body pushed askew to the axes goes where she pushes it); the X / Y motors
// and friction are off meanwhile (World::pushUberHandle took the brakes off her bound).
void Scene::Impl::driveJoint3(Joint3E& e, const Joint3& j) {
    using Axis6 = JPH::SixDOFConstraintSettings::EAxis;
    const auto force = [](float impulse) { return impulse <= 0 ? FLT_MAX : impulse * kFrame * kSolver * kM; };
    const bool pushed = j.grip || j.push.x != 0 || j.push.y != 0;
    JPH::Vec3 lo = JPH::Vec3::sReplicate(-FLT_MAX), hi = JPH::Vec3::sReplicate(FLT_MAX), target = JPH::Vec3::sZero();
    for (int k = 0; k < 3; ++k) {
        const Axis6 axis = Axis6(Axis6::TranslationX + k);
        if (j.limited[k]) lo.SetComponent(uint32_t(k), std::min(j.lo[k], j.hi[k]) * kM), hi.SetComponent(uint32_t(k), std::max(j.lo[k], j.hi[k]) * kM);
        const bool hers = pushed && k < 2;
        e.c->GetMotorSettings(axis).SetForceLimit(force(j.force[k]));
        e.c->SetMotorState(axis, j.motor[k] && !hers ? JPH::EMotorState::Velocity : JPH::EMotorState::Off);
        target.SetComponent(uint32_t(k), (j.motor[k] && !hers ? j.speed[k] : 0.0f) * kFrame * kM);
        e.c->SetMaxFriction(axis, j.friction > 0 && !hers ? force(j.friction) : 0.0f);
    }
    e.c->SetTranslationLimits(lo, hi);
    e.c->SetTargetVelocityCS(target);
    bool wake = !target.IsNearZero(0.0f); // a running motor wakes it
    if (pushed) {
        const vec3 v = G(bi->GetLinearVelocity(e.body)) * kUnitsPerMetre / kFrame; // units a frame
        glm::vec2 dv = (glm::vec2(j.push) - glm::vec2(v)) * j.pushGain;
        const float len = glm::length(dv), most = j.pushBound > 0 ? j.pushBound / e.bodyMass : FLT_MAX;
        if (len > most) dv *= most / len;
        if (len > 0) {
            bi->SetLinearVelocity(e.body, Jm((v + vec3(dv, 0)) * kFrame));
            wake = true;
        }
    }
    // [I] nothing from the floor while she pushes or holds it: tru.exe's block gains speed at exactly her impulse bound,
    // pushed or pulled (Wine trace, docs/GAMEPLAY.md "Push and pull objects"). Let go, the floor's friction is back.
    bi->SetFriction(e.body, pushed ? 0.0f : kJoint3Friction);
    if (wake && !bi->IsActive(e.body)) bi->ActivateBody(e.body);
}

void Scene::setJoints3(std::vector<std::pair<uint64_t, Joint3*>> joints) {
    Impl& m = *impl_;
    std::vector<Impl::Joint3E> next;
    for (auto& [key, j] : joints) {
        const auto old = std::ranges::find_if(m.joints3, [&](const Impl::Joint3E& e) { return e.key == key; });
        const bool same = old != m.joints3.end() && old->physics == j->physics && old->model == j->model && old->mass == j->mass;
        if (old != m.joints3.end() && !same) m.dropJoint3(*old);
        Impl::Joint3E n = same ? std::move(*old) : m.makeJoint3(key, *j);
        if (old != m.joints3.end()) old->key = ~uint64_t(0);
        if (n.x != j->x || n.v != j->v) m.placeJoint3(n, j->x, j->v), n.x = j->x, n.v = j->v; // set from outside
        n.live = j;
        next.push_back(std::move(n));
    }
    for (auto& e : m.joints3)
        if (e.key != ~uint64_t(0)) m.dropJoint3(e);
    m.joints3 = std::move(next);
}

void Scene::setLoose(std::span<const Loose> loose) {
    Impl& m = *impl_;
    std::vector<Impl::LooseE> next;
    std::vector<const Loose*> hangs; // new bodies' hinges, made once every body exists
    for (const auto& l : loose) {
        const auto it = std::ranges::find(m.loose, l.id, &Impl::LooseE::id);
        if (it != m.loose.end()) {
            next.push_back(*it), it->id = INT32_MIN;
            next.back().physics = l.physics;
            continue;
        }
        if (l.hang.on && l.physics && !l.rail) hangs.push_back(&l);
        if (!l.physics) continue;
        if (l.rail) { // the joint body becomes the object, colliding, in the frame it has at coordinate 0
            if (auto* e = m.findJoint(l.rail); e && !e->solid) {
                const MassProps mp = massProps(*l.physics);
                m.bi->SetShape(e->body, new JPH::RotatedTranslatedShape(JPH::Vec3::sZero(), J(glm::normalize(glm::quat_cast(mat3(l.model)))),
                                                                        looseShape(*l.physics, mp.com)), false, JPH::EActivation::Activate);
                m.bi->SetObjectLayer(e->body, e->j.counterweighted ? kLayerRail : kLayerLoose);
                m.bi->SetMotionQuality(e->body, JPH::EMotionQuality::LinearCast);
                e->solid = true;
            }
            continue;
        }
        MassProps mp = massProps(*l.physics);
        if (mp.mass <= 0) mp.mass = 666, mp.com = vec3(0, 0, 20), mp.inertia = mat3(0.4f * 666 * 20 * 20); // tru.exe's fallback mass [O]
        const quat rot = glm::normalize(glm::quat_cast(mat3(l.model)));
        next.push_back({l.id, m.body(looseShape(*l.physics, mp.com), vec3(l.model * glm::vec4(mp.com, 1)), rot, kLayerLoose, mp.mass,
                                     mp.inertia, "l" + std::to_string(l.id)), mp.com, l.physics});
        next.back().offRail = l.offRail;
        if (l.vel != vec3(0) || l.angVel != vec3(0))
            m.bi->SetLinearAndAngularVelocity(next.back().body, Jm(l.vel), J(l.angVel)), next.back().settle = false;
    }
    // A hinge goes with either of its bodies.
    const auto has = [&](int32_t id) { return std::ranges::find(next, id, &Impl::LooseE::id) != next.end(); };
    for (auto& e : m.loose)
        if (e.id != INT32_MIN && e.hang) m.sys.RemoveConstraint(e.hang), e.hang = nullptr;
    for (auto& e : next)
        if (e.hang && !has(e.hangOn)) m.sys.RemoveConstraint(e.hang), e.hang = nullptr, e.hangOn = 0;
    for (const Loose* l : hangs) {
        const auto self = std::ranges::find(next, l->id, &Impl::LooseE::id), on = std::ranges::find(next, l->hang.on, &Impl::LooseE::id);
        if (self == next.end() || on == next.end() || self->hang) continue;
        // Both bodies stand as `model` has them (a body made this step) or as simulated (the one it hangs on, made
        // before): a hinge built in world space keeps that relative pose as angle 0 [I: the section's angle at its
        // freeing, not its joint coordinate, is 0; the limits are shifted by the caller].
        JPH::HingeConstraintSettings s;
        s.mPoint1 = s.mPoint2 = Jm(l->hang.pivot);
        s.mHingeAxis1 = s.mHingeAxis2 = J(glm::normalize(l->hang.axis));
        s.mNormalAxis1 = s.mNormalAxis2 = J(perpendicular(glm::normalize(l->hang.axis)));
        if (l->hang.limited) s.mLimitsMin = std::min(l->hang.lo, 0.0f), s.mLimitsMax = std::max(l->hang.hi, 0.0f);
        self->hang = m.bi->CreateConstraint(&s, on->body, self->body), self->hangOn = l->hang.on;
        m.sys.AddConstraint(self->hang);
    }
    for (auto& r : m.rope) // a bend goes with the body it is pinned to
        if (std::ranges::find(m.loose, r.on, &Impl::LooseE::id) != m.loose.end() && std::ranges::find(next, r.on, &Impl::LooseE::id) == next.end()) m.dropRope(r);
    std::erase_if(m.rope, [](const Impl::RopeE& r) { return r.body.IsInvalid(); });
    for (auto& e : m.loose)
        if (e.id != INT32_MIN) m.remove(e.body);
    m.loose = std::move(next);
}

void Scene::setLooseDrives(std::span<const LooseDrive> drives) { impl_->looseDrives.assign(drives.begin(), drives.end()); }

std::optional<Scene::LooseMotion> Scene::looseMotion(int32_t id) const {
    const auto it = std::ranges::find(impl_->loose, id, &Impl::LooseE::id);
    if (it == impl_->loose.end()) return std::nullopt;
    return LooseMotion{G(impl_->bi->GetCenterOfMassPosition(it->body)) * kUnitsPerMetre, G(impl_->bi->GetLinearVelocity(it->body)) * kUnitsPerMetre,
                       G(impl_->bi->GetAngularVelocity(it->body))};
}

void Scene::setRopeBends(std::span<const RopeBend> bends) {
    Impl& m = *impl_;
    constexpr float kRadius = 4.7407503f, kMass = 5.0f, kDamping = 0.02f; // 0x699A50 RopeBend_CreateBody: 0x4EE2B0 PhysShape_InitSphere(4.74), 0x4DC770 MassProps_SetSphere(5.0, 4.74), 0x4D8D00 RigidBody_SetLinearDamping / 0x4D8D20 RigidBody_SetAngularDamping(0.02)
    std::vector<Impl::RopeE> next;
    for (const RopeBend& b : bends) {
        const auto on = std::ranges::find(m.loose, b.on, &Impl::LooseE::id);
        if (on == m.loose.end()) continue;
        const size_t j = next.size();
        if (j < m.rope.size() && m.rope[j].on == b.on && !m.rope[j].body.IsInvalid() &&
            glm::distance(G(m.bi->GetCenterOfMassPosition(m.rope[j].body)) * kUnitsPerMetre, b.at) < 20.0f) { // still where its pin holds it
            // 0x6B3570 repins a sliding bend. Jolt saves the impulse, but the local point is supplied by the game.
            auto* pin = static_cast<JPH::PointConstraint*>(m.rope[j].pin.GetPtr());
            pin->SetPoint1(JPH::EConstraintSpace::LocalToBodyCOM, Jm(b.local - on->com));
            next.push_back(m.rope[j]), next.back().force = b.force;
            m.rope[j].body = JPH::BodyID(), m.rope[j].pin = nullptr; // kept
            continue;
        }
        if (j < m.rope.size()) m.dropRope(m.rope[j]);
        Impl::RopeE e{b.on, {}, nullptr, b.force};
        const JPH::RVec3 pin = m.bi->GetCenterOfMassTransform(on->body) * Jm(b.local - on->com); // `at` on the body as it is now
        JPH::BodyCreationSettings s(new JPH::SphereShape(kRadius * kM), pin, JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, kLayerRope);
        s.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        s.mMassPropertiesOverride.mMass = kMass;
        s.mLinearDamping = s.mAngularDamping = kDamping * kFrame;
        s.mAllowSleeping = false;
        e.body = m.add(s, "q" + std::to_string(j), JPH::EActivation::Activate);
        m.bi->SetLinearVelocity(e.body, m.bi->GetPointVelocity(on->body, pin)); // moving with what it is pinned to
        JPH::PointConstraintSettings p; // in the bodies' own frames: the same constraint whenever it is made (a load)
        p.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
        p.mPoint1 = Jm(b.local - on->com), p.mPoint2 = JPH::Vec3::sZero();
        e.pin = m.bi->CreateConstraint(&p, on->body, e.body);
        m.sys.AddConstraint(e.pin);
        next.push_back(std::move(e));
    }
    for (auto& r : m.rope) m.dropRope(r); // the ones not kept
    m.rope = std::move(next);
}

std::optional<mat4> Scene::loose(int32_t id) const {
    const auto it = std::ranges::find(impl_->loose, id, &Impl::LooseE::id);
    if (it == impl_->loose.end()) return std::nullopt;
    JPH::RVec3 p;
    JPH::Quat q;
    impl_->bi->GetPositionAndRotation(it->body, p, q);
    return glm::translate(mat4(1), G(p) * kUnitsPerMetre) * glm::mat4_cast(G(q)) * glm::translate(mat4(1), -it->com);
}

// The stream worker can build immutable meshes. Body creation, IDs and live face filters stay on the simulation tick.
struct Scene::PreparedTerrain {
    const collision::Face* faces;
    vec3 offset;
    JPH::RefConst<JPH::Shape> solid, query;
    std::vector<bool> groups;
};

std::shared_ptr<const Scene::PreparedTerrain> Scene::prepareTerrain(const collision::CollisionMesh& mesh, vec3 offset) {
    initJolt();
    const auto to = glm::translate(mat4(1), offset);
    auto query = meshShape(mesh, to, true);
    auto solid = std::ranges::all_of(mesh.faces, vehicleFace) ? query : meshShape(mesh, to, false, true);
    return std::make_shared<PreparedTerrain>(mesh.faces.data(), offset, std::move(solid), std::move(query), mesh.terrainGroupStates());
}

void Scene::setTerrain(std::span<const Terrain> units) {
    Impl& m = *impl_;
    std::vector<Impl::TerrainE> next;
    for (const auto& u : units) {
        // Removing a room can move a surviving unit in World's vector. Its face storage stays put.
        // A script may have opened the floor in place (l4_traprooms). Compare the live
        // group bits with the ones baked into the cached or worker-prepared shapes.
        const auto it = std::ranges::find_if(m.terrain, [&](const Impl::TerrainE& e) {
            return e.t.name == u.name && e.t.offset == u.offset && e.t.prepared == u.prepared &&
                   e.t.mesh && u.mesh && e.source == u.mesh->faces.data() && e.groups == u.mesh->terrainGroupStates();
        });
        if (it != m.terrain.end() && it->t.mesh == u.mesh) next.push_back(std::move(*it)), it->t.mesh = nullptr;
        else if (it != m.terrain.end()) next.push_back({u, it->shape, {}, it->built, it->query});
        else if (const auto& p = u.prepared; p && u.mesh && p->faces == u.mesh->faces.data() && p->offset == u.offset &&
                                            p->groups == u.mesh->terrainGroupStates())
            next.push_back({u, p->solid, {}, true, p->query});
        else next.push_back({u, nullptr, {}, false, nullptr});
    }
    for (auto& e : m.terrain)
        if (e.t.mesh) m.remove(e.body), m.remove(e.vehicleBody);
    m.terrain = std::move(next);
}

void Scene::setColliders(std::span<const collision::Dynamic> dynamics) {
    Impl& m = *impl_;
    std::vector<Impl::ProxyE> next;
    for (const auto& d : dynamics) {
        if (!d.shape) continue;
        // Reusing another instance's body turns a removal into a one-tick kinematic sweep.
        const auto it = std::ranges::find_if(m.proxies, [&](const auto& p) { return p.id == d.id && p.shape == d.shape; });
        if (it != m.proxies.end()) {
            next.push_back(std::move(*it));
            next.back().transform = d.transform;
            it->body = JPH::BodyID();
        } else next.push_back({d.id, d.shape, d.transform, {}});
    }
    for (auto& p : m.proxies) m.remove(p.body);
    m.proxies = std::move(next);
}

void Scene::setPlates(std::span<const Plate> plates, std::span<const Weight> weights) {
    Impl& m = *impl_;
    m.weights.assign(weights.begin(), weights.end());
    // A section can lose collision or change its bind frame without changing
    // the slider. Keep the Jolt contact cache only while its surface matches.
    std::erase_if(m.plateMeshes, [&](const auto& entry) {
        if (std::ranges::find(plates, entry.first, &Plate::joint) != plates.end()) return false;
        if (auto* e = m.findJoint(entry.first)) e->plateChanged = true;
        return true;
    });
    for (const auto& p : plates) {
        auto& meshes = m.plateMeshes[p.joint];
        if (std::ranges::equal(meshes, p.meshes, [](const auto& a, const auto& b) {
                return a.shape == b.shape && a.transform == b.transform;
            })) continue;
        if (auto* e = m.findJoint(p.joint)) e->plateChanged = true;
        meshes.assign(p.meshes.begin(), p.meshes.end());
    }
}

void Scene::setCharacter(const Character* c) {
    if (c) impl_->character = *c;
    else impl_->character.reset();
}

void Scene::setWater(std::span<const Water> water) { impl_->water.assign(water.begin(), water.end()); }

namespace {
// The part of a primitive under the water plane z = h: its volume (units^3) and centre (units).
struct Submerged { float volume = 0; vec3 centre{0}; };

// tru.exe 0x4D90D0 Sphere_SubmergedVolume (sphere, also the capsule's radius): the cap under the plane, its centroid
// 3 (2r - d)^2 / (4 (3r - d)) under the centre for the cap depth d.
Submerged sphereUnder(vec3 c, float r, float h) {
    const float above = c.z - h;
    if (above >= r) return {};
    if (above <= -r) return {4.1887903f * r * r * r, c};
    const float d = r - above;
    const float drop = 0.75f * (2 * r - d) * (2 * r - d) / (3 * r - d);
    return {1.0471976f * (3 * r - d) * d * d, c - vec3(0, 0, drop)};
}

// One tetrahedron's part under the plane (vertex heights above it in `d`).
void tetraUnder(const std::array<vec3, 4>& v, const std::array<float, 4>& d, float& volume, vec3& moment) {
    const auto add = [&](vec3 a, vec3 b, vec3 c, vec3 e) {
        const float vol = std::abs(glm::dot(b - a, glm::cross(c - a, e - a))) / 6.0f;
        volume += vol, moment += vol * 0.25f * (a + b + c + e);
    };
    const auto cut = [&](int i, int j) { return v[size_t(i)] + (v[size_t(j)] - v[size_t(i)]) * (d[size_t(i)] / (d[size_t(i)] - d[size_t(j)])); };
    std::array<int, 4> below{}, above{};
    int nb = 0, na = 0;
    for (int i = 0; i < 4; ++i) (d[size_t(i)] < 0 ? below[size_t(nb++)] : above[size_t(na++)]) = i;
    if (nb == 0) return;
    if (nb == 4) return add(v[0], v[1], v[2], v[3]);
    if (nb == 1) {
        const int a = below[0];
        return add(v[size_t(a)], cut(a, above[0]), cut(a, above[1]), cut(a, above[2]));
    }
    if (nb == 3) { // the whole less the corner over the plane
        const int a = above[0];
        float cv = 0;
        vec3 cm{0};
        const auto corner = [&](vec3 p, vec3 q, vec3 r, vec3 s) { cv = std::abs(glm::dot(q - p, glm::cross(r - p, s - p))) / 6.0f, cm = cv * 0.25f * (p + q + r + s); };
        corner(v[size_t(a)], cut(a, below[0]), cut(a, below[1]), cut(a, below[2]));
        float fv = 0;
        vec3 fm{0};
        std::swap(volume, fv), std::swap(moment, fm);
        add(v[0], v[1], v[2], v[3]);
        std::swap(volume, fv), std::swap(moment, fm);
        volume += fv - cv, moment += fm - cm;
        return;
    }
    const int a = below[0], b = below[1], c = above[0], e = above[1]; // a wedge: prism a-ac-ae / b-bc-be
    const vec3 ac = cut(a, c), ae = cut(a, e), bc = cut(b, c), be = cut(b, e);
    add(v[size_t(a)], ac, ae, v[size_t(b)]);
    add(v[size_t(b)], ac, ae, be);
    add(v[size_t(b)], ac, be, bc);
}

// A box (frame f: centre and axes, full side lengths `size`) under the plane, exact [I: tru.exe's 0x4DDC50 Physics_BoxVolumeUnderPlane_guess is not
// decoded].
Submerged boxUnder(const mat4& f, vec3 size, float h) {
    std::array<vec3, 8> c;
    std::array<float, 8> d;
    int below = 0;
    for (int i = 0; i < 8; ++i) {
        const vec3 local = 0.5f * size * vec3(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1);
        c[size_t(i)] = vec3(f * glm::vec4(local, 1)), d[size_t(i)] = c[size_t(i)].z - h, below += d[size_t(i)] < 0;
    }
    if (below == 0) return {};
    if (below == 8) return {size.x * size.y * size.z, vec3(f[3])};
    static constexpr int kTetra[6][4] = {{0, 1, 3, 7}, {0, 3, 2, 7}, {0, 2, 6, 7}, {0, 6, 4, 7}, {0, 4, 5, 7}, {0, 5, 1, 7}};
    float volume = 0;
    vec3 moment{0};
    for (const auto& t : kTetra)
        tetraUnder({c[size_t(t[0])], c[size_t(t[1])], c[size_t(t[2])], c[size_t(t[3])]},
                   {d[size_t(t[0])], d[size_t(t[1])], d[size_t(t[2])], d[size_t(t[3])]}, volume, moment);
    return volume > 0 ? Submerged{volume, moment / volume} : Submerged{};
}
} // namespace

// tru.exe 0x6AD070 WaterVolume_UpdateContents, every frame for each water volume, over the Havok shapes in its box: a primitive with a buoyancy
// percent b (Prim::buoyancy; 0 = none at all) gets 0x4DEE60 PhysPrimitive_ApplyBuoyancy with the volume's density +0x80, linear drag +0x84 linearDrag and
// angular drag +0x88 angularDrag each x b / 100 [O: read at l1_seatop and l2_cliffclimb, 4.56e-5 kg per unit^3 (1001 kg/m^3), 0.5,
// 0.01], the plane at the volume's surface + its waves (0x69DA80 Water_GetWaveHeight) over the primitive's own centre, and the current
// x the flow percent (0x6ACB60 WaterVolume_GetFlow's per-frame vector) as the fluid's velocity. 0x4DEE60 PhysPrimitive_ApplyBuoyancy with the submerged volume V (at
// most the primitive's, Vfull) and its centre C:
//   force at C  = V density g up + (fluid - body velocity at C) x linear drag x share
//   torque      = -angular velocity x reach^2 x angular drag x share
//   share       = body mass / its shape count x V / Vfull; reach = the sphere's radius, the box's diagonal (size +0x50)
// so a hull's buoyant primitives each ride the waves under them: ms_uo_yacht's six 70 % spheres heave, pitch and roll it.
// The engine's velocities are per 30 Hz frame and the drag force / torque is integrated over frames [O: Wine, the
// yacht body's +0xA0 linearVelocity vertical speed is its centre's rise per 1/30 s], so per second either drag is kFrame x the
// coefficient: Jolt's metres / seconds take 15 and 0.3.
void Scene::Impl::buoyancy(float dt) {
    const auto waterAt = [&](vec3 c) -> const Water* {
        for (const Water& wv : water) {
            const vec3 d = c - wv.centre;
            const glm::vec2 local(wv.yaw.x * d.x + wv.yaw.y * d.y, -wv.yaw.y * d.x + wv.yaw.x * d.y);
            if (std::abs(local.x) <= wv.half.x && std::abs(local.y) <= wv.half.y && std::abs(d.z) <= wv.half.z) return &wv;
        }
        return nullptr;
    };
    const auto surfaceAt = [](const Water& in, vec3 c) { return in.surface + (in.waves ? in.waves(in.user, glm::vec2(c), in.seconds) : 0.0f); };
    constexpr float kDensity = 4.56e-5f, kLinearDrag = 0.5f * kFrame, kAngularDrag = 0.01f * kFrame;
    const float g = sys.GetGravity().Length();
    const auto shaped = [](const Prim& p) { return p.solid() && !(p.kind == PrimKind::Sphere && p.head[2] == 2); }; // 0x48E710 Physics_CreatePrimShape
    for (auto& l : loose) {
        if (l.offRail) bi->SetGravityFactor(l.body, multibodyGravityFactor(dt));
        else if (l.physics && l.physics->physClass == 50) {
            // PC loose submerged portable (971, body +0xA8): -1.5, -2.99256
            // per half frame, even with zero buoyancy on both primitives.
            const vec3 c = G(bi->GetCenterOfMassPosition(l.body)) * kUnitsPerMetre;
            const Water* in = waterAt(c);
            const bool submerged = in && c.z < surfaceAt(*in, c);
            bi->SetGravityFactor(l.body, submerged ? multibodyGravityFactor(dt) : 1.0f);
        }
        if (water.empty()) continue;
        const bool settle = std::exchange(l.settle, false);
        if (!l.physics || std::ranges::none_of(l.physics->prims, [](const Prim& p) { return p.buoyancy > 0; })) continue;
        const auto shapes = std::ranges::count_if(l.physics->prims, shaped);
        float invMass = 0;
        {
            JPH::BodyLockRead lock(sys.GetBodyLockInterfaceNoLock(), l.body);
            if (!lock.Succeeded() || !lock.GetBody().IsDynamic()) continue;
            invMass = lock.GetBody().GetMotionProperties()->GetInverseMass();
        }
        if (invMass <= 0 || shapes == 0) continue;
        JPH::RVec3 bp;
        JPH::Quat bq;
        bi->GetPositionAndRotation(l.body, bp, bq);
        const auto frameOf = [&](const Prim& p, const mat4& model) {
            const mat4 seg = p.segment < int(l.physics->segments.size()) ? l.physics->segments[size_t(p.segment)] : mat4(1);
            return model * seg * glm::translate(mat4(1), p.pos) * glm::mat4_cast(p.rot);
        };
        if (settle) {
            // A floating body made without a recorded state (a unit load, an old save) starts at its buoyant rest
            // under its pose's orientation, instead of dropping from its intro pose and ringing for seconds: tru.exe's
            // yacht is already afloat, ~60 under its mean and still settling, in the first frame it is drawn after a
            // load (l1_seatop under Wine: 312 under its intro pose a frame after it, a fall no frame's motion covers)
            // [I: tru.exe's own placement is not decoded]. The rest: the weight equals the buoyancy (0x4DEE60 PhysPrimitive_ApplyBuoyancy with
            // the volume's density) of the waves under each primitive, the body raised or lowered by dz.
            const mat4 model0 = glm::translate(mat4(1), G(bp) * kUnitsPerMetre) * glm::mat4_cast(G(bq)) * glm::translate(mat4(1), -l.com);
            const auto lift = [&](float dz) { // buoyant mass at dz minus the body's
                double kg = 0;
                for (const Prim& p : l.physics->prims) {
                    if (!shaped(p) || p.buoyancy <= 0) continue;
                    const mat4 f = glm::translate(mat4(1), vec3(0, 0, dz)) * frameOf(p, model0);
                    const Water* in = waterAt(vec3(f[3]));
                    if (!in) continue;
                    const float h = surfaceAt(*in, vec3(f[3]));
                    float sub, full;
                    if (p.kind == PrimKind::Box) sub = boxUnder(f, p.size, h).volume, full = p.size.x * p.size.y * p.size.z;
                    else
                        sub = sphereUnder(vec3(f[3]), p.radius, h).volume,
                        full = 4.1887903f * p.radius * p.radius * p.radius + (p.kind == PrimKind::Capsule ? 3.1415927f * p.radius * p.radius * p.length : 0.0f);
                    kg += double(std::min(sub, full)) * kDensity * (float(p.buoyancy) / 100.0f);
                }
                return kg - 1.0 / invMass;
            };
            float lo = -4000, hi = 4000; // lift falls as the body rises
            if (lift(lo) > 0 && lift(hi) < 0) {
                for (int i = 0; i < 40; ++i) (lift(0.5f * (lo + hi)) > 0 ? lo : hi) = 0.5f * (lo + hi);
                bp += JPH::RVec3(0, 0, 0.5f * (lo + hi) / kUnitsPerMetre);
                bi->SetPositionAndRotation(l.body, bp, bq, JPH::EActivation::Activate);
                bi->SetLinearAndAngularVelocity(l.body, JPH::Vec3::sZero(), JPH::Vec3::sZero());
            }
        }
        const vec3 com = G(bi->GetCenterOfMassPosition(l.body)) * kUnitsPerMetre;
        const mat4 model = glm::translate(mat4(1), G(bp) * kUnitsPerMetre) * glm::mat4_cast(G(bq)) * glm::translate(mat4(1), -l.com);
        const vec3 v = G(bi->GetLinearVelocity(l.body)), w = G(bi->GetAngularVelocity(l.body));
        const float perShape = 1.0f / invMass / float(shapes);
        for (const Prim& p : l.physics->prims) {
            if (!shaped(p) || p.buoyancy <= 0) continue;
            const mat4 f = frameOf(p, model);
            const vec3 c = vec3(f[3]);
            const Water* in = waterAt(c);
            if (!in) continue;
            const float h = surfaceAt(*in, c);
            Submerged s;
            float full = 0, reach = 0;
            if (p.kind == PrimKind::Box) {
                s = boxUnder(f, p.size, h), full = p.size.x * p.size.y * p.size.z, reach = glm::length(p.size);
            } else {
                s = sphereUnder(c, p.radius, h), reach = p.radius;
                full = 4.1887903f * p.radius * p.radius * p.radius + (p.kind == PrimKind::Capsule ? 3.1415927f * p.radius * p.radius * p.length : 0.0f);
            }
            if (s.volume <= 0 || full <= 0) continue;
            const float sub = std::min(s.volume, full), scale = float(p.buoyancy) / 100.0f, share = perShape * sub / full;
            const vec3 at = (s.centre - com) * kM;
            const vec3 fluid = in->flow && p.flow ? in->flow(in->user, c) / 30.0f * (float(p.flow) / 100.0f) * kM : vec3(0);
            const vec3 force = vec3(0, 0, sub * kDensity * scale * g) + (fluid - (v + glm::cross(w, at))) * (kLinearDrag * scale * share);
            bi->AddForce(l.body, J(force), JPH::RVec3(Jm(s.centre)));
            bi->AddTorque(l.body, J(-w * (reach * kM) * (reach * kM) * (kAngularDrag * scale * share)));
        }
    }
}

// A blast's push on the bodies in its radius. tru.exe [O]: the area hit 0x69F1E0 Combat_AreaHit knocks instances (message 0x91) at
// knock .. edge by their distance, heading away from the centre at the explosion record's elevation, and hands the
// near knock to 0x493170 Physics_BlastShapesInRadius -> 0x492CC0 Physics_BlastApplyShapeImpulse for every Havok shape whose centre is within the radius:
//   impulse = min(0.0004 x the shape's surface area (0x4D9420 PhysShape_GetSurfaceArea) x knock x (1 - distance / radius) x the primitive's
//                 blast share (Prim::blast percent; 0: none), the body's mass (+0x14C) x 200)
// at the shape's point nearest the centre (0x4DF090 CollisionShape_NearestPoint), along (shape centre - blast centre) raised by half their distance
// (straight up when the two coincide), unless level collision lies between the two centres (0x4E8FC0 Terrain_RayCast).
// Loose bodies take exactly that per primitive. Joint bodies and ragdolls [I]: one velocity change per body of
// near .. edge units/s over the radius along the raised line, at the centre of mass.
void Scene::blast(vec3 at, float radius, float near, float edge) {
    Impl& m = *impl_;
    const auto blocked = [&](vec3 to) {
        const JPH::RRayCast ray(Jm(at), Jm(to - at));
        JPH::RayCastSettings rs;
        rs.SetBackFaceMode(JPH::EBackFaceMode::CollideWithBackFaces);
        for (const auto& t : m.terrain) {
            if (t.body.IsInvalid()) continue;
            JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> hit;
            m.bi->GetTransformedShape(t.body).CastRay(ray, rs, hit);
            if (hit.HadHit()) return true;
        }
        return false;
    };
    const auto shapes = [&](const Impl::LooseE& l) {
        float invMass = 0;
        {
            JPH::BodyLockRead lock(m.sys.GetBodyLockInterfaceNoLock(), l.body);
            if (lock.Succeeded() && lock.GetBody().IsDynamic()) invMass = lock.GetBody().GetMotionProperties()->GetInverseMass();
        }
        const auto world = loose(l.id);
        if (invMass <= 0 || !world) return;
        const float cap = 200.0f / invMass;
        for (const Prim& p : l.physics->prims) {
            if (!p.solid() || p.blast == 0) continue;
            const mat4 seg = p.segment < int(l.physics->segments.size()) ? l.physics->segments[size_t(p.segment)] : mat4(1);
            const mat4 f = *world * seg * glm::translate(mat4(1), p.pos) * glm::mat4_cast(p.rot);
            const vec3 c(f[3]);
            vec3 d = c - at;
            const float dist = glm::length(d);
            if (dist > radius || dist < 1e-5f || blocked(c)) continue;
            d.z += 0.5f * dist;
            const float eps = 6.1035156e-05f;
            d = std::abs(d.x) < eps && std::abs(d.y) < eps && std::abs(d.z) < eps ? vec3(0, 0, 1) : glm::normalize(d);
            const vec3 local = glm::transpose(mat3(f)) * (at - c); // the blast centre in the primitive's frame
            float area = 0;
            vec3 nearest(0);
            if (p.kind == PrimKind::Box) {
                area = 2 * (p.size.x * p.size.y + p.size.y * p.size.z + p.size.z * p.size.x);
                nearest = glm::clamp(local, -0.5f * p.size, 0.5f * p.size);
            } else if (p.kind == PrimKind::Sphere) {
                area = 12.566371f * p.radius * p.radius;
                nearest = glm::normalize(local) * std::min(p.radius, glm::length(local));
            } else {
                area = p.radius * 6.2831855f * (2 * p.radius + p.length);
                const vec3 axis(0, 0, std::clamp(local.z, -0.5f * p.length, 0.5f * p.length));
                const vec3 out = local - axis;
                nearest = axis + (glm::length(out) > p.radius ? glm::normalize(out) * p.radius : out);
            }
            const float impulse = std::min(0.01f * float(p.blast) * 0.0004f * area * near * (1 - dist / radius), cap);
            if (impulse <= 0) continue;
            m.bi->AddImpulse(l.body, Jm(d * impulse), JPH::RVec3(Jm(c + mat3(f) * nearest)));
        }
    };
    const auto push = [&](JPH::BodyID id) {
        const vec3 p = G(m.bi->GetCenterOfMassPosition(id)) * kUnitsPerMetre, d = p - at;
        const float l = glm::length(d);
        if (l >= radius) return;
        m.bi->AddLinearVelocity(id, Jm((l > 1e-3f ? glm::normalize(d + vec3(0, 0, 0.5f * l)) : vec3(0, 0, 1)) * glm::mix(near, edge, l / radius)));
    };
    for (size_t i = 0; i < bodies.size(); ++i)
        if (bodies[i].invMass > 0) push(m.hingeBodies[i]);
    for (const auto& l : m.loose)
        if (l.physics) shapes(l);
        else push(l.body);
    for (const auto& r : m.ragdolls)
        for (const auto b : r.bodies) push(b);
}

bool Scene::knock(int32_t id, vec3 velocity, vec3 at) {
    const auto it = std::ranges::find(impl_->loose, id, &Impl::LooseE::id);
    if (it == impl_->loose.end()) return false;
    float invMass = 0;
    {
        JPH::BodyLockRead lock(impl_->sys.GetBodyLockInterfaceNoLock(), it->body);
        if (lock.Succeeded() && lock.GetBody().IsDynamic()) invMass = lock.GetBody().GetMotionProperties()->GetInverseMass();
    }
    if (invMass <= 0) return false;
    impl_->bi->SetLinearAndAngularVelocity(it->body, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    impl_->bi->AddImpulse(it->body, Jm(velocity) / invMass, JPH::RVec3(Jm(at)));
    impl_->beginKnock(*it, G(impl_->bi->GetCenterOfMassPosition(it->body)) * kUnitsPerMetre);
    return true;
}

// ---- vehicles ---------------------------------------------------------------------------------------------------------
// tru.exe's Vehicle is one rigid body (cdc physics; no Havok in the exe, docs/re/BINARIES.md §5.3) with a ray per wheel
// from its suspension top (0x792900 Vehicle_UpdateWheels) and a spring along it;
// Jolt's VehicleConstraint is the same model (ray collision tester). Mapping: docs/formats/PHYSICS.md "Vehicles".
Scene::Impl::VehicleE Scene::Impl::makeVehicle(int32_t id, const VehicleSpec& spec, const mat4& model) {
    MassProps mp = massProps(*spec.physics);
    if (mp.mass <= 0) mp.mass = 666, mp.com = vec3(0, 0, 20), mp.inertia = mat3(0.4f * 666 * 20 * 20); // as setLoose
    const quat rot = glm::normalize(glm::quat_cast(mat3(model)));
    const auto bodyId = body(looseShape(*spec.physics, mp.com), vec3(model * glm::vec4(mp.com, 1)), rot, kLayerVehicle,
                             mp.mass, mp.inertia, "v" + std::to_string(id));
    bi->SetMotionQuality(bodyId, JPH::EMotionQuality::LinearCast); // fast over thin terrain
    JPH::VehicleConstraintSettings s;
    s.mUp = JPH::Vec3(0, 0, 1), s.mForward = JPH::Vec3(0, -1, 0); // model -Y forward
    s.mMaxPitchRollAngle = spec.maxPitchRoll > 0 ? spec.maxPitchRoll : JPH::JPH_PI;
    auto* ctl = new JPH::WheeledVehicleControllerSettings;
    for (size_t i = 0; i < spec.wheels.size(); ++i) {
        const auto& w = spec.wheels[i];
        auto* ws = new JPH::WheelSettingsWV;
        ws->mPosition = Jm(w.attach - mp.com);
        ws->mSuspensionDirection = JPH::Vec3(0, 0, -1), ws->mSteeringAxis = ws->mWheelUp = JPH::Vec3(0, 0, 1);
        ws->mWheelForward = JPH::Vec3(0, -1, 0);
        ws->mSuspensionMinLength = 0, ws->mSuspensionMaxLength = std::max(w.travel * kM, 0.001f);
        ws->mSuspensionSpring.mFrequency = w.frequency, ws->mSuspensionSpring.mDamping = w.damping;
        ws->mRadius = std::max(w.radius * kM, 0.01f), ws->mWidth = std::max(w.width * kM, 0.01f);
        if (w.mass > 0) ws->mInertia = 0.5f * w.mass * ws->mRadius * ws->mRadius;
        ws->mAngularDamping = 0;
        if (w.friction > 0) { // Jolt's default curves (peak 1.2 at slip 0.06 / 3 degrees) scaled to the data's peak
            ws->mLongitudinalFriction.Clear(), ws->mLateralFriction.Clear();
            for (const auto& [slip, f] : {std::pair(0.0f, 0.0f), {0.06f, 1.0f}, {0.2f, 0.833f}}) ws->mLongitudinalFriction.AddPoint(slip, f * w.friction);
            for (const auto& [slip, f] : {std::pair(0.0f, 0.0f), {3.0f, 1.0f}, {20.0f, 0.833f}}) ws->mLateralFriction.AddPoint(slip, f * w.friction);
        }
        ws->mMaxSteerAngle = w.steer, ws->mMaxBrakeTorque = w.brake, ws->mMaxHandBrakeTorque = w.handBrake;
        // tru.exe applies a wheel's forces `raise` x (attach -> contact) above the contact (0x792900 Vehicle_UpdateWheels); Jolt takes one
        // fixed point: the same fraction of the full travel [I].
        ws->mEnableSuspensionForcePoint = w.raise > 0;
        ws->mSuspensionForcePoint = ws->mPosition + ws->mSuspensionDirection * ((1 - w.raise) * ws->mSuspensionMaxLength);
        s.mWheels.push_back(ws);
    }
    // The wheels roll free and brake; the drive is tru.exe's force per wheel (drive). Jolt's engine stays out: one
    // differential (Jolt needs a driven wheel) behind a manual gearbox left in neutral.
    ctl->mDifferentials.resize(1);
    ctl->mDifferentials[0].mRightWheel = int(spec.wheels.size()) - 1;
    ctl->mTransmission.mMode = JPH::ETransmissionMode::Manual;
    s.mController = ctl;
    JPH::Body* b = sys.GetBodyLockInterfaceNoLock().TryGetBody(bodyId);
    JPH::Ref<JPH::VehicleConstraint> c = new JPH::VehicleConstraint(*b, s);
    c->SetVehicleCollisionTester(new JPH::VehicleCollisionTesterRay(kLayerVehicle, JPH::Vec3(0, 0, 1)));
    sys.AddConstraint(c), sys.AddStepListener(c);
    return {id, &spec, bodyId, mp.com, c, {}, vec3(0), vec3(0)};
}

// The engine (tru.exe 0x791D10 Vehicle_ComputeEngineTorque, 0x792900 Vehicle_UpdateWheels): rpm from the speed of the driven wheels over the ground, sum(drive x
// v / radius) x ratio; torque from the curve (none above the top rpm; reverse: its fixed torque) x throttle x ratio;
// each driven wheel on the ground pushes its drive share / radius of it along the body's forward axis, at its force
// point. (Uses only state Jolt saves: the wheels' contact bodies.)
void Scene::Impl::drive(const VehicleE& v) {
    const VehicleSpec& spec = *v.spec;
    if (v.drive.forward <= 0 || spec.torque.empty()) return;
    const JPH::RMat44 world = bi->GetWorldTransform(v.body);
    const JPH::Vec3 forward = world.Multiply3x3(JPH::Vec3(0, -1, 0)); // the force's direction: the body's (0x792900 Vehicle_UpdateWheels)
    const float speed = bi->GetLinearVelocity(v.body).Dot(forward); // m/s
    const float ratio = v.drive.reverse ? spec.reverseRatio : spec.ratio;
    float omega = 0;
    for (const auto& w : spec.wheels) omega += w.drive * std::abs(speed) / std::max(w.radius * kM, 0.01f);
    const float wheelRpm = omega * ratio * 60 / (2 * JPH::JPH_PI);
    if (wheelRpm > spec.maxRpm) return;
    // Launch (0x791D10 Vehicle_ComputeEngineTorque flag bit 22): the torque is read at the rpm the rider revved up to, not at the wheels'.
    const float rpm = v.drive.rpm > 0 ? v.drive.rpm : wheelRpm;
    float torque = spec.reverseTorque;
    if (!v.drive.reverse) {
        const float x = std::clamp(rpm, spec.minRpm, spec.maxRpm) / spec.maxRpm * float(spec.torque.size() - 1);
        const size_t i = std::min(size_t(x), spec.torque.size() - 1), j = std::min(i + 1, spec.torque.size() - 1);
        torque = spec.maxTorque * (spec.torque[i] + (spec.torque[j] - spec.torque[i]) * (x - float(i)));
    }
    torque *= v.drive.forward * v.drive.torqueScale * ratio * (v.drive.reverse ? -1.0f : 1.0f);
    const auto& wheels = v.c->GetWheels();
    for (size_t i = 0; i < wheels.size(); ++i) {
        const auto& w = spec.wheels[i];
        if (w.drive <= 0 || !wheels[i]->HasContact()) continue;
        const JPH::WheelSettings* ws = wheels[i]->GetSettings();
        const JPH::Vec3 local = ws->mEnableSuspensionForcePoint ? ws->mSuspensionForcePoint : ws->mPosition;
        bi->AddForce(v.body, forward * (w.drive * torque / std::max(w.radius * kM, 0.01f)), world * local);
    }
}

// This step's driver input, frame shift and kicks (after a restored state, which records the previous inputs).
void Scene::Impl::driveVehicles() {
    for (auto& v : vehicles) {
        if (v.shift != vec3(0)) bi->SetPosition(v.body, bi->GetPosition(v.body) + Jm(v.shift), JPH::EActivation::Activate);
        if (v.kick != vec3(0)) bi->AddLinearVelocity(v.body, Jm(v.kick));
        auto* c = static_cast<JPH::WheeledVehicleController*>(v.c->GetController());
        c->SetDriverInput(0, v.drive.right, v.drive.brake, v.drive.handBrake);
        drive(v);
        // Lean: the roll about the forward axis (from the world's up) is servoed to drive.lean at leanRate on the ground
        // and in the air (tru.exe 0x793680 Bike::Update: a motor on the body; Vehicle.cpp picks the target); pitch is free up to the
        // data's tilt limit (mMaxPitchRollAngle). Jolt's MotorcycleController leans with a spring that pumped energy
        // into this light, tall chassis (and a parked bike falls over).
        const JPH::Quat q = bi->GetRotation(v.body);
        const JPH::Vec3 fwd = q * JPH::Vec3(0, -1, 0), up = q * JPH::Vec3(0, 0, 1), side = fwd.Cross(JPH::Vec3(0, 0, 1));
        if (side.LengthSq() > 1e-4f) {
            const float roll = -std::asin(std::clamp(up.Dot(side.Normalized()), -1.0f, 1.0f)); // + = left side down
            const JPH::Vec3 w = bi->GetAngularVelocity(v.body);
            bi->SetAngularVelocity(v.body, w + fwd * (-v.spec->leanRate * (v.drive.lean - roll) - w.Dot(fwd)));
        }
        if (v.drive.yawTorque != 0) bi->AddTorque(v.body, up * v.drive.yawTorque);
        if (v.drive.sideForce != 0) bi->AddForce(v.body, q * JPH::Vec3(v.drive.sideForce, 0, 0));
        if (const auto& wheels = v.c->GetWheels(); v.drive.pushWheel >= 0 && size_t(v.drive.pushWheel) < wheels.size()) {
            const JPH::Wheel& wh = *wheels[size_t(v.drive.pushWheel)];
            const JPH::RVec3 at = wh.HasContact() ? wh.GetContactPosition() : bi->GetWorldTransform(v.body) * wh.GetSettings()->mPosition;
            bi->AddForce(v.body, q * JPH::Vec3(v.drive.push.x, v.drive.push.y, v.drive.push.z), at);
        }
        if (const JPH::Vec3 w = bi->GetAngularVelocity(v.body); v.drive.maxYawRate > 0 && std::abs(w.GetZ()) > v.drive.maxYawRate)
            bi->SetAngularVelocity(v.body, JPH::Vec3(w.GetX(), w.GetY(), std::copysign(v.drive.maxYawRate, w.GetZ())));
        if (const auto& wheels = v.c->GetWheels(); v.drive.pinWheel >= 0 && size_t(v.drive.pinWheel) < wheels.size() && wheels[size_t(v.drive.pinWheel)]->HasContact()) {
            const JPH::Vec3 r = JPH::Vec3(wheels[size_t(v.drive.pinWheel)]->GetContactPosition() - bi->GetCenterOfMassPosition(v.body));
            const JPH::Vec3 lin = bi->GetLinearVelocity(v.body), at = lin + bi->GetAngularVelocity(v.body).Cross(r);
            bi->SetLinearVelocity(v.body, lin - JPH::Vec3(at.GetX(), at.GetY(), 0));
        }
        v.shift = v.kick = vec3(0);
    }
}

void Scene::setVehicles(std::span<const Vehicle> vehicles) {
    Impl& m = *impl_;
    std::vector<Impl::VehicleE> next;
    for (const auto& v : vehicles) {
        const auto it = std::ranges::find(m.vehicles, v.id, &Impl::VehicleE::id);
        if (it != m.vehicles.end() && it->spec == v.spec) next.push_back(std::move(*it)), it->id = INT32_MIN;
        else if (v.spec && v.spec->physics) next.push_back(m.makeVehicle(v.id, *v.spec, v.model));
        else continue;
        next.back().drive = v.drive, next.back().shift += v.shift, next.back().kick += v.kick;
    }
    for (auto& v : m.vehicles)
        if (v.id != INT32_MIN) m.dropVehicle(v);
    m.vehicles = std::move(next);
}

std::optional<VehicleState> Scene::vehicle(int32_t id) const {
    const auto it = std::ranges::find(impl_->vehicles, id, &Impl::VehicleE::id);
    if (it == impl_->vehicles.end()) return std::nullopt;
    VehicleState s;
    JPH::RVec3 p;
    JPH::Quat q;
    impl_->bi->GetPositionAndRotation(it->body, p, q);
    s.model = glm::translate(mat4(1), G(p) * kUnitsPerMetre) * glm::mat4_cast(G(q)) * glm::translate(mat4(1), -it->com);
    s.vel = G(impl_->bi->GetLinearVelocity(it->body)) * kUnitsPerMetre;
    const auto& wheels = it->c->GetWheels();
    for (size_t i = 0; i < wheels.size(); ++i)
        if (wheels[i]->HasContact()) s.contacts |= 1u << i;
    if (!wheels.empty()) s.wheelAngle = wheels.back()->GetRotationAngle();
    s.rpm = static_cast<const JPH::WheeledVehicleController*>(it->c->GetController())->GetEngine().GetCurrentRPM();
    return s;
}

bool Scene::lastRestoreApplied() const { return impl_->restored; }
bool Scene::restorePending() const { return bool(impl_->pending); }

void Scene::finishRestore(const Character& lara) {
    Impl& m = *impl_;
    if (!m.pending) return;
    setCharacter(m.pendingIds.contains("a") ? &lara : nullptr);
    m.createSolids();
    m.applyRestore();
}

// Order: new solids, a pending restored state (Scene::restore), drives (which may rebuild constraints), kinematic
// moves, the fixed constraint order, Jolt's step. A loaded scene therefore steps exactly as the saved one would have.
void Scene::step(float dt) {
    Impl& m = *impl_;
    m.createSolids();
    if (m.pending) m.applyRestore();
    for (size_t i = 0; i < hinges.size(); ++i) { // limits; motor toward the target, rate-limited, landing on it
        const Hinge& h = hinges[i];
        Axis& a = *m.hingeJoints[i];
        m.limits(a, true, h.lo, h.hi);
        if (h.target && h.maxTorque > 0) {
            a.h()->GetMotorSettings().SetTorqueLimit(h.maxTorque * kM * kM);
            a.h()->SetMotorState(JPH::EMotorState::Velocity);
            a.h()->SetTargetAngularVelocity(std::clamp((*h.target - a.q()) / dt, -h.maxSpeed, h.maxSpeed));
        } else {
            a.h()->SetMotorState(JPH::EMotorState::Off);
        }
    }
    for (auto& e : m.joints) { // a pushed driver's followers drop their motors (tru.exe: her push drives the chain)
        if (e.live->velocityDelta != 0) {
            const float scale = e.j.counterweighted ? multibodyForceScale(dt) : 1.0f;
            m.placeJoint(e, e.live->x, e.live->v + e.live->velocityDelta * scale);
            e.live->velocityDelta = 0;
        }
        if (e.j.onRail() && e.live->hookImpulse != vec3(0)) {
            // 0x4DD710 ignores force on the sleeping anchor until the connected island wakes in 0x4F0800.
            if (e.live->awakeFrames == 0) {
                m.bi->ActivateBody(e.ax->carrier);
                m.bi->ActivateBody(e.body);
                e.live->awakeFrames = Joint1::sleepDelay;
            } else {
                const auto arm = m.bi->GetRotation(e.body) * Jm(e.j.hookArm - e.j.loadedArm());
                const auto impulse = Jm(e.live->hookImpulse * (kFrame * multibodyForceScale(dt)));
                m.bi->AddImpulse(e.body, impulse, m.bi->GetCenterOfMassPosition(e.body) + arm);
            }
            e.live->hookImpulse = vec3(0);
        }
        if (e.j.multibodyGravity() && e.j.mass > 0) m.bi->SetGravityFactor(e.body, multibodyGravityFactor(dt));
        bool followerOfPush = false;
        for (const auto& l : m.links)
            if (l.l.follower == e.key)
                if (const auto* d = m.findJoint(l.l.driver); d && d->live && d->live->push != 0) followerOfPush = true;
        m.driveJoint(e, *e.live, followerOfPush);
    }
    for (const auto& l : m.links) {
        const auto* a = m.findJoint(l.l.driver);
        const auto* b = m.findJoint(l.l.follower);
        if (!a || !b || (!a->j.allowSleep && !b->j.allowSleep)) continue;
        const bool first = m.bi->IsActive(a->body), second = m.bi->IsActive(b->body);
        if (first != second) m.bi->ActivateBody(first ? b->body : a->body);
    }
    for (auto& e : m.joints3)
        if (e.live) m.driveJoint3(e, *e.live);
    m.driveVehicles();
    m.moveProxies(dt);
    m.driveCharacter(dt);
    m.buoyancy(dt);
    for (const auto& r : m.rope) // the rope's pull on its bends (Scene::setRopeBends)
        if (r.force != vec3(0)) m.bi->AddForce(r.body, Jm(r.force));
    for (const LooseDrive& d : std::exchange(m.looseDrives, {})) { // Scene::setLooseDrives: this step only
        const auto l = std::ranges::find(m.loose, d.id, &Impl::LooseE::id);
        if (l == m.loose.end()) continue;
        float invMass = 0;
        JPH::Mat44 inertia = JPH::Mat44::sIdentity();
        {
            JPH::BodyLockRead lock(m.sys.GetBodyLockInterfaceNoLock(), l->body);
            if (!lock.Succeeded() || !lock.GetBody().IsDynamic()) continue;
            const JPH::MotionProperties& mp = *lock.GetBody().GetMotionProperties();
            invMass = mp.GetInverseMass();
            inertia = mp.GetInverseInertiaForRotation(JPH::Mat44::sRotation(lock.GetBody().GetRotation())).Inversed3x3();
        }
        if (invMass <= 0) continue;
        m.bi->AddForce(l->body, Jm(d.accel) / invMass); // both wake the body
        m.bi->AddTorque(l->body, inertia.Multiply3x3(J(d.spin)));
    }
    for (auto& l : m.loose) // knocked bodies clear of where they were knocked: the walls hold them again
        if (l.clear > 0 && glm::distance(G(m.bi->GetCenterOfMassPosition(l.body)) * kUnitsPerMetre, l.knockedAt) > l.clear)
            m.bi->SetUserData(l.body, 0), l.clear = 0;
    m.reorder();
    m.sys.Update(dt, 1, &m.temp, &m.jobs);
    for (size_t i = 0; i < bodies.size(); ++i) {
        JPH::RVec3 p;
        JPH::Quat q;
        const auto id = m.hingeBodies[i];
        m.bi->GetPositionAndRotation(id, p, q);
        bodies[i].pos = G(p) * kUnitsPerMetre, bodies[i].rot = G(q);
        bodies[i].vel = G(m.bi->GetLinearVelocity(id)) * kUnitsPerMetre, bodies[i].angVel = G(m.bi->GetAngularVelocity(id));
    }
    // 0x4EF830 integrates the solved velocity once. Jolt's additional position solve
    // otherwise moves the slide a second time as the ring turns. Keep the momentum.
    for (auto& e : m.joints) {
        auto& j = *e.live;
        if (!j.rail || !j.grappleLoaded || !m.bi->IsActive(e.body)) continue;
        if (!j.hinge) {
            const float speed = glm::dot(G(m.bi->GetLinearVelocity(e.body)), j.axis) * kUnitsPerMetre;
            m.bi->SetPosition(e.body, Jm(j.pivot + j.arm + j.axis * (e.x + speed * dt)), JPH::EActivation::DontActivate);
            continue;
        }
        // 0x4DD920 normalizes q + (omega * dt / 2) * q. The carrier is integrated first.
        const float omega = glm::dot(G(m.bi->GetAngularVelocity(e.body)), j.axis);
        const auto q = glm::angleAxis(e.x + 2.0f * std::atan(omega * dt * 0.5f), j.axis);
        const auto offset = m.bi->GetCenterOfMassPosition(e.ax->carrier) - e.ax->carrierZero;
        m.bi->SetPositionAndRotation(e.body, Jm(j.pivot + q * j.loadedArm()) + offset, J(q), JPH::EActivation::DontActivate);

        // 0x4EC9C0 tests all bodies before sleeping the island. The hook has the strictest limits.
        if (!j.payload) continue;
        const auto arm = m.bi->GetRotation(e.body) * Jm(j.hookArm - j.loadedArm());
        const auto tip = m.bi->GetCenterOfMassPosition(e.body) + arm;
        const bool still = m.bi->GetPointVelocity(e.body, tip).Length() < 0.01f * kFrame * kM &&
                           m.bi->GetAngularVelocity(e.body).Length() < 0.01f * kFrame &&
                           m.bi->GetLinearVelocity(e.ax->carrier).Length() < kFrame * kM;
        j.awakeFrames = still ? std::max(0.0f, j.awakeFrames - dt * kFrame) : Joint1::sleepDelay;
        if (j.awakeFrames == 0) {
            const JPH::BodyID bodies[]{e.ax->carrier, e.body};
            m.bi->DeactivateBodies(bodies, 2);
        }
    }
    for (auto& e : m.joints) {
        Joint1& j = *e.live;
        if (j.hinge) {
            j.x = e.x + wrap(e.ax->q() - wrap(e.x));
            j.v = glm::dot(G(m.bi->GetAngularVelocity(e.body)), j.axis) / kFrame;
        } else {
            j.x = e.ax->q() * kUnitsPerMetre;
            j.v = glm::dot(G(m.bi->GetLinearVelocity(e.body)), j.axis) * kUnitsPerMetre / kFrame;
        }
        j.push = 0, j.pushBound = 0, j.grip = false;
        e.x = j.x, e.v = j.v, e.live = nullptr;
    }
    for (auto& e : m.swings) {
        const vec3 com = G(m.bi->GetCenterOfMassPosition(e.body)) * kUnitsPerMetre;
        const quat rot = G(m.bi->GetRotation(e.body));
        e.live->pose = glm::translate(mat4(1), com - rot * e.com) * glm::mat4_cast(rot);
        e.live = nullptr;
    }
    for (auto& e : m.joints3) {
        if (!e.live) continue;
        Joint3& j = *e.live;
        j.x = G(m.bi->GetCenterOfMassPosition(e.body)) * kUnitsPerMetre - e.com0;
        j.v = G(m.bi->GetLinearVelocity(e.body)) * kUnitsPerMetre / kFrame;
        j.push = vec3(0), j.pushBound = 0, j.grip = false, j.pushGain = 1;
        e.x = j.x, e.v = j.v, e.live = nullptr;
    }
}

// Header: bodies {key, Jolt BodyID}, constraint zeros {key, ref}, constraint count.
// Version 2 also records active knocks {loose ID, origin}. Jolt omits body user data from
// PhysicsSystem::SaveState(All): global, bodies, contact cache, constraints (our link rows record their warm start).
std::string Scene::save() const {
    const Impl& m = *impl_;
    // Restoring defers body and joint creation until the first simulation step. A second
    // save at the load screen must keep the original IDs, constraints and contact cache.
    if (m.pending) return m.pending->GetData();
    JPH::StateRecorderImpl r;
    const auto str = [&](const std::string& s) { r.Write(uint32_t(s.size())), r.WriteBytes(s.data(), s.size()); };
    std::vector<std::pair<std::string, JPH::BodyID>> ids;
    std::vector<std::pair<std::string, float>> refs;
    for (size_t i = 0; i < m.hingeBodies.size(); ++i) ids.push_back({"h" + std::to_string(i), m.hingeBodies[i]});
    for (size_t i = 0; i < m.hingeJoints.size(); ++i) refs.push_back({"h" + std::to_string(i), m.hingeJoints[i]->ref});
    for (const auto& e : m.joints) ids.push_back({Impl::jointKey(e.key), e.body}), refs.push_back({Impl::jointKey(e.key), e.ax->ref});
    for (const auto& s : m.swings) ids.push_back({"s" + std::to_string(s.key), s.body});
    for (const auto& e : m.joints3) ids.push_back({"f" + std::to_string(e.key), e.body});
    for (const auto& l : m.loose) ids.push_back({"l" + std::to_string(l.id), l.body});
    for (const auto& v : m.vehicles) ids.push_back({"v" + std::to_string(v.id), v.body});
    for (const auto& r : m.ragdolls)
        for (size_t b = 0; b < r.bodies.size(); ++b) ids.push_back({"r" + std::to_string(r.id) + "." + std::to_string(b), r.bodies[b]});
    for (const auto& t : m.terrain) {
        if (!t.body.IsInvalid()) ids.push_back({"t" + t.t.name, t.body});
        if (!t.vehicleBody.IsInvalid()) ids.push_back({"b" + t.t.name, t.vehicleBody});
    }
    for (size_t i = 0; i < m.proxies.size(); ++i)
        if (!m.proxies[i].body.IsInvalid()) ids.push_back({"p" + std::to_string(i), m.proxies[i].body});
    if (!m.lara.IsInvalid()) ids.push_back({"a", m.lara});
    for (size_t i = 0; i < m.rope.size(); ++i) ids.push_back({"q" + std::to_string(i), m.rope[i].body});
    const uint32_t knocks = uint32_t(std::ranges::count_if(m.loose, [](const auto& l) { return l.clear > 0; }));
    r.Write(uint32_t(knocks ? 2 : 1));
    r.Write(uint32_t(ids.size()));
    for (const auto& [key, id] : ids) str(key), r.Write(id.GetIndexAndSequenceNumber());
    r.Write(uint32_t(refs.size()));
    for (const auto& [key, ref] : refs) str(key), r.Write(ref);
    r.Write(uint32_t(m.ordered().size()));
    if (knocks) {
        r.Write(knocks);
        for (const auto& l : m.loose)
            if (l.clear > 0) r.Write(l.id), r.Write(l.knockedAt.x), r.Write(l.knockedAt.y), r.Write(l.knockedAt.z);
    }
    m.sys.SaveState(r, JPH::EStateRecorderState::All);
    return r.GetData();
}

bool Scene::restore(std::string_view state) {
    Impl& m = *impl_;
    m.restored = false;
    for (auto& l : m.links) m.sys.RemoveConstraint(l.c);
    // Each suspended body owns a constraint to its parent joint. Drop that constraint before the parent.
    for (auto& s : m.swings) m.sys.RemoveConstraint(s.c), m.remove(s.body);
    m.swings.clear();
    for (auto it = m.joints.rbegin(); it != m.joints.rend(); ++it) m.dropJoint(*it);
    for (auto& e : m.joints3) m.dropJoint3(e);
    m.joints3.clear();
    clearHinges();
    for (auto& r : m.rope) m.dropRope(r); // before the loose bodies they are pinned to
    m.rope.clear();
    for (auto& l : m.loose) {
        if (l.hang) m.sys.RemoveConstraint(l.hang);
        m.remove(l.body);
    }
    for (auto& v : m.vehicles) m.dropVehicle(v);
    for (auto& r : m.ragdolls) m.dropRagdoll(r);
    for (auto& t : m.terrain) m.remove(t.body), m.remove(t.vehicleBody);
    for (auto& p : m.proxies) m.remove(p.body);
    m.remove(m.lara);
    m.links.clear(), m.joints.clear(), m.loose.clear(), m.vehicles.clear(), m.proxies.clear(), m.ragdolls.clear();
    m.pending.reset(), m.pendingIds.clear(), m.reserved.clear(), m.pendingRefs.clear(), m.pendingKnocks.clear();
    if (state.empty()) return false; // old saves and New Game also discard a pending restore from the previous session
    auto r = std::make_unique<JPH::StateRecorderImpl>();
    r->WriteBytes(state.data(), state.size());
    const auto str = [&] {
        uint32_t n = 0;
        r->Read(n);
        std::string s(r->IsFailed() || n > state.size() ? 0 : n, '\0');
        r->ReadBytes(s.data(), s.size());
        return s;
    };
    uint32_t version = 0, count = 0;
    r->Read(version), r->Read(count);
    if ((version != 1 && version != 2) || count > 4096 || r->IsFailed()) return false;
    for (uint32_t i = 0; i < count && !r->IsFailed(); ++i) {
        const std::string key = str();
        uint32_t raw = 0;
        r->Read(raw);
        const JPH::BodyID id(raw);
        if (id.GetIndex() >= 4096 || !m.reserved.insert(id.GetIndex()).second || !m.pendingIds.emplace(key, id).second)
            return m.pendingIds.clear(), m.reserved.clear(), false;
    }
    r->Read(count);
    for (uint32_t i = 0; i < count && !r->IsFailed(); ++i) {
        const std::string key = str();
        r->Read(m.pendingRefs[key]);
    }
    r->Read(m.pendingConstraints);
    bool valid = !r->IsFailed();
    if (valid && version == 2) {
        r->Read(count);
        valid = !r->IsFailed() && count <= m.pendingIds.size();
        for (uint32_t i = 0; i < count && valid; ++i) {
            int32_t id = 0;
            vec3 p(0);
            r->Read(id), r->Read(p.x), r->Read(p.y), r->Read(p.z);
            valid = !r->IsFailed() && std::isfinite(glm::length(p)) && m.pendingIds.contains("l" + std::to_string(id)) &&
                    m.pendingKnocks.emplace(id, p).second;
        }
    }
    if (!valid) return m.pendingIds.clear(), m.reserved.clear(), m.pendingRefs.clear(), m.pendingKnocks.clear(), false;
    m.pending = std::move(r);
    // A pre-constructor save has no bodies yet. Restore its world settings
    // before the newly loaded unit creates its first constraints.
    if (m.pendingIds.empty() && !m.pendingConstraints) m.applyRestore();
    return true;
}

// ---- ragdolls ---------------------------------------------------------------------------------------------------------
// tru.exe 0x4F0B40 Ragdoll_CreateBoneBodyAndJoint per bone: a capsule from the start to the end point (radius, the total mass x share), and a joint to
// its parent at start + pivot: 1 a hinge about axis 1 (0x4DF5D0 HingeJoint_Init), 2 limits about axes 1 and 2 (0x4E08A0 PhysJoint_InitTwoAxisLimit), 3 a cone
// and limits about its twist axis (0x4EE5C0 Ragdoll_CreateConeTwistJoint): axis 1, or the bone when 0x49AFA0 Vec3_IsZero says axis 1 is unset [I]. Ours: a Jolt
// SixDOF constraint (pyramid swing), translation fixed, X = axis 1 (type 3: the twist axis, swinging within the cone
// about Y and Z), Y = axis 2; built with the bodies in the bind pose, so a joint's zero is the bind pose [I] (the
// poacher's death pose lies inside the limits so measured, knees and elbows included); joint friction like the motor
// bounds (impulse per 1/60 s step, PHYSICS.md "Havok -> Jolt") [I]. Parent and child do not collide (Jolt's filter).
void Scene::setRagdolls(std::span<const Ragdoll> ragdolls) {
    constexpr float pi = JPH::JPH_PI, kFriction = 0.6f; // surface friction [I] (Jolt's 0.2 lets bodies slide down stairs)
    Impl& m = *impl_;
    std::vector<const Ragdoll*> sorted; // by id: a fixed constraint order (Impl::ordered)
    for (const auto& r : ragdolls) sorted.push_back(&r);
    std::ranges::sort(sorted, {}, [](const Ragdoll* r) { return r->id; });
    std::vector<Impl::RagdollE> next;
    for (const Ragdoll* r : sorted) {
        if (const auto it = std::ranges::find(m.ragdolls, r->id, &Impl::RagdollE::id); it != m.ragdolls.end()) {
            next.push_back(std::move(*it)), it->id = INT32_MIN;
            continue;
        }
        if (!r->def || r->def->bones.empty() || r->frames.size() < r->def->bones.size()) continue;
        const RagdollDef& d = *r->def;
        const size_t n = d.bones.size();
        Impl::RagdollE e{r->id, {}, {}, {}};
        JPH::Ref<JPH::GroupFilterTable> filter = new JPH::GroupFilterTable(uint32_t(n));
        for (size_t b = 0; b < n; ++b)
            if (d.bones[b].parent >= 0) filter->DisableCollision(JPH::CollisionGroup::SubGroupID(b), JPH::CollisionGroup::SubGroupID(d.bones[b].parent));
        const auto bind = [&](int s) { return s >= 0 && size_t(s) < r->bind.size() ? r->bind[size_t(s)] : vec3(0); };
        std::vector<vec3> from(n), to(n);
        for (size_t b = 0; b < n; ++b) { // in the bind pose: body frame = its start segment's (rotation-free) bind frame
            const RagdollBone& o = d.bones[b];
            const vec3 seg = bind(o.segment);
            from[b] = seg + o.startOffset, to[b] = bind(o.endSegment) + o.endOffset;
            const vec3 dir = to[b] - from[b];
            const float len = glm::length(dir), radius = std::max(o.radius, 1.0f) * kM;
            JPH::Ref<JPH::ShapeSettings> s;
            if (len > 1e-3f) s = new JPH::CapsuleShapeSettings(0.5f * len * kM, radius);
            else s = new JPH::SphereShapeSettings(radius);
            const quat rot = len > 1e-3f ? quat(vec3(0, 1, 0), dir / len) : quat(1, 0, 0, 0); // Jolt capsules run along Y
            JPH::BodyCreationSettings bs(made(JPH::RotatedTranslatedShapeSettings(Jm(0.5f * (from[b] + to[b]) - seg), J(rot), s)), Jm(seg),
                                         JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, kLayerLoose);
            bs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            bs.mMassPropertiesOverride.mMass = std::max(d.mass * o.massShare * 0.01f, 0.1f);
            bs.mCollisionGroup = JPH::CollisionGroup(filter, JPH::CollisionGroup::GroupID(uint32_t(r->id)), JPH::CollisionGroup::SubGroupID(b));
            bs.mMotionQuality = JPH::EMotionQuality::LinearCast;
            bs.mFriction = kFriction, bs.mAngularDamping = 0.5f; // as the hinge bodies [I]
            e.bodies.push_back(m.add(bs, "r" + std::to_string(r->id) + "." + std::to_string(b), JPH::EActivation::Activate));
        }
        for (size_t b = 0; b < n; ++b) {
            const RagdollBone& o = d.bones[b];
            if (o.parent < 0 || o.joint < 1 || o.joint > 3) continue;
            const vec3 bone = to[b] - from[b];
            const bool axis = glm::length(o.axis1) > 1e-6f;
            const vec3 x = axis ? glm::normalize(o.axis1) : o.joint == 3 && glm::length(bone) > 1e-3f ? glm::normalize(bone) : vec3(1, 0, 0);
            const vec3 hint = o.joint == 2 ? o.axis2 : vec3(0);
            const vec3 y0 = hint - x * glm::dot(hint, x);
            const vec3 y = glm::length(y0) > 1e-3f ? glm::normalize(y0) : perpendicular(x);
            JPH::SixDOFConstraintSettings s; // world space, bodies in the bind pose
            s.mPosition1 = s.mPosition2 = Jm(from[b] + o.pivot);
            s.mAxisX1 = s.mAxisX2 = J(x), s.mAxisY1 = s.mAxisY2 = J(y);
            s.mSwingType = JPH::ESwingType::Pyramid;
            using A = JPH::SixDOFConstraintSettings::EAxis;
            for (const A a : {A::TranslationX, A::TranslationY, A::TranslationZ}) s.MakeFixedAxis(a);
            const auto rad = [&](int k) { return std::clamp(glm::radians(o.limits[k]), -pi, pi); };
            const auto limit = [&](A a, float lo, float hi) { s.SetLimitedAxis(a, std::min(lo, hi), std::max(lo, hi)); };
            limit(A::RotationX, rad(0), rad(1));
            if (o.joint == 1) s.MakeFixedAxis(A::RotationY), s.MakeFixedAxis(A::RotationZ);
            else if (o.joint == 2) limit(A::RotationY, rad(2), rad(3)), s.MakeFixedAxis(A::RotationZ);
            else limit(A::RotationY, -std::abs(rad(4)), std::abs(rad(4))), limit(A::RotationZ, -std::abs(rad(4)), std::abs(rad(4)));
            for (const A a : {A::RotationX, A::RotationY, A::RotationZ}) s.mMaxFriction[a] = o.friction * kFrame * kSolver * kM * kM;
            JPH::Ref<JPH::Constraint> c = m.bi->CreateConstraint(&s, e.bodies[size_t(o.parent)], e.bodies[b]);
            m.sys.AddConstraint(c);
            e.joints.push_back(c), e.jointBones.push_back(int(b));
        }
        size_t hit = 0; // the bone nearest the hit point takes the impulse
        for (size_t b = 0; b < n; ++b) {
            const mat4& f = r->frames[b];
            const vec3 v = b < r->velocity.size() ? r->velocity[b] : vec3(0);
            m.bi->SetPositionRotationAndVelocity(e.bodies[b], Jm(vec3(f[3])), J(glm::normalize(glm::quat_cast(mat3(f)))), Jm(v), JPH::Vec3::sZero());
            if (glm::distance(vec3(f[3]), r->hitPoint) < glm::distance(vec3(r->frames[hit][3]), r->hitPoint)) hit = b;
        }
        if (r->impulse != vec3(0)) m.bi->AddImpulse(e.bodies[hit], Jm(r->impulse), m.bi->GetCenterOfMassPosition(e.bodies[hit]));
        next.push_back(std::move(e));
    }
    for (auto& e : m.ragdolls)
        if (e.id != INT32_MIN) m.dropRagdoll(e);
    m.ragdolls = std::move(next);
}

void Scene::removeRagdoll(int32_t id) {
    auto& all = impl_->ragdolls;
    const auto it = std::ranges::find(all, id, &Impl::RagdollE::id);
    if (it == all.end()) return;
    impl_->dropRagdoll(*it);
    all.erase(it);
}

std::optional<Scene::RagdollPose> Scene::ragdoll(int32_t id) const {
    const auto it = std::ranges::find(impl_->ragdolls, id, &Impl::RagdollE::id);
    if (it == impl_->ragdolls.end()) return std::nullopt;
    RagdollPose p;
    p.asleep = true;
    for (const auto b : it->bodies) {
        JPH::RVec3 at;
        JPH::Quat q;
        impl_->bi->GetPositionAndRotation(b, at, q);
        p.frames.push_back(glm::translate(mat4(1), G(at) * kUnitsPerMetre) * glm::mat4_cast(G(q)));
        if (impl_->bi->IsActive(b)) p.asleep = false;
    }
    return p;
}

std::vector<Scene::RagdollJoint> Scene::ragdollJoints(int32_t id) const {
    std::vector<RagdollJoint> out;
    const auto it = std::ranges::find(impl_->ragdolls, id, &Impl::RagdollE::id);
    if (it == impl_->ragdolls.end()) return out;
    using A = JPH::SixDOFConstraintSettings::EAxis;
    for (size_t k = 0; k < it->joints.size() && k < it->jointBones.size(); ++k) {
        auto* c = static_cast<JPH::SixDOFConstraint*>(it->joints[k].GetPtr());
        const JPH::BodyID parent = c->GetBody1()->GetID(), child = c->GetBody2()->GetID();
        const JPH::Vec3 w = impl_->bi->GetAngularVelocity(child) - impl_->bi->GetAngularVelocity(parent);
        const JPH::Vec3 lambda = c->GetTotalLambdaRotation();
        bool limit = false;
        for (const A a : {A::RotationX, A::RotationY, A::RotationZ})
            if (!c->IsFixedAxis(a) && !c->IsFreeAxis(a) && std::abs(lambda[int(a) - int(A::RotationX)]) > 1e-7f) limit = true;
        out.push_back({it->jointBones[k], G(impl_->bi->GetCenterOfMassPosition(child)) * kUnitsPerMetre, glm::degrees(w.Length()), limit});
    }
    return out;
}

namespace {
// stepRopeSwing's own Jolt system: one rope body and the pivot, no collision layers that meet. Per thread (worlds tick
// on their own threads in the tests); emptied after every call, so it carries nothing from one call to the next.
struct RopeSim {
    struct Init { Init() { initJolt(); } } init;
    JPH::BroadPhaseLayerInterfaceTable layers{1, 1};
    JPH::ObjectLayerPairFilterTable pairs{1};
    std::optional<JPH::ObjectVsBroadPhaseLayerFilterTable> broad;
    JPH::TempAllocatorMalloc temp;
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    JPH::PhysicsSystem sys;
    RopeSim() {
        layers.MapObjectToBroadPhaseLayer(0, JPH::BroadPhaseLayer(0));
        broad.emplace(layers, 1, pairs, 1);
        sys.Init(4, 0, 4, 4, layers, *broad, pairs);
    }
};
} // namespace

void stepRopeSwing(RopeSwing& r, float dt) {
    thread_local RopeSim sim;
    JPH::BodyInterface& bi = sim.sys.GetBodyInterfaceNoLock();
    sim.sys.SetGravity(Jm(vec3(0, 0, -r.gravity)));
    JPH::BodyCreationSettings u(new JPH::SphereShape(30.0f * kM), Jm(r.pos), JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, 0);
    u.mAllowedDOFs = JPH::EAllowedDOFs::TranslationX | JPH::EAllowedDOFs::TranslationY | JPH::EAllowedDOFs::TranslationZ;
    u.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    u.mMassPropertiesOverride.mMass = r.mass;
    u.mLinearDamping = r.damping, u.mAngularDamping = 0, u.mAllowSleeping = false;
    u.mMaxLinearVelocity = 1.0e4f; // m/s: Jolt's default 500 (1900 units/s) is under her swing speeds
    u.mLinearVelocity = J(r.vel * kM);
    const JPH::BodyID user = bi.CreateAndAddBody(u, JPH::EActivation::Activate);
    JPH::BodyCreationSettings p(new JPH::SphereShape(3.95f * kM), Jm(r.pivot), JPH::Quat::sIdentity(), JPH::EMotionType::Static, 0);
    const JPH::BodyID pivot = bi.CreateAndAddBody(p, JPH::EActivation::DontActivate);
    JPH::DistanceConstraintSettings c;
    c.mSpace = JPH::EConstraintSpace::WorldSpace;
    c.mPoint1 = Jm(r.pivot), c.mPoint2 = Jm(r.pos);
    c.mMinDistance = 0, c.mMaxDistance = r.length * kM;
    JPH::TwoBodyConstraint* rope = bi.CreateConstraint(&c, pivot, user);
    sim.sys.AddConstraint(rope);
    sim.sys.Update(dt, 1, &sim.temp, &sim.jobs);
    r.pos = G(bi.GetCenterOfMassPosition(user)) / kM;
    r.vel = G(bi.GetLinearVelocity(user)) / kM;
    sim.sys.RemoveConstraint(rope);
    bi.RemoveBody(user), bi.DestroyBody(user);
    bi.RemoveBody(pivot), bi.DestroyBody(pivot);
}

} // namespace ou::physics
