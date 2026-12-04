// Enemy types from object DRMs (skeleton, role clips, enemy data) and enemy / generator intros of the loaded
// units. Layouts and evidence: docs/GAMEPLAY.md "Enemies".
#include "game/ai/Enemy.hpp"

#include "cdc/Cdc.hpp"
#include "formats/Formats.hpp"
#include "game/Game.hpp"
#include "physics/Physics.hpp"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace ou::game::ai {

namespace {

constexpr float kPi = 3.14159265f;
constexpr uint32_t kEnemyDataMagic = 0xDAF00018; // tru.exe 0x63C190 Enemy_Init refuses enemy data without it
constexpr uint32_t kEnemyFamily = 0x400000;     // ObjectBase oflags2 (+4) bit: "enemy" family (0x5BF0E0 OBTABLE_SelectObjectFamily)
constexpr int kUnknownPath = -2;                // EnemyState::path of a save without patrol fields

template <class T> T read(const cdc::Section& s, uint32_t off) {
    if (off + sizeof(T) > s.data.size()) throw cdc::FormatError("enemy data: read past the section end");
    T v;
    std::memcpy(&v, s.data.data() + off, sizeof v);
    return v;
}

std::optional<cdc::Drm> readObject(const cdc::BigfileSet& bf, const std::string& name) {
    auto bytes = bf.read("pc-w\\" + name + ".drm");
    if (!bytes) return std::nullopt;
    return cdc::parseDrm(std::move(*bytes));
}

uint32_t oflags2(const cdc::Drm& d) {
    const auto base = formats::objectBaseSection(d);
    return base ? read<uint32_t>(d.sections[*base], 4) : 0;
}

// Relocated pointer stored at `off` in section `section`.
std::optional<cdc::Pointer> ptrAt(const cdc::Drm& d, uint32_t section, uint32_t off) {
    const auto p = cdc::sectionPointers(d, section);
    const auto it = p.find(off);
    return it == p.end() ? std::nullopt : std::optional(it->second);
}

float deg(int16_t d) { return float(d) * kPi / 180.0f; }

// Chunk object `id` (objectlist) of a death record (ChunkDoll in Enemy.hpp; tru.exe 0x696F90 ChunkDoll_TryStart / 0x696B90 ChunkDoll_CreatePiece); nullopt when
// it is missing or has no pieces.
std::optional<ChunkDoll> loadChunkDoll(const cdc::BigfileSet& bf, uint16_t id) {
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    if (!list) return std::nullopt;
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    const auto name = names.find(id);
    const auto drm = name == names.end() ? std::nullopt : readObject(bf, name->second);
    const auto base = drm ? formats::objectBaseSection(*drm) : std::nullopt;
    const auto data = base ? ptrAt(*drm, *base, 0xC8) : std::nullopt;
    if (!data) return std::nullopt;
    const cdc::Section& ds = drm->sections[data->section];
    const uint32_t o = data->offset;
    const auto pieces = ptrAt(*drm, data->section, o + 0x1C);
    const uint32_t n = std::min(read<uint32_t>(ds, o + 0x18), 64u);
    if (!pieces || !n) return std::nullopt;
    ChunkDoll c{name->second, read<int32_t>(ds, o + 0x10), read<int32_t>(ds, o + 0x14), {}, {}};
    const cdc::Section& ps = drm->sections[pieces->section];
    for (uint32_t k = 0; k < n; ++k) {
        const uint32_t e = pieces->offset + 0x14 * k;
        c.pieces.push_back({read<uint8_t>(ps, e), read<int16_t>(ps, e + 2), read<int16_t>(ps, e + 4), read<float>(ps, e + 8),
                            read<uint32_t>(ps, e + 0x10)});
        while (c.models.size() <= size_t(c.pieces.back().model)) c.models.push_back(physics::loadObjectPhysics(*drm, uint32_t(c.models.size())));
    }
    return c;
}

// Senses record (layout: Senses in Enemy.hpp).
Senses readSenses(const cdc::Section& s, uint32_t o) {
    const auto cone = [&](uint32_t c) { return Cone{float(read<int16_t>(s, c)), deg(read<int16_t>(s, c + 2)), deg(read<int16_t>(s, c + 4))}; };
    Senses r;
    r.body = {cone(o + 4), cone(o + 0xA)};
    const auto pick = [&](uint32_t k) { const int16_t v = read<int16_t>(s, o + 0x10 + k); return v >= 0 ? v : read<int16_t>(s, o + 4 + k); };
    r.eye = {float(pick(0)), deg(pick(2)), deg(pick(4))};
    r.ray = read<uint8_t>(s, o + 0x44) == 0;
    r.loseTrack = read<float>(s, o + 0x20);
    return r;
}
} // namespace

// Clip names tried per role, first match wins: cats / thralls / spiders, soldiers (poacher, merc), bats. Fire, reload
// and death clips come from the enemy data records instead.
const std::array<std::vector<std::string_view>, size_t(Role::Count)> kRoleCandidates = {{
    {"passive_idle", "idle_passive", "idle"},                                         // Idle
    {"attack_idle", "idle_aggresive", "idle_aggressive", "idle_combat_stand", "swim_forward_medium"}, // Alert
    {"walk_forward_2", "walk", "combat_walk_forward", "bat_fly_passive", "swim_forward_slow", "walk_forward1"}, // Walk
    {"run_forward_2", "run", "combat_run_forward", "bat_fly_aggressive", "swim_forward_fast", "swim_forward_medium", "run_forward2"}, // Run
    {"simple_attack_static1", "rifle_bash", "attack_bite", "simple_attack", "slash_attack", "slash", "bite_2", "burst_attack",
     "simple_attack1"},                                                                // Attack
    {"hitreact_medium_front", "hitreact_medium", "hit_front", "hit_react_light_front", "hit_react_medium", "hit",
     "hit_react_medium_front"},                                                        // Hit
    {"death_static", "death_shot", "death", "damage_front_death", "dead_shot_front"}, // Death
    {"spawn_from_pool"},                                                              // Spawn
}};

bool isEnemyObject(const cdc::BigfileSet& bigfile, const std::string& name) {
    const auto d = readObject(bigfile, name);
    return d && (oflags2(*d) & kEnemyFamily);
}

std::shared_ptr<const EnemyType> loadEnemyType(const cdc::BigfileSet& bigfile, const std::string& name) {
    const auto drm = readObject(bigfile, name);
    if (!drm) throw std::runtime_error("pc-w\\" + name + ".drm not in bigfile");
    const auto base = formats::objectBaseSection(*drm);
    if (!base || !(oflags2(*drm) & kEnemyFamily)) throw std::runtime_error(name + ": not an enemy object");
    auto t = std::make_shared<EnemyType>();
    t->name = name;
    for (const auto& s : drm->sections)
        if (s.type == cdc::SectionType::Object) t->objectId = uint16_t(s.id); // object section id = objectlist id
    // Enemy data: ObjectBase +0xC8 (the instance+0x50 data tru.exe 0x63C190 Enemy_Init reads).
    const auto data = ptrAt(*drm, *base, 0xC8);
    if (!data) throw cdc::FormatError(name + ": ObjectBase +0xC8 has no enemy data");
    const cdc::Section& ed = drm->sections[data->section];
    const uint32_t o = data->offset;
    if (read<uint32_t>(ed, o) != kEnemyDataMagic) throw cdc::FormatError(name + ": enemy data magic mismatch");
    t->enemyClass = int32_t(read<uint32_t>(ed, o + 4));
    t->behaviour = read<uint8_t>(ed, o + 0xC);
    t->tuning.radius = read<float>(ed, o + 0x2C);
    // Component list (+0x20 componentListHead, next +0x1C): each field is read from the first node where it is non-null (getters
    // 0x614400..0x614940).
    const auto field = [&](uint32_t off) -> std::optional<cdc::Pointer> {
        auto node = ptrAt(*drm, data->section, o + 0x20);
        for (int hop = 0; node && hop < 16; ++hop, node = ptrAt(*drm, node->section, node->offset + 0x1C))
            if (const auto p = ptrAt(*drm, node->section, node->offset + off)) return p;
        return std::nullopt;
    };
    // Hit points: node +0x3C health_3C health block {casual, tomb raider, master} floats; tru.exe 0x63C190 Enemy_Init -> 0x620CC0 Enemy_GetMaxHealth -> 0x6E77B0 HealthBlock_GetForLevel picks
    // by the enemy health tailoring level 0x6E7710 Tailoring_GetEnemyHealthLevel (non-positive -> the middle one) into the health object at comp+0x2C64 health_2C64.
    if (const auto h = field(0x3C)) {
        for (uint32_t l = 0; l < 3; ++l) t->tuning.healthLevels[l] = read<float>(drm->sections[h->section], h->offset + 4 * l);
        t->tuning.health = t->tuning.healthLevels[1];
        // [I] block +0xC staggerDamage (cats 80, thralls 0), copied to comp+0x2C6C damageSinceMove next to the health object: read as the damage it
        // takes to stagger (EnemyHealth::m_damageSinceMove, TRLAU-menu-hook) — unconfirmed.
        t->tuning.staggerDamage = read<float>(drm->sections[h->section], h->offset + 0xC);
    }
    if (const auto r = field(0x5C); r && r->offset + 0x844 <= drm->sections[r->section].data.size()) { // EnemyTuning::DamageScale
        const cdc::Section& s = drm->sections[r->section];
        const auto f = [&](uint32_t off) { return read<float>(s, r->offset + off); };
        auto& d = t->tuning.damageScale;
        d.flag = f(0x838), d.class6 = f(0x820), d.class10 = f(0x824), d.class13 = f(0x828), d.class14 = f(0x83C), d.class16 = f(0x840);
        d.type1 = f(0x814), d.type2 = f(0x81C), d.type3 = f(0x818);
    }
    if (const auto s = field(0x30)) t->tuning.senses = t->tuning.combatSenses = readSenses(drm->sections[s->section], s->offset);
    if (const auto s = field(0x38)) t->tuning.combatSenses = readSenses(drm->sections[s->section], s->offset);
    if (const auto w = field(0x20)) { // 0x614400 EnemyData_GetWeaponRecord -> 0x614950 EnemyWeapon_Attach attaches it: {+2 gun, +8 segment field} (guns 2 / 3 at +4 / +6, none here)
        t->weapon = read<uint16_t>(drm->sections[w->section], w->offset + 2);
        t->gunMarker = read<int16_t>(drm->sections[w->section], w->offset + 8);
    }
    if (const auto list = t->weapon ? bigfile.read("\\tr8\\pc-w\\objectlist.txt") : std::nullopt) {
        const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
        if (const auto n = names.find(t->weapon); n != names.end()) t->weaponObject = n->second;
        if (const auto gun = t->weaponObject.empty() ? std::nullopt : loadWeapon(bigfile, t->weaponObject)) t->muzzle = gun->muzzle;
        const auto phys = physics::loadObjectPhysics(*drm); // segment field: < 0 HInfo marker -id (poachers -75), >= 0 segment
        int seg = t->gunMarker;
        for (const auto& m : phys.hmarkers)
            if (-m.id == t->gunMarker) seg = m.segment;
        if (const auto f = phys.frame(t->gunMarker); f && seg >= 0)
            t->gunSegment = seg, t->gunMount = glm::inverse(phys.segments[size_t(seg)]) * *f;
    }

    // Clip refs {s16 type, s16 idx}: type 1 -> ObjectBase +0x60 clipTable table (count +0x5C clipCount, 0x24-byte entries), entry +4 -> s16
    // animation-list index (0x626F10 Enemy_SetAnimSlotClip / 0x4325D0 ObjectBase_GetAnimEntry). Type 2 (anim requests) is not resolved: "".
    const auto list = anim::animList(*drm);
    const auto table = ptrAt(*drm, *base, 0x60);
    const uint32_t tableCount = read<uint32_t>(drm->sections[*base], 0x5C);
    const auto clipRef = [&](const cdc::Section& s, uint32_t off) -> std::string {
        const int16_t type = read<int16_t>(s, off), idx = read<int16_t>(s, off + 2);
        if (type != 1 || idx < 0 || uint32_t(idx) >= tableCount || !table) return {};
        const auto e = ptrAt(*drm, table->section, table->offset + 0x24 * uint32_t(idx) + 4);
        if (!e) return {};
        const int16_t a = read<int16_t>(drm->sections[e->section], e->offset);
        return a >= 0 && size_t(a) < list.size() ? list[size_t(a)].name : std::string();
    };
    std::vector<cdc::Pointer> attackRecords; // tuning.attacks[i]'s record (PatrolAttack names one by pointer)
    for (uint32_t off = 0x68; off <= 0x9C; off += 4) {
        const auto p = field(off);
        if (!p) continue;
        const cdc::Section& s = drm->sections[p->section];
        const uint32_t r = p->offset;
        attackRecords.push_back(*p);
        t->tuning.attacks.push_back({off, clipRef(s, r + 0x78), clipRef(s, r + 0x7C), clipRef(s, r + 0x84),
                                     read<float>(s, r + 0x154), int(read<uint32_t>(s, r + 0x158)), read<int16_t>(s, r + 0x13E),
                                     read<int16_t>(s, r + 0x144), read<int16_t>(s, r + 0x13A), float(read<uint32_t>(s, r + 0x34)) / 1000.0f,
                                     deg(read<uint8_t>(s, r + 0x1F0))});
    }
    if (const auto p = field(0x64)) {
        const cdc::Section& s = drm->sections[p->section];
        const uint32_t n = std::min(read<uint32_t>(s, p->offset + 0xC8), 32u);
        for (uint32_t k = 0; k < n; ++k) {
            const uint32_t e = p->offset + 0xCC + 0x14 * k;
            t->tuning.deaths.push_back({clipRef(s, e), int(read<uint32_t>(s, e + 0xC)), read<uint8_t>(s, e + 0x10), read<int32_t>(s, e + 4),
                                        read<int32_t>(s, e + 8), read<int16_t>(s, e + 2) != -1});
        }
        auto& rg = t->tuning.regenerate;
        rg.clip = clipRef(s, p->offset + 0x20);
        rg.up = clipRef(s, p->offset + 0x24);
        rg.time = read<float>(s, p->offset + 0x28) * (1.0f / 30.0f);
        t->tuning.deathImpulse = read<float>(s, p->offset + 0x4C);
        t->tuning.deathTimer = float(read<int16_t>(s, p->offset + 0x1C)) * (1.0f / 30.0f);
        if (const uint16_t chunk = read<uint16_t>(s, p->offset + 0x46)) t->chunks = loadChunkDoll(bigfile, chunk);
        const uint32_t kills = std::min(read<uint32_t>(s, p->offset + 0x64), 16u);
        for (uint32_t k = 0; k < kills; ++k) {
            const uint32_t e = p->offset + 0x68 + 0xC * k;
            rg.kills.push_back({read<int32_t>(s, e), read<int32_t>(s, e + 4), (read<uint32_t>(s, e + 8) & 1) != 0});
        }
    }

    // Model-0 skeleton and the role clips.
    uint32_t model = 0;
    for (const uint32_t id : formats::objectRenderModels(*drm))
        if ((model = id)) break;
    std::vector<std::string> warnings;
    for (auto& sk : anim::decodeSkeletons(*drm, warnings))
        if (model && sk.renderModelId == model) t->skeleton = std::move(sk);
    if (t->skeleton.bones.empty()) throw cdc::FormatError(name + ": no skeleton for render model " + std::to_string(model));
    float top = 0;
    for (const vec3 p : anim::bindPositions(t->skeleton)) top = std::max(top, p.z);
    if (top > t->tuning.radius) t->tuning.height = top; // [I] capsule up to the highest bind-pose bone
    t->tuning.top = top;
    t->bind = anim::bindPositions(t->skeleton);
    t->ragdoll = physics::loadRagdoll(*drm);
    if (t->ragdoll && std::ranges::any_of(t->ragdoll->bones, [&](const physics::RagdollBone& b) {
            return size_t(b.segment) >= t->bind.size() || size_t(b.endSegment) >= t->bind.size();
        }))
        t->ragdoll.reset();

    const auto loadClip = [&](std::string_view want) {
        if (want.empty() || t->clips.count(want)) return !want.empty();
        const auto e = std::find_if(list.begin(), list.end(), [&](const anim::AnimEntry& x) { return x.name == want; });
        if (e == list.end()) return false;
        const auto s = std::find_if(drm->sections.begin(), drm->sections.end(), [&](const cdc::Section& x) {
            return x.type == cdc::SectionType::Animation && x.id == e->animId;
        });
        if (s == drm->sections.end()) return false;
        t->clips.emplace(std::string(want), anim::decodeClip(s->data));
        return true;
    };
    for (size_t r = 0; r < size_t(Role::Count); ++r)
        for (const auto want : kRoleCandidates[r])
            if (loadClip(want)) {
                t->roles[r] = std::string(want);
                break;
            }

    // NavPower links: node +0x14C u8[16] -> PathSpec linkUsageFlags (0x6148B0 EnemyData_GetNavLinkUsageFlags, read by 0x662EC0 EnemyNav_QueryPath). The cats' jump
    // records (start, -1, in-air, landing clip refs, then -9, a distance, ...; 0x44 bytes) sit in their enemy data
    // block (down / up / over), whose reader is not traced [U]: the clips go by name, across [I] for level links;
    // small spiders have one jump set (jump_start / _loop / _end) for every kind [I].
    if (const auto p = field(0x14C))
        for (uint32_t i = 0; i < 16; ++i)
            if (read<uint8_t>(drm->sections[p->section], p->offset + i)) t->linkUsage |= uint16_t(1u << i);
    const auto jumpSet = [&](const char* start, const char* air, const char* land) {
        EnemyType::LinkClips c;
        if (!loadClip(air)) return c;
        c.air = air;
        if (loadClip(start)) c.start = start;
        if (loadClip(land)) c.land = land;
        return c;
    };
    t->jumpUp = jumpSet("jump_up_start", "jump_up_inair_static", "jump_up_end");
    t->jumpDown = jumpSet("jump_down_start", "jump_down_inair_static", "jump_down_end");
    t->jumpAcross = jumpSet("jump_across_start", "jump_across_inair_static", "jump_across_end");
    if (!t->jumpUp.valid() && !t->jumpDown.valid() && !t->jumpAcross.valid())
        t->jumpUp = t->jumpDown = t->jumpAcross = jumpSet("jump_start", "jump_loop", "jump_end");

    // Adrenaline head shot record (list node +0x54, HeadShotMove). The hosted clips' events: the ObjectBase animation
    // list (+0x54 animCount count, +0x58 animList_58 {i16 anim, i16, u32 event-list DTP id, char* name}), each list's command records (info & 3
    // == 2: byte +8 = command, u16 +2 = frame; docs/formats/EFFECTS.md).
    if (const auto p = field(0x54)) {
        const cdc::Section& s = drm->sections[p->section];
        auto& hs = t->tuning.headShot;
        if (read<int16_t>(s, p->offset + 0xE) != -1) hs.distance = read<float>(s, p->offset + 0x10), hs.blend = read<float>(s, p->offset + 0x14) * (1.0f / 30.0f);
        const auto eventFrame = [&](std::string_view clip, int command) -> float {
            const cdc::Section& ob = drm->sections[*base];
            const auto lp = ptrAt(*drm, *base, 0x58);
            const uint32_t n = read<uint32_t>(ob, 0x54);
            if (!lp || n > 4096) return -1;
            for (uint32_t i = 0; i < n && i < list.size(); ++i) {
                if (list[i].name != clip) continue;
                const uint32_t id = read<uint32_t>(drm->sections[lp->section], lp->offset + 12 * i + 4);
                for (const auto& ev : drm->sections) {
                    if (ev.type != cdc::SectionType::DtpData || ev.id != id) continue;
                    for (uint32_t at = 4; at + 8 <= ev.data.size();) {
                        const auto info = read<uint16_t>(ev, at);
                        if (info == 0xFFFF) break;
                        if ((info & 3) == 2 && at + 9 <= ev.data.size() && ev.data[at + 8] == command) return float(read<uint16_t>(ev, at + 2)) / 30.0f;
                        at += 8 + uint32_t(info >> 12) * 4;
                    }
                }
            }
            return -1;
        };
        static constexpr std::string_view kHosted[4] = {"hosted_enemy_aa_handguns", "hosted_enemy_aa_shotgun", "hosted_enemy_aa_rifle", "hosted_enemy_aa_hammer"};
        for (size_t k = 0; k < 4 && hs.valid(); ++k)
            if (loadClip(kHosted[k])) hs.clips[k] = {std::string(kHosted[k]), eventFrame(kHosted[k], 5), eventFrame(kHosted[k], 4)};
        for (const std::string_view r : {"hitreact_vault_adren", "hit_react_vault_adren"})
            if (hs.reaction.empty() && loadClip(r)) hs.reaction = r;
    }

    // Patrol (list node +0x48) and search (+0xD8) parameters (Enemy.hpp PatrolStyle / SearchStyle). MoveNav sets
    // (0x61B0C0 EnemyBehavior_PatrolMove::SelectMoveNav): the walk clip at +0x18 (+0x14 startClip start, +0x1C stopClip stop, +0x20 endIdleClip end idle in every set read), the arrival
    // distance s16 max(+0x1C0, +0x1C2) (0x628990 EnemyBehavior_PatrolMove::Method4). Weighted lists (0x60F450 AnimList_PickWeighted): count +0x0C, entries at +0x10.
    constexpr float kCount = 1.0f / 30.0f; // [I] record counts are 30 Hz frames (as Enemy.cpp)
    const auto moveSet = [&](const cdc::Pointer& p, std::string& walk, float& arrive) {
        const cdc::Section& s = drm->sections[p.section];
        if (p.offset + 0x1C4 > s.data.size()) return;
        walk = clipRef(s, p.offset + 0x18);
        if (!loadClip(walk)) walk.clear();
        arrive = std::max(read<int16_t>(s, p.offset + 0x1C0), read<int16_t>(s, p.offset + 0x1C2));
    };
    const auto idleList = [&](const cdc::Pointer& p) {
        std::vector<IdleAnim> r;
        const cdc::Section& s = drm->sections[p.section];
        for (uint32_t k = 0, n = std::min(read<uint32_t>(s, p.offset + 0xC), 16u); k < n; ++k) {
            const uint32_t e = p.offset + 0x10 + 0xC * k;
            IdleAnim a{clipRef(s, e), read<uint32_t>(s, e + 4), read<int16_t>(s, e + 8) * kCount, read<int16_t>(s, e + 0xA) * kCount};
            if (a.weight && loadClip(a.clip)) r.push_back(std::move(a));
        }
        return r;
    };
    const auto recordIndex = [&](const cdc::Pointer& p) {
        for (size_t i = 0; i < attackRecords.size(); ++i)
            if (attackRecords[i].section == p.section && attackRecords[i].offset == p.offset) return int(i);
        return -1;
    };
    if (const auto p = field(0x48)) {
        const cdc::Section& s = drm->sections[p->section];
        if (const auto set = ptrAt(*drm, p->section, p->offset)) {
            moveSet(*set, t->patrol.walk, t->patrol.arrive);
            const cdc::Section& ss = drm->sections[set->section];
            t->patrol.turnLeft = clipRef(ss, set->offset + 0x58), t->patrol.turnRight = clipRef(ss, set->offset + 0x5C);
            if (!loadClip(t->patrol.turnLeft)) t->patrol.turnLeft.clear();
            if (!loadClip(t->patrol.turnRight)) t->patrol.turnRight.clear();
        }
        if (const auto l = ptrAt(*drm, p->section, p->offset + 4); l && read<int32_t>(s, p->offset + 0xC) > 0) t->patrol.idles = idleList(*l);
        for (uint32_t k = 0; k < 2; ++k)
            if (const auto a = ptrAt(*drm, p->section, p->offset + 0x10 + 4 * k)) t->patrol.attack[k] = recordIndex(*a);
    }
    if (const auto p = field(0xCC)) { // FlankStyle: R = record + 0x10
        const cdc::Section& s = drm->sections[p->section];
        const uint32_t r = p->offset + 0x10;
        auto& f = t->flank;
        if (const auto set = ptrAt(*drm, p->section, r)) moveSet(*set, f.run, f.arrive);
        f.valid = true;
        f.inside = read<uint32_t>(s, r + 4) & 1;
        f.travelW = read<float>(s, r + 8), f.laraW = read<float>(s, r + 0xC), f.dirW = read<float>(s, r + 0x10);
        f.coneW = read<float>(s, r + 0x14), f.maxCost = read<float>(s, r + 0x18), f.frontRange = read<float>(s, r + 0x1C);
        f.minRange = read<float>(s, r + 0x20), f.maxRange = read<float>(s, r + 0x24), f.frontAngle = float(read<int32_t>(s, r + 0x28));
        f.closeDist = read<int16_t>(s, r + 0x2C), f.closeCost = read<float>(s, r + 0x30), f.nearCost = read<float>(s, r + 0x34);
        f.travel = read<int16_t>(s, r + 0x38), f.lara = read<int16_t>(s, r + 0x3A), f.nearDist = read<int16_t>(s, r + 0x44);
        f.gather = read<int16_t>(ed, o + 0xE);
    }
    if (const auto p = field(0xE4)) { // DodgeStyle: {+0 step, +4 -> MoveNav set (+0x34 left, +0x38 right), +8 trigger, +0xC / +0x10}
        const cdc::Section& s = drm->sections[p->section];
        auto& d = t->dodge;
        d.step = float(read<int32_t>(s, p->offset)), d.trigger = read<float>(s, p->offset + 8);
        d.rest = read<float>(s, p->offset + 0xC) * kCount, d.retry = read<float>(s, p->offset + 0x10) * kCount;
        if (const auto set = ptrAt(*drm, p->section, p->offset + 4)) {
            const cdc::Section& ss = drm->sections[set->section];
            d.left = clipRef(ss, set->offset + 0x34), d.right = clipRef(ss, set->offset + 0x38);
            if (!loadClip(d.left) || !loadClip(d.right)) d.left.clear(), d.right.clear(); // type-2 refs (soldiers): no sidestep
        }
    }
    if (const auto p = field(0x4C)) { // InvestigateStyle: +0x08 moveSet MoveNav set, +0x0C / +0x10 clip refs, +0x18
        const cdc::Section& s = drm->sections[p->section];
        auto& iv = t->investigate;
        if (const auto set = ptrAt(*drm, p->section, p->offset + 8)) moveSet(*set, iv.walk, iv.arrive);
        iv.start = clipRef(s, p->offset + 0xC), iv.end = clipRef(s, p->offset + 0x10);
        if (!loadClip(iv.start)) iv.start.clear();
        if (!loadClip(iv.end)) iv.end.clear();
        iv.hear = read<float>(s, p->offset + 0x18);
    }
    if (const auto p = field(0xD8)) { // 0x61E480 EnemyBehavior_Search::CheckAvailable: searches when the record's +0x00 moveSet set is there
        const cdc::Section& s = drm->sections[p->section];
        if (const auto set = ptrAt(*drm, p->section, p->offset)) {
            auto& se = t->search;
            moveSet(*set, se.walk, se.arrive);
            se.start = clipRef(s, p->offset + 4);
            if (!loadClip(se.start)) se.start.clear();
            if (const auto l = ptrAt(*drm, p->section, p->offset + 0x24)) se.idles = idleList(*l);
            se.time = float(read<int32_t>(s, p->offset + 0x18)) * kCount;
            se.step = 1264.22f, se.angle = kPi / 2; // [I] 4 m within ±90° (merc +0x34 reads 1264 / 90, cats' the eye range)
        }
    }
    for (const auto& a : t->tuning.attacks)
        for (const auto* c : {&a.clip, &a.shotClip, &a.followClip}) loadClip(*c);
    for (const auto& d : t->tuning.deaths) loadClip(d.clip);
    // Knock-down / get-up pairs and the vault reaction (Mode::Knocked), by name; Lara's vault clip from this DRM.
    const auto knock = [&](std::initializer_list<std::pair<const char*, const char*>> pairs) {
        for (const auto& [fall, up] : pairs)
            if (loadClip(fall) && loadClip(up)) return EnemyType::KnockClips{fall, up};
        return EnemyType::KnockClips{};
    };
    t->knockFront = knock({{"hitreact_heavy_forward", "get_up_back"}, {"hitreact_heavy_knockdown", "hitreact_heavy_getup"},
                           {"hitreact_thrown_back", "hitreact_thrown_getup"}, {"stun_start", "stun_end"}});
    t->knockBack = knock({{"hitreact_heavy_back", "get_up_front"}, {"heavy_hitreact_knockdown_rear", "heavy_hitreact_getup_rear"},
                          {"hitreact_thrown_forward", "hitreact_thrown_getup"}});
    for (const char* c : {"hitreact_vault", "hit_react_vault", "damage_vault"}) // soldiers have only the adrenaline vault's
        if (loadClip(c)) { t->vaultClip = c; break; }
    if (loadClip("death_permanent")) t->permanentDeath = "death_permanent";
    if (const auto e = std::find_if(list.begin(), list.end(), [](const anim::AnimEntry& x) { return x.name == "hosted_enemy_vault"; }); e != list.end())
        for (const auto& sec : drm->sections)
            if (sec.type == cdc::SectionType::Animation && sec.id == e->animId) { t->laraVault = anim::decodeClip(sec.data); break; }

    // Melee damage per blow: the record whose clip is our attack clip (panther simple_attack_static1 -> +0x88, 50);
    // [I] a single melee record otherwise (bat +0x80 attach_bite_loop while we play attack_bite). No record (thralls):
    // the [I] 120 default.
    std::vector<const Attack*> melee;
    for (const auto& a : t->tuning.attacks)
        if (!a.ranged() && !a.clip.empty()) melee.push_back(&a);
    const auto m = std::find_if(melee.begin(), melee.end(), [&](const Attack* a) { return a->clip == t->roles[size_t(Role::Attack)]; });
    if (const Attack* a = m != melee.end() ? *m : melee.size() == 1 ? melee[0] : nullptr) {
        t->tuning.attackDamage = a->damage;
        t->tuning.attackType = a->type == 2 ? kDamageHeavy : kDamageLight;
    }
    if (t->flyer()) { // [I] bites from just outside its radius, one per 1.5 s (the latch record's 10 s cooldown is unused)
        t->tuning.attackRange = t->tuning.radius + 150.0f;
        t->tuning.attackReach = t->tuning.radius + 250.0f;
        t->tuning.attackCooldown = 1.5f;
    }
    if (t->aquatic()) {
        // Sharks have no attack records (+0x68..+0x9C). Their bite: node +0xC4 swimRecord record (0x61FF40 AI_ResolveSharkBiteRecord_guess keeps it at AI +0x3724) +0x50:
        // blueshark 200, the bite measured under Wine (6 of 6, OU-CMB-003), greenland 300; which code reads it for the bite is
        // not traced [I]. Use the actual fast-swim root cycle rather than the bat's speed.
        if (const auto b = field(0xC4)) t->tuning.attackDamage = read<float>(drm->sections[b->section], b->offset + 0x50);
        // [O Wine] bite range, origin to origin (Enemy::tick): every pass that came within 370 of her bit; bites landed at
        // 196..405 (w2/SharkAi6/s2: a shark origin 0..172 under hers, 196..367 across).
        t->tuning.attackRange = 370.0f;
        t->tuning.attackReach = 405.0f;
        // EnemyBehavior_CloseCombat's slots (0x6108A0 EnemyBehavior_CloseCombat_RollSlot, rolled at its start 0x627F00 EnemyBehavior_CloseCombat::Start and again once a slot ran out): a slot
        // lasts the combat record's (node +0xCC combatRecord) s32 +4 .. +8 counts (blueshark 60 / 120 = 2..4 s) and goes to its Circle or
        // Sidestep child by the record's bytes +0xC / +0xD (blueshark 50 / 50). Wine: Close phases 2.0..5.6 s, one per 14 s.
        if (const auto c = field(0xCC)) {
            const auto& sec = drm->sections[c->section];
            t->tuning.closeTime = {float(read<int32_t>(sec, c->offset + 4)) / 30.0f, float(read<int32_t>(sec, c->offset + 8)) / 30.0f};
            t->tuning.slotShare = {read<uint8_t>(sec, c->offset + 0xC), read<uint8_t>(sec, c->offset + 0xD)};
        }
        // Reach: enemy data +0x88 reachHeight (395.1; +0x84 navReachHorizontal 948.2 across), the limits 0x6391F0 EnemyBehavior_CloseCombat_CanRun and 0x6298C0 EnemyBehavior_Circle::CanRun hand to 0x64A5B0 Enemy_SwimSpaceNearestPointInReach.
        t->tuning.reachHeight = read<float>(ed, o + 0x88);
        // Swim speed: the fast-swim clip's root cycle; the blueshark's has none, so [O Wine] the median speed of its passes
        // (EnemyBehavior_Close) in tru.exe, 1780 units/s (OU-CMB-003 traces; greenland unmeasured).
        t->tuning.flySpeed = 1780.0f;
        const anim::Clip* run = t->clip(Role::Run);
        const double seconds = run ? run->durationSeconds() : 0;
        if (run && seconds > 0) {
            const vec3 cycle = rootTranslation(*run, seconds, true) - rootTranslation(*run, 0, true);
            if (const float distance = glm::length(cycle); distance > 1e-3f) t->tuning.flySpeed = distance / float(seconds);
        }
        loadClip("death_float_loop");
    }
    // Tranquilizer naps (EnemyBehavior_Nap): cats' sleep_start / sleep_loop / sleep_end; nagas' tranq_sleep_start /
    // tranq_sleep_loop, waking with rest_to_idle [I: they have no sleep end clip].
    for (const auto& c : {std::array<std::string, 3>{"sleep_start", "sleep_loop", "sleep_end"},
                          std::array<std::string, 3>{"tranq_sleep_start", "tranq_sleep_loop", "rest_to_idle"}})
        if (loadClip(c[0]) && loadClip(c[1]) && loadClip(c[2])) {
            t->sleeps = true, t->sleepClips = c;
            break;
        }
    // Crawlers' drop off a wall [I: the original crawls down the wall instead, EnemyState_Corner*].
    for (const char* c : {"fall_loop", "falling_loop", "jump_loop"})
        if (loadClip(c)) { t->fallClip = c; break; }
    for (const char* c : {"jump_end", "fall_land_front", "fall_land"})
        if (loadClip(c)) { t->landClip = c; break; }
    // Soldiers' barks and cover (Enemy: the spotter's bark, Mode::Cover); absent for the others.
    for (const char* c : {"combat_bark_01", "combat_bark_02", "combat_stand_to_crouch", "combat_idle_crouch", "combat_crouch_to_stand"})
        loadClip(c);
    // A spit record (green naga +0x88 spit_attack, 150): a ranged blow [I].
    for (size_t i = 0; i < t->tuning.attacks.size(); ++i)
        if (t->tuning.attacks[i].clip.find("spit") != std::string::npos && t->clips.count(t->tuning.attacks[i].clip)) t->spit = int(i);
    loadClip(t->tuning.regenerate.clip), loadClip(t->tuning.regenerate.up);

    // Death clips that end lying down: the last frame's median bone height under a third of the bind pose's (the
    // median, as helper bones such as the dropped rifle fly far off).
    const auto median = [](std::vector<float> z) {
        std::nth_element(z.begin(), z.begin() + long(z.size() / 2), z.end());
        return z.empty() ? 0.0f : z[z.size() / 2];
    };
    std::vector<float> bind;
    for (const vec3 p : anim::bindPositions(t->skeleton)) bind.push_back(p.z);
    for (const auto& [n, c] : t->clips) {
        if (n.find("death") == std::string::npos && n.find("hitreact_thrown") == std::string::npos) continue;
        std::vector<float> z;
        for (const auto& b : anim::worldMatrices(t->skeleton, anim::sample(c, t->skeleton, c.durationSeconds(), false))) z.push_back(b[3].z);
        if (median(z) < median(bind) / 3) t->lyingDeaths.insert(n);
    }
    return t;
}

std::shared_ptr<const EnemyType> Enemies::typeOf(const std::string& name) {
    if (const auto it = types_.find(name); it != types_.end()) return it->second;
    auto& t = types_[name]; // tried once: nullptr = not spawnable
    if (!bigfile_) return nullptr;
    try {
        t = loadEnemyType(*bigfile_, name);
        if (!t->spawnable()) {
            warnings.push_back("enemy " + name + ": no idle/run/death clip with an attack clip or fire record; not spawned");
            t = nullptr;
        }
    } catch (const std::exception& e) {
        warnings.push_back("enemy " + name + ": " + e.what());
    }
    return t;
}

void Enemy::restore(const EnemyState& s) {
    s_ = prev_ = s;
    updatePose(0, true);
}

// World <-> unit frame of every position a saved / stashed state holds.
static void shift(EnemyState& s, vec3 d) {
    s.pos += d, s.lastSeen += d, s.cover += d, s.goal += d, s.leapFrom += d, s.leapTo += d;
    for (vec3& r : s.recent) r += d;
}

void Enemies::setUnits(const std::vector<script::UnitRef>& units) {
    const auto loaded = [&](const std::string& n) {
        return std::any_of(units.begin(), units.end(), [&](const script::UnitRef& u) { return u.name == n; });
    };
    const size_t before = enemies_.size();
    std::erase_if(enemies_, [&](const auto& e) {
        if (e->unit.empty() || loaded(e->unit)) return false;
        EnemyState s = e->state();
        shift(s, -offsets_[e->unit]);
        stash_[e->uid()] = s; // generator spawns: uid = their generator's, re-spawned with it below
        return true;
    });
    std::erase_if(generators_, [&](const Generator& g) {
        if (loaded(g.unit)) return false;
        if (g.fired) firedGenerators_.insert(g.uid);
        return true;
    });
    if (enemies_.size() != before) ++version_, sync();
    std::erase_if(units_, [&](const std::string& n) { return !loaded(n); });
    std::erase_if(nodes_, [&](const auto& kv) { return !loaded(kv.first); });
    std::erase_if(graphs_, [&](const auto& kv) { return !loaded(kv.first); });
    std::erase_if(links_, [&](const auto& kv) { return !loaded(kv.first); });
    std::erase_if(dormant_, [&](const auto& kv) { return !loaded(kv.second.first); });
    const auto rebuildNodes = [&] { // in unit-name order (std::map), so streaming order never changes them
        worldNodes_.clear();
        for (const auto& [name, records] : nodes_)
            for (const auto& r : records)
                for (formats::PlannerNode p : r) {
                    p.frame[3] += glm::vec4(offsets_[name], 0);
                    worldNodes_.push_back(p);
                }
        navs_.clear();
        for (const auto& [name, graphs] : graphs_)
            for (const auto& g : graphs) navs_[g.layer].add(g, offsets_[name]);
        for (auto& [layer, m] : navs_) // every layer: 0x48B770 NavLink_Create keeps bfx's default layer mask (all)
            for (const auto& [name, links] : links_)
                for (const auto& l : links) m.addLink(l, offsets_[name]);
    };
    rebuildNodes();
    if (!bigfile_) return;
    for (const auto& u : units) {
        if (!u.drm || std::find(units_.begin(), units_.end(), u.name) != units_.end()) continue;
        units_.push_back(u.name);
        offsets_[u.name] = u.offset;
        if (objectNames_.empty()) {
            const auto list = bigfile_->read("\\tr8\\pc-w\\objectlist.txt");
            if (!list) throw cdc::FormatError("\\tr8\\pc-w\\objectlist.txt not in bigfile");
            objectNames_ = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
        }
        const formats::Unit parsed = formats::parseUnit(*u.drm);
        nodes_[u.name] = parsed.plannerNodes;
        graphs_[u.name] = parsed.navGraphs;
        links_[u.name] = parsed.navLinks;
        rebuildNodes();
        for (const auto& in : parsed.intros) {
            if (formats::dormant(in) && !(born && born(in.uniqueId))) {
                dormant_.insert_or_assign(in.uniqueId, std::pair{u.name, in}); // not introduced at load (0x5C2360 Unit_IntroduceInstancesAtLoad)
                continue;
            }
            spawnIntro(u.name, in);
        }
    }
}

void Enemies::birth(int32_t uid) {
    const auto d = dormant_.find(uid);
    if (d == dormant_.end()) return;
    auto [unit, in] = std::move(d->second);
    dormant_.erase(d);
    spawnIntro(unit, in);
}

void Enemies::spawnIntro(const std::string& unit, const formats::Intro& in) {
    const auto n = objectNames_.find(in.objectId);
    if (n == objectNames_.end()) return;
    const vec3 offset = offsets_[unit];
    // Patrol paths (intro data +0x34 waterDepth / +0x38 flowSourceMarker / +0x40..): planner nodes of its record, world frame.
    const auto patrol = [&] {
        std::vector<std::vector<PatrolPoint>> out;
        const auto& records = nodes_[unit];
        if (in.patrolRecord < 0 || size_t(in.patrolRecord) >= records.size()) return out;
        const auto& rec = records[size_t(in.patrolRecord)];
        for (const auto& path : in.patrolPaths) {
            auto& w = out.emplace_back();
            for (const uint32_t k : path.nodes)
                if (k < rec.size()) {
                    const auto& node = rec[k];
                    w.push_back({node.pos() + offset, -vec3(node.frame[1]), (node.flags & 2) != 0, node.mode >= 1 ? node.mode : int(path.pointMode)});
                }
        }
        return out;
    };
    const vec3 pos = vec3(in.position[0], in.position[1], in.position[2]) + offset;
    const float yaw = in.rotation[2] - kPi / 2; // intro rotation z is the model yaw (as findSpawn)
    if (n->second.ends_with("_generator")) {
        // [O] generator ObjectBase +0xDE spawnedObject u16 = the spawned object (mayan_thrall_pool_generator -> 600 mayan_thrall)
        auto& spawned = generatorObjects_[n->second];
        if (spawned.empty())
            if (const auto d = readObject(*bigfile_, n->second))
                if (const auto b = formats::objectBaseSection(*d))
                    if (const auto it = objectNames_.find(read<uint16_t>(d->sections[*b], 0xDE)); it != objectNames_.end())
                        spawned = it->second;
        if (spawned.empty()) return;
        const bool fired = firedGenerators_.contains(in.uniqueId);
        // by uid (as enemies_): a born generator lands where a load puts it
        Generator& g = *generators_.insert(std::ranges::upper_bound(generators_, in.uniqueId, {}, &Generator::uid),
                                           Generator{in.uniqueId, unit, spawned, pos, yaw, 2528.45f, fired});
        g.patrolPaths = patrol(), g.patrolMode = in.patrolMode;
        if (const auto s = stash_.find(in.uniqueId); fired && s != stash_.end())
            if (auto type = typeOf(spawned)) {
                auto& e = add(std::move(type), in.uniqueId, pos, yaw);
                e.unit = unit, e.generator = in.uniqueId;
                e.patrolPaths = g.patrolPaths, e.patrolMode = g.patrolMode;
                EnemyState st = s->second;
                shift(st, offset);
                e.restore(st);
            }
        return;
    }
    auto& isEnemy = enemyObjects_.try_emplace(n->second, -1).first->second;
    if (isEnemy < 0) isEnemy = isEnemyObject(*bigfile_, n->second);
    if (!isEnemy) return;
    auto type = typeOf(n->second);
    if (!type) return;
    auto& e = add(std::move(type), in.uniqueId, pos, yaw, false, {in.rotation[0], in.rotation[1]});
    e.unit = unit;
    e.patrolMode = in.patrolMode;
    e.patrolPaths = patrol();
    e.setPatrol(0);
    if (const auto s = stash_.find(in.uniqueId); s != stash_.end()) {
        EnemyState st = s->second;
        shift(st, offset);
        e.restore(st);
        if (st.path == kUnknownPath) e.setPatrol(0); // a save from before patrols
    }
}

namespace {
nlohmann::json vec(vec3 v) { return {v.x, v.y, v.z}; }
vec3 vec(const nlohmann::json& j) { return {j.at(0).get<float>(), j.at(1).get<float>(), j.at(2).get<float>()}; }

nlohmann::json toJson(const EnemyState& s) {
    nlohmann::json ragdoll = nlohmann::json::array();
    for (const glm::mat4& m : s.ragdoll) ragdoll.push_back(std::vector<float>(&m[0][0], &m[0][0] + 16));
    nlohmann::json pieces = nlohmann::json::array();
    for (const glm::mat4& m : s.pieces) pieces.push_back(std::vector<float>(&m[0][0], &m[0][0] + 16));
    nlohmann::json pieceVel = nlohmann::json::array();
    for (const vec3 v : s.pieceVel) pieceVel.push_back(vec(v));
    nlohmann::json recent = nlohmann::json::array();
    for (const vec3 v : s.recent) recent.push_back(vec(v));
    return {{"mode", int(s.mode)}, {"pos", vec(s.pos)}, {"yaw", s.yaw}, {"vz", s.vz}, {"clip", s.clip}, {"clipTime", s.clipTime},
            {"loop", s.loop}, {"health", s.health}, {"modeTime", s.modeTime}, {"unseenTime", s.unseenTime},
            {"cooldown", s.cooldown}, {"blowLanded", s.blowLanded}, {"damageSinceReaction", s.damageSinceReaction},
            {"lastSeen", vec(s.lastSeen)}, {"fire", s.fire}, {"shotsLeft", s.shotsLeft}, {"shotTimer", s.shotTimer},
            {"fireCooldown", s.fireCooldown}, {"rng", s.rng}, {"tip", s.tip}, {"sleep", s.sleep}, {"drowsy", s.drowsy},
            {"tilt", {s.tilt.x, s.tilt.y}}, {"down", s.down}, {"melee", s.melee}, {"cover", vec(s.cover)},
            {"coverCooldown", s.coverCooldown}, {"path", s.path}, {"patrolIndex", s.patrolIndex}, {"patrolStep", s.patrolStep},
            {"visited", s.visited}, {"phase", s.phase}, {"phaseTime", s.phaseTime}, {"phaseLength", s.phaseLength},
            {"goal", vec(s.goal)}, {"searchTime", s.searchTime}, {"ragdollPhase", s.ragdollPhase}, {"ragdoll", std::move(ragdoll)},
            {"killAt", vec(s.killAt)}, {"killDir", vec(s.killDir)}, {"knock", vec(s.knock)}, {"ragdollAt", s.ragdollAt}, {"pieces", std::move(pieces)},
            {"pieceVel", std::move(pieceVel)}, {"flankWait", s.flankWait}, {"dodgeWait", s.dodgeWait}, {"recent", std::move(recent)},
            {"recentNext", s.recentNext}, {"recentCount", s.recentCount}, {"leap", s.leap}, {"leapFrom", vec(s.leapFrom)},
            {"leapTo", vec(s.leapTo)}, {"leapTime", s.leapTime}, {"leapLength", s.leapLength}};
}

EnemyState stateFromJson(const nlohmann::json& j) {
    EnemyState s;
    const int mode = j.at("mode").get<int>();
    if (mode < 0 || mode > int(Mode::Circle)) throw std::runtime_error("enemy mode " + std::to_string(mode));
    s.mode = Mode(mode);
    s.pos = vec(j.at("pos")), s.yaw = j.at("yaw"), s.vz = j.at("vz"), s.clip = j.at("clip"), s.clipTime = j.at("clipTime");
    s.loop = j.at("loop"), s.health = j.at("health"), s.modeTime = j.at("modeTime"), s.unseenTime = j.at("unseenTime");
    s.cooldown = j.at("cooldown"), s.blowLanded = j.at("blowLanded"), s.damageSinceReaction = j.at("damageSinceReaction");
    s.lastSeen = vec(j.at("lastSeen")), s.fire = j.at("fire"), s.shotsLeft = j.at("shotsLeft"), s.shotTimer = j.at("shotTimer");
    s.fireCooldown = j.at("fireCooldown"), s.rng = j.at("rng"), s.tip = j.at("tip");
    s.sleep = j.value("sleep", 0.0f), s.drowsy = j.value("drowsy", 0.0f); // older saves: awake
    if (const auto t = j.find("tilt"); t != j.end()) s.tilt = {t->at(0).get<float>(), t->at(1).get<float>()};
    s.down = j.value("down", 0.0f), s.melee = j.value("melee", -1);
    if (const auto c = j.find("cover"); c != j.end()) s.cover = vec(*c);
    s.coverCooldown = j.value("coverCooldown", 0.0f);
    s.path = j.value("path", kUnknownPath), s.patrolIndex = j.value("patrolIndex", -1), s.patrolStep = j.value("patrolStep", 1);
    s.visited = j.value("visited", 0u), s.phase = j.value("phase", 0), s.phaseTime = j.value("phaseTime", 0.0f);
    s.phaseLength = j.value("phaseLength", 0.0f), s.searchTime = j.value("searchTime", 0.0f);
    if (const auto g = j.find("goal"); g != j.end()) s.goal = vec(*g);
    s.flankWait = j.value("flankWait", 0.0f), s.dodgeWait = j.value("dodgeWait", 0.0f); // older saves: ready
    if (const auto r = j.find("recent"); r != j.end())
        for (size_t k = 0; k < s.recent.size() && k < r->size(); ++k) s.recent[k] = vec(r->at(k));
    s.recentNext = j.value("recentNext", 0), s.recentCount = j.value("recentCount", 0);
    s.leap = j.value("leap", 0), s.leapTime = j.value("leapTime", 0.0f), s.leapLength = j.value("leapLength", 0.0f); // older saves: none
    if (const auto l = j.find("leapFrom"); l != j.end()) s.leapFrom = vec(*l);
    if (const auto l = j.find("leapTo"); l != j.end()) s.leapTo = vec(*l);
    s.ragdollPhase = j.value("ragdollPhase", 0); // older saves: none (dead bodies hold their clip's last frame)
    for (const auto& m : j.value("ragdoll", nlohmann::json::array())) {
        const auto f = m.get<std::vector<float>>();
        if (f.size() != 16) throw std::runtime_error("enemy ragdoll frame of " + std::to_string(f.size()) + " values");
        s.ragdoll.push_back(glm::make_mat4(f.data()));
    }
    if (const auto k = j.find("killAt"); k != j.end()) s.killAt = vec(*k);
    if (const auto k = j.find("killDir"); k != j.end()) s.killDir = vec(*k);
    if (const auto k = j.find("knock"); k != j.end()) s.knock = vec(*k);
    s.ragdollAt = j.value("ragdollAt", 0.0f); // older saves: at once (they took over at the clip's end)
    for (const auto& m : j.value("pieces", nlohmann::json::array())) {
        const auto f = m.get<std::vector<float>>();
        if (f.size() != 16) throw std::runtime_error("enemy chunk piece of " + std::to_string(f.size()) + " values");
        s.pieces.push_back(glm::make_mat4(f.data()));
    }
    for (const auto& v : j.value("pieceVel", nlohmann::json::array())) s.pieceVel.push_back(vec(v));
    return s;
}
} // namespace

nlohmann::json Enemies::serialize() const {
    std::map<int32_t, EnemyState> states = stash_; // streamed out; loaded ones overwrite below
    std::set<int32_t> fired = firedGenerators_;
    for (const auto& e : enemies_) {
        if (e->unit.empty()) continue; // added by hand (tests), not from a unit
        EnemyState s = e->state();
        const auto off = offsets_.find(e->unit);
        const vec3 o = off == offsets_.end() ? vec3(0) : off->second;
        shift(s, -o);
        states[e->uid()] = s;
    }
    for (const auto& g : generators_)
        if (g.fired) fired.insert(g.uid);
    nlohmann::json st = nlohmann::json::object();
    for (const auto& [uid, s] : states) st[std::to_string(uid)] = toJson(s);
    nlohmann::json guards = nlohmann::json::object();
    for (const auto& [uid, g] : guards_) {
        auto& a = guards[std::to_string(uid)] = nlohmann::json::array();
        for (const Guard& z : g) a.push_back({z.record, z.node, z.inner, z.outer});
    }
    return {{"states", st}, {"firedGenerators", fired}, {"deadAtCheckpoint", deadAtCheckpoint_}, {"guards", guards}};
}

void Enemies::restore(const nlohmann::json& j) {
    std::map<int32_t, EnemyState> states;
    std::set<int32_t> fired, dead;
    try {
        for (const auto& [uid, s] : j.at("states").items()) states[std::stoi(uid)] = stateFromJson(s);
        fired = j.at("firedGenerators").get<std::set<int32_t>>();
        dead = j.at("deadAtCheckpoint").get<std::set<int32_t>>();
        guards_.clear(); // older saves: none (the intro scripts' constructors set them again)
        if (const auto g = j.find("guards"); g != j.end())
            for (const auto& [uid, a] : g->items())
                for (const auto& z : a)
                    guards_[std::stoi(uid)].push_back({z.at(0).get<uint32_t>(), z.at(1).get<uint32_t>(), z.at(2).get<float>(), z.at(3).get<float>()});
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("enemy state: ") + e.what());
    }
    std::erase_if(enemies_, [](const auto& e) { return !e->unit.empty(); });
    generators_.clear();
    units_.clear(), dormant_.clear(); // setUnits() spawns every loaded unit again, from the restored stash
    stash_ = std::move(states), firedGenerators_ = std::move(fired), deadAtCheckpoint_ = std::move(dead);
    ++version_;
    sync();
}

} // namespace ou::game::ai
