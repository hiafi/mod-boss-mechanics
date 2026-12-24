/*
 * mod-boss-mechanics: `.mech desc` (STAGE-M5-HANDOFF §3.6, WP-K). See MechanicDescCommand.h.
 *
 * Reads the registry only (Registry::FindEncounterOfUnit, Encounter::descriptor / units / held, CastNotes, Claims):
 * what a script or a program's `describe` set, not a bot's view of it (`.mech bots` prints the bots' side).
 */

#include "MechanicDescCommand.h"
#include "Chat.h"
#include "Creature.h"
#include "GameTime.h"
#include "Map.h"
#include "MechanicRegistry.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include <algorithm>
#include <string>
#include <vector>

namespace BossMechanics
{
    namespace
    {
        std::string SpellLabel(uint32 id)
        {
            SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
            return Acore::StringFormat("{} ({})", id, info && info->SpellName[0] ? info->SpellName[0] : "?");
        }

        std::string UnitLabel(Map* map, uint64 raw)
        {
            ObjectGuid const guid(raw);
            if (Creature const* c = map->GetCreature(guid))
                return Acore::StringFormat("{} {} {:.0f}%{}", c->GetName(), guid.ToString(), c->GetHealthPct(),
                    c->IsAlive() ? "" : " dead");
            if (Player const* p = ObjectAccessor::FindConnectedPlayer(guid))
                return p->GetName();
            return guid.ToString();
        }

        std::string WhoName(Who who)
        {
            switch (who)
            {
                case Who::Any:
                    return "any";
                case Who::Melee:
                    return "melee";
                case Who::Ranged:
                    return "ranged";
                case Who::Tank:
                    return "tank";
                case Who::Healer:
                    return "healer";
                case Who::Dps:
                    return "dps";
                case Who::MainTank:
                    return "main tank";
                case Who::AssistTank:
                    return "assist tank";
                case Who::Weapon:
                    return "weapon";
                case Who::Spell:
                    return "spell";
            }
            return "?";
        }

        std::string When(Condition const& c);

        // Dire Maul BM-D2: control kind bits as "slow, stun" ("none" for 0).
        std::string ControlKindsLabel(std::uint8_t bits)
        {
            std::string out;
            for (std::size_t k = 0; k < kControlKinds; ++k)
                if (bits & (1u << k))
                    out += (out.empty() ? "" : ", ") + std::string(Desc::ControlKindName(static_cast<ControlKind>(k)));
            return out.empty() ? std::string("none") : out;
        }

        // A nested condition's text without its " when" (" always" for Always).
        std::string Inner(Condition const& c)
        {
            std::string const s = When(c);
            return s.empty() ? std::string(" always") : s.substr(5);
        }

        // "" for Always; otherwise " when <condition>".
        std::string When(Condition const& c)
        {
            switch (c.kind)
            {
                case CondKind::Always:
                    return "";
                case CondKind::HasAura:
                    return " when aura " + SpellLabel(c.id);
                case CondKind::LacksAura:
                    return " when no aura " + SpellLabel(c.id);
                case CondKind::NearUnit:
                    return Acore::StringFormat(" when within {:.0f} yd of entry {}", c.value, c.id);
                case CondKind::InZone:
                    return Acore::StringFormat(" when in mechanic #{}", c.id);
                case CondKind::Phase:
                    return Acore::StringFormat(" when phase {}", c.id);
                case CondKind::OwnerBelowPct:
                    return Acore::StringFormat(" when the owner is below {:.0f}%", c.value);
                case CondKind::NearPlayer:
                    return Acore::StringFormat(" when a player is within {:.0f} yd", c.value);
                case CondKind::BelowPct:
                    return Acore::StringFormat(" when below {:.0f}% health", c.value);
                case CondKind::NearPlayerLacking:
                    return Acore::StringFormat(" when a player without {} is within {:.0f} yd", SpellLabel(c.id),
                        c.value);
                case CondKind::OwnerStacksAtLeast:
                    return Acore::StringFormat(" when the owner has {:.0f}+ stacks of {}", c.value, SpellLabel(c.id));
                case CondKind::All:
                {
                    std::string out;
                    for (Condition const& sub : c.all)
                        out += (out.empty() ? "" : " and") + Inner(sub);
                    return out.empty() ? std::string() : " when" + out;
                }
                case CondKind::Not:
                    return c.all.empty() ? std::string() : " when not (" + Inner(c.all.front()) + " )";
                case CondKind::Custom:
                    return " when (script condition)";
            }
            return "";
        }

        std::string UnitOrEntry(Map* map, uint32 entry, uint64 guid)
        {
            if (guid)
                return "unit " + UnitLabel(map, guid);
            return entry ? Acore::StringFormat("entry {}", entry) : std::string("any unit");
        }

        bool BelongsTo(Encounter const& e, uint64 raw)
        {
            if (e.owner.GetRawValue() == raw)
                return true;
            for (EncounterUnit const& u : e.units)
                if (u.guid.GetRawValue() == raw)
                    return true;
            return false;
        }

        void PrintEncounter(ChatHandler* handler, Map* map, Registry const& reg, Encounter const& e)
        {
            Descriptor const& d = e.descriptor;
            Milliseconds const now = GameTime::GetGameTimeMS();
            handler->PSendSysMessage("Descriptor of {}: phase {}, {} interrupt(s), {} dispel(s), {} purge(s), "
                "{} target(s), {} ignore(s), {} taunt swap(s), {} pass(es), {} hold(s), {} heal-until, {} move "
                "cost(s), {} band(s), stamp {}", UnitLabel(map, e.owner.GetRawValue()), d.phase, d.interrupts.size(),
                d.dispels.size(), d.purges.size(), d.targets.size(), d.ignores.size(), d.tauntSwaps.size(),
                d.passes.size(), d.holds.size(), d.healUntil.size(), d.moveCosts.size(), d.rangeBands.size(),
                e.descriptorStamp);
            for (InterruptEntry const& i : d.interrupts)
                handler->PSendSysMessage("  kick {} by {}: {}{}{}", SpellLabel(i.spellId), UnitOrEntry(map,
                    i.casterEntry, 0), i.priority ? Acore::StringFormat("priority {}", int32(i.priority))
                    : std::string("DO NOT KICK"), i.every.count() ? Acore::StringFormat(", every {} ms",
                    i.every.count()) : std::string(), When(i.when));
            for (DispelEntry const& x : d.dispels)
                handler->PSendSysMessage("  dispel {}: priority {}{}{}{}{}", SpellLabel(x.auraId), int32(x.priority),
                    x.urgent ? ", urgent" : "", x.deadline.count() ? Acore::StringFormat(", deadline {} ms",
                    x.deadline.count()) : std::string(), x.rankAura ? ", most stacks of " + SpellLabel(x.rankAura)
                    + " first" : std::string(), When(x.when));
            for (PurgeEntry const& x : d.purges)
                handler->PSendSysMessage("  purge {} on {}: priority {}", SpellLabel(x.auraId), UnitOrEntry(map,
                    x.unitEntry, 0), int32(x.priority));
            for (TargetEntry const& t : d.targets)
            {
                // Zul'Gurub BM-Z1: KillTogetherWith lists several partners (entries and units).
                std::string partners;
                if (t.partnerEntry)
                    partners = std::to_string(t.partnerEntry);
                for (uint32 entry : t.partnerEntries)
                    partners += (partners.empty() ? "" : ", ") + std::to_string(entry);
                for (uint64 unit : t.partnerUnits)
                    partners += (partners.empty() ? "" : ", ") + UnitLabel(map, unit);
                handler->PSendSysMessage("  target {}: priority {:+}, {}{}{}{}{}", t.hostilePlayers
                    ? std::string("hostile players") : UnitOrEntry(map, t.entry, t.guid),
                    int32(t.priority), WhoName(t.who), t.aoeOk ? ", AoE ok" : "", t.Together()
                    ? Acore::StringFormat(", together with {} within {:.0f}%{}", partners, t.togetherPct,
                        t.evenPct > 0.f ? Acore::StringFormat(", evened at {:.0f}%", t.evenPct) : std::string())
                    : std::string(), t.breakOut ? ", break-out" : "", When(t.when));
            }
            for (IgnoreEntry const& x : d.ignores)
                handler->PSendSysMessage("  ignore {}{}{}{}", UnitOrEntry(map, x.entry, x.guid), x.who == Who::Any
                    ? std::string() : Acore::StringFormat(" ({} only)", WhoName(x.who)), x.kicksOk ? ", kicks ok" : "",
                    When(x.when));
            // Zul'Farrak F17: bots heal a carrier of the aura on to pct, reading it as readAsPct meanwhile.
            for (HealUntilEntry const& x : d.healUntil)
                handler->PSendSysMessage("  heal until {} to {:.0f}% (read as {:.0f}%)", SpellLabel(x.auraId), x.pct,
                    x.readAsPct);
            // Molten Core BM-MC1 (F33): who the healers write off, by stacks.
            for (HealWeightEntry const& x : d.healWeights)
                handler->PSendSysMessage("  heal weight: {} loses {:.0f}% of a heal per stack (weight {:.2f}, tanks "
                    "{:.2f})", SpellLabel(x.auraId), x.lossPct, x.weight, x.tankWeight);
            // Gnomeregan BM-G: the move cost (no optional move above the stacks) and the preferred band.
            for (MoveCostEntry const& x : d.moveCosts)
                handler->PSendSysMessage("  move cost: above {} stacks of {}, no optional move (dodges by the "
                    "shortest way out)", x.aboveStacks, SpellLabel(x.auraId));
            for (RangeBandEntry const& x : d.rangeBands)
                handler->PSendSysMessage("  ranged band: {:.1f} to {:.1f} yd from the owner{}{}", x.minYd, x.maxYd,
                    x.who == Who::Any ? std::string() : Acore::StringFormat(" ({} only)", WhoName(x.who)),
                    Desc::RangeBandValid(x) ? "" : " (invalid: ignored)");
            for (RangeBandEntry const& x : d.rangeBands)
                for (RangeBandEntry::KeepOutCircle const& k : x.keepOut)
                    handler->PSendSysMessage("    band keep-out: {:.1f} yd round ({:.1f}, {:.1f})", k.radiusYd, k.x,
                        k.y);
            // Stormwind Stockade BM-S (F51): the friendly units a bot tank turns a frontal away from.
            for (FrontalProtectEntry const& x : d.frontalProtects)
                handler->PSendSysMessage("  frontal protect {}: weight {:.1f}{}", UnitOrEntry(map, x.entry, x.guid),
                    x.weight, When(x.when));
            // Wailing Caverns BM-W1 (F25): the units a bot tank aims a frontal at.
            for (FrontalAimEntry const& x : d.frontalAims)
                handler->PSendSysMessage("  frontal aim {}: weight {:.1f}{}", UnitOrEntry(map, x.entry, x.guid),
                    x.weight, When(x.when));
            // Blackrock Depths WP-DS (BD3): each hold, and the encounter's live units it covers now by its aura (the
            // `when` part is judged by the bots' view, not here).
            for (HoldEntry const& h : d.holds)
            {
                std::string what = h.action == HoldEntry::Action::Damage ? Acore::StringFormat(
                    "damage (school mask 0x{:02X})", h.schoolMask) : h.action == HoldEntry::Action::Interrupts
                    ? std::string("interrupts") : std::string("all attacks");
                if (h.action == HoldEntry::Action::Controls)    // Dire Maul BM-D2 (F62b)
                    what = Acore::StringFormat("controls ({}{})", ControlKindsLabel(h.controlMask),
                        h.freshOnly ? ", fresh only" : "");
                std::string covered;
                std::vector<ObjectGuid> units{ e.owner };
                for (EncounterUnit const& u : e.units)
                    units.push_back(u.guid);
                for (ObjectGuid const& g : units)
                {
                    Creature const* c = map->GetCreature(g);
                    if (!c || !c->IsAlive()
                        || (h.guid ? h.guid != g.GetRawValue() : h.entry && h.entry != c->GetEntry())
                        || (h.auraId && !c->HasAura(h.auraId)))
                        continue;
                    covered += (covered.empty() ? "" : ", ") + UnitLabel(map, g.GetRawValue());
                }
                handler->PSendSysMessage("  hold {} on {}{}{}: now on {}", what, UnitOrEntry(map, h.entry, h.guid),
                    h.auraId ? " while aura " + SpellLabel(h.auraId) : std::string(), When(h.when),
                    covered.empty() ? std::string("-") : covered);
            }
            // Dire Maul BM-D2 (F61): each control entry, the kinds still worth something and its protect aura.
            for (ControlEntry const& x : d.controls)
            {
                std::string worth;
                for (std::size_t k = 0; k < kControlKinds; ++k)
                    worth += Acore::StringFormat("{}{} {}", worth.empty() ? "" : ", ",
                        Desc::ControlKindName(static_cast<ControlKind>(k)), x.worth[k] == kControlFull ? "full"
                        : x.worth[k] == kControlHalf ? "half" : "spent");
                handler->PSendSysMessage("  control on {}{}{}: {}; gap {} ms{}{}", UnitOrEntry(map, x.entry, x.guid),
                    x.auraId ? " while aura " + SpellLabel(x.auraId) : std::string(), When(x.when), worth,
                    x.gap.count(), x.protectAura ? Acore::StringFormat("; protect {} within {:.0f} yd",
                    SpellLabel(x.protectAura), x.withinYd) : std::string(), x.scriptKnockback
                    ? "; knockback by script" : "");
            }
            // Blackrock Spire WP-TS: each swap boss now, with its victim and the victim's stacks.
            for (TauntSwapEntry const& t : d.tauntSwaps)
            {
                handler->PSendSysMessage("  taunt swap on {}: {} at {} stacks{}{}", (t.guid || t.bossEntry)
                    ? UnitOrEntry(map, t.bossEntry, t.guid) : std::string("the owner"), SpellLabel(t.debuffSpell),
                    int32(t.swapAtStacks), t.anyCaster ? ", stacks from any caster" : "", When(t.when));
                std::vector<ObjectGuid> units{ e.owner };
                for (EncounterUnit const& u : e.units)
                    units.push_back(u.guid);
                for (ObjectGuid const& g : units)
                {
                    Creature const* c = map->GetCreature(g);
                    if (!c || !c->IsAlive() || (t.guid ? t.guid != g.GetRawValue()
                        : t.bossEntry ? t.bossEntry != c->GetEntry() : g != e.owner))
                        continue;
                    Unit const* victim = c->GetVictim();
                    uint32 stacks = 0;
                    if (victim && t.debuffSpell)
                    {
                        if (t.anyCaster)
                            stacks = victim->GetAuraCount(t.debuffSpell);
                        else if (Aura const* a = victim->GetAura(t.debuffSpell, g))
                            stacks = std::max<uint32>(a->GetStackAmount(), 1);
                    }
                    handler->PSendSysMessage("    {}: victim {}, {} stack(s)", UnitLabel(map, g.GetRawValue()),
                        victim ? victim->GetName() : std::string("-"), stacks);
                }
            }
            // Blackrock Spire WP-PS: each pass, with the player holding it now (`.mech bots` has the throws).
            for (PassEntry const& p : d.passes)
            {
                std::string how = p.how == PassEntry::Throw::Item ? Acore::StringFormat("item {}", p.item)
                    : p.how == PassEntry::Throw::Spell ? "spell " + SpellLabel(p.spell)
                    : "aura moved" + (p.afterAura ? ", then " + SpellLabel(p.afterAura) : std::string());
                std::string triggers;
                for (PassTrigger const& t : p.triggers)
                {
                    std::string one;
                    switch (t.kind)
                    {
                        case PassTrigger::Kind::HeldFor:
                            one = Acore::StringFormat("held {} ms", t.ms.count());
                            break;
                        case PassTrigger::Kind::UnitNear:
                            one = Acore::StringFormat("{} within {:.0f} yd{}", t.entry ? Acore::StringFormat(
                                "entry {}", t.entry) : std::string("the owner"), t.yd, When(t.when));
                            break;
                        case PassTrigger::Kind::Casting:
                            one = Acore::StringFormat("{} casts {}", t.entry ? Acore::StringFormat("entry {}",
                                t.entry) : std::string("the owner"), SpellLabel(t.id));
                            break;
                        case PassTrigger::Kind::Mechanic:
                            one = Acore::StringFormat("mechanic tag {} live", t.id);
                            break;
                        case PassTrigger::Kind::HolderWhen:
                            one = "holder" + Inner(t.when);
                            break;
                        case PassTrigger::Kind::CatcherWhen:
                            one = "a catcher in reach" + Inner(t.when);
                            break;
                    }
                    triggers += (triggers.empty() ? "" : "; ") + one + (t.urgent ? " (urgent)" : "");
                }
                std::string holder = "-";
                for (MapReference const& ref : map->GetPlayers())
                    if (Player const* pl = ref.GetSource(); pl && pl->HasAura(p.holderAura))
                        holder = pl->GetName();
                // Razorfen Kraul BM-R1 (F38): the stack rank, after the preference.
                std::string const rank = p.rankAura ? Acore::StringFormat(", {} stacks of {} next", p.rankFewest
                    ? "fewest" : "most", SpellLabel(p.rankAura)) : std::string();
                handler->PSendSysMessage("  pass {} by {}, {:.0f} yd{}: catch{}{}{}, far from {} unit(s){}, zones tag "
                    "{} within {:.0f} yd, ready {}; throw on: {}; {} minimum hold(s); holder now {}", SpellLabel(
                    p.holderAura), how, p.range, p.sight ? "" : " (no sight)", Inner(p.catchWhen), p.preferSet
                    ? ", first" + Inner(p.prefer) : std::string(), rank, p.farFrom.size(), p.keepFromYd > 0.f
                    ? Acore::StringFormat(" (keep {:.0f} yd)", p.keepFromYd) : std::string(), p.zoneTag, p.zoneYd,
                    int32(p.readyCatchers), triggers.empty() ? std::string("never") : triggers, p.holds.size(),
                    holder);
            }
            // Zul'Gurub BM-Z1: the pledge (bots keep a buff, then cancel it) and the pending taunt swap events.
            for (KeepBuffEntry const& k : d.keepBuffs)
                handler->PSendSysMessage("  keep buff {}: cancel at {} own stack(s){}{}", SpellLabel(k.auraId),
                    k.selfStacks ? std::to_string(k.selfStacks) : std::string("no"), k.ownerAura && k.ownerStacks
                    ? Acore::StringFormat(", or at {} stack(s) of {} on the owner", k.ownerStacks,
                    SpellLabel(k.ownerAura)) : std::string(), Desc::NeverHolds(k.cancelWhen) ? std::string()
                    : ", or" + When(k.cancelWhen));
            for (TauntSwapEvent const& x : d.tauntSwapEvents)
                if (Milliseconds(x.until) > now)
                    handler->PSendSysMessage("  taunt swap event: {} off {} for {} ms more", UnitLabel(map, x.boss),
                        UnitLabel(map, x.victim), (Milliseconds(x.until) - now).count());
            for (uint32 aura : d.hostilePlayerAuras)
                handler->PSendSysMessage("  hostile player aura {} (a charmed teammate with it is a target)",
                    SpellLabel(aura));
            // Sunken Temple R-ST2 B (CLEAR1): the controls bots never break.
            for (uint32 aura : d.keepControls)
                handler->PSendSysMessage("  keep control {} (bots never break it)", SpellLabel(aura));
            for (EncounterUnit const& u : e.units)
                handler->PSendSysMessage("  unit {} (entry {}){}", UnitLabel(map, u.guid.GetRawValue()), u.entry,
                    u.despawnAtEnd ? ", despawns at the end" : "");
            for (HeldPlayer const& h : e.held)
                handler->PSendSysMessage("  held {} by {}{}", UnitLabel(map, h.player.GetRawValue()), UnitLabel(map,
                    h.prison.GetRawValue()), h.aura ? ", aura " + SpellLabel(h.aura) : std::string());
            for (Desc::CastNote const& n : reg.CastNotes().All())
            {
                if (!BelongsTo(e, n.caster))
                    continue;
                handler->PSendSysMessage("  cast note {} by {}: next {}, last start {}", SpellLabel(n.spellId),
                    UnitLabel(map, n.caster), n.nextAt ? Acore::StringFormat("in {} ms", (*n.nextAt - now).count())
                    : std::string("-"), n.lastStart ? Acore::StringFormat("{} ms ago", (now - *n.lastStart).count())
                    : std::string("-"));
            }
            for (Desc::Claim const& c : reg.Claims().All())
            {
                if (!BelongsTo(e, c.cast.caster) || c.expires <= now)
                    continue;
                handler->PSendSysMessage("  claim {} by {} (started {} ms ago): {} for {} ms more",
                    SpellLabel(c.cast.spellId), UnitLabel(map, c.cast.caster), (now - c.cast.start).count(),
                    UnitLabel(map, c.bot), (c.expires - now).count());
            }
        }
    }

    bool HandleMechDescCommand(ChatHandler* handler)
    {
        Player* gm = handler->GetPlayer();
        Map* map = gm->GetMap();
        Registry const* reg = Registry::Get(map);
        if (!reg)
        {
            handler->PSendSysMessage("No boss mechanics registry on this map.");
            return true;
        }
        // The selected creature's encounter (as owner or tracked unit); else every described encounter on the map.
        if (Creature const* selected = handler->getSelectedCreature())
        {
            Encounter const* e = reg->FindEncounterOfUnit(selected->GetGUID());
            if (!e || !e->described)
            {
                handler->PSendSysMessage("{} has no described encounter.", selected->GetName());
                return true;
            }
            PrintEncounter(handler, map, *reg, *e);
            return true;
        }
        uint32 shown = 0;
        reg->ForEachEncounter([&](Encounter const& e)
        {
            if (!e.described || e.ending)
                return;
            ++shown;
            PrintEncounter(handler, map, *reg, e);
        });
        handler->PSendSysMessage("{} described encounter(s) on this map (revision {}).", shown,
            reg->DescriptorRevision());
        return true;
    }
}
