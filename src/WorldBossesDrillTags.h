/*
 * mod-boss-mechanics: the ledger tags of the T1 world bosses' drills (`world-bosses-shapes` at 20 players and
 * `world-bosses-shapes-10` at 10; T1 world bosses build §3.9, WP-G1).
 *
 * No AzerothCore includes. One table for both sides (Uldaman LESSONS A.3 #4, U10): src/MechanicDrill.h's drill rows
 * post these tags, and the boss Logic headers in mod-dungeon-bosses (src/WorldBosses/AzuregosLogic.h,
 * KazzakLogic.h) register their live shapes under the same numbers, so a live hit and a drill hit read the same sweep
 * key (`<Kind>/<tag>`; mechanics_sweep.py key_tag reads the tag alone). A live shape with a tag not listed here has no
 * bar: add it here and to the bar arrays in MechanicDrill.h (and DRILL_BARS) in the same change.
 *
 * Blocks: the baseline 1-9, Azuregos 10-49, Lord Kazzak 50-89. The names are the build handoff's mechanic ids
 * (AZ1-AZ14, KZ1-KZ15).
 */

#ifndef MOD_BOSS_MECHANICS_WORLD_BOSSES_DRILL_TAGS_H
#define MOD_BOSS_MECHANICS_WORLD_BOSSES_DRILL_TAGS_H

#include <cstdint>

namespace BossMechanics::Drill
{
    // Row 1, the baseline at 20 bots (2 tanks, 4 healers, 14 DPS): drill only, no live shape.
    constexpr std::uint32_t kWbTagBaseSpread = 1;       // a 6 yd spread for everyone
    constexpr std::uint32_t kWbTagBaseCircle = 2;       // a 6 yd circle under one member
    // Azuregos (W1).
    constexpr std::uint32_t kWbTagVacuum = 10;          // AZ1 Arcane Vacuum: the drill's ring Stack (live: a teleport)
    constexpr std::uint32_t kWbTagFrostBreath = 11;     // AZ2 Frost Breath, Cone(me, 120, 30), tank exempt
    constexpr std::uint32_t kWbTagFlameNova = 12;       // AZ3 Flame Nova, Circle(me, 15)
    constexpr std::uint32_t kWbTagImplosion = 13;       // AZ4 Implosion, Donut(me, 10, 50)
    constexpr std::uint32_t kWbTagManastorm = 14;       // AZ5 Manastorm, 8 yd lasting storms (10% a second)
    constexpr std::uint32_t kWbTagLivingBomb = 15;      // AZ9 Living Bomb, RunOut(10), never the current tank
    constexpr std::uint32_t kWbTagArcaneBlast = 16;     // AZ10 Arcane Blast not kicked (group failure)
    // Lord Kazzak (W2).
    constexpr std::uint32_t kWbTagMarkOfKazzak = 50;    // KZ5 Mark of Kazzak, RunOut(10), never the current tank
    constexpr std::uint32_t kWbTagBrand = 51;           // KZ6 Brand of the Legion, 8 yd on the bearer, 4 inside
    constexpr std::uint32_t kWbTagFelRift = 52;         // KZ9 a fel rift's infernal landing, Circle(point, 8)
    constexpr std::uint32_t kWbTagImmolation = 53;      // KZ10 Immolation, 8 yd on an infernal, ranged and healers

    constexpr std::uint32_t kWbFirstAzuregosTag = 10;
    constexpr std::uint32_t kWbFirstKazzakTag = 50;
    constexpr std::uint32_t kWbLastTag = 89;
}

#endif
