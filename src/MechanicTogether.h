/*
 * mod-boss-mechanics: the three-way kill together with a held floor (Zul'Gurub BM-Z1, HANDOFF §3.2.4; gap F23).
 * Thekal's Blood Oath (TK1) and Hakkar's Oath of Shirvallah (HK16): the three must die within 10 s of each other or
 * the fallen rise. Bots answer it with two rules, both boss data:
 * - leveling (Desc::PickTarget, TargetEntry::KillTogetherWith): a member more than `levelPct` below the healthiest
 *   live other member is not picked, so the damage goes to the healthiest and the bars come down together;
 * - the floor (FloorHeld below, an Attacks hold per member): a member at or below `floorPct` is held (no attack from
 *   any bot or pet, no AoE count, no kick) while every member of the group is alive and found and one is still above
 *   the floor. Once the last one reaches it, or any member dies or is gone, nothing is held and the bots burst.
 * Zul'Gurub BR-TK adds two opt-in rules (KillTogetherSpec): evenPct (TargetEntry::Even: the healthier first once two
 * are that far apart, so the bars stay close rather than drifting a whole levelPct apart) and levelHoldPct (LevelHeld
 * below: the backstop ignore on a member already too far below the healthiest other).
 * Mechanic::AddKillTogether (BossMechanics.h) writes both into a descriptor for a set of units.
 *
 * No AzerothCore includes: tests/zg_bmz1_test.cpp compiles this with the host compiler.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_TOGETHER_H
#define MOD_BOSS_MECHANICS_MECHANIC_TOGETHER_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace BossMechanics::Together
{
    // A group member as the hold sees it now (found on the map; a missing one is left out of the list).
    struct Member
    {
        std::uint64_t guid = 0;
        bool alive = true;
        float healthPct = 100.f;
    };

    // Hold attacks on `self` now? `expected`: the group's size as registered (a member missing from `members`: gone,
    // release). The floor is off at 0 or below.
    inline bool FloorHeld(std::vector<Member> const& members, std::uint64_t self, float floorPct, std::size_t expected)
    {
        if (floorPct <= 0.f || members.size() < expected || members.empty())
            return false;
        Member const* me = nullptr;
        bool anyAbove = false;
        for (Member const& m : members)
        {
            if (!m.alive)
                return false;       // one fell: burst the rest
            if (m.guid == self)
                me = &m;
            if (m.healthPct > floorPct)
                anyAbove = true;
        }
        return me && me->healthPct <= floorPct && anyAbove;
    }

    // Zul'Gurub BR-TK, the level backstop (KillTogetherSpec::levelHoldPct, an ignore for the `who` bots): is `self`
    // more than `levelPct` below the healthiest other member? Off at 0 or below, while a member is missing or dead (as
    // the floor: burst the rest) and for a member not found.
    inline bool LevelHeld(std::vector<Member> const& members, std::uint64_t self, float levelPct, std::size_t expected)
    {
        if (levelPct <= 0.f || members.size() < expected || members.empty())
            return false;
        Member const* me = nullptr;
        float top = -1.f;
        for (Member const& m : members)
        {
            if (!m.alive)
                return false;
            if (m.guid == self)
                me = &m;
            else
                top = std::max(top, m.healthPct);
        }
        return me && top >= 0.f && me->healthPct < top - levelPct;
    }

    // The members other than `self` (for KillTogetherWith's partner list).
    inline std::vector<std::uint64_t> Others(std::vector<std::uint64_t> const& group, std::uint64_t self)
    {
        std::vector<std::uint64_t> out;
        for (std::uint64_t g : group)
            if (g != self && std::find(out.begin(), out.end(), g) == out.end())
                out.push_back(g);
        return out;
    }
}

#endif
