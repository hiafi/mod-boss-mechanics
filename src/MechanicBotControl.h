/*
 * mod-boss-mechanics: the bots' controls by kind (Dire Maul BM-D2; HANDOFF §3.11, FACTS-FRAMEWORK F61, F62b).
 *
 * A descriptor's ControlEntry (MechanicDescriptor.h) names a unit and the kinds of control still worth something on it
 * (slow, root, stun, knockback, taunt). `boss control` casts one, one bot at a time per unit, through
 * PlayerbotAI::CastSpell as `boss kick` does (a pet's control through the core's pet cast path, as `boss kick` casts
 * Spell Lock). Every bot of the group runs the same plan (MechanicControlRules.h, Control::Assign): the units nearest a
 * protected player first, each taking the best bid of the bots not used yet; a picked bot that has not cast after
 * kDeferAfter gives way. A claim (Registry::ClaimCast with Control::kClaimSpell) keeps the unit to one control per
 * entry gap. While the brain walks, holds a spot or freezes, only instants go; casts never run into a Quiet window.
 *
 * `boss control hold` (F62b) drops a stock cast whose spell spends a kind a HoldEntry::Controls holds on its target (a
 * unit-target spell) or on an encounter unit inside its area (an area or cone around the bot, a ground area at the
 * target), so the rotations do not spend the counted kinds first.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_BOT_CONTROL_H
#define MOD_BOSS_MECHANICS_MECHANIC_BOT_CONTROL_H

#include "MechanicBotGuard.h"

#if BOSS_MECHANICS_WITH_BOTS

#include "Action.h"
#include "Duration.h"
#include "MechanicBotStrategy.h"
#include "Multiplier.h"
#include "Trigger.h"
#include <string>

class PlayerbotAI;

namespace BossMechanics
{
    struct MechanicBotState;

    namespace BotControl
    {
        // Brings st.control up to date for `now` (replans at most every kReplan; `force` replans now). Bot's map
        // thread.
        void Refresh(PlayerbotAI* botAI, MechanicBotState& st, Milliseconds now, bool force = false);

        // The `.mech bots` line of the control counters and the current plan.
        std::string ReportLine(MechanicBotState const& st);
    }
}

class BossControlDueTrigger : public Trigger
{
public:
    explicit BossControlDueTrigger(PlayerbotAI* botAI) : Trigger(botAI, "boss control due", 1) { }

    bool IsActive() override;

private:
    BossMechanics::MechanicBotStateRef _state;
};

class BossControlAction : public Action
{
public:
    explicit BossControlAction(PlayerbotAI* botAI) : Action(botAI, "boss control") { }

    bool isUseful() override;
    bool Execute(Event event) override;

private:
    BossMechanics::MechanicBotStateRef _state;
};

class MechanicBotControlHoldMultiplier : public Multiplier
{
public:
    explicit MechanicBotControlHoldMultiplier(PlayerbotAI* botAI) : Multiplier(botAI, "boss control hold") { }

    float GetValue(Action* action) override;

private:
    BossMechanics::MechanicBotStateRef _state;
};

#endif

#endif
