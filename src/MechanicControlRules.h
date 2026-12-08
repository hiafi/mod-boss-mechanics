/*
 * mod-boss-mechanics: the bots' controls by kind (Dire Maul BM-D2; HANDOFF §3.11, FACTS-FRAMEWORK F61, F62b). The pure
 * half of MechanicBotControl.cpp: which kind a spell spends (slow, root, stun, knockback, taunt), the class tables the
 * picker prefers, one bot's choice of a control for a unit, who of the group casts on which unit (one at a time per
 * unit, the kick picker's shape), the unit's busy test, the knockback's direction and the per-bot state. No
 * AzerothCore includes: tests/dm_bmd2_test.cpp compiles it with the host compiler. The descriptor side
 * (ControlEntry, HoldEntry::Controls, Desc::ControlOn, HeldControlMask, SetControlWorth) is MechanicDescriptor.h.
 *
 * The source of truth for "this spell is a stun" is the spell itself (Classify on its three effects, cached per id):
 * the glue scans what each bot and its pet know, so a reworked class's control is found without a table row, and a
 * stock id the rework gave to something else is never used as a control. The class table (kTable) is the preference
 * order within a kind (a listed spell before an unlisted one, then the shorter cooldown) and the documented kit; a row
 * whose spell no longer classifies as its kind is simply never offered. kNever lists ids the picker never casts.
 *
 * Kinds as the boss's counter sees them (KT-DM F62 counts auras by mechanic on apply): a spell that carries two kinds
 * (Typhoon: a knockback and a daze) spends both, so the choice prefers the option that spends the fewest other kinds
 * the entry still values. Crowd control the boss's immunity set closes (fear, charm, sleep, polymorph, sap, banish,
 * shackle, incapacitate, horror, disorient) is not a control kind and is never offered, even when it also slows.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_CONTROL_RULES_H
#define MOD_BOSS_MECHANICS_MECHANIC_CONTROL_RULES_H

#include "MechanicDescriptor.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

class SpellInfo;

namespace BossMechanics
{
    // The kinds `info` spends as a control (ControlBit bits; 0: none, or crowd control, or passive or positive).
    // MechanicBotControl.cpp, cached per spell id; usable from boss scripts too (the KT-DM counter, F62).
    std::uint8_t ControlKindsOf(SpellInfo const* info);
}

namespace BossMechanics::Control
{
    using Ms = Desc::Ms;
    using Key = Desc::Key;

    // ----------------------------------------------------------------------------------------------------------------
    // Classification (SharedDefines.h / SpellAuraDefines.h values)
    // ----------------------------------------------------------------------------------------------------------------

    constexpr std::uint32_t kEffectSchoolDamage = 2;
    constexpr std::uint32_t kEffectApplyAura = 6;
    constexpr std::uint32_t kEffectHealthLeech = 9;
    constexpr std::uint32_t kEffectWeaponDamageNoSchool = 17;
    constexpr std::uint32_t kEffectWeaponPercentDamage = 31;
    constexpr std::uint32_t kEffectWeaponDamage = 58;
    constexpr std::uint32_t kEffectKnockBack = 98;
    constexpr std::uint32_t kEffectAttackMe = 114;
    constexpr std::uint32_t kEffectNormalizedWeaponDamage = 121;
    constexpr std::uint32_t kEffectAreaAuraEnemy = 129;
    constexpr std::uint32_t kEffectKnockBackDest = 144;

    constexpr std::uint32_t kAuraPeriodicDamage = 3;
    constexpr std::uint32_t kAuraModPossess = 2;
    constexpr std::uint32_t kAuraModConfuse = 5;
    constexpr std::uint32_t kAuraModCharm = 6;
    constexpr std::uint32_t kAuraModFear = 7;
    constexpr std::uint32_t kAuraModTaunt = 11;
    constexpr std::uint32_t kAuraModStun = 12;
    constexpr std::uint32_t kAuraModRoot = 26;
    constexpr std::uint32_t kAuraModDecreaseSpeed = 33;
    constexpr std::uint32_t kAuraPeriodicLeech = 53;
    constexpr std::uint32_t kAuraTransform = 56;

    constexpr std::uint32_t kTargetCaster = 1;
    constexpr std::uint32_t kTargetUnitEnemy = 6;
    constexpr std::uint32_t kTargetSrcAreaEnemy = 15;
    constexpr std::uint32_t kTargetDestAreaEnemy = 16;
    constexpr std::uint32_t kTargetSrcCaster = 22;
    constexpr std::uint32_t kTargetConeEnemy24 = 24;
    constexpr std::uint32_t kTargetUnitAny = 25;
    constexpr std::uint32_t kTargetDestTargetEnemy = 53;
    constexpr std::uint32_t kTargetDestDest = 87;
    constexpr std::uint32_t kTargetConeEnemy104 = 104;

    // Mechanics of crowd control a reworked boss's immunity set closes (Fengus keeps fear, charm, sleep, polymorph and
    // disarm closed; ruling 76): MECHANIC_CHARM 1, DISORIENTED 2, FEAR 5, SLEEP 10, KNOCKOUT 14 (incapacitate:
    // Gouge, Repentance), POLYMORPH 17, BANISH 18, SHACKLE 20, TURN 23, HORROR 24, SAPPED 30.
    inline bool CrowdMechanic(std::uint32_t mechanic)
    {
        switch (mechanic)
        {
            case 1: case 2: case 5: case 10: case 14: case 17: case 18: case 20: case 23: case 24: case 30:
                return true;
            default:
                return false;
        }
    }

    enum class Reach : std::uint8_t
    {
        None,       // nothing the picker can aim (a self-only effect, a persistent area, a totem)
        Unit,       // at the unit
        SelfArea,   // round the caster (Frost Nova, Thunderstorm): the unit within radiusYd of it
        Cone,       // in front of the caster (Cone of Cold, Shockwave, Typhoon): the caster faces the unit first
        Ground      // an area at a point (Shadowfury): cast at the unit's spot, within the spell's range
    };

    struct EffectFacts
    {
        std::uint32_t effect = 0;
        std::uint32_t aura = 0;         // ApplyAuraName
        std::uint32_t targetA = 0;
        std::uint32_t targetB = 0;
        std::uint32_t mechanic = 0;     // the effect's own mechanic
        float radiusYd = 0.f;
    };

    struct SpellFacts
    {
        std::array<EffectFacts, 3> effects{};
        std::uint32_t mechanic = 0;     // the spell's mechanic
        bool passive = false;
        bool positive = false;
        bool channeled = false;
    };

    struct Classified
    {
        std::uint8_t kinds = 0;         // ControlBit bits
        Reach reach = Reach::None;
        float radiusYd = 0.f;           // SelfArea, Cone, Ground
        bool damage = false;            // it also deals damage (Frost Shock, Concussion Blow): a slow that is a nuke
        bool crowd = false;             // crowd control: never a control kind
    };

    inline Reach ReachOf(EffectFacts const& e)
    {
        if (e.targetA == kTargetUnitEnemy || e.targetA == kTargetUnitAny)
            return Reach::Unit;
        if (e.targetA == kTargetConeEnemy24 || e.targetA == kTargetConeEnemy104)
            return Reach::Cone;
        if (e.targetA == kTargetSrcAreaEnemy || (e.targetA == kTargetSrcCaster && e.targetB == kTargetSrcAreaEnemy))
            return Reach::SelfArea;
        if (e.targetB == kTargetDestAreaEnemy && (e.targetA == kTargetDestTargetEnemy || e.targetA == kTargetDestDest))
            return Reach::Ground;
        return Reach::None;
    }

    // The kind one effect spends (0: none).
    inline std::uint8_t KindOfEffect(EffectFacts const& e)
    {
        if (e.effect == kEffectKnockBack || e.effect == kEffectKnockBackDest)
            return ControlBit(ControlKind::Knockback);
        if (e.effect == kEffectAttackMe)
            return ControlBit(ControlKind::Taunt);
        if (e.effect != kEffectApplyAura && e.effect != kEffectAreaAuraEnemy)
            return 0;
        switch (e.aura)
        {
            case kAuraModDecreaseSpeed: return ControlBit(ControlKind::Slow);
            case kAuraModRoot: return ControlBit(ControlKind::Root);
            case kAuraModStun: return ControlBit(ControlKind::Stun);
            case kAuraModTaunt: return ControlBit(ControlKind::Taunt);
            default: return 0;
        }
    }

    inline bool DamageEffect(EffectFacts const& e)
    {
        switch (e.effect)
        {
            case kEffectSchoolDamage:
            case kEffectHealthLeech:
            case kEffectWeaponDamageNoSchool:
            case kEffectWeaponPercentDamage:
            case kEffectWeaponDamage:
            case kEffectNormalizedWeaponDamage:
                return true;
            case kEffectApplyAura:
                return e.aura == kAuraPeriodicDamage || e.aura == kAuraPeriodicLeech;
            default:
                return false;
        }
    }

    // What the spell spends as a control, and how the picker aims it. A passive, positive or channeled spell is none (a
    // channel would root the caster for its length: Mind Flay, Hurricane); so is crowd control (any effect that
    // confuses, fears, charms, possesses or transforms, or a crowd mechanic on the spell or a kind effect). Only
    // effects that reach an enemy (ReachOf) count; the reach is the first kind effect's, a Unit reach preferred.
    inline Classified Classify(SpellFacts const& s)
    {
        Classified out;
        if (s.passive || s.positive || s.channeled)
            return out;
        if (CrowdMechanic(s.mechanic))
        {
            out.crowd = true;
            return out;
        }
        for (EffectFacts const& e : s.effects)
        {
            bool const applies = e.effect == kEffectApplyAura || e.effect == kEffectAreaAuraEnemy;
            if (applies && (e.aura == kAuraModConfuse || e.aura == kAuraModFear || e.aura == kAuraModCharm
                || e.aura == kAuraModPossess || e.aura == kAuraTransform))
            {
                out = Classified();
                out.crowd = true;
                return out;
            }
            if (e.targetA == kTargetCaster)
                continue;
            out.damage = out.damage || DamageEffect(e);
            std::uint8_t const kind = KindOfEffect(e);
            Reach const reach = ReachOf(e);
            if (!kind || reach == Reach::None)
                continue;
            if (CrowdMechanic(e.mechanic))
            {
                out = Classified();
                out.crowd = true;
                return out;
            }
            out.kinds = static_cast<std::uint8_t>(out.kinds | kind);
            if (out.reach == Reach::None || (reach == Reach::Unit && out.reach != Reach::Unit))
            {
                out.reach = reach;
                out.radiusYd = e.radiusYd;
            }
        }
        if (!out.kinds)
            out.reach = Reach::None;
        return out;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // The class tables (preference within a kind; first-rank ids: the glue maps a known rank to its first)
    // ----------------------------------------------------------------------------------------------------------------

    enum class Caster : std::uint8_t
    {
        Bot,    // PlayerbotAI::CastSpell
        Pet     // the bot's pet casts it (the core's pet cast path, as `boss kick` casts Spell Lock)
    };

    struct ControlSpell
    {
        std::uint32_t id = 0;       // first rank
        char const* name = "";
        ControlKind kind = ControlKind::Slow;
        Caster caster = Caster::Bot;
    };

    // Every class's controls, by kind: stock 3.3.5 first-rank ids and the rework's own (core apps/dbc-tools/source/
    // classes, read 2026-12-07). Taunts are the taunt swap's verified single-target rows (MechanicTauntSwap.h). Within
    // a kind a bot uses the first listed spell it can cast now, then any unlisted control it knows (shorter cooldown
    // first). Not listed on purpose: Death Grip (a pull toward the caster), Charge and Intercept (they move the
    // caster), Intimidation (the pet's next hit stuns: no aura of the hunter's), Earthbind and Capacitor (totems), Ice
    // and Frost traps (objects), the channels (Mind Flay, Hurricane), crowd control (Gouge, Repentance, Hibernate).
    //   Warrior  stun Concussion Blow 12809, Shockwave 46968 (cone); slow Hamstring 1715, Piercing Howl 12323 (area);
    //            taunt Taunt 355, Mocking Blow 694
    //   Paladin  stun Hammer of Justice 853; slow Avenger's Shield 31935 (daze); taunt Hand of Reckoning 62124
    //   Druid    stun Bash 5211, Maim 22570 (combo points); root Mass Entanglement 200334 (rework), Entangling Roots
    //            339 (1.5 s cast); knockback Typhoon 50516 (cone, and a daze); taunt Growl 6795
    //   Rogue    stun Kidney Shot 408 (combo points); slow Deadly Throw 26679
    //   Hunter   slow Concussive Shot 5116, Wing Clip 2974; taunt Distracting Shot 20736; pet: stun Sonic Blast 50519,
    //            Ravage 50518; root Pin 50245, Web 4167, Venom Web Spray 54706; slow Tendon Rip 50271; knockback Tail
    //            Sweep 201985 (rework)
    //   Mage     root Frost Nova 122 (round the mage); slow Cone of Cold 120 (cone), Slow 31589; knockback Blast Wave
    //            11113 (round the mage, and a daze); stun Deep Freeze 44572 (a frozen target)
    //   Shaman   slow Frost Shock 8056; knockback Thunderstorm 51490 (round the shaman)
    //   Priest   none outside crowd control and Mind Flay (a channel) in the stock kit
    //   Warlock  stun Shadowfury 30283 (ground); slow Curse of Exhaustion 18223; taunt Demonic Taunt 200839 (rework);
    //            pet: taunt Torment 3716 (Voidwalker)
    //   DK       slow Chains of Ice 45524; taunt Dark Command 56222; pet: stun Gnaw 47481 (ghoul)
    inline constexpr std::array<ControlSpell, 42> kTable = { {
        { 12809, "Concussion Blow", ControlKind::Stun, Caster::Bot },
        { 46968, "Shockwave", ControlKind::Stun, Caster::Bot },
        { 853, "Hammer of Justice", ControlKind::Stun, Caster::Bot },
        { 5211, "Bash", ControlKind::Stun, Caster::Bot },
        { 22570, "Maim", ControlKind::Stun, Caster::Bot },
        { 408, "Kidney Shot", ControlKind::Stun, Caster::Bot },
        { 30283, "Shadowfury", ControlKind::Stun, Caster::Bot },
        { 44572, "Deep Freeze", ControlKind::Stun, Caster::Bot },
        { 50519, "Sonic Blast", ControlKind::Stun, Caster::Pet },
        { 50518, "Ravage", ControlKind::Stun, Caster::Pet },
        { 47481, "Gnaw", ControlKind::Stun, Caster::Pet },
        { 122, "Frost Nova", ControlKind::Root, Caster::Bot },
        { 200334, "Mass Entanglement", ControlKind::Root, Caster::Bot },
        { 339, "Entangling Roots", ControlKind::Root, Caster::Bot },
        { 50245, "Pin", ControlKind::Root, Caster::Pet },
        { 4167, "Web", ControlKind::Root, Caster::Pet },
        { 54706, "Venom Web Spray", ControlKind::Root, Caster::Pet },
        { 51490, "Thunderstorm", ControlKind::Knockback, Caster::Bot },
        { 50516, "Typhoon", ControlKind::Knockback, Caster::Bot },
        { 11113, "Blast Wave", ControlKind::Knockback, Caster::Bot },
        { 201985, "Tail Sweep", ControlKind::Knockback, Caster::Pet },
        { 1715, "Hamstring", ControlKind::Slow, Caster::Bot },
        { 12323, "Piercing Howl", ControlKind::Slow, Caster::Bot },
        { 31935, "Avenger's Shield", ControlKind::Slow, Caster::Bot },
        { 26679, "Deadly Throw", ControlKind::Slow, Caster::Bot },
        { 5116, "Concussive Shot", ControlKind::Slow, Caster::Bot },
        { 2974, "Wing Clip", ControlKind::Slow, Caster::Bot },
        { 120, "Cone of Cold", ControlKind::Slow, Caster::Bot },
        { 31589, "Slow", ControlKind::Slow, Caster::Bot },
        { 8056, "Frost Shock", ControlKind::Slow, Caster::Bot },
        { 18223, "Curse of Exhaustion", ControlKind::Slow, Caster::Bot },
        { 45524, "Chains of Ice", ControlKind::Slow, Caster::Bot },
        { 50271, "Tendon Rip", ControlKind::Slow, Caster::Pet },
        { 355, "Taunt", ControlKind::Taunt, Caster::Bot },
        { 62124, "Hand of Reckoning", ControlKind::Taunt, Caster::Bot },
        { 6795, "Growl", ControlKind::Taunt, Caster::Bot },
        { 56222, "Dark Command", ControlKind::Taunt, Caster::Bot },
        { 203722, "Insult", ControlKind::Taunt, Caster::Bot },
        { 200839, "Demonic Taunt", ControlKind::Taunt, Caster::Bot },
        { 20736, "Distracting Shot", ControlKind::Taunt, Caster::Bot },
        { 694, "Mocking Blow", ControlKind::Taunt, Caster::Bot },
        { 3716, "Torment", ControlKind::Taunt, Caster::Pet },
    } };

    // Never cast by the picker, whatever they classify as (first-rank ids): Death Grip 49576 (pulls the unit to the
    // caster), Gouge 1776, Repentance 20066, Blind 2094, Sap 6770, Shackle Undead 9484, Banish 710, Hibernate 2637,
    // Cyclone 33786, Polymorph 118 (crowd control the boss's set closes, in case the rework moved a mechanic), and
    // Hurricane 16914 (a channel).
    inline constexpr std::array<std::uint32_t, 11> kNever = { {
        49576, 1776, 20066, 2094, 6770, 9484, 710, 2637, 33786, 118, 16914,
    } };

    inline bool Never(std::uint32_t firstRankId)
    {
        return std::find(kNever.begin(), kNever.end(), firstRankId) != kNever.end();
    }

    constexpr std::size_t kUnlisted = 1000;     // an unlisted control's table rank

    // The table rank of a first-rank id (kUnlisted: not listed).
    inline std::size_t TableRank(std::uint32_t firstRankId)
    {
        for (std::size_t i = 0; i < kTable.size(); ++i)
            if (kTable[i].id == firstRankId)
                return i;
        return kUnlisted;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // One bot's choice of a control for one unit
    // ----------------------------------------------------------------------------------------------------------------

    // A control spell is no use on a unit that is under one already: a stunned, rooted or knocked back unit takes no
    // control (they overlap), a slowed one takes no second slow, a taunted one no second taunt. `active`: the kinds the
    // unit is under now (ControlBit bits).
    inline bool Busy(std::uint8_t active, ControlKind k)
    {
        std::uint8_t const hard = ControlBit(ControlKind::Stun) | ControlBit(ControlKind::Root)
            | ControlBit(ControlKind::Knockback);
        if (active & hard)
            return true;
        return (active & ControlBit(k)) != 0;
    }

    // A knockback from `caster` pushes `unit` along caster -> unit; it helps the protected player at `protect` only
    // when that direction points away from them (the caster stands on the protected player's side of the unit). The
    // cosine of the angle between the push and unit - protect must be at least kPushAwayCos. A unit on the protected
    // player's spot (no direction) is pushed away whichever way it goes.
    constexpr float kPushAwayCos = 0.25f;

    inline bool PushesAway(float cx, float cy, float ux, float uy, float px, float py)
    {
        float const dx = ux - cx;
        float const dy = uy - cy;
        float const ax = ux - px;
        float const ay = uy - py;
        float const lp = std::sqrt(dx * dx + dy * dy);
        float const la = std::sqrt(ax * ax + ay * ay);
        if (la < 0.01f)
            return true;
        if (lp < 0.01f)
            return false;
        return (dx * ax + dy * ay) / (lp * la) >= kPushAwayCos;
    }

    // One control a bot could cast on the unit, as the runtime sees it now.
    struct Option
    {
        std::uint32_t spellId = 0;
        std::uint8_t kinds = 0;     // every kind it spends (Classify)
        bool pet = false;
        std::size_t tableRank = kUnlisted;
        Ms readyAt{ 0 };            // its cooldown, the GCD, power, lost control
        Ms cooldown{ 0 };           // its recovery once used (the cheaper one first)
        Ms castMs{ 0 };             // its cast time (0: instant)
        bool usable = true;         // form, gear, range, line of sight, the unit's immunity, the knockback rule
    };

    // The rank of a choice among options and among bots: higher worth first, then fewer other valued kinds spent
    // (waste), then the entry's kind order, then the table, then the cheaper cooldown.
    struct Rank
    {
        std::uint8_t worth = 0;
        std::uint8_t waste = 0;
        std::uint8_t kindRank = 0;
        std::size_t tableRank = kUnlisted;
        Ms cooldown{ 0 };
        ControlKind kind = ControlKind::Slow;

        bool Better(Rank const& o) const
        {
            if (worth != o.worth)
                return worth > o.worth;
            if (waste != o.waste)
                return waste < o.waste;
            if (kindRank != o.kindRank)
                return kindRank < o.kindRank;
            if (tableRank != o.tableRank)
                return tableRank < o.tableRank;
            return cooldown < o.cooldown;
        }
    };

    inline std::uint8_t KindRank(ControlEntry const& e, ControlKind k)
    {
        for (std::size_t i = 0; i < e.order.size(); ++i)
            if (e.order[i] == k)
                return static_cast<std::uint8_t>(i);
        return static_cast<std::uint8_t>(kControlKinds);
    }

    // How an option ranks for the entry: its main kind is the valued one it spends that ranks best (worth, then the
    // entry's order); nullopt when it spends no valued kind, or its main kind is busy on the unit.
    inline std::optional<Rank> RankOf(Option const& o, ControlEntry const& e, std::uint8_t active)
    {
        std::optional<Rank> best;
        for (std::size_t k = 0; k < kControlKinds; ++k)
        {
            ControlKind const kind = static_cast<ControlKind>(k);
            if (!(o.kinds & ControlBit(kind)) || e.worth[k] == kControlSpent || Busy(active, kind))
                continue;
            Rank r;
            r.worth = e.worth[k];
            r.kindRank = KindRank(e, kind);
            r.tableRank = o.tableRank;
            r.cooldown = o.cooldown;
            r.kind = kind;
            if (!best || r.worth > best->worth || (r.worth == best->worth && r.kindRank < best->kindRank))
                best = r;
        }
        if (!best)
            return std::nullopt;
        for (std::size_t k = 0; k < kControlKinds; ++k)
            if ((o.kinds & (1u << k)) && e.worth[k] > kControlSpent && static_cast<ControlKind>(k) != best->kind)
                ++best->waste;
        return best;
    }

    // The bot's control for the unit now: the best usable option ready now whose cast time fits `maxCastMs` (0 while
    // the brain walks or holds a spot: instants only). nullopt: none.
    inline std::optional<std::size_t> Choose(std::vector<Option> const& options, ControlEntry const& e,
        std::uint8_t active, Ms now, Ms maxCastMs, Rank* rankOut = nullptr)
    {
        std::optional<std::size_t> pick;
        Rank pickRank;
        for (std::size_t i = 0; i < options.size(); ++i)
        {
            Option const& o = options[i];
            if (!o.usable || o.readyAt > now || o.castMs > maxCastMs)
                continue;
            std::optional<Rank> const r = RankOf(o, e, active);
            if (!r)
                continue;
            if (!pick || r->Better(pickRank))
            {
                pick = i;
                pickRank = *r;
            }
        }
        if (pick && rankOut)
            *rankOut = pickRank;
        return pick;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Who casts on which unit
    // ----------------------------------------------------------------------------------------------------------------

    struct Bid
    {
        Key bot = 0;
        Rank rank;
    };

    // One unit an entry asks for now, its bids (the best choice of every bot that could cast now), in the order the
    // units go (the nearest to a protected player first).
    struct UnitAsk
    {
        Key unit = 0;
        std::size_t entry = 0;      // into Descriptor::controls
        float danger = 0.f;         // yd to the nearest protected player (0: none named)
        Ms dueFor{ 0 };             // how long this bot has seen it due with no claim
        std::vector<Bid> bids;
    };

    // The units in the order they go: the nearest to a protected player first, then the lower guid.
    inline void OrderAsks(std::vector<UnitAsk>& asks)
    {
        std::stable_sort(asks.begin(), asks.end(), [](UnitAsk const& a, UnitAsk const& b)
        {
            if (a.danger != b.danger)
                return a.danger < b.danger;
            return a.unit < b.unit;
        });
    }

    inline bool BidBetter(Bid const& a, Bid const& b)
    {
        if (a.rank.Better(b.rank))
            return true;
        if (b.rank.Better(a.rank))
            return false;
        return a.bot < b.bot;
    }

    // Each bot runs this on the same facts and gets the same answer. Units go in order; each takes the best bid of a
    // bot not used yet (a bot casts on one unit per plan); the self bot casts when it is that bid, or when the unit has
    // been due `deferAfter` with no claim and the self bot has a bid there (the picked bot could not act: it was
    // casting, it lost control; the claim book keeps the cast to one). Returns the index into `asks` the self bot
    // takes, nullopt: none.
    inline std::optional<std::size_t> Assign(std::vector<UnitAsk> const& asks, Key self, Ms deferAfter)
    {
        std::vector<Key> used;
        for (std::size_t u = 0; u < asks.size(); ++u)
        {
            UnitAsk const& ask = asks[u];
            Bid const* best = nullptr;
            bool selfBids = false;
            for (Bid const& b : ask.bids)
            {
                if (std::find(used.begin(), used.end(), b.bot) != used.end())
                    continue;
                if (b.bot == self)
                    selfBids = true;
                if (!best || BidBetter(b, *best))
                    best = &b;
            }
            if (!best)
                continue;
            if (best->bot == self || (selfBids && ask.dueFor >= deferAfter))
                return u;
            used.push_back(best->bot);
        }
        return std::nullopt;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Per-bot state (MechanicBotState::control)
    // ----------------------------------------------------------------------------------------------------------------

    // The claim one control takes on its unit (Registry::ClaimCast with this spell id and start 0): no real spell id
    // is this high, so it never meets a kick's claim.
    constexpr std::uint32_t kClaimSpell = 0xFFFFFFC1u;
    // A picked bot that has not cast after this long gives way to any bot with a bid (Assign).
    constexpr Ms kDeferAfter{ 600 };
    // A spell the bot's cast refused (out of sight, a failed check) is not offered again for this long.
    constexpr Ms kRefusedFor{ 1000 };
    // Cast times the picker allows while the bot is not walking or holding a spot for a mechanic (Entangling Roots).
    constexpr Ms kMaxCastMs{ 1500 };
    // Units of one entry the plan looks at (the nearest to a protected player first): bounds the cost on a squad.
    constexpr std::size_t kMaxUnits = 6;

    struct Due
    {
        Key unit = 0;
        Ms since{ 0 };
    };

    struct Refused
    {
        std::uint32_t spellId = 0;
        Ms until{ 0 };
    };

    struct State
    {
        Ms planAt{ -1 };                // the tick the plan below is for (-1: never)
        bool active = false;            // a descriptor with a control entry applies to the bot
        // The control this bot casts now (unit 0: none).
        Key unit = 0;
        std::size_t entry = 0;
        std::uint32_t spellId = 0;
        bool pet = false;
        ControlKind kind = ControlKind::Slow;
        Ms gap{ 0 };
        std::vector<Due> due;           // units seen due with no claim, and since when (the deferral)
        std::vector<Refused> refused;
        // Counters (`.mech bots`).
        std::uint32_t cast = 0;         // controls cast by `boss control`
        std::uint32_t refusedCasts = 0; // ...that the cast refused
        std::uint32_t held = 0;         // stock casts the Controls hold dropped (once per spell and second)
        std::uint32_t heldSpell = 0;    // ...the last one counted, and when
        Ms heldAt{ -1 };
    };

    // Notes the units due now (`dueNow`, no claim on them) and returns how long each has been due; units no longer
    // due are dropped.
    inline std::vector<Ms> DueFor(std::vector<Due>& due, std::vector<Key> const& dueNow, Ms now)
    {
        std::vector<Due> kept;
        std::vector<Ms> out;
        for (Key u : dueNow)
        {
            auto it = std::find_if(due.begin(), due.end(), [u](Due const& d) { return d.unit == u; });
            Ms const since = it != due.end() ? it->since : now;
            kept.push_back({ u, since });
            out.push_back(now - since);
        }
        due = std::move(kept);
        return out;
    }

    inline bool IsRefused(std::vector<Refused>& refused, std::uint32_t spellId, Ms now)
    {
        refused.erase(std::remove_if(refused.begin(), refused.end(), [now](Refused const& r)
        {
            return r.until <= now;
        }), refused.end());
        return std::any_of(refused.begin(), refused.end(), [spellId](Refused const& r)
        {
            return r.spellId == spellId;
        });
    }
}

#endif
