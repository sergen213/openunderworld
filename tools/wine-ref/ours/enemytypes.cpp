// Dump what ours decodes per enemy type for the Wine combat comparisons (docs/REFERENCE_COMPARISON.md M40..M46): health
// levels, senses ranges, attack records (damage, burst shots / gap / start delay, cooldown), melee tuning and each role
// clip's root speed (segment 0 translation, first to last key, over the clip's length). Build like intros.cpp but
// against libou_game and its dependencies (tools/wine-ref/README.md "Chart traces"; easiest: the link line of
// ou_game_tests with this object instead of the test objects):
//   enemytypes "<game dir>" poacher poacher_long_range cat_panther ...
#include "cdc/Cdc.hpp"
#include "game/ai/Enemy.hpp"
#include <cmath>
#include <cstdio>
using namespace ou;
int main(int argc, char** argv) {
    if (argc < 3) return 2;
    const cdc::BigfileSet bf(argv[1]);
    static const char* const roles[] = {"idle", "alert", "walk", "run", "attack", "hit", "death", "spawn"};
    for (int k = 2; k < argc; ++k) {
        const auto t = game::ai::loadEnemyType(bf, argv[k]);
        if (!t) { std::printf("%s: not loaded\n", argv[k]); continue; }
        const auto& u = t->tuning;
        std::printf("%s health %.0f levels %.0f %.0f %.0f eye %.0f combat-eye %.0f attackDamage %.0f range %.0f reach %.0f cooldown %.2f\n",
                    argv[k], u.health, u.healthLevels[0], u.healthLevels[1], u.healthLevels[2], u.senses.eye.range,
                    u.combatSenses.eye.range, u.attackDamage, u.attackRange, u.attackReach, u.attackCooldown);
        for (const auto& a : u.attacks)
            std::printf("  attack +0x%X clip '%s' shot '%s' follow '%s' damage %.0f type %d shots %d gap %d delay %d cooldown %.2f\n", a.node,
                        a.clip.c_str(), a.shotClip.c_str(), a.followClip.c_str(), a.damage, a.type, a.shots, a.gap, a.startDelay, a.cooldown);
        for (int r = 0; r < int(game::ai::Role::Count); ++r) {
            const auto* c = t->clip(game::ai::Role(r));
            if (!c || c->tracks.empty() || c->keyCount < 2) continue;
            const auto& tr = c->tracks[0];
            const auto d = [&](int ch) { return tr[size_t(ch)].empty() ? 0.0f : tr[size_t(ch)].back() - tr[size_t(ch)].front(); };
            const double len = c->durationSeconds() * (c->keyCount - 1) / c->keyCount;
            std::printf("  role %s '%s' %.3f s root %.1f units/s\n", roles[r], t->clipName(game::ai::Role(r)).c_str(), c->durationSeconds(),
                        len > 0 ? std::hypot(d(anim::TransX), d(anim::TransY)) / len : 0.0);
        }
    }
}
