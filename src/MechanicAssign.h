/*
 * mod-boss-mechanics: bot assignment for the player kinds (dungeon-mechanics STAGE-M3-HANDOFF §3.5, §3.6).
 *
 * Pure header: no AzerothCore or playerbots includes (tests/assign_test.cpp compiles it with the host compiler). Every
 * bot computes the same answer from the same registry state (decision §7.1: no messaging, no leader): the inputs are
 * plain values, ties always fall to the lowest guid, and sticky claims keep the answer stable while bots move.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_ASSIGN_H
#define MOD_BOSS_MECHANICS_MECHANIC_ASSIGN_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace BossMechanics::Assign
{
    // One eligible player of a Soak. etaMs and deadlineMs share a time base (absolute GameTime ms: now + straight
    // distance / run speed + StartDelayMs; deadline = from − SafetyMarginMs). claimedSince: when the bot's current
    // claim on this mechanic began (Reservation::since; 0 = no claim). last: the player's role is the rule's last
    // role (Ordering::roleLast, Scarlet Monastery F7: the tank takes the Vigil Flame only when nobody else can).
    // later: the player's role is the rule's middle tier (Ordering::roleLater, Dire Maul BM-D1 F58: Kreeg's mugs, the
    // tank after the DPS and before the healer); `last` wins when both are set. healthPct: the player's health
    // percent now (Razorfen Kraul BM-R1 F46, read only under SoakRule::mostHealthBandPct). barred: a bot the Soak's
    // own claim rules keep off it now (Blackfathom Deeps BM-B1, F70: ClaimAt's condition fails for it, or a
    // NoClaimDuring mechanic is live and it does not stand inside); a barred bot never claims.
    struct Claimant { std::uint64_t guid = 0; bool bot = false; bool insideNow = false; std::uint32_t stacks = 0;
                      std::int64_t etaMs = 0; std::int64_t claimedSince = 0; /* 0 = no claim */
                      bool last = false; bool later = false; float healthPct = 100.f; bool barred = false; };
    // count: bodies needed; ordered: rank by aura stacks (ascending or not); capStacks > 0: players at or above it
    // never claim; minStacks > 0: players below it never claim (Gnomeregan BM-G, Ordering::minStacks).
    // keepSticky: a lasting soak whose window is already open; a sticky claim stays whatever its eta (the claimer
    // trails a moving circle and is briefly outside; STAGE-M3-R-REPORT m-5).
    // mostHealthBandPct > 0 (Razorfen Kraul BM-R1 F46, F47; Ordering::mostHealthBandPct): after the stack key, the
    // most health first, compared in bands of that many percent (HealthKey); 0: no health key.
    struct SoakRule { std::uint32_t count = 0; bool ordered = false, ascending = true; std::uint32_t capStacks = 0;
                      std::int64_t deadlineMs = 0; bool keepSticky = false; std::uint32_t minStacks = 0;
                      std::uint32_t mostHealthBandPct = 0; };

    namespace Detail
    {
        // The rule's stack key: smaller is better (0 when the rule is not ordered).
        inline std::int64_t StackKey(SoakRule const& rule, std::uint32_t stacks)
        {
            if (!rule.ordered)
                return 0;
            return rule.ascending ? static_cast<std::int64_t>(stacks) : -static_cast<std::int64_t>(stacks);
        }
    }

    // Razorfen Kraul BM-R1 (F46, F47): the rule's health key, smaller is better (the most health first): minus the
    // health band, floor(pct / band) with pct clamped to [0, 100]; 0 for everyone when the rule has no health key.
    // With a band of 10, 95% and 99% share band 9 (a tie the eta breaks); 100% is band 10.
    inline std::int64_t HealthKey(SoakRule const& rule, float healthPct)
    {
        if (rule.mostHealthBandPct == 0)
            return 0;
        float const pct = std::isfinite(healthPct) ? std::clamp(healthPct, 0.f, 100.f) : 0.f;
        return -static_cast<std::int64_t>(std::floor(pct / static_cast<float>(rule.mostHealthBandPct)));
    }

    // Blackfathom Deeps BM-B1 (F70, MechanicRef::ClaimRank): the order an exclusive group's Soaks are claimed in: the
    // best rank first, then the earlier resolve, then the lower id. Returns indices into `soaks` (rank, resolve ms,
    // id per Soak).
    struct RankedSoak { std::int32_t rank = 1; std::int64_t resolveMs = 0; std::uint32_t id = 0; };

    inline std::vector<std::size_t> ClaimOrder(std::vector<RankedSoak> const& soaks)
    {
        std::vector<std::size_t> idx(soaks.size());
        for (std::size_t i = 0; i < idx.size(); ++i)
            idx[i] = i;
        std::stable_sort(idx.begin(), idx.end(), [&soaks](std::size_t a, std::size_t b)
        {
            RankedSoak const& x = soaks[a];
            RankedSoak const& y = soaks[b];
            if (x.rank != y.rank)
                return x.rank > y.rank;
            return x.resolveMs != y.resolveMs ? x.resolveMs < y.resolveMs : x.id < y.id;
        });
        return idx;
    }

    // Who claims: players already inside first (humans and bots, by the rule, up to count); then sticky bot claims
    // that are still eligible and can make it (eta <= deadline); then bots ranked by (stacks per the rule, health
    // band per the rule (Razorfen Kraul BM-R1; off by default), eta, guid).
    // Players at or above capStacks, or below minStacks, never claim; count 0: nobody. Late bots fill leftover slots
    // last (best effort).
    // Humans count only once they stand inside. The caller passes eligible players only (Registry::IsEligible), so a
    // claim of a player no longer listed is dropped. Returned in claim order, each guid once.
    // Scarlet Monastery F7 (Ordering::roleLast): steps 1-3 run over the players who are not `last` first, then over
    // the `last` ones for the slots left; step 4 (late bots) runs only after both tiers, the others first. So a
    // last-role player claims only when the others cannot fill the count (no other eligible player, or none of them
    // a bot that can come), and a late non-tank never outranks a last-role player who can make it; one standing
    // inside still counts as a body (extra bodies never fail a Soak) but is not given a claim the others can take.
    // Dire Maul BM-D1 (F58, Ordering::roleLater): a middle tier between the two, run the same way (steps 1-3 over the
    // others, then the `later` players, then the `last` ones; step 4 in that order too). With no `later` player the
    // middle pass is empty and the claim order is F7's.
    inline std::vector<std::uint64_t> SoakClaimers(std::vector<Claimant> const& players, SoakRule const& rule)
    {
        std::vector<std::uint64_t> out;
        if (rule.count == 0)
            return out;

        std::vector<Claimant const*> pool;
        pool.reserve(players.size());
        for (Claimant const& c : players)
        {
            if (rule.capStacks > 0 && c.stacks >= rule.capStacks)
                continue;
            if (rule.minStacks > 0 && c.stacks < rule.minStacks)
                continue;
            if (c.bot && c.barred)
                continue;   // BM-B1 (F70)
            bool dup = false;
            for (Claimant const* q : pool)
                dup = dup || q->guid == c.guid;
            if (!dup)
                pool.push_back(&c);
        }

        std::vector<bool> taken(pool.size(), false);
        // F7 and BM-D1: the pass's tier (0 everyone else, 1 the `later` players, 2 the `last` ones).
        int tierNow = 0;
        auto tierOf = [](Claimant const& c) { return c.last ? 2 : c.later ? 1 : 0; };
        auto pick = [&](auto&& want, auto&& less)
        {
            std::vector<std::size_t> idx;
            for (std::size_t i = 0; i < pool.size(); ++i)
                if (!taken[i] && tierOf(*pool[i]) == tierNow && want(*pool[i]))
                    idx.push_back(i);
            std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) { return less(*pool[a], *pool[b]); });
            for (std::size_t i : idx)
            {
                if (out.size() >= rule.count)
                    return;
                taken[i] = true;
                out.push_back(pool[i]->guid);
            }
        };
        auto byRule = [&](Claimant const& a, Claimant const& b)
        {
            std::int64_t const ka = Detail::StackKey(rule, a.stacks);
            std::int64_t const kb = Detail::StackKey(rule, b.stacks);
            if (ka != kb)
                return ka < kb;
            std::int64_t const ha = HealthKey(rule, a.healthPct);     // BM-R1 F46: 0 for both when off
            std::int64_t const hb = HealthKey(rule, b.healthPct);
            if (ha != hb)
                return ha < hb;
            if (a.etaMs != b.etaMs)
                return a.etaMs < b.etaMs;
            return a.guid < b.guid;
        };
        auto byRuleNoEta = [&](Claimant const& a, Claimant const& b)
        {
            std::int64_t const ka = Detail::StackKey(rule, a.stacks);
            std::int64_t const kb = Detail::StackKey(rule, b.stacks);
            if (ka != kb)
                return ka < kb;
            std::int64_t const ha = HealthKey(rule, a.healthPct);     // BM-R1 F46: 0 for both when off
            std::int64_t const hb = HealthKey(rule, b.healthPct);
            return ha != hb ? ha < hb : a.guid < b.guid;
        };
        auto bySince = [](Claimant const& a, Claimant const& b)
        {
            return a.claimedSince != b.claimedSince ? a.claimedSince < b.claimedSince : a.guid < b.guid;
        };

        for (int const tier : { 0, 1, 2 })
        {
            tierNow = tier;
            // 1. Inside now (humans and bots).
            pick([](Claimant const& c) { return c.insideNow; }, byRuleNoEta);
            // 2. Sticky bot claims that can still make it (oldest claim first).
            pick([&](Claimant const& c)
            {
                return c.bot && c.claimedSince != 0 && (rule.keepSticky || c.etaMs <= rule.deadlineMs);
            }, bySince);
            // 3. Bots that can make it.
            pick([&](Claimant const& c) { return c.bot && c.etaMs <= rule.deadlineMs; }, byRule);
        }
        // 4. Late bots, best effort: only once nobody of either tier can make it (a late non-tank must not take the
        // slot from a `last` player who can; STAGE-R-1-FW M-1), the others before the `last` ones.
        for (int const tier : { 0, 1, 2 })
        {
            tierNow = tier;
            pick([](Claimant const& c) { return c.bot; }, byRule);
        }
        return out;
    }

    // Zul'Farrak F14 (MechanicRef::HealerWithinTankReach): a bot healer is offered a Soak only while the soak's shape
    // lies within healer reach of its nearest live group tank, so the healer leash (LockRules::HealerOutOfReach) never
    // pulls it back off a claim. `shapeToTankYd`: the tank's distance to the shape (0 when it stands inside it; < 0:
    // no live tank, nothing to keep in reach). A healer holding a claim (`claimed`) keeps it until the distance
    // passes reach + kHealerSoakReachKeepYd, so a tank stepping about at the edge does not flip the claim.
    inline constexpr float kHealerSoakReachKeepYd = 3.f;

    inline bool HealerSoakOutOfReach(float shapeToTankYd, float reachYd, bool claimed)
    {
        if (shapeToTankYd < 0.f || reachYd <= 0.f)
            return false;
        return shapeToTankYd > reachYd + (claimed ? kHealerSoakReachKeepYd : 0.f);
    }

    // One live Soak of an exclusive group (MechanicRef::OneClaimPerBot, the same tag): its eligible players and rule.
    struct SoakInput { std::vector<Claimant> players; SoakRule rule; };

    // Claimers of an exclusive group: a player claims at most one Soak of the group, so one low-meter bot does not
    // claim every soul of a drain (Scholomance STAGE-R-B-MALICIA-LATE-REPORT S-4). The caller passes the group in a
    // fixed order (earliest resolve first, then the lowest id); each Soak runs SoakClaimers on the players no earlier
    // Soak took. A bot whose live claim (claimedSince) sits on a later Soak is kept for it: an earlier Soak takes it
    // only while it stands inside (step 1), so claims do not hop between souls. One claimer list per input, in order.
    inline std::vector<std::vector<std::uint64_t>> ExclusiveSoakClaimers(std::vector<SoakInput> const& soaks)
    {
        // home: the Soak holding a bot's oldest live claim (ties to the earlier Soak); soaks.size() = none.
        auto homeOf = [&](std::uint64_t guid)
        {
            std::size_t home = soaks.size();
            std::int64_t since = 0;
            for (std::size_t i = 0; i < soaks.size(); ++i)
                for (Claimant const& c : soaks[i].players)
                    if (c.guid == guid && c.bot && c.claimedSince != 0
                        && (home == soaks.size() || c.claimedSince < since))
                    {
                        home = i;
                        since = c.claimedSince;
                    }
            return home;
        };

        std::vector<std::vector<std::uint64_t>> out(soaks.size());
        std::vector<std::uint64_t> taken;
        for (std::size_t i = 0; i < soaks.size(); ++i)
        {
            std::vector<Claimant> pool;
            for (Claimant const& c : soaks[i].players)
            {
                if (std::find(taken.begin(), taken.end(), c.guid) != taken.end())
                    continue;
                std::size_t const home = homeOf(c.guid);
                if (!c.insideNow && home < soaks.size() && home > i)
                    continue;   // kept for its own, later Soak
                pool.push_back(c);
            }
            out[i] = SoakClaimers(pool, soaks[i].rule);
            taken.insert(taken.end(), out[i].begin(), out[i].end());
        }
        return out;
    }

    // Gnomeregan HEROIC-13 G (logging only, no rule reads it): why a candidate of an exclusive Soak group holds no
    // claim in it, in the order ExclusiveSoakClaimers rules them out. `eligibleAny`: eligible for at least one Soak of
    // the group (Registry::IsEligible); `heldBackAll`: left out of every such Soak's claimants (a bot healer past its
    // tank's reach, HealerHeldBack); `slotLeft`: one of those Soaks still has fewer claimers than its count.
    enum class NoClaim : std::uint8_t { Claimed, Ineligible, HealerReach, Human, TankLast, GroupFull, Unpicked };

    inline NoClaim WhyNoClaim(bool claimed, bool eligibleAny, bool heldBackAll, bool bot, bool last, bool slotLeft)
    {
        if (claimed)
            return NoClaim::Claimed;
        if (!eligibleAny)
            return NoClaim::Ineligible;
        if (heldBackAll)
            return NoClaim::HealerReach;
        if (!bot)
            return NoClaim::Human;          // a human counts only once inside (step 1)
        if (!slotLeft)
            return last ? NoClaim::TankLast : NoClaim::GroupFull;
        return NoClaim::Unpicked;           // a stack cap or floor (capStacks, minStacks) left it out; else unexpected
    }

    inline char const* NoClaimName(NoClaim why)
    {
        switch (why)
        {
            case NoClaim::Claimed:      return "claimed";
            case NoClaim::Ineligible:   return "ineligible";
            case NoClaim::HealerReach:  return "healer-reach";
            case NoClaim::Human:        return "human";
            case NoClaim::TankLast:     return "tank-last";
            case NoClaim::GroupFull:    return "all-claimed";
            default:                    return "unpicked";
        }
    }

    struct Point { std::uint64_t guid = 0; float x = 0.f, y = 0.f; };

    // The Stack(Cluster) leader: `sticky` while it is still listed, else the medoid (the player with the smallest
    // sum of distances to the others; ties on the lowest guid). 0 when there is nobody.
    inline std::uint64_t ClusterLeader(std::vector<Point> const& players, std::uint64_t sticky)
    {
        if (sticky != 0)
            for (Point const& p : players)
                if (p.guid == sticky)
                    return sticky;
        std::uint64_t best = 0;
        double bestSum = std::numeric_limits<double>::infinity();
        for (Point const& a : players)
        {
            double sum = 0.0;
            for (Point const& b : players)
                sum += std::hypot(static_cast<double>(a.x) - b.x, static_cast<double>(a.y) - b.y);
            if (sum < bestSum - 1e-6 || (std::fabs(sum - bestSum) <= 1e-6 && a.guid < best))
            {
                bestSum = sum;
                best = a.guid;
            }
        }
        return best;
    }

    // A carrier's slot (rotates the slot ring): its rank by guid among the carriers (the number of distinct carrier
    // guids below it), whether or not `me` is listed.
    inline std::uint32_t SlotOf(std::vector<std::uint64_t> carriers, std::uint64_t me)
    {
        std::sort(carriers.begin(), carriers.end());
        carriers.erase(std::unique(carriers.begin(), carriers.end()), carriers.end());
        return static_cast<std::uint32_t>(std::lower_bound(carriers.begin(), carriers.end(), me) - carriers.begin());
    }
}

#endif
