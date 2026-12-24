/*
 * mod-boss-mechanics: the tags, numbers and pure rules of the Molten Core drills (Molten Core build WP G0: HANDOFF
 * section 4.4 rows 1, 2, 11 and 12; WP G1: rows 3 to 10).
 *
 *   row 1   `molten-core-flight-rule`, `-spots`, `-none` (MechanicDrill.h): 20 bots sent 21 or 28 yd or thrown 20
 *           over 12 to 40 pools, prepared by the solver's rule, by spots handed out, or not at all. BM grammar.
 *   row 2   `molten-core-kite-a`, `-b`: a tank walks a boss round a held pack ahead of a marcher, by Flee (A) or by a
 *           Park that a script moves every 2 s (B).
 *   row 11  `molten-core-pack`: a pack of five under one stalker, two of them killed.
 *   row 12  `molten-core-brands`, `-uncured`: the seven carried brands, one every 30 s; uncured: nobody answers them.
 *   row 3   `molten-core-shazzrah`: the raid gathers at the two ends of a portal pair and is let in, eight casts.
 *   row 4   `molten-core-geddon`: two bombs passed on beside a flooded third, then four, then two nobody plans.
 *   rows 5 to 7  `molten-core-ragnaros`: thrown carriers and a burning band, eight adds on one point, two chasers.
 *   row 8   `molten-core-golemagg`: a burning line between two moving units, with its 2 s warning and without.
 *   row 9   `molten-core-majordomo`: two parked wings that trade shields, and players who carry a coal to a guard.
 *   row 10  `molten-core-gehennas`: a fire that is a hazard below 5 stacks and the cure from there on, and the Fist
 *           that lands one second into a Drought.
 *
 *   the pulls  `molten-core-pulls`: real trash packs pulled from inside, a split, a puller who dies at once (F-1).
 *
 * Every row but the first is a program drill (MechanicDescriptorDrills.h) that summons one driver creature (IsDriver).
 * Its script is mod-dungeon-bosses src/MoltenCore/DrillMoltenCore.cpp (rows 2, 11, 12), DrillMoltenCoreBosses.cpp
 * (rows 3 to 10) or DrillMoltenCoreTrash.cpp (the pulls), its row lives in a scratch world schema only (the build's G0-
 * and G1-RUN-PLAN), so on a live server these programs summon nothing and say so.
 *
 * Rows 3 to 10 each hold their own control: events with the bots' orders left out, judged by the same rule. A control
 * that fails no more than the real events says that the measure sees nothing (the row's _BLIND tag).
 *
 * No AzerothCore includes: tests/drill_test.cpp models rows 1 and 2 with it and checks every number below; the driver
 * asks the same functions. mechanics_sweep.py mirrors the bars from the arrays in MechanicDrill.h (kMcore*).
 */

#ifndef MOD_BOSS_MECHANICS_MOLTEN_CORE_DRILL_H
#define MOD_BOSS_MECHANICS_MOLTEN_CORE_DRILL_H

#include "MechanicFlee.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

namespace BossMechanics::Drill::MoltenCore
{
    // ---- tags ------------------------------------------------------------------------------------------------------
    // Each in the slice of the fight it stands in for (MoltenCoreRework.h). 1600-1610 are the kit's live brand tags.
    enum Tag : std::uint32_t
    {
        TAG_PACK_WARNED         = 1611,     // row 11: a warned circle, five members up
        TAG_PACK_LASTING        = 1612,     // row 11: a member's lasting circle
        TAG_PACK_SHAPE_LOST     = 1613,     // row 11: a living member's shape, or the pack's encounter, is gone (group)
        TAG_PACK_WARNED_AFTER   = 1614,     // row 11: a warned circle once a member is dead
        TAG_BRAND_NOT_FIRED     = 1615,     // row 12: a beat found nobody (group)
        TAG_BRAND_OUTLIVED      = 1616,     // row 12: a brand's shape stands past its longest life (group)
        TAG_PULL_SIZE           = 1617,     // the pulls: a pack that is not as big as its kind asks for (group)
        TAG_PULL_PACKS          = 1618,     // the pulls: not one pack owner and one encounter a pull (group)
        TAG_PULL_RESET          = 1619,     // the pulls: a pack that went home before the drill sent it (group)

        TAG_FLIGHT_POOL         = 1646,     // row 1: a pool's own tick
        TAG_FLIGHT_RUN_RULE     = 1647,     // row 1: a run that met a pool, plan by plan
        TAG_FLIGHT_RUN_SPOTS    = 1648,
        TAG_FLIGHT_RUN_NONE     = 1649,
        TAG_FLIGHT_THROW_RULE   = 1767,     // row 1: a throw that landed on one
        TAG_FLIGHT_THROW_SPOTS  = 1768,
        TAG_FLIGHT_THROW_NONE   = 1769,

        TAG_KITE_FLEE           = 1672,     // row 2: the marcher's circle (plan A's hint; plan B's own small one)
        TAG_KITE_BURST          = 1673,     // row 2: the kneel's or the touch's burst
        TAG_KITE_A_FENCE        = 1674,     // row 2, plan A: past the pack's fence, once a call (group)
        TAG_KITE_A_TOUCHED      = 1675,     // ... reached before the raid's kill (group)
        TAG_KITE_A_WINDOW       = 1676,     // ... not between 5 and 15 yd of him at the kill (group)
        TAG_KITE_B_FENCE        = 1677,
        TAG_KITE_B_TOUCHED      = 1678,
        TAG_KITE_B_WINDOW       = 1679,

        // Rows 3 to 10: the drills' own verdicts, all of the group. The bosses' own tags come from their *Logic.h.
        TAG_GEH_BURNED          = 1660,     // row 10: a fire that burned somebody who must stay out twice or more, or a
                                            // Drought's Fist that caught more than one
        TAG_GEH_UNCURED         = 1661,     // row 10: a fire that cured too few
        TAG_GEH_BLIND           = 1662,

        TAG_SHAZ_LEFT           = 1690,     // row 3: a cast that ended with a player outside the portals
        TAG_SHAZ_TANKS          = 1691,     // row 3: ... with no tank behind one of the two ends
        TAG_SHAZ_BLIND          = 1692,

        TAG_GED_BLAST_TWO       = 1705,     // row 4: a bomb that hit anybody but its carrier, two up and the lava
        TAG_GED_BLAST_FOUR      = 1706,     // row 4: ... four up
        TAG_GED_WRONG_JUMP      = 1707,     // row 4: a bomb that went to another than the bot sent to catch it
        TAG_GED_BLIND           = 1708,

        TAG_GOL_CROSSED         = 1731,     // row 8: a hunt whose burning line hit somebody, with the 2 s warning
        TAG_GOL_BITTEN          = 1732,     // row 8: a hunt that caught its prey
        TAG_GOL_ADRIFT          = 1733,     // row 8: the off tank's dog far from its spot as a hunt starts
        TAG_GOL_BLIND           = 1734,

        TAG_MAJ_RETURNED        = 1750,     // row 9: a trade after which too much damage went into the wrong shield
        TAG_MAJ_ADRIFT          = 1751,     // row 9: an Elite far from its park as the shields trade
        TAG_MAJ_CARRIED_LATE    = 1752,     // row 9: a coal that reached no guard in time
        TAG_MAJ_BLIND           = 1753,

        // The Ragnaros slice is full: these stand in the free end of the hard mode's.
        TAG_RAG_THROWN_BAD      = 1776,     // row 5: a carrier that landed on a trap, in the burning band or in lava
        TAG_RAG_SON_ARRIVED     = 1777,     // row 6: a Son that reached the hammer, the raid as the fight tells it
        TAG_RAG_AIM_MISSED      = 1778,     // row 7: a lined up throw that broke no meteor
        TAG_RAG_BLIND           = 1779,
    };

    // ---- the drivers -----------------------------------------------------------------------------------------------
    constexpr std::uint32_t NPC_DRIVER_KITE = 302250;
    constexpr std::uint32_t NPC_DRIVER_PACK = 302251;
    constexpr std::uint32_t NPC_DRIVER_BRANDS = 302252;
    constexpr std::uint32_t NPC_DRIVER_PULLS = 302253;
    constexpr std::uint32_t kDriverFirst = NPC_DRIVER_KITE;
    constexpr std::uint32_t kDriverLast = NPC_DRIVER_PULLS;
    // Rows 3 to 10. 302254 to 302258 between the two groups are the kit's own creatures.
    constexpr std::uint32_t NPC_DRIVER_SHAZZRAH = 302259;
    constexpr std::uint32_t NPC_DRIVER_GEDDON = 302260;
    constexpr std::uint32_t NPC_DRIVER_RAGNAROS = 302261;
    constexpr std::uint32_t NPC_DRIVER_GOLEMAGG = 302262;
    constexpr std::uint32_t NPC_DRIVER_MAJORDOMO = 302263;
    constexpr std::uint32_t NPC_DRIVER_GEHENNAS = 302264;
    constexpr std::uint32_t kBossDriverFirst = NPC_DRIVER_SHAZZRAH;
    constexpr std::uint32_t kBossDriverLast = NPC_DRIVER_GEHENNAS;
    // The driver's other mode (kite: plan B; brands: uncured): the program adds it with aura=205009, Marked (drill).
    constexpr std::uint32_t kDriverModeAura = 205009;

    constexpr bool IsDriver(std::uint32_t entry)
    {
        return (entry >= kDriverFirst && entry <= kDriverLast)
            || (entry >= kBossDriverFirst && entry <= kBossDriverLast);
    }

    // ---- row 2: the kite -------------------------------------------------------------------------------------------
    // Garr's numbers (docs/dungeons/molten-core-garr-rework.md): a call every 45 s, the called one marches at 2.5 yd a
    // second (4 from the seventh call on), 5 yd is a touch, about 20 s of the raid's damage kills it, and it should
    // fall between 5 and 15 yd of him. The pack holds him within 40 yd of it.
    constexpr std::uint32_t kKiteFirstMs = 10000;
    constexpr std::uint32_t kKitePeriodMs = 45000;
    constexpr std::uint32_t kKiteCalls = 6;
    constexpr std::uint32_t kKiteSlowCalls = 3;         // the first three at 2.5, then at 4
    constexpr float kKiteSlowYdS = 2.5f;
    constexpr float kKiteFastYdS = 4.f;
    constexpr std::uint32_t kKiteKillMs = 20000;
    constexpr float kKiteTouchYd = 5.f;
    constexpr float kKiteBurstYd = 15.f;
    constexpr float kKiteFenceYd = 40.f;
    constexpr float kKitePackYd = 25.f;                 // he is put this far from the pack, on his tank's side
    constexpr std::uint32_t kKiteSettleMs = 8000;       // his tank walks to him there; from then on he follows it
    constexpr std::uint32_t kKiteSeconds = 265;

    // When he is walked: the marcher is within its touch, the way it makes while the tank and he get going, and a yard
    // of him; until it is kKiteRestYd farther than that. Between the two he stands, the raid hits him, and the marcher
    // closes in: that keeps it in the kill window. 1.5 s was too late in the first drill (2026-12-23: 12 of 18 calls
    // touched, he had not moved 1.5 to 1.8 s after the order); 3.5 s was too early in the third (6 of 18 kills 16.4 to
    // 16.5 yd off, window 15). 2.5 s is the user's ruling, as GarrLogic.h kWalkLeadS. Not run in a sim.
    constexpr float kKiteLagS = 2.5f;
    constexpr float kKiteSpareYd = 1.f;
    constexpr float kKiteRestYd = 2.5f;
    // Near the kill the march left is short, so he walks less: an early start alone runs out of the window. The time
    // left is a guess in a fight (the marcher's health), so it is stretched by this much, and the drill guesses wrong
    // on purpose, a different way each call of a speed.
    constexpr float kKiteLeftFactor = 1.2f;
    constexpr float kKiteLeftErrors[] = { 1.f, 0.8f, 1.4f };
    // Plan A: the tank's spots stay this near the pack; he trails the tank by a few yards.
    constexpr float kKiteHoldYd = 33.f;
    constexpr float kKiteFleeNearYd = 20.f;             // ... and this far from it (the design's 20 to 35 yd)
    constexpr float kKiteNearYd = 14.f;                 // and never through the pack
    // Plan B: the Park's radius, its period and its life (a little longer: never a gap).
    constexpr float kKiteParkYd = 4.f;
    constexpr std::uint32_t kKiteParkMs = 2000;
    constexpr std::uint32_t kKiteParkLifeMs = 2500;
    constexpr float kKiteParkStepYd = 13.f;             // from him to the next Park
    constexpr float kKiteTurnWeight = 0.5f;

    constexpr float KiteSpeed(std::uint32_t call)
    {
        return call < kKiteSlowCalls ? kKiteSlowYdS : kKiteFastYdS;
    }

    // Seconds until the kill as the walk's rule guesses them, `atMs` into the call.
    constexpr float KiteLeftS(std::uint32_t call, std::uint32_t atMs)
    {
        float const left = atMs >= kKiteKillMs ? 0.f : static_cast<float>(kKiteKillMs - atMs) / 1000.f;
        return left * kKiteLeftFactor * kKiteLeftErrors[call % std::size(kKiteLeftErrors)];
    }

    constexpr bool KiteWalks(bool walking, float gapYd, float speed, float leftS)
    {
        return gapYd < kKiteTouchYd + kKiteSpareYd + speed * std::min(kKiteLagS, leftS)
            + (walking ? kKiteRestYd : 0.f);
    }

    // Plan A: how the tank runs. The driver adds the pack's guid as the unit to keep near.
    inline Flee::Spec KiteFlee()
    {
        return Flee::Spec().TowardRoles(0).Leg(8.f).Band(kKiteFleeNearYd, kKiteHoldYd - 5.f);
    }

    // Plan B: where the next Park goes. A step round the pack, away from the marcher and never past it, inside the
    // fence and outside the pack, and rather on his tank's side: he waits while the tank goes round him. nullopt: no
    // such step (he stays where he is).
    inline std::optional<Flee::Vec2> ParkSpot(Flee::Vec2 boss, Flee::Vec2 tank, Flee::Vec2 pack, Flee::Vec2 marcher)
    {
        constexpr int kBearings = 24;
        float const now = Flee::Dist(boss, marcher);
        std::optional<Flee::Vec2> best;
        float bestScore = 0.f;
        for (int i = 0; i < kBearings; ++i)
        {
            float const a = 2.f * Flee::kPi * static_cast<float>(i) / static_cast<float>(kBearings);
            Flee::Vec2 const p{ boss.x + std::cos(a) * kKiteParkStepYd, boss.y + std::sin(a) * kKiteParkStepYd };
            float const d = Flee::Dist(p, pack);
            if (d > kKiteHoldYd || d < kKiteNearYd)
                continue;
            float const passes = std::max(0.f, now - Flee::SegmentDistance(boss, p, marcher));
            // The middle of the ring leaves room for the next step.
            float const score = Flee::Dist(p, marcher) - 2.f * passes - kKiteTurnWeight * Flee::Dist(tank, p)
                - 0.25f * std::fabs(d - (kKiteHoldYd + kKiteNearYd) * 0.5f);
            if (!best || score > bestScore)
            {
                best = p;
                bestScore = score;
            }
        }
        return best;
    }

    // The ground. A runner's leg that ends off the navmesh, or whose way round a hole is long, is one the solver can
    // give no spot for: he stands still, and since nothing he reads has changed he is given the same leg again until
    // the marcher has him. So the drill measures the kite only where the whole ring round the pack can be walked, as
    // it can round Garr's (his room, the pack 25 yd to the east or south of him: no gap that a leg meets).
    constexpr float kKiteGroundStepYd = 5.f;
    constexpr int kKiteGroundSteps = 4;                 // the pack goes at most 20 yd along each axis
    constexpr float kKiteSnapYd = 0.35f;                // a cell whose nearest floor is farther than this is a gap

    struct KiteGround
    {
        Flee::Vec2 pack;
        std::uint32_t cells = 0;            // 1 yd cells of the ring the kite uses
        std::uint32_t gaps = 0;             // ... with no floor
    };

    // The cells of the ring round a pack that have no floor. It stops counting at `enough`.
    template <typename OnFloor>
    KiteGround CountKiteGaps(Flee::Vec2 pack, OnFloor const& onFloor, std::uint32_t enough = 0xFFFFFFFF)
    {
        KiteGround out;
        out.pack = pack;
        int const reach = static_cast<int>(kKiteHoldYd) + 1;
        for (int y = -reach; y <= reach; ++y)
            for (int x = -reach; x <= reach; ++x)
            {
                float const r = std::hypot(static_cast<float>(x), static_cast<float>(y));
                if (r < kKiteNearYd || r > kKiteHoldYd + 0.5f)
                    continue;

                ++out.cells;
                if (!onFloor(Flee::Vec2{ pack.x + static_cast<float>(x), pack.y + static_cast<float>(y) })
                    && ++out.gaps >= enough)
                    return out;
            }
        return out;
    }

    // Where the pack goes: the spot near `from` with the fewest gaps round it, the nearest of equals.
    template <typename OnFloor>
    KiteGround FindKiteGround(Flee::Vec2 from, OnFloor const& onFloor)
    {
        std::vector<Flee::Vec2> spots;
        for (int y = -kKiteGroundSteps; y <= kKiteGroundSteps; ++y)
            for (int x = -kKiteGroundSteps; x <= kKiteGroundSteps; ++x)
                spots.push_back({ from.x + static_cast<float>(x) * kKiteGroundStepYd,
                    from.y + static_cast<float>(y) * kKiteGroundStepYd });
        std::stable_sort(spots.begin(), spots.end(), [from](Flee::Vec2 a, Flee::Vec2 b)
        {
            return Flee::Dist(a, from) + 0.01f < Flee::Dist(b, from);
        });
        KiteGround best = CountKiteGaps(spots.front(), onFloor);
        for (std::size_t i = 1; i < spots.size() && best.gaps; ++i)
            if (KiteGround const g = CountKiteGaps(spots[i], onFloor, best.gaps); g.gaps < best.gaps)
                best = g;
        return best;
    }

    // One call's verdicts, from what the driver reads every tick. Each is true at most once a call.
    struct KiteJudge
    {
        bool fence = false;
        bool touched = false;
        bool window = false;

        bool Fence(float packYd)
        {
            return packYd > kKiteFenceYd && !std::exchange(fence, true);
        }
        // `killed`: the raid's damage had put it down by then.
        bool Touched(float gapYd, bool killed)
        {
            return !killed && gapYd <= kKiteTouchYd && !std::exchange(touched, true);
        }
        // At the kill. A call that was touched has its verdict already.
        bool Window(float gapYd)
        {
            return !touched && (gapYd < kKiteTouchYd || gapYd > kKiteBurstYd) && !std::exchange(window, true);
        }
    };

    // ---- row 11: the pack ------------------------------------------------------------------------------------------
    constexpr std::uint32_t kPackMobs = 5;
    constexpr std::uint32_t kPackDeathsMs[] = { 22000, 40000 };     // the second and the third member
    constexpr std::uint32_t kPackWarnedEveryMs = 6000;
    constexpr std::uint32_t kPackWarnMs = 3000;
    constexpr float kPackWarnedYd = 5.f;
    constexpr float kPackLastingYd = 4.f;
    constexpr float kPackRingYd = 16.f;                 // each member's lasting circle, round the pack
    constexpr std::uint32_t kPackSeconds = 60;
    constexpr std::uint32_t kPackEndMs = 58000;

    // ---- row 12: the brands ----------------------------------------------------------------------------------------
    constexpr std::uint32_t kBrands = 7;
    constexpr std::uint32_t kBrandFirstMs = 10000;
    constexpr std::uint32_t kBrandPeriodMs = 30000;
    constexpr std::uint32_t kBrandSeconds = 260;
    constexpr std::uint32_t kBrandGraceMs = 3000;       // a tick late is not a shape left behind

    // The longest a shape of a brand's tag may stand from its firing on, with nobody answering it: the warning, the
    // life, and for the marcher 20 yd at 2.5 yd a second to its touch, the 5 s channel and the burst (once more for
    // a goal that died). 0: no limit is known for the tag.
    constexpr std::uint32_t BrandLimitMs(std::uint32_t tag)
    {
        switch (tag)
        {
            case 1600: return 4000;         // Kress: the marks
            case 1601: return 64000;        // Kress: the pools
            case 1602: return 60000;        // Blaz: the circle on the marcher
            case 1603: return 65000;        // Blaz: the burst
            case 1604: return 8000;         // Zeth: the fuse
            case 1605: return 3000;         // Mazj: the portals
            case 1606: return 2000;         // Koro: the spear
            case 1607: return 62000;        // Koro: the standard's fire
            case 1608: return 62000;        // Koro: the pull
            case 1609: return 10000;        // Theri: the chain
            case 1610: return 10000;        // Theri: the pair
            default: return 0;
        }
    }

    // When a brand's tags must be gone: `firedMs` the clock at its firing.
    constexpr bool BrandOutlived(std::uint32_t tag, std::uint32_t firedMs, std::uint32_t nowMs)
    {
        std::uint32_t const limit = BrandLimitMs(tag);
        return limit && nowMs > firedMs + limit + kBrandGraceMs;
    }

    // Which brand a tag belongs to, in the brands' own order (Kress 0 .. Theri 6); kBrands: none.
    constexpr std::uint32_t BrandOfTag(std::uint32_t tag)
    {
        return tag == 1600 || tag == 1601 ? 0u : tag == 1602 || tag == 1603 ? 2u : tag == 1605 ? 3u : tag == 1604 ? 4u
            : tag >= 1606 && tag <= 1608 ? 5u : tag == 1609 || tag == 1610 ? 6u : kBrands;
    }

    // ================================================================================================================
    // Rows 3 to 10 (WP G1)
    // ================================================================================================================

    // The picks of one iteration. The same run number gives the same picks, another run others: three iterations are
    // three samples, and a bad one can be run again.
    class Rolls
    {
    public:
        explicit constexpr Rolls(std::uint32_t run) : _state(0x9E3779B97F4A7C15ull * (std::uint64_t(run) + 1)) { }

        constexpr std::uint32_t Next()
        {
            _state += 0x9E3779B97F4A7C15ull;
            std::uint64_t z = _state;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return static_cast<std::uint32_t>((z ^ (z >> 31)) >> 32);
        }
        constexpr std::uint32_t Below(std::uint32_t n) { return n ? Next() % n : 0; }
        constexpr float Unit() { return static_cast<float>(Next() >> 8) / 16777216.f; }
        constexpr float Between(float lo, float hi) { return lo + (hi - lo) * Unit(); }

        // `n` of `all`, each at most once.
        template <typename T>
        std::vector<T> Take(std::vector<T> all, std::size_t n)
        {
            for (std::size_t i = 0; i < all.size() && i < n; ++i)
                std::swap(all[i], all[i + Below(static_cast<std::uint32_t>(all.size() - i))]);
            if (all.size() > n)
                all.erase(all.begin() + static_cast<std::ptrdiff_t>(n), all.end());
            return all;
        }

    private:
        std::uint64_t _state;
    };

    // How far the drill's floor plan is turned in this run: no two of the first nine are alike, and none is a multiple
    // of the squares' and thirds' own symmetry.
    constexpr float TurnOf(std::uint32_t run)
    {
        return static_cast<float>(run % 9) * 0.71f;
    }

    // The room: a disc of floor. The sim's ground has a hill 10 yd east of the group and holes past 38 yd, so the
    // stand-in is put where the disc has the fewest gaps (at most 20 yd along each axis), and the run says how many.
    struct RoomGround
    {
        Flee::Vec2 center;
        std::uint32_t cells = 0;
        std::uint32_t gaps = 0;
    };

    template <typename OnFloor>
    RoomGround CountRoomGaps(Flee::Vec2 center, float radius, OnFloor const& onFloor,
        std::uint32_t enough = 0xFFFFFFFF)
    {
        RoomGround out;
        out.center = center;
        int const reach = static_cast<int>(radius);
        for (int y = -reach; y <= reach; ++y)
            for (int x = -reach; x <= reach; ++x)
            {
                if (std::hypot(static_cast<float>(x), static_cast<float>(y)) > radius)
                    continue;
                ++out.cells;
                if (!onFloor(Flee::Vec2{ center.x + static_cast<float>(x), center.y + static_cast<float>(y) })
                    && ++out.gaps >= enough)
                    return out;
            }
        return out;
    }

    template <typename OnFloor>
    RoomGround FindRoomGround(Flee::Vec2 from, float radius, OnFloor const& onFloor)
    {
        std::vector<Flee::Vec2> spots;
        for (int y = -kKiteGroundSteps; y <= kKiteGroundSteps; ++y)
            for (int x = -kKiteGroundSteps; x <= kKiteGroundSteps; ++x)
                spots.push_back({ from.x + static_cast<float>(x) * kKiteGroundStepYd,
                    from.y + static_cast<float>(y) * kKiteGroundStepYd });
        std::stable_sort(spots.begin(), spots.end(), [from](Flee::Vec2 a, Flee::Vec2 b)
        {
            return Flee::Dist(a, from) + 0.01f < Flee::Dist(b, from);
        });
        RoomGround best = CountRoomGaps(spots.front(), radius, onFloor);
        for (std::size_t i = 1; i < spots.size() && best.gaps; ++i)
            if (RoomGround const g = CountRoomGaps(spots[i], radius, onFloor, best.gaps); g.gaps < best.gaps)
                best = g;
        return best;
    }

    // A room with more gaps than this measures the ground, not the boss: the run does not count.
    constexpr float kRoomGapsPct = 1.f;
    constexpr bool RoomCounts(RoomGround const& g)
    {
        return g.cells && static_cast<float>(g.gaps) * 100.f <= kRoomGapsPct * static_cast<float>(g.cells);
    }

    // Failures of the real events and of the control, by the same rule.
    struct Tally
    {
        std::uint32_t events = 0;
        std::uint32_t failed = 0;

        void Count(bool bad)
        {
            ++events;
            failed += bad ? 1u : 0u;
        }
        constexpr float Share() const
        {
            return events ? static_cast<float>(failed) / static_cast<float>(events) : 0.f;
        }
    };

    // The measure sees nothing: no control ran, or it failed no more often than the real events and less than half.
    constexpr bool Blind(Tally const& real, Tally const& control)
    {
        return !control.events || (control.Share() < 0.5f && control.Share() <= real.Share() + 0.2f);
    }

    // Row 7 and the pulls are judged for a sweep as a whole, on its last iteration. `iterations` 0: unknown, so each.
    constexpr bool LastRun(std::uint32_t run, std::uint32_t iterations) { return run + 1 >= iterations; }

    // ---- the two tanks (F-1g) --------------------------------------------------------------------------------------
    // The bots settle among themselves who their main tank is (PlayerbotAI::GetMainTankGuid), and Who::MainTank and
    // Who::AssistTank follow that. In the sim it is not the one the stand-in hits: a driver that gives a tank a unit
    // asks these, never the stand-in's victim.
    struct TankView
    {
        std::uint64_t guid = 0;
        bool flagged = false;           // the group's main tank flag
        bool tank = false;
        bool alive = true;
    };
    // `group` in the group's own order. 0: none.
    inline std::uint64_t MainTankOf(std::vector<TankView> const& group)
    {
        for (TankView const& v : group)
            if (v.flagged)
                return v.guid;
        for (TankView const& v : group)
            if (v.tank && v.alive)
                return v.guid;
        return 0;
    }
    inline std::uint64_t OtherTankOf(std::vector<TankView> const& group)
    {
        std::uint64_t const main = MainTankOf(group);
        for (TankView const& v : group)
            if (v.tank && v.alive && v.guid != main)
                return v.guid;
        return 0;
    }

    // ---- the trash pulls (F-1) -------------------------------------------------------------------------------------
    // Real trash, pulled by a player who stands in it. Until F-1 every raised mob that saw a player opened a pack of
    // its own and raised another swarm.
    enum class PullCase : std::uint8_t
    {
        Imps,           // one imp fills up to the swarm of the raid
        Hounds,         // one hound fills up to the pack of the raid
        Split,          // a Firelord's first Lava Spawn becomes two, once, 15 s after it rose
        TankHolds,      // the puller dies at once, the tank has one of the mobs: the pack stays
        NobodyHolds     // the puller dies at once and nobody has touched a mob: read on the log, no bar
    };
    struct Pull
    {
        PullCase kind;
        std::uint32_t atMs;
        std::uint32_t lastsMs;
    };
    // The Firelord's Spawns rise at 5 and 20 s, the first splits at 20 s; the next of either comes at 35 s.
    inline constexpr Pull kPulls[] = { { PullCase::Imps, 5000, 14000 }, { PullCase::Hounds, 25000, 14000 },
        { PullCase::Split, 45000, 30000 }, { PullCase::TankHolds, 81000, 14000 },
        { PullCase::NobodyHolds, 101000, 10000 } };
    constexpr std::uint32_t kPullSeconds = 120;
    constexpr std::uint32_t kPullOneSpawnMs = 17000;    // of the Split pull: one Spawn stands
    constexpr std::uint32_t kPullSpawnsEnd = 3;         // ... and at its end the two halves and the second one
    constexpr std::uint32_t kPullHealth = 30000000;     // nobody dies while the drill counts
    constexpr char const* PullName(PullCase kind)
    {
        return kind == PullCase::Imps ? "imps" : kind == PullCase::Hounds ? "hounds" : kind == PullCase::Split
            ? "split" : kind == PullCase::TankHolds ? "tank-holds" : "nobody-holds";
    }

    // ---- row 3: Shazzrah -------------------------------------------------------------------------------------------
    // His loop is 30 s with one long cast. Casts 3 and 6 name the ends 4 s late, at the swing (HANDOFF 4.4 row 3, and
    // what D5 did not build): the control.
    constexpr std::uint32_t kShazSeconds = 250;
    constexpr std::uint32_t kShazFirstMs = 10000;
    constexpr std::uint32_t kShazCasts = 8;
    constexpr float kShazRoomYd = 36.f;                 // the square's corners stand 25 yd out, the orb 10 round one
    constexpr bool ShazLate(std::uint32_t cast) { return cast == 3 || cast == 6; }

    // ---- row 4: Geddon ---------------------------------------------------------------------------------------------
    constexpr std::uint32_t kGedSeconds = 262;
    constexpr float kGedRoomYd = 38.f;                  // his lines stand 26 yd and more from him, 2 yd off the wall
    struct GedPhase
    {
        std::uint32_t fromMs;
        std::uint32_t toMs;                             // no bomb is armed after a fuse before it
        std::uint32_t bombs;
        std::uint32_t staggerMs;
        bool lava;                                      // a third of the floor is flooded, 5 s after its warning
        bool planned;                                   // false: nobody is told where to stand (the control)
    };
    inline constexpr GedPhase kGedPhases[] = { { 8000, 112000, 2, 4000, true, true },
        { 124000, 222000, 4, 2000, false, true }, { 232000, 258000, 2, 4000, false, false } };

    // ---- rows 5 to 7: Ragnaros -------------------------------------------------------------------------------------
    constexpr std::uint32_t kRagSeconds = 433;
    constexpr float kRagRoomYd = 38.f;                  // the open floor looked for; his own goes on to 72 yd
    // Row 5: Wraths 11 s apart, each on his clock's own seconds (BeatAt: a band at :54 and a Wrath at :55): the band is
    // seen first, the Wrath a second later, and one band burns as the throws leave. Two bands hold the Wrath up until
    // they have burned, 7 s after they are seen (ruling R1). The third and the sixth are the control: the circles
    // without the look behind.
    constexpr std::uint32_t kRagWrathFirstMs = 8000;
    constexpr std::uint32_t kRagWrathEveryMs = 11000;
    constexpr std::uint32_t kRagWraths = 8;
    constexpr std::uint32_t kRagWrathAfterBandMs = 1000;
    constexpr std::uint32_t kRagVerdictMs = 1200;       // after the throw (0.9 s in the air)
    // His floor and the traps go once the last verdict is spoken: a band's 7 s, the circles' 2 s and this.
    constexpr std::uint32_t kRagFloorGoneMs = kRagWrathFirstMs + kRagWraths * kRagWrathEveryMs - 200;
    constexpr bool RagUnprepared(std::uint32_t wrath) { return wrath == 2 || wrath == 5; }
    enum class RagBand : std::uint8_t
    {
        Near,
        Middle,
        Both            // only the far band is left: 7 s of warning, and the Wrath after them
    };
    // The told: two bands three times, as all of heroic, the near one twice and the middle one once (stage 2 of normal,
    // one Wrath of a kill). With two bands nobody on the ledge has an answer, so that Wrath waits (ruling R1). The
    // control's is the near one: its carriers are the farthest out, so none of them walks out of a band and away from
    // what lies behind him.
    constexpr RagBand RagBandOf(std::uint32_t wrath)
    {
        constexpr RagBand kTold[] = { RagBand::Both, RagBand::Near, RagBand::Middle, RagBand::Both, RagBand::Near,
            RagBand::Both };
        return RagUnprepared(wrath) ? RagBand::Near : kTold[(wrath - wrath / 3) % std::size(kTold)];
    }
    // The room is his own: the stand-in has his reach, the bands are as they are, and what is lava or void there lies
    // here as lasting ground (mod-dungeon-bosses RagnarosFloor.h, turned with the Sons' places). The solver and the
    // verdict read the same data. Beyond its end a ring stands in for the rest of it.
    constexpr float kRagReachYd = 20.f;
    constexpr float kRagFloorOutYd = 95.f;              // the ring's outer edge: his arena's
    constexpr float kRagPlacedYd = 5.f;                 // farther from his place: he was not moved
    constexpr std::uint32_t kRagFloorSets = 5;          // a bot plans with the 24 nearest circles of a set: all of them
    constexpr std::uint32_t kRagTraps = 14;             // the ground the throws land on
    constexpr float kRagTrapFromYd = 30.f;
    constexpr float kRagTrapToYd = 68.f;
    // Is a carrier whom this Wrath's fire caught the throw's fault? The single band burns as he is thrown. The two burn
    // before his circle comes: that is the way out of them (ruling R2), told apart on the log line.
    constexpr bool RagBurnCounts(RagBand band, bool caught) { return caught && band != RagBand::Both; }
    // A throw's verdict. `burned`: by RagBurnCounts.
    constexpr bool RagThrowBad(bool dry, bool trap, bool burned) { return !dry || trap || burned; }
    // What a bot can walk in the Wrath's 2 s, 0.15 s to start left out: no way longer than this is its fault.
    constexpr float kRagAnswerMostYd = 13.f;
    // More told throws without an answer than this: the scene is wrong and the row says nothing.
    constexpr bool RagSceneWrong(std::uint32_t noAnswer, std::uint32_t told) { return noAnswer * 4 > told; }
    // Row 6: two waves of eight, one for each way to share them out, and between them one that nobody is told about.
    // Then one of heroic Sons (more health) shared out as the fight does, judged apart on its own log line.
    // Which way comes first changes from one iteration to the next, so one sweep compares the two. In a told wave a Son
    // slowed by half all the way (110 yd at 2 yd/s, 55 s) is dead or there with time to spare; the untold ones run
    // 110 yd in 28 s. What still walks at the end is no verdict: that wave is UNDECIDED and the row BLIND.
    struct RagWave
    {
        std::uint32_t atMs;
        std::uint32_t lastsMs;
        bool heroic;
    };
    inline constexpr RagWave kRagWaves[] = { { 98000, 75000, false }, { 175000, 30000, false },
        { 207000, 75000, false }, { 284000, 75000, true } };
    enum class SonPlan : std::uint8_t
    {
        Groups,         // one raid group per Son, the nearest first under it
        OldOrder,       // the nearest first alone
        Untold          // the control
    };
    // The fight's way: its arrivals alone are judged (TAG_RAG_SON_ARRIVED), the other's are on the log lines.
    constexpr SonPlan kRagShippedPlan = SonPlan::Groups;
    constexpr SonPlan SonPlanOf(std::uint32_t run, std::size_t wave)
    {
        if (wave < std::size(kRagWaves) && kRagWaves[wave].heroic)
            return kRagShippedPlan;
        return wave == 1 ? SonPlan::Untold : (wave == 0) == (run % 2 == 0) ? SonPlan::Groups : SonPlan::OldOrder;
    }
    constexpr char const* SonPlanName(SonPlan plan)
    {
        return plan == SonPlan::Groups ? "groups" : plan == SonPlan::OldOrder ? "old-order" : "untold";
    }
    // They rise where they rise in his room (McRagnaros::SonSpots from one of the hammer's three places), 51 to 110 yd
    // from the hammer. The room is laid over the sim's ground turned so that the ways stay as long as they are: a way
    // round something may be this much longer than the straight one.
    constexpr std::uint32_t kRagRoomTurns = 36;
    constexpr float kRagWayDetour = 1.1f;
    constexpr float kRagWaySlackYd = 1.f;
    constexpr bool RagWayHolds(float wayYd, float straightYd)
    {
        return wayYd <= straightYd * kRagWayDetour + kRagWaySlackYd;
    }
    // The first of `turns` for which `score` reaches `full`, looked at from `from` on; else the first of the best.
    template <typename Score>
    std::uint32_t BestTurn(std::uint32_t turns, std::uint32_t from, std::uint32_t full, Score const& score)
    {
        std::uint32_t best = from % turns;
        std::uint32_t most = 0;
        for (std::uint32_t i = 0; i < turns; ++i)
        {
            std::uint32_t const turn = (from + i) % turns;
            std::uint32_t const has = score(turn);
            if (has >= full)
                return turn;
            if (has > most)
            {
                most = has;
                best = turn;
            }
        }
        return best;
    }
    // The room's turn: all the Sons' ways first, then at most this much of his dry floor on a gap of the sim's ground.
    // `gaps` and `dry` in square yards; the score of a turn that holds is full.
    constexpr float kRagFloorGapsPct = 1.f;
    constexpr std::uint32_t RagTurnScore(std::uint32_t ways, std::uint32_t gaps, std::uint32_t dry)
    {
        std::uint32_t const most = static_cast<std::uint32_t>(static_cast<float>(dry) * kRagFloorGapsPct / 100.f);
        return ways * 1001 + (gaps <= most ? 1000 : 1000 - std::min<std::uint32_t>(1000, gaps - most));
    }
    // The body of a Son: 12143 in the live world (its armor comes from the engine's own tables).
    constexpr std::uint8_t kRagSonLevel = 60;
    constexpr float kRagSonFireResistance = 50.f;
    // Row 7: the chasers, and the Wraths. A second apart the boss's rule is asked with picks of its own: the first
    // answer that lines a carrier up is thrown, at least 6 s after the last Wrath; with none for 11 s a plain one goes.
    constexpr std::uint32_t kRagMeteorsMs = 361000;
    constexpr std::uint32_t kRagMeteorsEndMs = 429000;
    constexpr std::uint32_t kRagAimedFirstMs = 371000;
    constexpr std::uint32_t kRagAimTryMs = 1000;
    constexpr std::uint32_t kRagAimGapMs = 6000;
    constexpr std::uint32_t kRagAimsMost = 5;           // of one iteration: the bar's three count against 15 a sweep
    constexpr std::uint32_t kRagAimTraps = 12;
    // The bar counts 7 misses against 15 throws. Fewer throws need this too: enough of them, and half of them good.
    constexpr std::uint32_t kRagAimsLeast = 7;          // of a sweep
    constexpr bool RagAimFails(std::uint32_t missed, std::uint32_t aims)
    {
        return aims < kRagAimsLeast || missed * 2 > aims;
    }
    enum class RagTry : std::uint8_t
    {
        Wait,
        Aimed,          // only if a carrier can be lined up
        Plain           // a Wrath whoever it finds
    };
    constexpr RagTry RagTryNow(std::uint32_t sinceWrathMs, std::uint32_t aims)
    {
        return sinceWrathMs >= kRagWrathEveryMs ? RagTry::Plain
            : sinceWrathMs >= kRagAimGapMs && aims < kRagAimsMost ? RagTry::Aimed : RagTry::Wait;
    }

    // ---- row 8: Golemagg -------------------------------------------------------------------------------------------
    constexpr std::uint32_t kGolSeconds = 262;
    constexpr float kGolRoomYd = 38.f;
    constexpr std::uint32_t kGolFirstMs = 14000;
    constexpr std::uint32_t kGolEveryMs = 24000;
    constexpr std::uint32_t kGolHunts = 10;
    // A round, from its hunt on: the hunt (10 s), then the draw: the other dog runs out past 30 yd and then round him
    // at 34, to one side or the other, as after a prey who runs along the wall: its chain sweeps the floor. So every
    // warned and unwarned round has a chain that burns, the hunt's own or this one, and the two are one sample. Then he
    // is described as Crusted from 3 s before the Earthquake's warning to its landing: where the damage bots stand by
    // then is what the ring finds.
    constexpr std::uint32_t kGolDrawMs = 11500;
    constexpr std::uint32_t kGolDrawLastsMs = 5500;
    constexpr float kGolDrawYd = 34.f;
    constexpr float kGolDrawTurnYd = 30.5f;             // its chain is taut: from here on it runs round him
    // What the drawn dog runs at: a place this far round from where it is, and this far from him.
    struct GolGoal
    {
        float aside = 0.f;              // radians
        float yards = 0.f;
    };
    constexpr GolGoal GolDrawGoal(float dogYd)
    {
        return dogYd < kGolDrawTurnYd ? GolGoal{ 0.1f, kGolDrawYd + 2.f } : GolGoal{ 0.35f, kGolDrawYd };
    }
    constexpr std::uint32_t kGolRoundOverMs = 17250;
    constexpr std::uint32_t kGolCrustedMs = 17500;
    constexpr std::uint32_t kGolQuakeMs = 20500;
    constexpr std::uint32_t kGolMoltenMs = 22700;
    constexpr float kGolAdriftYd = 8.f;                 // the hold's radius, a dog's melee reach and a little
    enum class GolHunt : std::uint8_t
    {
        Warned,         // as his fight: the bots see the line 2 s before it burns
        Unwarned,       // it burns from its first poll on: the comparison
        Still           // the prey is told nothing: the bite's control
    };
    constexpr GolHunt HuntOf(std::uint32_t hunt)
    {
        return hunt == 4 || hunt == 9 ? GolHunt::Still : hunt % 2 ? GolHunt::Unwarned : GolHunt::Warned;
    }
    // The still prey stands this near to its dog. Straight there it is 4 s of the hunt's 10; from 30 and 39 yd away the
    // dog was once not there in time, and then the control says nothing.
    constexpr float kGolStillPreyYd = 25.f;
    constexpr bool GolStillReached(float yards) { return yards <= kGolStillPreyYd; }

    // ---- row 9: Majordomo ------------------------------------------------------------------------------------------
    constexpr std::uint32_t kMajSeconds = 262;
    constexpr float kMajRoomYd = 34.f;
    constexpr std::uint32_t kMajFirstTradeMs = 10000;   // the shields go up; from there on a trade every 30 s
    constexpr std::uint32_t kMajThrowMs = 15000;        // after each trade: two players onto the coals
    constexpr std::uint32_t kMajTrades = 8;
    constexpr std::uint32_t kMajCoalMostMs = 20000;     // a throw's last word: 5 s to land, 15 s from the coals on
    constexpr std::uint32_t kMajGraceMs = 4000;         // to cross: 37 yd at 7 yd a second, less a caster's range
    constexpr float kMajWrongPct = 10.f;                // of a trade's damage
    constexpr float kMajAdriftYd = 9.f;                 // the park's radius and a melee reach
    // The last two: neither the shields nor the carriers are told to the bots.
    constexpr bool MajUntold(std::uint32_t trade) { return trade >= 6; }

    constexpr bool TooMuchWrong(std::uint64_t wrong, std::uint64_t all)
    {
        return static_cast<double>(wrong) * 100.0 > static_cast<double>(kMajWrongPct) * static_cast<double>(all);
    }

    // ---- row 10: Gehennas ------------------------------------------------------------------------------------------
    constexpr std::uint32_t kGehSeconds = 250;
    constexpr float kGehRoomYd = 32.f;
    constexpr std::uint32_t kGehFirstMs = 10000;
    constexpr std::uint32_t kGehEveryMs = 14000;        // his own is 10 s: a fire here is over before the next
    constexpr std::uint32_t kGehFires = 16;
    constexpr std::uint32_t kGehBurnedMost = 1;         // a tick a player may take on the way out (just cured)
    constexpr std::uint32_t kGehCuredPct = 50;          // of the players it can let in
    constexpr std::uint32_t kGehCaughtMost = 1;         // players a Drought's Fist may catch, all warned 3 s
    // Where in his fight a fire of the drill stands (heroic, ms since the pull): its phase comes from his own clock.
    // The driver checks both against GehennasLogic.h at compile time: no Rain burns as a Drought begins (R-1-3 m-2), so
    // no fire here is shut mid-burn; a Fist raised at loop second 58 lands at 61, where it cures nobody.
    constexpr std::uint32_t kGehRainClockMs = 90000;
    constexpr std::uint32_t kGehFistClockMs = 118000;
    enum class GehFire : std::uint8_t
    {
        Plain,          // a Rain of the rush: a Zone below 5 stacks, the cure from there on
        DroughtFist,    // raised before a Drought, landing in it: one Zone for all from its warning on
        Untold          // drawn for nobody and told to nobody: the script judges it (the control)
    };
    constexpr GehFire FireOf(std::uint32_t fire)
    {
        return fire % 5 == 4 ? GehFire::Untold : fire % 5 == 2 ? GehFire::DroughtFist : GehFire::Plain;
    }
}

#endif
