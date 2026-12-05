/*
 * mod-boss-mechanics: the bots' side of the Zul'Gurub raid additions (BM-Z1, HANDOFF §3.2.4): the Quiet kind
 * (MechanicQuiet.h) and the pledge (KeepBuffEntry, MechanicDescriptor.h). The event taunt swap is in
 * MechanicBotTauntSwap.cpp, the ZoneSet hazards in MechanicBotView.cpp, the pass triggers in MechanicBotPass.cpp.
 *
 * | Kind       | Name       | Class               | What                                                          |
 * | multiplier | boss quiet | BossQuietMultiplier | refuses a cast or item use that would run into a Quiet window |
 * |            |            |                     | the bot is listed in; inside a NoAttack window every spell,   |
 * |            |            |                     | item, attack, taunt, kick and throw, and movement unless      |
 * |            |            |                     | AllowMove (the brain's own move, hold and face always go)     |
 *
 * Plus, outside the engine (BotRaid::AfterTick, from the waker after every registry tick, casting or not):
 * - a cast or channel in progress that would run into a window is broken (RequestSpellInterrupt), and so is any cast
 *   inside an open NoAttack window; the swing and the wand stop there too;
 * - the pledge: a bot carrying a KeepBuffEntry's buff cancels it once the entry's rule holds (its own stacks, the
 *   owner's stacks of the counted aura, or the condition on the bot).
 * Released bots are left alone (the stock AI has them back), as the lock does.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_BOT_RAID_H
#define MOD_BOSS_MECHANICS_MECHANIC_BOT_RAID_H

#include "MechanicBotGuard.h"

#if BOSS_MECHANICS_WITH_BOTS

#include "Duration.h"
#include "MechanicBotStrategy.h"
#include "MechanicQuiet.h"
#include "Multiplier.h"
#include <string>
#include <vector>

class Action;
class Player;
class PlayerbotAI;

namespace BossMechanics
{
    class Registry;
    struct MechanicBotState;

    namespace BotRaid
    {
        // The Quiet windows binding the bot now (a live Quiet that lists it: its targets, else it is an eligible
        // candidate), refreshed at most once per game-time ms. Empty without a registry or such a window.
        std::vector<Quiet::Window> const& QuietWindows(Player* bot, MechanicBotState& st, Milliseconds now);

        // The waker's per-bot step: the Quiet cast break and swing stop, then the pledge's cancel.
        void AfterTick(PlayerbotAI* botAI, Player* bot, MechanicBotState& st, Registry const& reg, Milliseconds now);

        // One `.mech bots` line.
        std::string ReportLine(MechanicBotState const& st);
    }
}

class BossQuietMultiplier : public Multiplier
{
public:
    explicit BossQuietMultiplier(PlayerbotAI* botAI) : Multiplier(botAI, "boss quiet") { }

    float GetValue(Action* action) override;

private:
    BossMechanics::MechanicBotStateRef _state;
};

#endif

#endif
