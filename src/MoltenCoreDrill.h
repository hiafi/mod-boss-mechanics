/*
 * mod-boss-mechanics: the tags, numbers and pure rules of the Molten Core drills (Molten Core build WP G0; HANDOFF
 * section 4.4 rows 1, 2, 11 and 12).
 *
 *   row 1   `molten-core-flight-rule`, `-spots`, `-none` (MechanicDrill.h): 20 bots sent 21 or 28 yd or thrown 20
 *           over 12 to 40 pools, prepared by the solver's rule, by spots handed out, or not at all. BM grammar.
 *   row 2   `molten-core-kite-a`, `-b`: a tank walks a boss round a held pack ahead of a marcher, by Flee (A) or by a
 *           Park that a script moves every 2 s (B).
 *   row 11  `molten-core-pack`: a pack of five under one stalker, two of them killed.
 *   row 12  `molten-core-brands`, `-uncured`: the seven carried brands, one every 30 s; uncured: nobody answers them.
 *
 * Rows 2, 11 and 12 are program drills (MechanicDescriptorDrills.h) that summon one driver creature each
 * (kDriverFirst..kDriverLast). Its script is mod-dungeon-bosses src/MoltenCore/DrillMoltenCore.cpp, its row lives in a
 * scratch world schema only (the build's G0-RUN-PLAN), so on a live server these programs summon nothing and say so.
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
    };

    // ---- the drivers -----------------------------------------------------------------------------------------------
    constexpr std::uint32_t NPC_DRIVER_KITE = 302250;
    constexpr std::uint32_t NPC_DRIVER_PACK = 302251;
    constexpr std::uint32_t NPC_DRIVER_BRANDS = 302252;
    constexpr std::uint32_t kDriverFirst = NPC_DRIVER_KITE;
    constexpr std::uint32_t kDriverLast = NPC_DRIVER_BRANDS;
    // The driver's other mode (kite: plan B; brands: uncured): the program adds it with aura=205009, Marked (drill).
    constexpr std::uint32_t kDriverModeAura = 205009;

    constexpr bool IsDriver(std::uint32_t entry)
    {
        return entry >= kDriverFirst && entry <= kDriverLast;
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
}

#endif
