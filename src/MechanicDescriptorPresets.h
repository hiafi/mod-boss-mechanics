/*
 * mod-boss-mechanics: named descriptor presets for the program entry `describe <name>` (STAGE-M5-HANDOFF §3.2,
 * §3.6): the training dummy's and the sim's stand-in for a boss script's Mechanic::Describe.
 *
 * No AzerothCore includes: tests/drill_plan_test.cpp and tests/descriptor_test.cpp read it with the host compiler.
 * Each preset builds a fresh Descriptor (a Custom condition cannot be a constant). WP-K's drill presets use the M5
 * stand-in ids of BossMechanicsIds.h and serve the descriptor drills (MechanicDescriptorDrills.h): interrupts,
 * dispels, purges, targets (with one `targets-*` preset per target row), ignore, and `descriptor` (every list at once,
 * the dummy's default loop and the sim slice). Programs never use Custom or InZone conditions: a preset cannot know a
 * runtime mechanic id, so the zone row plays InZone with HasAura (STAGE-M5-D-REPORT open item 3).
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_DESCRIPTOR_PRESETS_H
#define MOD_BOSS_MECHANICS_MECHANIC_DESCRIPTOR_PRESETS_H

#include "BossMechanicsIds.h"
#include "MechanicDescriptor.h"
#include <chrono>
#include <cstdint>
#include <string_view>
#include <vector>

namespace BossMechanics::Desc
{
    struct Preset
    {
        char const* name = "";
        char const* summary = "";       // one line for `.mech` replies
        Descriptor (*build)() = nullptr;
    };

    // ---- WP-K drill presets (STAGE-M5-HANDOFF §3.6) ----
    namespace DrillPresets
    {
        using std::chrono::milliseconds;
        namespace I = BossMechanics::Ids;

        // Interrupts: low (casters, 1) < mid (2) < high (3), the do-not-kick cast (0) never; the owner's casts are
        // listed for any caster (casterEntry 0: the dummy live, SimTarget in the sim). Cadences match the drills'
        // `every`; the runner's NoteNextCast overrides them.
        inline void AddInterrupts(Descriptor& d)
        {
            d.interrupts.emplace_back(I::NPC_DRILL_CASTER, I::SPELL_DRILL_CAST_LOW, 1, milliseconds(3000));
            d.interrupts.emplace_back(0, I::SPELL_DRILL_CAST_MID, 2, milliseconds(12000));
            d.interrupts.emplace_back(0, I::SPELL_DRILL_CAST_HIGH, 3, milliseconds(12000));
            d.interrupts.emplace_back(0, I::SPELL_DRILL_CAST_NO_KICK, 0);
        }

        // Dispels: the stun urgent, the deadline debuff urgent with 4 s left (of 8), the four types normal.
        inline void AddDispels(Descriptor& d)
        {
            d.dispels.emplace_back(I::SPELL_DRILL_STUN, 3, true);
            d.dispels.emplace_back(I::SPELL_DRILL_DEADLINE, 2, false, milliseconds(4000));
            for (std::uint32_t aura : { I::SPELL_DRILL_DEBUFF_MAGIC, I::SPELL_DRILL_DEBUFF_CURSE,
                I::SPELL_DRILL_DEBUFF_POISON, I::SPELL_DRILL_DEBUFF_DISEASE })
                d.dispels.emplace_back(aura, 1);
        }

        // Purges: the Magic buff before the Enrage, on the Drill Adds.
        inline void AddPurges(Descriptor& d)
        {
            d.purges.emplace_back(I::NPC_DRILL_ADD, I::SPELL_DRILL_PURGEABLE, 2);
            d.purges.emplace_back(I::NPC_DRILL_ADD, I::SPELL_DRILL_ENRAGE, 1);
        }

        inline Descriptor Interrupts()
        {
            Descriptor d;
            AddInterrupts(d);
            return d;
        }

        inline Descriptor Dispels()
        {
            Descriptor d;
            AddDispels(d);
            return d;
        }

        // The buffed adds rank below the dummy, so they live through the drill and keep being rebuffed.
        inline Descriptor Purges()
        {
            Descriptor d;
            AddPurges(d);
            d.targets.emplace_back(I::NPC_DRILL_ADD, -1);
            return d;
        }

        // Fixed order, adds over the boss, come and go: the caster (2), the adds (1), then the dummy (0).
        inline Descriptor Targets()
        {
            Descriptor d;
            d.targets.emplace_back(I::NPC_DRILL_CASTER, 2);
            d.targets.emplace_back(I::NPC_DRILL_ADD, 1);
            return d;
        }

        // Aura-keyed: an add with Aiming (2) before the others (1).
        inline Descriptor TargetsAim()
        {
            Descriptor d;
            d.targets.emplace_back(I::NPC_DRILL_ADD, 2, Who::Dps, Condition::HasAura(I::SPELL_DRILL_AIMING));
            d.targets.emplace_back(I::NPC_DRILL_ADD, 1);
            return d;
        }

        // Zone-conditional: an add "in the zone" (Marked (drill) on it, the InZone stand-in) is a target; outside
        // it is on the ignore list (the Unforgiven's phantoms outside the firelight).
        inline Descriptor TargetsZone()
        {
            Descriptor d;
            d.targets.emplace_back(I::NPC_DRILL_ADD, 1, Who::Dps, Condition::HasAura(I::SPELL_MARKED_DRILL));
            d.ignores.emplace_back(I::NPC_DRILL_ADD, Condition::LacksAura(I::SPELL_MARKED_DRILL));
            return d;
        }

        // Phase: the caster below the dummy, above it in phase 2 (`describe targets-phase phase=<n>`).
        inline Descriptor TargetsPhase()
        {
            Descriptor d;
            d.targets.emplace_back(I::NPC_DRILL_CASTER, -1);
            d.targets.emplace_back(I::NPC_DRILL_CASTER, 1, Who::Dps, Condition::Phase(2));
            d.phase = 1;
            return d;
        }

        // GUID follow: `describe targets-follow follow=<entry>` turns the first entry of that creature into its
        // first live add's guid (priority 1); the other adds of the entry rank below the dummy.
        inline Descriptor TargetsFollow()
        {
            Descriptor d;
            d.targets.emplace_back(I::NPC_DRILL_ADD, 1);
            d.targets.emplace_back(I::NPC_DRILL_ADD, -1);
            return d;
        }

        // Kill together within 10%: the caster and the add, each the other's partner.
        inline Descriptor TargetsTogether()
        {
            Descriptor d;
            d.targets.push_back(TargetEntry(I::NPC_DRILL_CASTER, 1).KillTogether(I::NPC_DRILL_ADD, 10.f));
            d.targets.push_back(TargetEntry(I::NPC_DRILL_ADD, 1).KillTogether(I::NPC_DRILL_CASTER, 10.f));
            return d;
        }

        // Role split on a shared pool: ranged on the caster, melee on the add.
        inline Descriptor TargetsSplit()
        {
            Descriptor d;
            d.targets.emplace_back(I::NPC_DRILL_CASTER, 1, Who::Ranged);
            d.targets.emplace_back(I::NPC_DRILL_ADD, 1, Who::Melee);
            return d;
        }

        // Break-out: prisons first, ordered by the held player's role (tank, healer, others).
        inline Descriptor TargetsBreakOut()
        {
            Descriptor d;
            d.targets.push_back(TargetEntry(I::NPC_DRILL_PRISON, 2).BreakOut());
            return d;
        }

        inline Descriptor Ignore()
        {
            Descriptor d;
            d.ignores.emplace_back(I::NPC_DRILL_COPY);
            return d;
        }

        // Blackrock Spire WP-TS, the two-tank drill: the dummy (the owner) stacks Taunt Swap (drill) 205024 on its
        // victim with each `cast`; at 3 the other tank taunts it. Stacks count from the dummy (the cast's caster). The
        // assist tank picks up the Drill Add (Who::AssistTank), as the second tank picks up Gizrul.
        inline Descriptor TauntSwapDrill()
        {
            Descriptor d;
            d.tauntSwaps.emplace_back(0, I::SPELL_DRILL_TAUNT_SWAP, 3);
            d.targets.emplace_back(I::NPC_DRILL_ADD, 1, Who::AssistTank);
            return d;
        }

        // Blackrock Spire WP-PS, the `pass` drill: the hot potato on the drill auras. The holder is whoever carries
        // Marked (drill) 205009 (the drill's `debuff 205009` hands it to one member); the module moves it to the
        // catcher itself (no item in the drill) and puts Baited (drill) 205008 on the thrower for 8 s, the drill's
        // Scorched Hands: a Baited player does not catch. Catchers far from the dummy (at least 10 yd for a ready
        // spot) and off the drill's egg circles (`pass-eggs`, tag kPassEggTag) within 4 yd; the holder throws once
        // the dummy is within 8 yd of it, or after 5 s, never before 1.5 s. Two ready catchers.
        constexpr std::uint32_t kPassEggTag = 60;

        inline Descriptor PassDrill()
        {
            Descriptor d;
            d.passes.push_back(PassEntry::MovingAura(I::SPELL_MARKED_DRILL, 30.f, I::SPELL_BAITED_DRILL,
                milliseconds(8000))
                .CatchWhen(Condition::LacksAura(I::SPELL_BAITED_DRILL))
                .FarFrom(0).KeepFrom(10.f).FewestZones(kPassEggTag, 4.f)
                .When(PassTrigger::UnitNear(0, 8.f)).When(PassTrigger::HeldFor(milliseconds(5000)))
                .MinHold(milliseconds(1500)).Flight(milliseconds(500)).ReadyCatchers(2));
            return d;
        }

        // Blackrock Depths WP-DS (BD3), Spell Eater's shape: the Drill Adds rank above the dummy; while one carries the
        // purgeable Magic buff (the shell) no bot casts magic damage on it (physical spells and white swings go on),
        // and the buff is on the purge list (the shell's reward).
        inline Descriptor HoldMagic()
        {
            Descriptor d;
            d.targets.emplace_back(I::NPC_DRILL_ADD, 1);
            d.holds.push_back(HoldEntry::Damage(I::NPC_DRILL_ADD, I::SPELL_DRILL_PURGEABLE, kSchoolMaskMagic));
            d.purges.emplace_back(I::NPC_DRILL_ADD, I::SPELL_DRILL_PURGEABLE, 2);
            return d;
        }

        // WP-DS, Commanding Aura's shape: the casters' high cast is on the kick list, but no kick lands on a caster
        // with Aiming (the aura that holds interrupts); the other caster is kicked as usual.
        inline Descriptor HoldKicks()
        {
            Descriptor d;
            d.interrupts.emplace_back(I::NPC_DRILL_CASTER, I::SPELL_DRILL_CAST_HIGH, 3);
            d.holds.push_back(HoldEntry::Interrupts(I::NPC_DRILL_CASTER, I::SPELL_DRILL_AIMING));
            return d;
        }

        // WP-DS, Gerstahn's Doubt: Magic Affliction is cured on the member with the most Taunt Swap (drill) stacks
        // first (the stacking stand-in for Doubt).
        inline Descriptor DispelStacks()
        {
            Descriptor d;
            d.dispels.push_back(DispelEntry(I::SPELL_DRILL_DEBUFF_MAGIC, 1).MostStacksFirst(I::SPELL_DRILL_TAUNT_SWAP));
            return d;
        }

        // Gnomeregan BM-G, Static's shape (§7 #12 A): a bot carrying more than kMoveCostDrillAbove Marked (drill)
        // stacks (the stand-in for Static, 10 at most) makes no optional move and dodges by the shortest way out;
        // ranged bots and healers prefer 11 to 12 yd from the dummy (the Electrocutioner's band).
        inline constexpr std::uint32_t kMoveCostDrillAbove = 4;
        inline constexpr float kMoveCostDrillBandMinYd = 11.f;
        inline constexpr float kMoveCostDrillBandMaxYd = 12.f;

        inline Descriptor MoveCostDrill()
        {
            Descriptor d;
            d.moveCosts.emplace_back(I::SPELL_MARKED_DRILL, kMoveCostDrillAbove);
            d.rangeBands.emplace_back(kMoveCostDrillBandMinYd, kMoveCostDrillBandMaxYd);
            return d;
        }

        // Stormwind Stockade BM-S (F51; G1 row 8, the lanterns' stand-in): the copies (ignored, so nobody attacks
        // them) are friendly units the bot tank turns a remembered Frontal away from, weight 1 each.
        inline Descriptor FrontalProtectDrill()
        {
            Descriptor d;
            d.ignores.emplace_back(I::NPC_DRILL_COPY);
            d.frontalProtects.emplace_back(I::NPC_DRILL_COPY);
            return d;
        }

        // T1 world bosses §3.9 row 5 (AZ12 Brittle, KZ12 Voidbound): the tanks trade at one stack.
        inline Descriptor TauntSwapOneStack()
        {
            Descriptor d;
            d.tauntSwaps.emplace_back(0, I::SPELL_DRILL_TAUNT_SWAP, 1);
            return d;
        }

        // T1 world bosses §3.9 row 7 (KZ10, KZ11): shades (Drill Adds) first, the infernal (a Drill Caster) second,
        // for the damage dealers and the assist tank both (as live Kazzak lists NPC_KAZZAK_INFERNAL; R-1 SIM m-6).
        inline Descriptor WorldBossAdds()
        {
            Descriptor d;
            d.targets.emplace_back(I::NPC_DRILL_ADD, 3);
            d.targets.emplace_back(I::NPC_DRILL_CASTER, 2);
            d.targets.emplace_back(I::NPC_DRILL_CASTER, 2, Who::AssistTank);
            return d;
        }

        // Zul'Gurub G2 (§3.9 row 6, HK2): the Sons' stand-ins (Drill Adds) are the assist tank's and the DPS's.
        inline Descriptor ZulGurubKillSpot()
        {
            Descriptor d;
            d.targets.emplace_back(I::NPC_DRILL_ADD, 2);
            d.targets.emplace_back(I::NPC_DRILL_ADD, 2, Who::AssistTank);
            return d;
        }

        // Zul'Gurub G2 (§3.9 row 7, JD1, JD6): the Delusions' pass at raid size on the drill auras, as D9's live entry
        // (STAGE-D9) with the module's MoveAura throw: Marked (drill) is the Delusions, Taunt Swap (drill) on the tank
        // the Hex (Prefer and CatcherWhen: the hexed tank first), Baited (drill) the thrower's 8 s; the holder throws
        // after 12 s otherwise, never before 1.5 s. One ready catcher.
        inline Descriptor ZulGurubPass()
        {
            Descriptor d;
            d.passes.push_back(PassEntry::MovingAura(I::SPELL_MARKED_DRILL, 30.f, I::SPELL_BAITED_DRILL,
                milliseconds(8000))
                .CatchWhen(Condition::LacksAura(I::SPELL_BAITED_DRILL))
                .Prefer(Condition::HasAura(I::SPELL_DRILL_TAUNT_SWAP))
                .When(PassTrigger::CatcherWhen(Condition::HasAura(I::SPELL_DRILL_TAUNT_SWAP)))
                .When(PassTrigger::HeldFor(milliseconds(12000)))
                .MinHold(milliseconds(1500)).Flight(milliseconds(500)).ReadyCatchers(1));
            return d;
        }

        // Razorfen Kraul G1 (§3.9 row 5, Ramtusk's heroic banner; BM-R1 F38): Marked (drill) is the banner, thrown
        // when the owner casts the do-not-kick cast (the War Banner's stand-in), never before 3 s; the thrower takes
        // Taunt Swap (drill) for 60 s (a banner stack's stand-in) and the catcher is the member with the fewest
        // Taunt Swap stacks (RankByStacks), away from the owner. One ready catcher.
        inline Descriptor RazorfenKraulBanner()
        {
            Descriptor d;
            d.passes.push_back(PassEntry::MovingAura(I::SPELL_MARKED_DRILL, 30.f, I::SPELL_DRILL_TAUNT_SWAP,
                milliseconds(60000))
                .RankByStacks(I::SPELL_DRILL_TAUNT_SWAP)
                .FarFrom(0)
                .When(PassTrigger::Casting(0, I::SPELL_DRILL_CAST_NO_KICK))
                .MinHold(milliseconds(3000)).Flight(milliseconds(500)).ReadyCatchers(1));
            return d;
        }

        // Blackfathom Deeps G1 (§3.9 row 7, Lorgus Jett's Static; F47, BM-B1's BotCondition): Marked (drill) is
        // Static. A bot at 2 or more, never the tank (Tank(0)), takes the totem (the Drill Add) first and holds every
        // attack on any unit without Aiming (the totem has it), Lorgus included; a bot below 2, and the tank at any
        // count, is bound by neither. The shield's purge is not drilled (the `purges` drill covers bot purging).
        inline Descriptor BlackfathomDeepsStatic()
        {
            Descriptor d;
            BotCondition const atTwo = BotCondition::Stacks(I::SPELL_MARKED_DRILL, 2).Tank(0);
            d.targets.push_back(TargetEntry(I::NPC_DRILL_ADD, 2).ForBotsAt(atTwo));
            d.holds.push_back(HoldEntry::Attacks(0, 0, Condition::LacksAura(I::SPELL_DRILL_AIMING)).ForBotsAt(atTwo));
            return d;
        }

        // Dire Maul G1-E (§3.9 row 3, Lethtendris LT1 / LT5): Pimgib held out of the kill order until a phase flips.
        // The Drill Add is ignored (no bot or pet damage on it) until phase 2 (her Gorged count reached, D3's script
        // Phase or BM-D1's OwnerStacksAtLeast), then the DPS take it first; phase 1 as built (`describe
        // dire-maul-pimgib phase=2` flips it).
        inline Descriptor DireMaulPimgib()
        {
            Descriptor d;
            d.ignores.emplace_back(I::NPC_DRILL_ADD, Condition::Not(Condition::Phase(2)));
            d.targets.emplace_back(I::NPC_DRILL_ADD, 2, Who::Dps, Condition::Phase(2));
            d.phase = 1;
            return d;
        }

        // Dire Maul G1-W (§3.9 row 6, Illyanna IR11 heroic Die Together; F42, rule 66): Ferra (the Drill Add) and
        // Illyanna (the Drill Caster). Phase 1 (above 35%) is the plain kill order, Ferra then Illyanna; phase 2 (one
        // of them below 35%: D6's script Phase; the drill flips it on a timer) makes them a kill-together group written
        // by one key (entry), leveled within kDieTogetherLevelPct and evened at kDieTogetherEvenPct (Thekal's BR-TK
        // numbers): the healthier one first, so both die inside the 15 s window. Phase 1 as built.
        inline constexpr float kDieTogetherLevelPct = 10.f;
        inline constexpr float kDieTogetherEvenPct = 2.f;

        inline Descriptor DireMaulDieTogether()
        {
            Descriptor d;
            d.targets.emplace_back(I::NPC_DRILL_ADD, 2, Who::Dps, Condition::Not(Condition::Phase(2)));
            d.targets.emplace_back(I::NPC_DRILL_CASTER, 1, Who::Dps, Condition::Not(Condition::Phase(2)));
            d.targets.push_back(TargetEntry(I::NPC_DRILL_ADD, 2, Who::Dps, Condition::Phase(2))
                .KillTogetherWith({ I::NPC_DRILL_CASTER }, {}, kDieTogetherLevelPct).Even(kDieTogetherEvenPct));
            d.targets.push_back(TargetEntry(I::NPC_DRILL_CASTER, 2, Who::Dps, Condition::Phase(2))
                .KillTogetherWith({ I::NPC_DRILL_ADD }, {}, kDieTogetherLevelPct).Even(kDieTogetherEvenPct));
            d.phase = 1;
            return d;
        }

        // Dire Maul G1-W (§3.9 row 7, Kalendris MK1, MK4, MK8 heroic; F44, F46): Magic Affliction is the Pain. Its
        // dispel is held while another player without it stands within 15 yd (NearPlayerLacking, the normal rule),
        // through phase 2 (Shadowform: never) and, in phase 3 (his 75%: the Magister and the Shade apart), until the
        // carrier stands within 10 yd of the Magister (the Drill Add; NearUnit by entry, so it reads the same on the
        // Descriptor Training Dummy and the dpssim SimTarget). Weapon users (melee and hunters) take the Magister
        // first, spell users keep the owner (the Shade) above it. Phase 1 as built.
        inline constexpr float kKalendrisLackingYd = 15.f;
        inline constexpr float kKalendrisMagisterYd = 10.f;
        inline constexpr std::uint32_t kKalendrisShadowPhase = 2;
        inline constexpr std::uint32_t kKalendrisSplitPhase = 3;

        inline Descriptor DireMaulKalendris()
        {
            Descriptor d;
            d.dispels.emplace_back(I::SPELL_DRILL_DEBUFF_MAGIC, 1, false, milliseconds(0), Condition::AllOf({
                Condition::Not(Condition::NearPlayerLacking(I::SPELL_DRILL_DEBUFF_MAGIC, kKalendrisLackingYd)),
                Condition::Not(Condition::Phase(kKalendrisShadowPhase)),
                Condition::AnyOf({ Condition::Not(Condition::Phase(kKalendrisSplitPhase)),
                    Condition::NearUnit(I::NPC_DRILL_ADD, kKalendrisMagisterYd) }) }));
            d.targets.emplace_back(I::NPC_DRILL_ADD, 2, Who::Weapon);
            d.targets.emplace_back(I::NPC_DRILL_ADD, -1, Who::Spell);
            d.phase = 1;
            return d;
        }

        // Dire Maul G1-N (§3.9 row 14, Kromcrush CK1, CK2, CK7 heroic; F76): his squads (Drill Adds) before him (a
        // Drill Caster stands in: the drill's owner has no entry to name). Phase 1 the plain order, squads first;
        // phase 2 (his 12%: D14's script Phase; the drill flips it on a timer) holds him while a squad member stands
        // within kKromcrushHoldYd of him (NearUnit by entry on the candidate), so the DPS finish the squads first and
        // he dies last. Phase 1 as built.
        inline constexpr float kKromcrushHoldYd = 60.f;
        inline constexpr std::uint32_t kKromcrushHoldPhase = 2;

        inline Descriptor DireMaulKromcrush()
        {
            Descriptor d;
            d.targets.emplace_back(I::NPC_DRILL_ADD, 2, Who::Dps);
            d.targets.emplace_back(I::NPC_DRILL_CASTER, 1, Who::Dps);
            d.ignores.push_back(IgnoreEntry(I::NPC_DRILL_CASTER, Condition::AllOf({
                Condition::Phase(kKromcrushHoldPhase), Condition::NearUnit(I::NPC_DRILL_ADD, kKromcrushHoldYd) }))
                .For(Who::Dps));
            d.phase = 1;
            return d;
        }

        // Every list at once (the `descriptor` drill): kicks, dispels, purges; prisons (3) before the aiming add
        // (2) before the casters (1) before the dummy; the purge adds below the dummy; the copies ignored.
        inline Descriptor All()
        {
            Descriptor d;
            AddInterrupts(d);
            AddDispels(d);
            AddPurges(d);
            d.targets.push_back(TargetEntry(I::NPC_DRILL_PRISON, 3).BreakOut());
            d.targets.emplace_back(I::NPC_DRILL_ADD, 2, Who::Dps, Condition::HasAura(I::SPELL_DRILL_AIMING));
            d.targets.emplace_back(I::NPC_DRILL_CASTER, 1);
            d.targets.emplace_back(I::NPC_DRILL_ADD, -1);
            d.ignores.emplace_back(I::NPC_DRILL_COPY);
            return d;
        }
    }

    inline std::vector<Preset> const& Presets()
    {
        static std::vector<Preset> const presets = {
            { "none", "an empty descriptor (clears the lists; phase 0)", [] { return Descriptor{}; } },
            { "interrupts", "kick high > mid > low (casters), never the do-not-kick cast", &DrillPresets::Interrupts },
            { "dispels", "urgent stun, deadline debuff (4 s left), then Magic, Curse, Poison, Disease",
                &DrillPresets::Dispels },
            { "purges", "purge the adds' Magic buff, then their Enrage; the adds rank below the dummy",
                &DrillPresets::Purges },
            { "targets", "caster, then adds, then the dummy", &DrillPresets::Targets },
            { "targets-aim", "the aiming add, then the other adds", &DrillPresets::TargetsAim },
            { "targets-zone", "adds with Marked (the zone stand-in) first, adds without it ignored",
                &DrillPresets::TargetsZone },
            { "targets-phase", "the caster below the dummy, first in phase 2 (phase 1 as built)",
                &DrillPresets::TargetsPhase },
            { "targets-follow", "one add followed by guid (follow=), the other adds below the dummy",
                &DrillPresets::TargetsFollow },
            { "targets-together", "the caster and the add die together (within 10%)", &DrillPresets::TargetsTogether },
            { "targets-split", "ranged on the caster, melee on the add", &DrillPresets::TargetsSplit },
            { "targets-breakout", "prisons first, the tank's, then the healer's", &DrillPresets::TargetsBreakOut },
            { "ignore", "the copies are ignored", &DrillPresets::Ignore },
            { "taunt-swap", "the tanks trade the dummy at 3 Taunt Swap stacks; the assist tank picks up the add",
                &DrillPresets::TauntSwapDrill },
            { "taunt-swap-1", "the tanks trade the dummy at every Taunt Swap stack (Brittle, Voidbound)",
                &DrillPresets::TauntSwapOneStack },
            { "world-bosses-adds", "shades first, the infernal second (damage dealers and the assist tank)",
                &DrillPresets::WorldBossAdds },
            { "pass", "Marked is the hot potato: thrown on near the dummy or after 5 s, away from the dummy and the "
                "egg circles; the thrower is Baited for 8 s", &DrillPresets::PassDrill },
            { "hold-magic", "no magic damage on an add with the purgeable buff (the shell); purge it",
                &DrillPresets::HoldMagic },
            { "hold-kicks", "kick the casters' high cast, never on a caster with Aiming", &DrillPresets::HoldKicks },
            { "dispel-stacks", "Magic Affliction cured on the member with the most Taunt Swap stacks first",
                &DrillPresets::DispelStacks },
            { "move-cost", "Static's shape: above 4 Marked (drill) stacks no optional move, dodges by the shortest "
                "way out; ranged bots and healers prefer 11-12 yd from the owner", &DrillPresets::MoveCostDrill },
            { "frontal-protect", "the copies are ignored and spared by the tank's frontal facing (Stockade BM-S)",
                &DrillPresets::FrontalProtectDrill },
            // Zul'Gurub G1 (§3.9 row 8): empty on purpose; `describe zul-gurub-together together=<entry>` adds the
            // group's targets and holds (Mechanic::AddKillTogether needs the live adds' guids, MechanicDrillPlan.h).
            { "zul-gurub-together", "the kill-together group of `together=` only (three-way, leveled, a floor)",
                [] { return Descriptor{}; } },
            { "zul-gurub-killspot", "the Sons' stand-ins (Drill Adds): the assist tank's, then killed (Zul'Gurub G2)",
                &DrillPresets::ZulGurubKillSpot },
            { "zul-gurub-pass", "Marked passed, the hexed tank (Taunt Swap) first, after 12 s otherwise (Zul'Gurub G2)",
                &DrillPresets::ZulGurubPass },
            { "razorfen-kraul-banner", "Marked thrown on the do-not-kick cast to the fewest Taunt Swap stacks, the "
                "thrower stacked (Razorfen Kraul G1, the banner)", &DrillPresets::RazorfenKraulBanner },
            { "blackfathom-deeps-static", "a bot at 2 Marked (never the tank) takes the aiming add and holds its "
                "attacks on the rest (Blackfathom Deeps G1, Lorgus's Static)", &DrillPresets::BlackfathomDeepsStatic },
            { "dire-maul-pimgib", "the add ignored until phase 2, then the DPS take it first (Dire Maul G1-E, "
                "Pimgib)", &DrillPresets::DireMaulPimgib },
            { "dire-maul-die-together", "Ferra (add) then Illyanna (caster); phase 2: killed together, evened "
                "(Dire Maul G1-W, Die Together)", &DrillPresets::DireMaulDieTogether },
            { "dire-maul-kalendris", "Pain (Magic Affliction) held near a player without it, in phase 2, and in phase "
                "3 away from the Magister (add); weapon users on the add, spell users on the owner (Dire Maul G1-W)",
                &DrillPresets::DireMaulKalendris },
            { "dire-maul-kromcrush", "the squads (adds) before Kromcrush (caster); phase 2 (12%): he is held while a "
                "squad member stands within 60 yd (Dire Maul G1-N)", &DrillPresets::DireMaulKromcrush },
            { "descriptor", "every list at once: kicks, dispels, purges, prisons > aiming add > casters, copies "
                "ignored", &DrillPresets::All },
        };
        return presets;
    }

    inline Preset const* FindPreset(std::string_view name)
    {
        for (Preset const& p : Presets())
            if (name == p.name)
                return &p;
        return nullptr;
    }
}

#endif
