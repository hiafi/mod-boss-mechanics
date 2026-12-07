/*
 * mod-boss-mechanics: a Spread whose radius differs per player (Stormwind Stockade BM-S, FACTS-FRAMEWORK F33; HANDOFF
 * §3.11, §7 #19 A and #22 A). Hamhock's heroic Static: each stack adds to the distance his Chain Lightning jumps to or
 * from that player, so one Spread carries a radius per player, `base + perStack x stacks` of an aura, read per player
 * whenever the registry or a bot evaluates it.
 *
 * The pair rule (§7 #22 A): a jump between two players uses the LARGER of their two radii. The registry's resolve,
 * ContainsPoint, the telegraph's rings and the bots' view all use it, and a boss script tests a jump with the same
 * function (Mechanic::SpreadReaches, or Reaches below on its own numbers), so what bots avoid is what the script hits.
 *
 * No AzerothCore includes: tests/stockade_bms_test.cpp compiles this with the host compiler. Distances are yards.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_SPREAD_RANGE_H
#define MOD_BOSS_MECHANICS_MECHANIC_SPREAD_RANGE_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace BossMechanics::SpreadRange
{
    // No per-player radius is ever below this (a negative perStackYd that shrinks the circle stops here).
    constexpr float kMinRadiusYd = 0.5f;

    // MechanicRef::RadiusPerStack(auraSpell, perStackYd, maxYd): the radius rule of one Spread. Off (auraSpell 0):
    // every player has the Spread's own radius, exactly as before BM-S.
    struct ByAura
    {
        std::uint32_t auraSpell = 0;    // the aura whose stacks (any caster) widen the player's circle; 0 = off
        float perStackYd = 0.f;         // yards per stack (finite; may be negative)
        float maxYd = 0.f;              // > 0: no radius above this (a technical ceiling, never a design cap)

        bool Active() const { return auraSpell != 0 && std::isfinite(perStackYd); }
    };

    // One player's radius: `baseYd + perStackYd x stacks`, capped at maxYd when set, never below kMinRadiusYd. The
    // rule off: baseYd.
    inline float RadiusFor(float baseYd, ByAura const& rule, std::uint32_t stacks)
    {
        if (!rule.Active())
            return baseYd;
        float r = baseYd + rule.perStackYd * static_cast<float>(stacks);
        if (rule.maxYd > 0.f)
            r = std::min(r, rule.maxYd);
        return std::max(kMinRadiusYd, r);
    }

    // The pair rule (§7 #22 A): the range of a jump between two players is the larger of their radii.
    inline float PairRange(float aYd, float bYd)
    {
        return std::max(aYd, bYd);
    }

    // Does a jump between two players `dist2dYd` apart on the plane and `dzYd` apart in height reach? Within the pair
    // range on the plane and within the Spread's height tolerance (Shape::zTolerance; <= 0: any height), the same test
    // Geo::Contains makes for the registry's circles.
    inline bool Reaches(float dist2dYd, float dzYd, float aYd, float bYd, float zToleranceYd)
    {
        if (zToleranceYd > 0.f && std::fabs(dzYd) > zToleranceYd)
            return false;
        return dist2dYd <= PairRange(aYd, bYd);
    }

    // The circle one carrier's resolve pass searches with: its own radius, or the largest radius of anyone it may hit
    // (each target is then judged at the pair range).
    inline float PassRadius(float carrierYd, std::vector<float> const& othersYd)
    {
        float r = carrierYd;
        for (float o : othersYd)
            r = std::max(r, o);
        return r;
    }

    // The carrier's side in the bots' view: its allies grouped by their pair range with it, one carried circle per
    // distinct range (ascending), so an ally with a wider circle than the carrier's is kept out of the wider one.
    // `allies`: (ally index, ally radius).
    struct PairGroup
    {
        float radiusYd = 0.f;
        std::vector<std::uint32_t> allies;
    };

    inline std::vector<PairGroup> GroupByPairRange(float mineYd,
        std::vector<std::pair<std::uint32_t, float>> const& allies)
    {
        constexpr float kSameYd = 1e-3f;
        std::vector<PairGroup> out;
        for (auto const& [index, theirsYd] : allies)
        {
            float const r = PairRange(mineYd, theirsYd);
            auto it = std::find_if(out.begin(), out.end(),
                [r](PairGroup const& g) { return std::fabs(g.radiusYd - r) <= kSameYd; });
            if (it == out.end())
            {
                out.push_back({ r, {} });
                it = out.end() - 1;
            }
            it->allies.push_back(index);
        }
        std::sort(out.begin(), out.end(),
            [](PairGroup const& a, PairGroup const& b) { return a.radiusYd < b.radiusYd; });
        return out;
    }
}

#endif
