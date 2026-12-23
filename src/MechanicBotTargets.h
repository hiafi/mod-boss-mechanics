/*
 * mod-boss-mechanics: the bots' target priority and ignore list (STAGE-M5-HANDOFF §3.5, WP-T). The pure rules are
 * MechanicTargetRules.h on top of Desc::PickTarget / Desc::IsIgnored (MechanicDescriptor.h).
 *
 * | Kind       | Name             | Class                       | What                                              |
 * | value      | attackers        | MechanicBotAttackersValue   | stock attackers minus ignored units (override)    |
 * | value      | boss kill target | MechanicBotKillTargetValue  | the focus (TargetRules::Focus), 100 ms cache      |
 * | trigger    | boss focus       | MechanicBotFocusTrigger     | an engaged focus that is not the current target   |
 * | action     | boss focus       | MechanicBotFocusAction      | ACTION_RAID + 2: Attack() the pick; an unseen     |
 * |            |                  |                             | pick: walk into its sight first                   |
 * | multiplier | boss focus       | MechanicBotFocusMultiplier  | stands the stock pickers down; zeroes actions on  |
 * |            |                  |                             | ignored units                                     |
 *
 * Plus, outside the engine:
 * - the `attackers` override feeds every picker and every AoE count (EnemyCountValues, HasEnoughAoeTargets); the
 *   module's contexts are appended to the class lists on the first world tick, after playerbots built them, and the
 *   last Add of a name wins (NamedObjectContext.h SharedNamedObjectContextList::Add). The waker logs once per bot at
 *   Debug which class its `attackers` value is;
 * - the strategy's target exclusions (MechanicBotStrategy::AppendTargetExclusions): the ignored encounter units;
 * - AttackersValue::SetTargetFilter (fork macro PLAYERBOTS_HAS_TARGET_FILTER): IsPossibleTarget drops ignored units,
 *   so RTI, skull and assist targets are filtered too;
 * - AfterTick (from the waker, once per bot and map update, so also while the bot casts): drops an ignored current
 *   target, melee victim or cast target, pulls the bot's pets, guardians and totems off ignored units, and samples
 *   the lower-priority and break-out clocks;
 * - a UnitScript OnDamage hook counts damage the bot and its minions deal to ignored units.
 *
 * Turned teammates (SFK F1, Descriptor::hostilePlayerAuras): AttackersValue::SetHostileTeammateFilter (fork macro
 * PLAYERBOTS_HAS_HOSTILE_TEAMMATE_FILTER) tells the fork which charmed teammates are hostile: the fork then lists
 * them as attackers and possible targets, accepts them as the current target, and leaves them out of its party
 * member values (buffs, cures, the AoE heal count; PartyMemberToHeal skips every charmed player already). The focus
 * ranks them through TargetEntry::HostilePlayers; the cure walk (MechanicBotDispel) skips them; AfterTick drops a
 * teammate that is no longer hostile (aura gone, charm still on) as a target.
 *
 * Focus pattern adapted from mod-playerbots' Magisters' Terrace strategy (src/Ai/Dungeon/MgT: MgTFocusAction,
 * MgTFocusOrderMultiplier).
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_BOT_TARGETS_H
#define MOD_BOSS_MECHANICS_MECHANIC_BOT_TARGETS_H

#include "MechanicBotGuard.h"

#if BOSS_MECHANICS_WITH_BOTS

#include "AttackAction.h"
#include "AttackersValue.h"
#include "Duration.h"
#include "MechanicBotStrategy.h"
#include "MechanicTargetRules.h"
#include "Multiplier.h"
#include "ObjectGuid.h"
#include "Trigger.h"
#include "Value.h"
#include <string>

class Map;
class Player;
class PlayerbotAI;
class Unit;

namespace BossMechanics
{
    class Registry;
    struct MechanicBotState;

    namespace BotTargets
    {
        // Is `unit` on the active descriptor's ignore list now, for this bot's view? Does not refresh the view.
        bool IsIgnoredNow(MechanicBotState& st, Registry const& reg, Player const* bot, Unit const* unit,
            Milliseconds now);
        // Razorfen Kraul F-1b: the kick pass's question, the same list without its KicksOk entries (an ignored unit's
        // listed casts stay kickable). Does not refresh the view.
        bool IsIgnoredForKicksNow(MechanicBotState& st, Registry const& reg, Player const* bot, Unit const* unit,
            Milliseconds now);

        // Blackrock Depths WP-DS (BD3): does an Interrupts hold keep every kick off `unit` now (Desc::KicksHeld)? The
        // schools a damaging spell may not come in on (Desc::HeldDamageMask; 0: none). Neither refreshes the view.
        bool KicksHeldNow(MechanicBotState& st, Registry const& reg, Player const* bot, Unit const* unit,
            Milliseconds now);
        uint32 HeldDamageMaskNow(MechanicBotState& st, Registry const& reg, Player const* bot, Unit const* unit,
            Milliseconds now);

        // SFK F1: is `unit` a teammate turned against the group for this bot now: a charmed player carrying one of the
        // active descriptor's hostilePlayerAuras (Desc::IsHostilePlayer)? Cheap for anything but a charmed player.
        // Does not refresh the view (the waker does, every map update).
        bool IsHostilePlayer(PlayerbotAI* botAI, Player const* bot, Unit const* unit);
        // The waker's per-bot step (MechanicBotWaker.cpp, every map update, on the map thread).
        void AfterTick(PlayerbotAI* botAI, Player* bot, MechanicBotState& st, Registry const& reg, Milliseconds now);

        // MechanicBotStrategy::AppendTargetExclusions: the owner and tracked units that are ignored now.
        void AppendExclusions(PlayerbotAI* botAI, GuidSet& exclusions);

        // Zul'Farrak F17: the health percent bots read for `unit` (the playerbots fork's heal read hook): `pct`, or
        // less while `unit` carries the aura of a healUntil entry of a live described encounter on its map and is
        // below that entry's percent (Desc::HealReadPct). Never raises it. F-1f (R-1-FW m4): the hook runs on the
        // reading bot's map thread and the unit may be on another map, so it reads only the per-map cache
        // (MechanicHealReadCache.h) PublishHealReads fills, never the unit's registry or auras. Any thread.
        float HealReadPct(Unit const* unit, float pct);
        // The map's rows of that cache (its players and their pets that carry a healUntil aura now): from the bot
        // after-tick, on the map's own update thread, every full map update.
        void PublishHealReads(Map* map, Registry const& reg, Milliseconds now);
        // Molten Core BM-MC1 (F33): the percent bot healers rank `unit` at (the playerbots fork's heal rank hook):
        // `pct`, or more while it carries stacks of a healWeights aura (MechanicHealWeight.h). Any thread: it reads
        // only a cache, which PublishHealReads fills too.
        float HealRankPct(Unit const* unit, float pct);

        // Sunken Temple R-ST2 B (CLEAR1): does a live described encounter on `unit`'s map list `auraId` in its
        // keepControls (Desc::KeepsControl)? The playerbots fork's keep control hook: its loss-of-control breakers
        // stand down on such an aura. Called from the unit's own map thread (the fork asks only about the bot itself
        // or a party member on its map), so it reads that map's registry.
        bool KeepsControl(Unit const* unit, uint32 auraId);

        // From the glue's latch (world thread): AttackersValue::SetTargetFilter and SetHostileTeammateFilter when the
        // fork has them, (Zul'Farrak F17) ai::health::SetHealReadHook and (Sunken Temple R-ST2 B)
        // ai::control::SetKeepControlHook, else nothing.
        void InstallTargetFilter();

        // One `.mech bots` line.
        std::string ReportLine(MechanicBotState const& st);
    }
}

// The damage hook on ignored units (AddSC_boss_mechanics_bots registers it).
void AddSC_boss_mechanics_bot_targets();

class MechanicBotAttackersValue : public AttackersValue
{
public:
    explicit MechanicBotAttackersValue(PlayerbotAI* botAI) : AttackersValue(botAI) { }

    GuidVector Calculate() override;

private:
    BossMechanics::MechanicBotStateRef _state;
};

class MechanicBotKillTargetValue : public CalculatedValue<BossMechanics::TargetRules::Focus>
{
public:
    explicit MechanicBotKillTargetValue(PlayerbotAI* botAI)
        : CalculatedValue<BossMechanics::TargetRules::Focus>(botAI, "boss kill target", 100) { }

    std::string const Format() override;

protected:
    BossMechanics::TargetRules::Focus Calculate() override;

private:
    BossMechanics::MechanicBotStateRef _state;
};

class MechanicBotFocusTrigger : public Trigger
{
public:
    explicit MechanicBotFocusTrigger(PlayerbotAI* botAI) : Trigger(botAI, "boss focus", 1) { }

    bool IsActive() override;
};

class MechanicBotFocusAction : public AttackAction
{
public:
    explicit MechanicBotFocusAction(PlayerbotAI* botAI) : AttackAction(botAI, "boss focus") { }

    bool isUseful() override;
    bool Execute(Event event) override;

private:
    // SM HEROIC-1 fix 3: the unseen pick while the brain holds (or walks, or freezes) the bot: ask the brain for the
    // walk into sight (Hold), and attack the best pick in sight meanwhile.
    bool HeldOutOfSight(BossMechanics::MechanicBotState& st, BossMechanics::TargetRules::Focus const& f, Unit* target,
        Unit* current, BossMechanics::TargetRules::SightWalk how, Milliseconds now);

    BossMechanics::MechanicBotStateRef _state;
    ObjectGuid _sightTarget;         // the unseen pick the bot last walked toward (TargetRules::Focus::unseen)...
    Milliseconds _sightRetryAt{ 0 }; // ...and when that walk may be planned again
};

class MechanicBotFocusMultiplier : public Multiplier
{
public:
    explicit MechanicBotFocusMultiplier(PlayerbotAI* botAI) : Multiplier(botAI, "boss focus") { }

    float GetValue(Action* action) override;

private:
    BossMechanics::MechanicBotStateRef _state;
};

#endif

#endif
