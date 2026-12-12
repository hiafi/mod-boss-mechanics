/*
 * mod-boss-mechanics: a rule judged on the bot itself (Blackfathom Deeps BM-B1, F47, F70; HANDOFF rule 104).
 *
 * The descriptor's conditions (Desc::Condition) are judged on the unit they name; this one is judged on the bot that
 * asks: its role and its own stacks of an aura. "A bot at N stacks does X" (Lorgus: at 2 Static, 6 on heroic, a bot
 * holds fire on him and hits the totem; Aku'mai: a bot washes at 3 Corrosion, 4 on heroic, its tank at 5) is one
 * BotCondition on a hold, a target entry, an ignore entry (HoldEntry / TargetEntry / IgnoreEntry ForBotsAt) or a Soak's
 * claim (MechanicRef::ClaimAt), never a playerbots hook or a per-boss strategy.
 *
 *     BotCondition::Stacks(SPELL_STATIC, 2).Tank(0)              // DPS and healers at 2, never the tank
 *     BotCondition::Stacks(SPELL_CORROSION, 4).Tank(5)           // heroic wash: 4, the tank at 5
 *         .Or(SPELL_SHADOW_SEEP, 3)                              // ...or 3 Seep, any role
 *
 * Pure header: no AzerothCore or playerbots includes (tests/blackfathom_deeps_bmb1_test.cpp compiles it on the host).
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_BOT_CONDITION_H
#define MOD_BOSS_MECHANICS_MECHANIC_BOT_CONDITION_H

#include <algorithm>
#include <cstdint>
#include <vector>

namespace BossMechanics
{
    // One term: the bot's stacks of `auraId` (any caster) at or above its role's threshold. A threshold of 0: never
    // for that role.
    struct BotStackTerm
    {
        std::uint32_t auraId = 0;
        std::uint32_t tank = 0;
        std::uint32_t healer = 0;
        std::uint32_t dps = 0;
    };

    // Holds when any term holds. Empty (the default): no condition, the entry concerns every bot as before.
    struct BotCondition
    {
        std::vector<BotStackTerm> terms;

        // At `n` stacks of `auraId`, every role (the role setters below change the term just made).
        static BotCondition Stacks(std::uint32_t auraId, std::uint32_t n)
        {
            BotCondition c;
            c.terms.push_back({ auraId, n, n, n });
            return c;
        }

        // Another term: `n` stacks of `auraId`, every role.
        BotCondition& Or(std::uint32_t auraId, std::uint32_t n)
        {
            terms.push_back({ auraId, n, n, n });
            return *this;
        }

        // The last term's threshold for one role (0: never for it).
        BotCondition& Tank(std::uint32_t n)
        {
            if (!terms.empty())
                terms.back().tank = n;
            return *this;
        }
        BotCondition& Healer(std::uint32_t n)
        {
            if (!terms.empty())
                terms.back().healer = n;
            return *this;
        }
        BotCondition& Dps(std::uint32_t n)
        {
            if (!terms.empty())
                terms.back().dps = n;
            return *this;
        }

        bool Set() const { return !terms.empty(); }

        // The auras it reads (each once), appended to `out`.
        void AurasInto(std::vector<std::uint32_t>& out) const
        {
            for (BotStackTerm const& t : terms)
                if (t.auraId && std::find(out.begin(), out.end(), t.auraId) == out.end())
                    out.push_back(t.auraId);
        }
    };

    // The term's threshold for a bot of this role (a tank that also heals reads as a tank).
    inline std::uint32_t BotThreshold(BotStackTerm const& t, bool tank, bool healer)
    {
        return tank ? t.tank : healer ? t.healer : t.dps;
    }

    // Does `c` hold for a bot of this role? `stacksOf(auraId)` gives its own stacks (0 without the aura). An empty
    // condition holds; a term with aura 0 or a threshold of 0 for the role never does.
    template <class StacksOf>
    bool BotConditionHolds(BotCondition const& c, bool tank, bool healer, StacksOf&& stacksOf)
    {
        if (!c.Set())
            return true;
        for (BotStackTerm const& t : c.terms)
        {
            std::uint32_t const need = BotThreshold(t, tank, healer);
            if (t.auraId && need > 0 && static_cast<std::uint32_t>(stacksOf(t.auraId)) >= need)
                return true;
        }
        return false;
    }
}

#endif
