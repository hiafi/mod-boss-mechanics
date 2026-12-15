/*
 * mod-boss-mechanics: the bots' controls by kind (Dire Maul BM-D2; MechanicBotControl.h, MechanicControlRules.h).
 *
 * ControlKindsOf (the classification, cached per spell id) builds without playerbots: boss scripts may call it (the
 * KT-DM counter, F62). The rest is the playerbots glue. The pet cast mirrors `boss kick`'s CastPetKick
 * (MechanicBotInterrupt.cpp), itself adapted from mod-playerbots' CastPetSpellAction (the core's pet cast path,
 * WorldSession::HandlePetActionHelper).
 */

#include "MechanicBotGuard.h"
#include "MechanicControlRules.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include <unordered_map>

namespace
{
    BossMechanics::Control::SpellFacts SpellFactsOf(SpellInfo const* info)
    {
        BossMechanics::Control::SpellFacts s;
        s.mechanic = info->Mechanic;
        s.passive = info->IsPassive();
        s.positive = info->IsPositive();
        s.channeled = info->IsChanneled();
        for (uint8 i = EFFECT_0; i < MAX_SPELL_EFFECTS; ++i)
        {
            SpellEffectInfo const& e = info->Effects[i];
            BossMechanics::Control::EffectFacts& f = s.effects[i];
            f.effect = e.Effect;
            f.aura = e.ApplyAuraName;
            f.targetA = e.TargetA.GetTarget();
            f.targetB = e.TargetB.GetTarget();
            f.mechanic = e.Mechanic;
            f.radiusYd = e.HasRadius() ? e.CalcRadius() : 0.f;
        }
        return s;
    }

    // Spell data does not change while the server runs: one classification per spell id and map thread.
    BossMechanics::Control::Classified const& ClassifiedOf(SpellInfo const* info)
    {
        thread_local std::unordered_map<uint32, BossMechanics::Control::Classified> cache;
        static BossMechanics::Control::Classified const none;
        if (!info)
            return none;
        if (auto const it = cache.find(info->Id); it != cache.end())
            return it->second;
        if (cache.size() >= 8192)
            cache.clear();
        return cache.emplace(info->Id, BossMechanics::Control::Classify(SpellFactsOf(info))).first->second;
    }
}

std::uint8_t BossMechanics::ControlKindsOf(SpellInfo const* info)
{
    return ClassifiedOf(info).kinds;
}

#if BOSS_MECHANICS_WITH_BOTS

#include "MechanicBotControl.h"
#include "BossMechanicsConfig.h"
#include "Creature.h"
#include "GameTime.h"
#include "GenericSpellActions.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "MechanicBotBrain.h"
#include "MechanicBotFacing.h"
#include "MechanicBotRaid.h"
#include "MechanicBotState.h"
#include "MechanicBotTargets.h"
#include "MechanicDescriptorView.h"
#include "MechanicRegistry.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "Pet.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "Spell.h"
#include "SpellHistory.h"
#include "StringFormat.h"
#include <algorithm>
#include <limits>

using namespace BossMechanics;

namespace
{
    constexpr char const* kLog = "module.bossmechanics.bots";

    // The plan is rebuilt at most this often (the trigger, the action's isUseful and the hold multiplier all ask).
    constexpr Milliseconds kReplan{ 200 };
    // A member's known controls (its spellbook and its pet's) are scanned again after this long.
    constexpr Milliseconds kSpellbookFor{ 5000 };
    // As `boss kick`: the GCD's remaining time is not readable; a control under it is taken as back after this.
    constexpr Milliseconds kGcdGuess{ 750 };
    // A member that lost control, or a pet already casting, is taken as able to cast again after this.
    constexpr Milliseconds kBusyGuess{ 500 };
    // An area or cone control with no radius in its data reaches this far.
    constexpr float kDefaultAreaYd = 8.f;
    // The hold multiplier's area test: encounter units this far beyond the radius count (they move).
    constexpr float kHoldAreaSlackYd = 2.f;

    Milliseconds Now()
    {
        return GameTime::GetGameTimeMS();
    }

    Milliseconds RecoveryOf(SpellInfo const* info)
    {
        return Milliseconds(std::max(info->RecoveryTime, info->CategoryRecoveryTime));
    }

    // The member's own pet, alive and on its map (a Pet: its spellbook is m_spells).
    Pet* ControlPet(Player* member)
    {
        Pet* pet = member->GetPet();
        if (!pet || !pet->IsAlive() || !pet->IsInWorld() || !pet->IsInMap(member))
            return nullptr;
        return pet;
    }

    struct KnownControl
    {
        uint32 id = 0;
        bool pet = false;
        std::size_t tableRank = Control::kUnlisted;
    };

    struct Spellbook
    {
        Milliseconds at{ -1 };
        std::vector<KnownControl> known;
    };

    // The controls a member and its pet know now (active ranks, the member's active spec), cached kSpellbookFor.
    std::vector<KnownControl> const& KnownControls(Player* member, Pet* pet, Milliseconds now)
    {
        thread_local std::unordered_map<uint64, Spellbook> books;
        uint64 const key = member->GetGUID().GetRawValue();
        if (books.size() >= 256 && !books.count(key))
            books.clear();
        Spellbook& b = books[key];
        if (b.at >= Milliseconds(0) && now >= b.at && now - b.at < kSpellbookFor)
            return b.known;
        b.at = now;
        b.known.clear();
        auto add = [&b](uint32 id, bool viaPet)
        {
            SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
            Control::Classified const& c = ClassifiedOf(info);
            if (!c.kinds || c.reach == Control::Reach::None)
                return;
            uint32 const first = sSpellMgr->GetFirstSpellInChain(id);
            if (Control::Never(first ? first : id))
                return;
            b.known.push_back({ id, viaPet, Control::TableRank(first ? first : id) });
        };
        uint8 const spec = member->GetActiveSpec();
        for (auto const& [id, ps] : member->GetSpellMap())
            if (ps && ps->State != PLAYERSPELL_REMOVED && ps->Active && ps->IsInSpec(spec))
                add(id, false);
        if (pet)
            for (auto const& [id, ps] : pet->m_spells)
                if (ps.state != PETSPELL_REMOVED)
                    add(id, true);
        return b.known;
    }

    // The kinds the unit is under now (ControlBit bits): Control::Busy reads them.
    uint8 ActiveKinds(Unit* u)
    {
        uint8 k = 0;
        if (u->HasAuraType(SPELL_AURA_MOD_STUN))
            k |= ControlBit(ControlKind::Stun);
        if (u->HasAuraType(SPELL_AURA_MOD_ROOT) || u->HasUnitState(UNIT_STATE_ROOT))
            k |= ControlBit(ControlKind::Root);
        if (u->HasAuraType(SPELL_AURA_MOD_DECREASE_SPEED))
            k |= ControlBit(ControlKind::Slow);
        if (u->HasAuraType(SPELL_AURA_MOD_TAUNT))
            k |= ControlBit(ControlKind::Taunt);
        if (u->GetMotionMaster() && u->GetMotionMaster()->GetCurrentMovementGeneratorType() == EFFECT_MOTION_TYPE)
            k |= ControlBit(ControlKind::Knockback);
        return k;
    }

    // The core drops a player knockback's effect on this unit (Spell::EffectKnockBack): a vehicle, a passenger, a
    // world or dungeon boss, a knockback-immune creature, a giant. ControlEntry::KnockbackByScript lifts it (the boss
    // script applies the push itself).
    bool KnockbackVoid(Unit* u, ControlEntry const& e)
    {
        if (e.scriptKnockback)
            return false;
        if ((u->IsCreature() && u->IsVehicle() && u->GetCreatureType() != CREATURE_TYPE_BEAST) || u->GetVehicle())
            return true;
        if (Creature* c = u->ToCreature())
            return c->isWorldBoss() || c->IsDungeonBoss() || c->IsImmuneToKnockback()
                || c->GetCreatureType() == CREATURE_TYPE_GIANT;
        return false;
    }

    // The kinds of `kinds` the spell lands on the unit (not immune to the whole spell, nor to the effect carrying it).
    uint8 LandedKinds(Unit* u, SpellInfo const* info, uint8 kinds)
    {
        if (u->IsImmunedToSpell(info, static_cast<Unit const*>(nullptr), info->GetSchoolMask()))
            return 0;
        Control::SpellFacts const facts = SpellFactsOf(info);
        uint8 landed = 0;
        for (uint8 i = EFFECT_0; i < MAX_SPELL_EFFECTS; ++i)
        {
            uint8 const k = Control::KindOfEffect(facts.effects[i]) & kinds;
            if (k && !u->IsImmunedToSpellEffect(info, i))
                landed |= k;
        }
        return landed;
    }

    // The control's source reaches the unit: a unit spell's range (melee range for melee spells), an area or cone's
    // radius round the source, a ground area's cast range; and line of sight.
    bool Reaches(Unit const* source, SpellInfo const* info, Control::Classified const& c, Unit const* u)
    {
        if (!source || !u)
            return false;
        bool inRange = false;
        switch (c.reach)
        {
            case Control::Reach::Unit:
            case Control::Reach::Ground:
            {
                bool const melee = info->RangeEntry && (info->RangeEntry->Flags & SPELL_RANGE_MELEE);
                inRange = melee ? source->IsWithinMeleeRange(u)
                    : source->IsWithinDistInMap(u, info->GetMaxRange(false));
                break;
            }
            case Control::Reach::SelfArea:
            case Control::Reach::Cone:
                inRange = source->IsWithinDistInMap(u, c.radiusYd > 0.f ? c.radiusYd : kDefaultAreaYd);
                break;
            default:
                return false;
        }
        return inRange && source->IsWithinLOSInMap(u);
    }

    bool HasBossMechanics(Player* member)
    {
        PlayerbotAI* ai = GET_PLAYERBOT_AI(member);
        return ai && (ai->HasStrategy("boss mechanics", BOT_STATE_COMBAT)
            || ai->HasStrategy("boss mechanics", BOT_STATE_NON_COMBAT));
    }

    // The live group players on the bot's map (bots and humans: the bearers of a protect aura), and the bots among
    // them with the strategy (the casters; the bot itself always).
    void GroupPlayers(Player* bot, std::vector<Player*>& players, std::vector<Player*>& bots)
    {
        players.clear();
        bots.clear();
        if (Group* group = bot->GetGroup())
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* m = ref->GetSource();
                if (!m || !m->IsInWorld() || !m->IsAlive() || m->GetMap() != bot->GetMap())
                    continue;
                players.push_back(m);
                if (m == bot || HasBossMechanics(m))
                    bots.push_back(m);
            }
        if (std::find(players.begin(), players.end(), bot) == players.end())
            players.push_back(bot);
        if (std::find(bots.begin(), bots.end(), bot) == bots.end())
            bots.push_back(bot);
    }

    // The bot's role as the descriptor's Who reads it (as MechanicBotTargets.cpp's BotFactsOf).
    Desc::BotFacts BotFactsOf(Player* p)
    {
        Desc::BotFacts facts;
        facts.tank = PlayerbotAI::IsTank(p);
        facts.healer = PlayerbotAI::IsHeal(p);
        facts.melee = PlayerbotAI::IsMelee(p);
        facts.mainTank = facts.tank && PlayerbotAI::IsMainTank(p);
        facts.hunter = PlayerbotAI::BotClass(p) == CLASS_HUNTER;    // a Hero bot: its profile class (Classless HC10)
        facts.guid = p->GetGUID().GetRawValue();
        return facts;
    }

    // The protect aura's bearer nearest the unit (nullptr: none).
    Player* NearestBearer(std::vector<Player*> const& players, uint32 aura, Unit const* u)
    {
        Player* best = nullptr;
        float bestYd = std::numeric_limits<float>::max();
        for (Player* p : players)
            if (p->HasAura(aura))
                if (float const yd = u->GetExactDist2d(p); yd < bestYd)
                {
                    best = p;
                    bestYd = yd;
                }
        return best;
    }

    struct MemberPick
    {
        uint32 spellId = 0;
        bool pet = false;
        ControlKind kind = ControlKind::Slow;
    };

    // One member's best control for the unit now (Control::Choose), or nullopt.
    std::optional<Control::Rank> BestFor(Player* member, Unit* u, ControlEntry const& e, uint8 active,
        Player const* bearer, Milliseconds now, Milliseconds maxCast, std::vector<Quiet::Window> const* quiet,
        std::vector<Control::Refused>* refused, MemberPick* pick)
    {
        Pet* pet = ControlPet(member);
        std::vector<KnownControl> const& known = KnownControls(member, pet, now);
        if (known.empty())
            return std::nullopt;
        bool const lostControl = member->HasUnitState(UNIT_STATE_LOST_CONTROL);
        Milliseconds busyUntil{ 0 };
        if (Spell* cast = member->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            if (cast->getState() == SPELL_STATE_PREPARING && cast->GetCastTimeRemaining() > 0)
                busyUntil = now + Milliseconds(cast->GetCastTimeRemaining());
        Milliseconds const margin(GetConfig().bots.safetyMarginMs);

        std::vector<Control::Option> options;
        for (KnownControl const& k : known)
        {
            SpellInfo const* info = sSpellMgr->GetSpellInfo(k.id);
            if (!info || (k.pet && !pet))
                continue;
            Control::Classified const& c = ClassifiedOf(info);
            Unit* source = k.pet ? static_cast<Unit*>(pet) : member;
            Control::Option o;
            o.spellId = k.id;
            o.pet = k.pet;
            o.tableRank = k.tableRank;
            o.cooldown = RecoveryOf(info);
            o.kinds = LandedKinds(u, info, c.kinds);
            if (o.kinds & ControlBit(ControlKind::Knockback))
                if (KnockbackVoid(u, e) || (bearer && !Control::PushesAway(source->GetPositionX(),
                    source->GetPositionY(), u->GetPositionX(), u->GetPositionY(), bearer->GetPositionX(),
                    bearer->GetPositionY())))
                    o.kinds = static_cast<uint8>(o.kinds & ~ControlBit(ControlKind::Knockback));
            if (!o.kinds)
                continue;
            o.castMs = Milliseconds(info->CalcCastTime(source));
            o.readyAt = now + Milliseconds(source->GetSpellHistory()->GetRemainingCooldown(k.id));
            if (!k.pet && member->GetSpellHistory()->HasGlobalCooldown(info))
                o.readyAt = std::max(o.readyAt, now + kGcdGuess);
            bool const shortOfPower = info->PowerType < MAX_POWERS
                && int32(source->GetPower(Powers(info->PowerType)))
                    < info->CalcPowerCost(source, info->GetSchoolMask());
            if (lostControl || shortOfPower || (k.pet && pet->HasUnitState(UNIT_STATE_CASTING)))
                o.readyAt = std::max(o.readyAt, now + kBusyGuess);
            o.readyAt = std::max(o.readyAt, busyUntil);
            o.usable = (k.pet || (info->CheckShapeshift(member->GetShapeshiftForm()) == SPELL_CAST_OK
                && member->HasItemFitToSpellRequirements(info))) && Reaches(source, info, c, u);
            // A cast with a cast time only standing still, and (the bot itself) never into a Quiet window.
            if (o.castMs > Milliseconds(0) && member->isMoving())
                o.usable = false;
            if (o.usable && quiet && !quiet->empty())
            {
                Quiet::Action a;
                a.kind = Quiet::ActionKind::Cast;
                a.busy = o.castMs;
                o.usable = Quiet::Judge(*quiet, now, margin, a) == Quiet::Verdict::Allow;
            }
            if (o.usable && refused && Control::IsRefused(*refused, k.id, now))
                o.usable = false;
            options.push_back(o);
        }
        Control::Rank rank;
        std::optional<std::size_t> const i = Control::Choose(options, e, active, now, maxCast, &rank);
        if (!i)
            return std::nullopt;
        if (pick)
        {
            pick->spellId = options[*i].spellId;
            pick->pet = options[*i].pet;
            pick->kind = rank.kind;
        }
        return rank;
    }

    // As `boss kick`'s CastPetKick (MechanicBotInterrupt.cpp; mod-playerbots' CastPetSpellAction): the pet is the
    // caster, Spell::CheckPetCast, the pet's cooldown, prepare. PlayerbotAI::CastSpell would toggle the pet's autocast.
    bool CastPetControl(Player* bot, SpellInfo const* info, Unit* target)
    {
        Pet* pet = ControlPet(bot);
        if (!pet || !pet->HasSpell(info->Id) || pet->GetSpellHistory()->HasCooldown(info->Id)
            || pet->HasUnitState(UNIT_STATE_CASTING))
            return false;
        Spell* spell = new Spell(pet, info, TRIGGERED_NONE);
        spell->m_targets.SetUnitTarget(target);
        spell->LoadScripts();
        SpellCastResult result = spell->CheckPetCast(target);
        if (result == SPELL_FAILED_UNIT_NOT_INFRONT && !pet->isPossessed() && !pet->IsVehicle())
        {
            pet->SetInFront(target);
            result = SPELL_CAST_OK;
        }
        if (result != SPELL_CAST_OK)
        {
            spell->finish(false);
            delete spell;
            return false;
        }
        bool const wasFollowing = pet->HasUnitState(UNIT_STATE_FOLLOW);
        pet->ClearUnitState(UNIT_STATE_FOLLOW);
        if (!info->IsCooldownStartedOnEvent())
            pet->GetSpellHistory()->StartCooldown(info, 0);
        bool const started = spell->prepare(&spell->m_targets) == SPELL_CAST_OK;
        if (wasFollowing && !pet->IsInCombat())
            pet->AddUnitState(UNIT_STATE_FOLLOW);
        return started;
    }

    // The spell a stock cast action casts (the lock's rule: GetCastSpellId when the fork has it, else the name).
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

    // The encounter's live units the bot may act on (the owner first, then the tracked units; not an ignored one).
    void EncounterUnits(Player* bot, MechanicBotState& st, Registry const& reg, Milliseconds now,
        std::vector<Unit*>& out)
    {
        out.clear();
        auto add = [&](ObjectGuid guid)
        {
            if (Unit* u = ObjectAccessor::GetUnit(*bot, guid); u && u->IsAlive() && u->IsInWorld()
                && u->GetMap() == bot->GetMap() && !BotTargets::IsIgnoredNow(st, reg, bot, u, now))
                out.push_back(u);
        };
        add(st.descriptor.owner);
        for (EncounterUnit const& u : st.descriptor.units)
            add(u.guid);
    }
}

void BotControl::Refresh(PlayerbotAI* botAI, MechanicBotState& st, Milliseconds now, bool force)
{
    Control::State& c = st.control;
    if (!force && c.planAt >= Milliseconds(0) && now >= c.planAt && now - c.planAt < kReplan)
        return;
    c.planAt = now;
    c.unit = 0;
    c.spellId = 0;
    c.pet = false;
    Player* bot = botAI ? botAI->GetBot() : nullptr;
    Registry* reg = bot && bot->IsInWorld() ? Registry::Get(bot->GetMap()) : nullptr;
    RefreshDescriptorView(reg, bot, st.descriptor);
    c.active = reg && bot->IsAlive() && st.descriptor.Active() && !st.descriptor.descriptor.controls.empty();
    if (!c.active)
    {
        c.due.clear();
        return;
    }

    Descriptor const& d = st.descriptor.descriptor;
    Desc::Context const ctx = ContextOf(st.descriptor, bot);
    uint64 const self = bot->GetGUID().GetRawValue();
    thread_local std::vector<Player*> players;
    thread_local std::vector<Player*> bots;
    thread_local std::vector<Unit*> units;
    GroupPlayers(bot, players, bots);
    EncounterUnits(bot, st, *reg, now, units);

    // While the brain walks, holds a spot or freezes: instants only. Never a cast into a Quiet window.
    bool const pinned = !BotBrain::Released(botAI, st, now) && (st.mode == MechanicBotMode::Escape
        || st.mode == MechanicBotMode::Hold || st.mode == MechanicBotMode::Freeze);
    Milliseconds const selfMaxCast = pinned ? Milliseconds(0) : Control::kMaxCastMs;
    std::vector<Quiet::Window> const& quiet = BotRaid::QuietWindows(bot, st, now);

    struct Candidate
    {
        Unit* unit = nullptr;
        float danger = 0.f;
        Player* bearer = nullptr;
    };
    struct SelfPick
    {
        uint64 unit = 0;
        std::size_t entry = 0;
        MemberPick pick;
    };
    std::vector<Control::UnitAsk> asks;
    std::vector<SelfPick> selfPicks;
    for (std::size_t ei = 0; ei < d.controls.size(); ++ei)
    {
        ControlEntry const& e = d.controls[ei];
        if (!Desc::WorthBits(e))
            continue;
        std::vector<Candidate> found;
        for (Unit* u : units)
        {
            if (!Desc::ControlOn(e, FactsOf(st.descriptor, *reg, u, now), ctx))
                continue;
            Candidate cand;
            cand.unit = u;
            if (e.protectAura)
            {
                cand.bearer = NearestBearer(players, e.protectAura, u);
                if (!cand.bearer)
                    continue;       // no one to protect: not due
                cand.danger = u->GetExactDist2d(cand.bearer);
                if (e.withinYd > 0.f && cand.danger > e.withinYd)
                    continue;
            }
            found.push_back(cand);
        }
        std::stable_sort(found.begin(), found.end(), [](Candidate const& a, Candidate const& b)
        {
            if (a.danger != b.danger)
                return a.danger < b.danger;
            return a.unit->GetGUID().GetRawValue() < b.unit->GetGUID().GetRawValue();
        });
        if (found.size() > Control::kMaxUnits)
            found.resize(Control::kMaxUnits);

        for (Candidate const& cand : found)
        {
            uint64 const unitKey = cand.unit->GetGUID().GetRawValue();
            Desc::CastKey const key{ unitKey, Control::kClaimSpell, Milliseconds(0) };
            if (!reg->CastClaimHolder(key).IsEmpty())
                continue;           // a control went on it within the entry's gap
            uint8 const active = ActiveKinds(cand.unit);
            Control::UnitAsk ask;
            ask.unit = unitKey;
            ask.entry = ei;
            ask.danger = cand.danger;
            for (Player* m : bots)
            {
                if (e.protectAura && m->HasAura(e.protectAura))
                    continue;       // the protected player never spends a control
                if (e.who != Who::Any && !Desc::Fits(e.who, BotFactsOf(m)))
                    continue;
                bool const isSelf = m == bot;
                MemberPick pick;
                std::optional<Control::Rank> const rank = BestFor(m, cand.unit, e, active, cand.bearer, now,
                    isSelf ? selfMaxCast : Control::kMaxCastMs, isSelf ? &quiet : nullptr,
                    isSelf ? &c.refused : nullptr, isSelf ? &pick : nullptr);
                if (!rank)
                    continue;
                ask.bids.push_back({ m->GetGUID().GetRawValue(), *rank });
                if (isSelf)
                    selfPicks.push_back({ unitKey, ei, pick });
            }
            if (!ask.bids.empty())
                asks.push_back(std::move(ask));
        }
    }

    Control::OrderAsks(asks);
    std::vector<Desc::Key> dueNow;
    dueNow.reserve(asks.size());
    for (Control::UnitAsk const& a : asks)
        dueNow.push_back(a.unit);
    std::vector<Milliseconds> const dueFor = Control::DueFor(c.due, dueNow, now);
    for (std::size_t i = 0; i < asks.size() && i < dueFor.size(); ++i)
        asks[i].dueFor = dueFor[i];

    std::optional<std::size_t> const mine = Control::Assign(asks, self, Control::kDeferAfter);
    if (!mine)
        return;
    Control::UnitAsk const& ask = asks[*mine];
    auto const it = std::find_if(selfPicks.begin(), selfPicks.end(), [&ask](SelfPick const& p)
    {
        return p.unit == ask.unit && p.entry == ask.entry;
    });
    if (it == selfPicks.end())
        return;
    c.unit = ask.unit;
    c.entry = ask.entry;
    c.spellId = it->pick.spellId;
    c.pet = it->pick.pet;
    c.kind = it->pick.kind;
    c.gap = d.controls[ask.entry].gap;
}

std::string BotControl::ReportLine(MechanicBotState const& st)
{
    Control::State const& c = st.control;
    std::string plan = "none";
    if (c.unit)
        plan = Acore::StringFormat("{} {} on {}{}", Desc::ControlKindName(c.kind), c.spellId,
            ObjectGuid(c.unit).ToString(), c.pet ? " (pet)" : "");
    return Acore::StringFormat("controls: cast {}, refused {}, held {}, {}, plan {}", c.cast, c.refusedCasts, c.held,
        c.active ? "control list on" : "no control list", plan);
}

bool BossControlDueTrigger::IsActive()
{
    MechanicBotState* st = _state.Get(botAI);
    if (!st)
        return false;
    BotControl::Refresh(botAI, *st, Now());
    return st->control.unit != 0;
}

bool BossControlAction::isUseful()
{
    MechanicBotState* st = _state.Get(botAI);
    if (!st)
        return false;
    BotControl::Refresh(botAI, *st, Now());
    return st->control.unit != 0;
}

bool BossControlAction::Execute(Event /*event*/)
{
    MechanicBotState* st = _state.Get(botAI);
    if (!st)
        return false;
    Milliseconds const now = Now();
    BotControl::Refresh(botAI, *st, now, true);
    Control::State& c = st->control;
    Registry* reg = Registry::Get(bot->GetMap());
    Unit* unit = c.unit ? ObjectAccessor::GetUnit(*bot, ObjectGuid(c.unit)) : nullptr;
    SpellInfo const* info = c.spellId ? sSpellMgr->GetSpellInfo(c.spellId) : nullptr;
    if (!reg || !unit || !unit->IsAlive() || !info)
        return false;
    Control::Classified const& cls = ClassifiedOf(info);
    bool const turns = cls.reach == Control::Reach::Cone || BotFacing::TurnsCaster(info);
    if (!c.pet && turns && BotFacing::WouldTurnAway(bot, *st, now, unit))
        return false;

    Desc::CastKey const key{ c.unit, Control::kClaimSpell, Milliseconds(0) };
    if (!reg->ClaimCast(key, bot->GetGUID(), now + c.gap))
        return false;
    bool cast = false;
    if (c.pet)
        cast = CastPetControl(bot, info, unit);
    else
    {
        if (cls.reach == Control::Reach::Cone)
            bot->SetFacingToObject(unit);
        cast = botAI->CanCastSpell(info->Id, unit, true) && botAI->CastSpell(info->Id, unit);
    }
    if (!cast)
    {
        reg->ReleaseCast(key, bot->GetGUID());
        c.refused.push_back({ info->Id, now + Control::kRefusedFor });
        ++c.refusedCasts;
        if (GetConfig().bots.debug)
            LOG_INFO(kLog, "Bot {}: boss control {} on {} refused", bot->GetName(), info->Id, unit->GetName());
        c.planAt = Milliseconds(-1);
        return false;
    }
    ++c.cast;
    if (GetConfig().bots.debug)
        LOG_INFO(kLog, "Bot {}: boss control {} ({}) on {}{}", bot->GetName(), info->Id, Desc::ControlKindName(c.kind),
            unit->GetName(), c.pet ? " by its pet" : "");
    c.due.clear();
    c.planAt = Milliseconds(-1);    // re-plan on the next look
    return true;
}

float MechanicBotControlHoldMultiplier::GetValue(Action* action)
{
    CastSpellAction* cast = action ? dynamic_cast<CastSpellAction*>(action) : nullptr;
    if (!cast)
        return 1.f;
    MechanicBotState* st = _state.Get(botAI);
    if (!st || !bot || !bot->IsInWorld())
        return 1.f;
    Registry* reg = Registry::Get(bot->GetMap());
    if (!reg)
        return 1.f;
    DescriptorView& v = st->descriptor;
    RefreshDescriptorView(reg, bot, v);
    if (!v.Active() || !Desc::HasHolds(v.descriptor, HoldEntry::Action::Controls))
        return 1.f;
    uint32 const spellId = CastSpellIdOf(botAI, cast);
    SpellInfo const* info = spellId ? sSpellMgr->GetSpellInfo(spellId) : nullptr;
    Control::Classified const& cls = ClassifiedOf(info);
    if (!cls.kinds)
        return 1.f;
    Milliseconds const now = Now();
    Desc::Context const ctx = ContextOf(v, bot);
    auto heldOn = [&](Unit const* u)
    {
        return u && u->IsAlive() && u != bot
            && (Desc::HeldControlMask(v.descriptor, FactsOf(v, *reg, u, now), ctx) & cls.kinds) != 0;
    };
    Unit* target = action->GetTarget();
    bool held = false;
    if (cls.reach == Control::Reach::Unit)
        held = heldOn(target);
    else
    {
        WorldObject const* center = cls.reach == Control::Reach::Ground && target ? static_cast<WorldObject*>(target)
            : static_cast<WorldObject*>(bot);
        float const reach = (cls.radiusYd > 0.f ? cls.radiusYd : kDefaultAreaYd) + kHoldAreaSlackYd;
        auto inReach = [&](ObjectGuid guid)
        {
            Unit const* u = ObjectAccessor::GetUnit(*bot, guid);
            return u && center->IsWithinDistInMap(u, reach) && heldOn(u);
        };
        held = inReach(v.owner) || std::any_of(v.units.begin(), v.units.end(),
            [&](EncounterUnit const& u) { return inReach(u.guid); });
    }
    if (!held)
        return 1.f;
    Control::State& c = st->control;
    if (c.heldSpell != spellId || c.heldAt < Milliseconds(0) || now - c.heldAt >= Milliseconds(1000))
    {
        ++c.held;
        c.heldSpell = spellId;
        c.heldAt = now;
        if (GetConfig().bots.debug)
            LOG_INFO(kLog, "Bot {}: stock `{}` dropped (controls hold)", bot->GetName(), action->getName());
    }
    return 0.f;
}

#endif
