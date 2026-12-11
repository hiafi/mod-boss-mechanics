/*
 * mod-boss-mechanics: the bots' side of the Zul'Gurub raid additions (BM-Z1): the Quiet multiplier and cast break, the
 * NoAttack swing stop and the pledge's cancel (MechanicBotRaid.h).
 */

#include "MechanicBotGuard.h"

#if BOSS_MECHANICS_WITH_BOTS

#include "MechanicBotRaid.h"
#include "AiObjectContext.h"
#include "AttackAction.h"
#include "BossMechanicsConfig.h"
#include "CharmInfo.h"
#include "Creature.h"
#include "GameTime.h"
#include "GenericSpellActions.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "Map.h"
#include "MechanicBotBrain.h"
#include "MechanicBotState.h"
#include "MechanicDescriptorView.h"
#include "MechanicRegistry.h"
#include "MovementActions.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include "UseItemAction.h"
#include <algorithm>
#include <string>
#include <vector>

using namespace BossMechanics;

namespace
{
    constexpr char const* kLog = "module.bossmechanics.bots";
    // Cast breaks closer together than this count once (the request stays set until the next AI tick), as the waker.
    constexpr Milliseconds kBreakDedup{ 500 };
    // After a break the lock holds back cast-time spells and item uses this long (MechanicBotWaker.cpp's value).
    constexpr Milliseconds kNoCastAfterBreak{ 500 };

    Milliseconds Now()
    {
        return GameTime::GetGameTimeMS();
    }

    // How long the bot is busy casting it: cast time, plus the channel (an endless channel counts as forever).
    Milliseconds BusyTime(SpellInfo const* info, Player* bot)
    {
        Milliseconds busy(info->CalcCastTime(bot));
        if (info->IsChanneled())
        {
            int32 const duration = info->GetDuration();
            if (duration < 0)
                return Solver::kForever;
            busy += Milliseconds(duration);
        }
        return busy;
    }

    // The item the action would use, by its name (MechanicBotLock.cpp's lookup): the longest of its on-use spells.
    Milliseconds ItemBusyTime(PlayerbotAI* botAI, Action* action, Player* bot)
    {
        std::vector<Item*> items = botAI->GetAiObjectContext()->GetValue<std::vector<Item*>>("inventory items",
            action->getName())->Get();
        if (items.empty() || !items.front())
            return Milliseconds(0);
        ItemTemplate const* proto = items.front()->GetTemplate();
        if (!proto)
            return Milliseconds(0);
        Milliseconds busy(0);
        for (auto const& spell : proto->Spells)
            if (spell.SpellId > 0 && spell.SpellTrigger == ITEM_SPELLTRIGGER_ON_USE)
                if (SpellInfo const* info = sSpellMgr->GetSpellInfo(spell.SpellId))
                    busy = std::max(busy, BusyTime(info, bot));
        return busy;
    }

    uint32 CastSpellIdOf(PlayerbotAI* botAI, CastSpellAction* cast)
    {
#if defined(PLAYERBOTS_HAS_CAST_SPELL_ID)
        (void)botAI;
        return cast->GetCastSpellId();
#else
        AiObjectContext* context = botAI->GetAiObjectContext();
        return AI_VALUE2(uint32, "spell id", cast->getSpell());
#endif
    }

    // The cast or channel in progress and its remaining time (MechanicBotWaker.cpp's CurrentCast).
    Spell* CurrentCast(Player* bot, Milliseconds& remaining)
    {
        if (Spell* spell = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            if (spell->getState() == SPELL_STATE_PREPARING)
            {
                remaining = Milliseconds(std::max(0, spell->GetCastTimeRemaining()));
                return spell;
            }
        if (Spell* channel = bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL))
        {
            int32 const timer = channel->GetCastTimeRemaining();
            remaining = timer < 0 ? Solver::kForever : Milliseconds(timer);
            return channel;
        }
        return nullptr;
    }

    // What the action is for the Quiet verdict. The module's own actions by name: the brain's move, hold and face are
    // ours; the pass catcher's walk is a move; every other `boss ...` action (focus, kick, taunt swap, pass throw,
    // dispel, purge) acts on someone.
    Quiet::Action Classify(PlayerbotAI* botAI, Player* bot, Action* action)
    {
        Quiet::Action a;
        std::string const& name = action->getName();
        if (dynamic_cast<MechanicBotMoveAction*>(action) || dynamic_cast<MechanicBotHoldAction*>(action)
            || dynamic_cast<MechanicBotFaceAction*>(action))
        {
            a.kind = Quiet::ActionKind::Ours;
            return a;
        }
        if (name == "boss pass catch")
        {
            a.kind = Quiet::ActionKind::Move;
            return a;
        }
        if (name.rfind("boss ", 0) == 0 && name.rfind("boss mechanic ", 0) != 0)
        {
            a.kind = Quiet::ActionKind::Attack;
            return a;
        }
        if (CastSpellAction* cast = dynamic_cast<CastSpellAction*>(action))
        {
            a.kind = Quiet::ActionKind::Cast;
            uint32 const id = CastSpellIdOf(botAI, cast);
            SpellInfo const* info = id ? sSpellMgr->GetSpellInfo(id) : nullptr;
            a.busyKnown = info != nullptr;
            a.busy = info ? BusyTime(info, bot) : Milliseconds(0);
            return a;
        }
        if (dynamic_cast<UseItemAction*>(action))
        {
            a.kind = Quiet::ActionKind::Item;
            a.busy = ItemBusyTime(botAI, action, bot);
            return a;
        }
        if (dynamic_cast<AttackAction*>(action))
        {
            a.kind = Quiet::ActionKind::Attack;
            return a;
        }
        if (dynamic_cast<MovementAction*>(action))
        {
            a.kind = Quiet::ActionKind::Move;
            return a;
        }
        return a;   // Other
    }

    // Is the bot listed by this live Quiet: its targets, else (before the window opens) an eligible candidate, and
    // once it opened the list fixed then.
    bool Lists(Registry const& reg, ActiveMechanic const& m, Player const* bot)
    {
        if (!m.quiet)
            return false;
        if (!m.targets.empty())
            return m.targets.count(bot->GetGUID()) != 0;
        if (m.quiet->opened)
            return m.quiet->listed.count(bot->GetGUID()) != 0;
        return reg.IsCandidate(m, bot) && reg.IsEligible(m, bot);
    }

    // Razorfen Kraul BM-R1 (F52): inside a strict HoldStill's window (`hold`) the bot's pets and guardians go passive,
    // drop their target and stop casting, every tick (the pet AI and the bot's own pet actions may pick a target
    // again); the react state each had is kept once (Quiet::NotePetHeld) and given back when no such window is open.
    // Totems are left alone (the judge does not count them).
    void StepPets(Player* bot, Quiet::BotState& q, bool hold)
    {
        if (!hold)
        {
            if (q.heldPets.empty())
                return;
            for (Quiet::PetHold const& h : q.heldPets)
            {
                Creature* c = ObjectAccessor::GetCreatureOrPetOrVehicle(*bot, ObjectGuid(h.guid));
                if (c && c->IsAlive() && c->GetCharmerOrOwnerGUID() == bot->GetGUID()
                    && c->GetReactState() == REACT_PASSIVE)
                    c->SetReactState(static_cast<ReactStates>(h.react));
            }
            q.heldPets.clear();
            return;
        }
        for (Unit* u : bot->m_Controlled)
        {
            Creature* c = u ? u->ToCreature() : nullptr;
            if (!c || !c->IsInWorld() || !c->IsAlive() || c->IsTotem())
                continue;
            Quiet::NotePetHeld(q.heldPets, c->GetGUID().GetRawValue(), static_cast<uint8>(c->GetReactState()));
            c->SetReactState(REACT_PASSIVE);
            bool stopped = false;
            if (c->GetVictim() || c->HasUnitState(UNIT_STATE_MELEE_ATTACKING))
                stopped = c->AttackStop() || stopped;
            if (c->IsNonMeleeSpellCast(false))
            {
                c->InterruptNonMeleeSpells(false);
                stopped = true;
            }
            if (CharmInfo* charm = c->GetCharmInfo())
                charm->SetIsCommandAttack(false);
            if (stopped)
                ++q.petsStopped;
        }
    }

    void StepPledge(Player* bot, MechanicBotState& st, Registry const& reg, Milliseconds now)
    {
        DescriptorView& v = st.descriptor;
        RefreshDescriptorView(&reg, bot, v);
        if (!v.Active() || v.descriptor.keepBuffs.empty())
            return;
        Unit const* owner = ObjectAccessor::GetUnit(*bot, v.owner);
        for (KeepBuffEntry const& e : v.descriptor.keepBuffs)
        {
            if (!e.auraId)
                continue;
            uint32 const stacks = bot->GetAuraCount(e.auraId);
            if (!stacks)
                continue;
            uint32 const ownerStacks = owner && e.ownerAura ? owner->GetAuraCount(e.ownerAura) : 0;
            bool const when = !Desc::NeverHolds(e.cancelWhen)
                && Desc::Holds(e.cancelWhen, FactsOf(v, reg, bot, now), ContextOf(v, bot));
            if (!Desc::KeepBuffCancels(e, stacks, ownerStacks, when))
                continue;
            bot->RemoveAurasDueToSpell(e.auraId, ObjectGuid::Empty, 0, AURA_REMOVE_BY_CANCEL);
            ++st.quiet.buffsCancelled;
            if (GetConfig().bots.debug)
                LOG_INFO(kLog, "Bot {}: keep buff {} cancelled ({} own stack(s), owner {} of {})", bot->GetName(),
                    e.auraId, stacks, ownerStacks, e.ownerAura);
        }
    }
}

std::vector<Quiet::Window> const& BotRaid::QuietWindows(Player* bot, MechanicBotState& st, Milliseconds now)
{
    Quiet::BotState& q = st.quiet;
    if (q.refreshedAt == now)
        return q.windows;
    q.refreshedAt = now;
    q.windows.clear();
    Registry const* reg = bot && bot->IsInWorld() ? Registry::Get(bot->GetMap()) : nullptr;
    if (!reg)
        return q.windows;
    Milliseconds const margin(GetConfig().bots.safetyMarginMs);
    reg->ForEachActive(now - margin, [&](ActiveMechanic const& m)
    {
        // Razorfen Kraul BM-R1 (F52): a strict HoldStill binds the bots it lists as a NoAttack window that also stops
        // their pets (Quiet::StrictHoldSpec); its freeze is the brain's, as for every HoldStill.
        bool const strictHold = m.kind == Kind::HoldStill && m.holdStrict && reg->HoldStillLists(m, bot);
        if (!strictHold && (m.kind != Kind::Quiet || !Lists(*reg, m, bot)))
            return;
        Quiet::Window w;
        w.mechanicId = m.id;
        w.from = m.resolveAt;
        w.to = std::max(m.expireAt, m.resolveAt);
        w.spec = strictHold ? Quiet::StrictHoldSpec() : m.quiet->spec;
        q.windows.push_back(w);
        if (m.id > q.lastMechanicId)
        {
            q.lastMechanicId = m.id;
            ++q.windowsSeen;
        }
    });
    return q.windows;
}

void BotRaid::AfterTick(PlayerbotAI* botAI, Player* bot, MechanicBotState& st, Registry const& reg, Milliseconds now)
{
    if (!botAI || !bot)
        return;
    StepPledge(bot, st, reg, now);

    std::vector<Quiet::Window> const& windows = QuietWindows(bot, st, now);
    if (windows.empty() || BotBrain::Released(botAI, st, now))
    {
        StepPets(bot, st.quiet, false);     // Razorfen Kraul BM-R1 (F52): give held pets back (none held: nothing)
        return;
    }
    Milliseconds const margin(GetConfig().bots.safetyMarginMs);
    StepPets(bot, st.quiet, Quiet::StopPets(windows, now, margin));   // BM-R1 (F52): strict HoldStill windows only
    Milliseconds remaining{ 0 };
    if (Spell const* spell = CurrentCast(bot, remaining))
    {
        if (Quiet::BreakCast(windows, now, remaining, margin))
        {
            botAI->RequestSpellInterrupt();
            botAI->SetNextCheckDelay(0);
            if (now - st.lastCastBreakAt >= kBreakDedup)
            {
                ++st.quiet.castsBroken;
                if (GetConfig().bots.debug)
                    LOG_INFO(kLog, "Bot {}: Quiet window: cast {} broken ({} ms left)", bot->GetName(),
                        spell->GetSpellInfo() ? spell->GetSpellInfo()->Id : 0, remaining.count());
            }
            st.lastCastBreakAt = now;
            st.noCastUntil = std::max(st.noCastUntil, now + kNoCastAfterBreak);
        }
    }
    if (Quiet::StopSwing(windows, now, margin))
    {
        bool stopped = false;
        if (bot->GetVictim() || bot->HasUnitState(UNIT_STATE_MELEE_ATTACKING))
            stopped = bot->AttackStop() || stopped;
        if (bot->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL))
        {
            bot->InterruptSpell(CURRENT_AUTOREPEAT_SPELL);
            stopped = true;
        }
        if (stopped)
            ++st.quiet.swingsStopped;
    }
}

std::string BotRaid::ReportLine(MechanicBotState const& st)
{
    Quiet::BotState const& q = st.quiet;
    return Acore::StringFormat("zg quiet: {} window(s) now, {} seen | casts blocked {}, attacks blocked {}, moves "
        "blocked {}, casts broken {}, swings stopped {}, pets stopped {} ({} held now) | pledge buffs cancelled {}",
        q.windows.size(), q.windowsSeen, q.castsBlocked, q.attacksBlocked, q.movesBlocked, q.castsBroken,
        q.swingsStopped, q.petsStopped, q.heldPets.size(), q.buffsCancelled);
}

float BossQuietMultiplier::GetValue(Action* action)
{
    if (!action)
        return 1.f;
    MechanicBotState* st = _state.Get(botAI);
    Player* bot = botAI ? botAI->GetBot() : nullptr;
    if (!st || !bot)
        return 1.f;
    Milliseconds const now = Now();
    std::vector<Quiet::Window> const& windows = BotRaid::QuietWindows(bot, *st, now);
    if (windows.empty() || BotBrain::Released(botAI, *st, now))
        return 1.f;
    Quiet::Action const a = Classify(botAI, bot, action);
    switch (Quiet::Judge(windows, now, Milliseconds(GetConfig().bots.safetyMarginMs), a))
    {
        case Quiet::Verdict::Allow:
            return 1.f;
        case Quiet::Verdict::BlockCast:
            ++st->quiet.castsBlocked;
            return 0.f;
        case Quiet::Verdict::BlockAttack:
            ++st->quiet.attacksBlocked;
            return 0.f;
        case Quiet::Verdict::BlockMove:
            ++st->quiet.movesBlocked;
            return 0.f;
    }
    return 1.f;
}

#endif
