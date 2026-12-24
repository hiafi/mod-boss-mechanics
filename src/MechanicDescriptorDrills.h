/*
 * mod-boss-mechanics: the M5 descriptor drills (STAGE-M5-HANDOFF §3.6, §1 acceptance item 2, WP-K).
 *
 * No AzerothCore includes: tests/drill_plan_test.cpp and tests/drill_test.cpp read it with the host compiler.
 *
 * An M4 drill (Drill::Def, MechanicDrill.h) is a list of `.mech test` lines. A descriptor drill is a program text
 * instead (the descriptor entries of MechanicDrillPlan.h: describe, add, cast, debuff, buff, swap, hold, wait), run
 * on the owner, so the same drill works on the Descriptor Training Dummy (300403) and on the dpssim SimTarget: nothing
 * in it depends on the dummy's AI. Drill::ParseProgram expands a drill's name in place:
 * - its entries start where the name stands, and it takes the time of its waits, then kProgramGapMs;
 * - everything it leaves running (a `cast every=` chain, an add or prison without ttl) ends with the drill, not with
 *   the loop (ProgramEntry::endMs), so drills in a row never overlap;
 * - `<name>:<n>` runs it n times in a row;
 * - a drill may name other drills (its sub-drills), at most kMaxProgramDrillDepth deep.
 *
 * The stand-in ids are BossMechanicsIds.h's M5 block (205010-205023, 300404-300407); the presets they describe are in
 * MechanicDescriptorPresets.h. The training dummy's gossip lists the drills marked `listed`.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_DESCRIPTOR_DRILLS_H
#define MOD_BOSS_MECHANICS_MECHANIC_DESCRIPTOR_DRILLS_H

#include <cstdint>
#include <string_view>
#include <vector>

namespace BossMechanics::Drill
{
    struct ProgramDef
    {
        char const* name = "";
        char const* summary = "";       // one line for the gossip and the command's reply
        char const* program = "";       // ParseProgram text; ends with a wait or a drill (nothing at its very end)
        bool listed = true;             // offered by the Descriptor Training Dummy's gossip (sub-drills are not)
    };

    constexpr std::uint32_t kMaxProgramDrillDepth = 3;    // descriptor-drills > targets > targets-order

    // The Descriptor Training Dummy's default program and the dpssim `descriptor` slice: every feature at once, 60 s.
    constexpr char const* kDescriptorProgram = "descriptor";
    // Every descriptor drill in turn (about 7 minutes a loop).
    constexpr char const* kDescriptorDrillsProgram = "descriptor-drills";

    inline std::vector<ProgramDef> const& ProgramDrills()
    {
        static std::vector<ProgramDef> const drills = {
            // ---- interrupts ----
            // Ordered across two casters: the owner casts mid (0 s), do-not-kick (3 s) and high (6 s) every 12 s; two
            // Drill Casters cast low every 3 s. Under that load a kicker holds its kick off the low casts for the
            // high one (the overload hold), so some low casts go through; the do-not-kick cast is never kicked.
            { "interrupts-order", "owner mid/no-kick/high every 12 s, two casters low every 3 s",
                "describe interrupts,add 300404 n=2,cast 205010 unit=300404 every=3000,cast 205011 every=12000,"
                "wait:3,cast 205013 every=12000,wait:3,cast 205012 every=12000,wait:30", false },
            // A fast caster: one Drill Caster casts the high cast (3 s) every 4 s, faster than any one kick comes
            // back, so two kickers alternate.
            { "interrupts-fast", "one caster casts high every 4 s: two kickers alternate",
                "describe interrupts,add 300404 n=1,cast 205012 unit=300404 every=4000,wait:30", false },
            { "interrupts", "kick order across the dummy and two casters, overload, do-not-kick, a fast caster",
                "interrupts-order,interrupts-fast" },

            // ---- dispels ----
            // Normal debuffs of every type, the urgent stun among them (first, past the gate), the deadline debuff
            // (dispelled before it expires), then normal Magic on two members wounded to 40% (the healers' 50% gate
            // holds it until they are healed) with an urgent stun and a deadline debuff that still go at once.
            // M5 WP-F (R M-1): a dispel removes a random aura of its type, so the stun and the deadline debuff (both
            // Magic) go on members without another Magic debuff (apart=1); the last case puts the stun on a member
            // with Magic Affliction on purpose: the first dispel may take the Affliction, a second one follows.
            { "dispels",
                "urgent stun first, deadline debuff before expiry, normal ones held while someone is under 50%",
                "describe dispels,debuff 205014,debuff 205015,debuff 205016,debuff 205017,wait:2,debuff 205018 apart=1,"
                "wait:8,debuff 205019 apart=1,wait:10,debuff 205014 n=2 hp=40,debuff 205018 apart=1,wait:10,"
                "debuff 205019 hp=40 apart=1,wait:10,debuff 205014,debuff 205018 with=205014,wait:8" },

            // ---- purges ----
            // Two Drill Adds with the purgeable Magic buff and the Enrage buff, both put back every 10 s; the adds
            // rank below the dummy, so they live through the drill.
            { "purges", "two adds with a purgeable Magic buff and an Enrage, rebuffed every 10 s",
                "describe purges,add 300405 n=2 aura=205021,buff 300405 205022,wait:10,buff 300405 205021,"
                "buff 300405 205022,wait:10,buff 300405 205021,buff 300405 205022,wait:10" },

            // ---- targets: one sub-drill per §1 target row ----
            // Fixed order, adds over the boss: the caster (2), then the adds (1), then the dummy (0).
            { "targets-order", "fixed order: caster, then adds, then the dummy",
                "describe targets,add 300404 n=1,add 300405 n=2,wait:20", false },
            // Come and go: an add that leaves after 8 s (if still alive) and a new one at 12 s.
            { "targets-comeback", "an add leaves after 8 s and another comes at 12 s: retarget each time",
                "describe targets,add 300405 n=1 ttl=8000,wait:12,add 300405 n=1 ttl=8000,wait:12", false },
            // Aura-keyed (Willey's aiming riflemen): the add with Aiming (205023) before the two without.
            { "targets-aim", "the aiming add before the two others",
                "describe targets-aim,add 300405 n=2,add 300405 n=1 aura=205023,wait:20", false },
            // Zone-conditional (the Unforgiven's firelight): the adds are ignored until they are "in the zone", which
            // a HasAura stand-in on Marked (drill) 205009 plays (InZone needs a runtime mechanic id).
            { "targets-zone", "adds ignored for 8 s, then in the zone (Marked) and first",
                "describe targets-zone,add 300405 n=2,wait:8,buff 300405 205009,wait:16", false },
            // Phase: the caster ranks below the dummy in phase 1 and above it in phase 2.
            { "targets-phase", "the caster below the dummy in phase 1, first in phase 2 (at 8 s)",
                "describe targets-phase phase=1,add 300404 n=1,wait:8,describe targets-phase phase=2,wait:12", false },
            // GUID follow through a swap (Jandice): the first Drill Add is followed by guid, a second one of the same
            // entry ranks below the dummy; the dummy trades places with an add twice.
            { "targets-follow", "follow one add by guid while the dummy swaps places with the adds",
                "add 300405 n=1,describe targets-follow follow=300405,add 300405 n=1,wait:6,swap 300405,wait:6,"
                "swap 300405,wait:12", false },
            // Kill together within 10% (Ravenian and Corvane): a caster and an add.
            { "targets-together", "a caster and an add die together (within 10%)",
                "describe targets-together,add 300404 n=1,add 300405 n=1,wait:25", false },
            // Role split on a shared pool (Marduk and Vectus): ranged on the caster, melee on the add.
            { "targets-split", "ranged on the caster, melee on the add",
                "describe targets-split,add 300404 n=1,add 300405 n=1,wait:20", false },
            // Break-out: two prisons, the tank's first (Marked stands in for the prison aura).
            { "targets-breakout", "two prisons hold members: the tank's broken first",
                "describe targets-breakout,hold 300407 n=2 pick=tank aura=205009,wait:20", false },
            { "targets", "fixed order, come and go, aiming, zone, phase, guid follow, kill together, role split, "
                "break-out", "targets-order,targets-comeback,targets-aim,targets-zone,targets-phase,targets-follow,"
                "targets-together,targets-split,targets-breakout" },

            // ---- ignore ----
            // Three Drill Copies beside the dummy: no bot or pet damage on them, AoE counts as if they were not there.
            { "ignore", "three copies beside the dummy: never hit, not counted for AoE",
                "describe ignore,add 300406 n=3,wait:30" },

            // ---- taunt swap (Blackrock Spire WP-TS) ----
            // Two tanks: the dummy stacks Taunt Swap (drill) 205024 on its victim every 6 s (the `cast` is the
            // dummy's, so the stacks count from it); at 3 the other tank taunts and the debuffed one keeps off. A tank
            // taunts only once its own stacks have fallen off (user ruling 2026-11-15): the debuff lasts 15 s from its
            // last stack, a boss's shape (Smolderweb's bite every 6 s), so the giver is clear by the taker's third
            // stack and a 60 s run shows a swap every 18 s (three). A Drill Add for the first 12 s: the assist tank
            // picks it up (Who::AssistTank) and still takes the first swap. Needs two tank bots (or a human tank and
            // a bot) in the group; not in the loops.
            { "taunt-swap", "two tanks trade the dummy at 3 stacks, again and again; the assist tank picks up an add "
                "first", "describe taunt-swap,add 300405 n=1 ttl=12000,cast 205024 every=6000,wait:60" },

            // ---- T1 world bosses (§3.9 rows 5 and 7, WP-G1) ----
            // Row 5: two tanks trade at one stack (Voidbound, Brittle); the dummy's cast every 16 s, four swaps a run.
            // Row 7: four shades (Drill Adds) first, then an infernal (a Drill Caster) the assist tank picks up.
            // Judged by the index's descriptor counters, not DRILL_BARS: sweep them alone. Not in the loops.
            { "world-bosses-swaps", "two tanks trade at one stack every 16 s (Voidbound, Brittle)",
                "describe taunt-swap-1,cast 205024 every=16000,wait:64", false },
            { "world-bosses-adds", "four shades, then an infernal (damage dealers, assist tank)",
                "describe world-bosses-adds,add 300405 n=4 ttl=20000,wait:4,add 300404 n=1 ttl=30000,wait:36", false },

            // ---- Zul'Gurub (§3.9 row 8, WP-G1) ----
            // The three-way kill together (TK1 Blood Oath, HK16 Oath of Shirvallah): three Drill Adds, leveled within
            // 10% and each held at a 3% floor until all three are there (Mechanic::AddKillTogether through `describe
            // together=`; Thekal's numbers, STAGE-D4). Its watcher posts the drill's ledger: a group failure under
            // kZgTagTogether (202) for each poll a held add lost health, and one under kZgTagTogetherSpread (430) when
            // the three died more than 10 s apart. Judged by DRILL_BARS "zul-gurub-together". Not in the loops.
            { "zul-gurub-together", "three adds die together: leveled within 10%, each held at 3% until all are",
                "add 300405 n=3 ttl=40000,describe zul-gurub-together together=300405 floor=3,wait:40", false },
            // ---- Zul'Gurub (§3.9 rows 6 and 7, WP-G2) ----
            // Row 6 (HK2, the Sons' kill spots): two Drill Adds for the assist tank (the preset: the assist tank
            // picks them up, the DPS kill them), each parked on its own clean kill spot 14-30 yd from the dummy and
            // held at 40% off it (`zul-gurub-killspot-steps`: `killspot ... add=300405 auto=1`); the killspot's own
            // ledger posts a group Pools/396 OffSpot (D10's live key) for an add that dies off its spot. 36 s, judged
            // by DRILL_BARS "zul-gurub-killspot". Not in the loops.
            { "zul-gurub-killspot", "two adds parked on clean kill spots by the assist tank, held at 40% off them",
                "describe zul-gurub-killspot,add 300405 n=2 ttl=36000,zul-gurub-killspot-steps:1", false },
            // Row 7 (JD1, JD6, the Delusions at raid size): Marked (the Delusions' stand-in) on one member is passed
            // (the module moves it; the thrower Baited 8 s and no catcher), the hexed tank first: the dummy puts
            // Taunt Swap (drill) on its tank every 20 s (the Hex's stand-in, 15 s), and a catcher with it is
            // preferred and thrown to at once; otherwise the holder throws after 12 s. Whoever holds it walks to
            // three named spots (`zul-gurub-pass-spots`: Spot/371, Spot/375, OffSpot per spec run). 40 s, judged by
            // DRILL_BARS "zul-gurub-pass". Not in the loops.
            { "zul-gurub-pass", "Marked passed at raid size, the hexed tank first; its holder walks to named spots",
                "describe zul-gurub-pass,debuff 205009 n=1,cast 205024 every=20000,zul-gurub-pass-spots:1", false },

            // ---- Stormwind Stockade (§3.9 rows 4 and 8, WP-G1) ----
            // Row 4 (DW1, Dextren's Risen): Drill Adds above the dummy (the `targets` preset: adds 1, the dummy 0) in
            // three waves 20 s apart, two, three, then four, each gone after 13 s (the 900 health in 13 s window of
            // HANDOFF §3.6). The walk to the guards is `stockade-shapes` cycle 3's crawls. Judged by the index's
            // descriptor counters (msLowerTarget, focusSwitches): its DRILL_BARS row gates nothing. Not in the loops.
            { "stockade-risen", "adds above the dummy in waves of two, three and four, each gone after 13 s",
                "describe targets,add 300405 n=2 ttl=13000,wait:20,add 300405 n=3 ttl=13000,wait:20,"
                "add 300405 n=4 ttl=13000,wait:20", false },
            // Row 8 (the hard mode, HM1, HM2, HM8; reported): the stream, one Drill Add (a rioter) every 5 s above the
            // dummy, each gone after its 30 s duel; then Lights Out: the frontal protect list over four Drill Copies
            // (the friendly guards, ignored by the bots) and `stockade-lights` (one lantern a player, the Flurry). The
            // `targets` preset ranks every add alike: KT-S's oldest-duel order (F46, a Custom condition on the duel
            // book) has no BM key, so the drill cannot judge it (STAGE-G1 report). 64 s; not in the loops.
            { "stockade-duels", "a stream of adds above the dummy, then Lights Out: lanterns, a Flurry sparing copies",
                "describe targets,add 300405 n=1 ttl=30000,wait:5,add 300405 n=1 ttl=30000,wait:5,"
                "add 300405 n=1 ttl=30000,wait:5,add 300405 n=1 ttl=30000,wait:5,add 300405 n=1 ttl=30000,wait:5,"
                "add 300405 n=1 ttl=30000,wait:5,describe frontal-protect,add 300406 n=4,stockade-lights:1", false },

            // ---- Razorfen Kraul (§3.9 row 5, WP G1) ----
            // Ramtusk's heroic banner (RT heroic; BM-R1 F38, §7 #9 A): Marked (drill, the banner) on one member is
            // thrown each time the owner casts the do-not-kick cast (every 12 s, the War Banner's stand-in); the
            // thrower takes Taunt Swap (drill) for 60 s and the catcher is the member with the fewest stacks, away
            // from the owner (RankByStacks). The rest of the fight is `razorfen-kraul-shapes` cycle 4. Judged by the
            // index's descriptor counters (no ledger tag): its DRILL_BARS row gates nothing. 48 s; not in the loops.
            { "razorfen-kraul-banner", "Marked thrown on the owner's cast to the member with the fewest Taunt Swap "
                "stacks", "describe razorfen-kraul-banner,debuff 205009 n=1,cast 205013 every=12000,wait:48", false },

            // ---- Dire Maul East (§3.9 row 3, WP G1-E) ----
            // Lethtendris's Pimgib (LT1, LT5): one Drill Add above the dummy, ignored by every bot for 20 s (phase
            // 1: she is below N Gorged; not AoE-safe), then the DPS's first target (phase 2) for 20 s. The tank spot
            // and the Spread are `dire-maul-east-shapes` cycle 2. Judged by the index's descriptor counters (no ledger
            // tag): its DRILL_BARS row gates nothing. Not in the loops.
            { "dire-maul-pimgib", "an add left alone until a phase flips, then the DPS's first target",
                "describe dire-maul-pimgib phase=1,add 300405 n=1 ttl=40000,wait:20,describe dire-maul-pimgib phase=2,"
                "wait:20", false },

            // ---- Blackfathom Deeps (§3.9 row 7, WP G1) ----
            // Lorgus Jett's Static hold (D5, F47; BM-B1's bot condition): one Drill Add with Aiming (the totem) and
            // `blackfathom-deeps-static-marks` (the healer and the tank at 1 Marked, two DPS at 2): a bot at 2 Marked,
            // never the tank, takes the add first and holds every attack on the dummy (Lorgus); the tank, the healer
            // and the DPS at 1 fight as usual. Judged by the index's descriptor counters (no ledger tag) and `.mech
            // bots` (bm-b1 hold); its DRILL_BARS row gates nothing. 40 s; not in the loops.
            { "blackfathom-deeps-static", "two DPS at 2 Marked hold off the owner and take the aiming add; the tank "
                "and healer at 1 fight on", "describe blackfathom-deeps-static,add 300405 n=1 ttl=40000 aura=205023,"
                "blackfathom-deeps-static-marks:1", false },

            // ---- Dire Maul West (§3.9 rows 6 and 7, WP G1-W) ----
            // Illyanna's heroic Die Together (IR11; F42): Ferra (a Drill Add) and Illyanna (a Drill Caster) above the
            // dummy; 4 s of the plain order (phase 1: Ferra first, so the bars part), then phase 2 (one of them below
            // 35%: the timer stands in for the health) levels them and the healthier goes first (Even). The shapes are
            // `dire-maul-west-shapes` cycle 1. Judged by the index's descriptor counters (no ledger tag): its
            // DRILL_BARS row gates nothing. Not in the loops.
            { "dire-maul-die-together", "two adds on the plain order, then killed together, the healthier first",
                "describe dire-maul-die-together phase=1,add 300405 n=1 ttl=34000,add 300404 n=1 ttl=34000,wait:4,"
                "describe dire-maul-die-together phase=2,wait:30", false },
            // Kalendris's dispel hold and body split (MK4, MK1 / MK8 heroic; F44, F46): Magic Affliction (the Pain) on
            // two members every 12 s; phase 1 (12 s) the normal hold (no Pain-free player within 15 yd), phase 2
            // (12 s, Shadowform) never, phase 3 (24 s, his 75%) only within 10 yd of the Magister, a Drill Add that
            // the weapon users take while the spell users stay on the owner (the Shade). The walk to him is
            // `dire-maul-west-shapes` cycle 2. Judged by the index's descriptor counters. Not in the loops.
            { "dire-maul-kalendris", "Pain held near a Pain-free player, in Shadowform, then away from the Magister "
                "add; weapon users on the add, spell users on the owner",
                "describe dire-maul-kalendris phase=1,debuff 205014 n=2,wait:12,describe dire-maul-kalendris phase=2,"
                "debuff 205014 n=2,wait:12,describe dire-maul-kalendris phase=3,add 300405 n=1 ttl=12000,"
                "debuff 205014 n=2,wait:12,add 300405 n=1 ttl=12000,debuff 205014 n=2,wait:12", false },

            // ---- Dire Maul North (§3.9 row 14, WP G1-N) ----
            // Kromcrush's squads and his 12% hold (CK1, CK2, CK7 heroic; F76): a Drill Caster (Kromcrush: the owner
            // cannot be named by entry) and squad Drill Adds above the dummy, 2 + 2 in phase 1 (the plain order:
            // squads first), then phase 2 (his 12%: the timer stands in for the health) with 1 + 1 more: he is held
            // while a squad member stands within 60 yd, so he dies last. The squad shapes, the orders and the little
            // one's chaser are `dire-maul-north-shapes` cycle 4. Judged by the index's descriptor counters (no ledger
            // tag): its DRILL_BARS row gates nothing. 48 s; not in the loops.
            { "dire-maul-kromcrush", "squads before their lord, then the lord held at 12% while a squad member lives "
                "near him", "describe dire-maul-kromcrush phase=1,add 300404 n=1 ttl=48000,add 300405 n=2 ttl=48000,"
                "wait:8,add 300405 n=2 ttl=40000,wait:8,describe dire-maul-kromcrush phase=2,add 300405 n=1 "
                "ttl=32000,wait:8,add 300405 n=1 ttl=24000,wait:24", false },

            // ---- Molten Core (build WP G0, HANDOFF section 4.4 rows 2, 11 and 12) ----
            // One driver creature each (MoltenCoreDrill.h kDriverFirst..kDriverLast; mod-dungeon-bosses
            // src/MoltenCore/DrillMoltenCore.cpp runs it): it exists in a scratch world schema only, so on a live
            // server these say "could not summon". No describe: the driver writes what the bots need on the owner's or
            // its pack's encounter, as a live fight does. aura=205009 on it is its other mode. Not in the loops.
            { "molten-core-kite-a", "a tank walks a boss round a held pack ahead of a marcher, 2.5 then 4 yd a second: "
                "the Flee rule", "add 302250 n=1 ttl=265000,wait:265", false },
            { "molten-core-kite-b", "a tank walks a boss round a held pack ahead of a marcher, 2.5 then 4 yd a second: "
                "a Park moved every 2 s", "add 302250 n=1 ttl=265000 aura=205009,wait:265", false },
            { "molten-core-pack", "a pack of five under one stalker, two killed: the others' shapes stay",
                "add 302251 n=1 ttl=60000,wait:60", false },
            { "molten-core-pulls", "real imp and hound packs pulled from inside, a Lava Spawn's split, a dead puller",
                "add 302253 n=1 ttl=120000,wait:120", false },
            { "molten-core-brands", "the seven carried brands of Molten Core, one every 30 s",
                "add 302252 n=1 ttl=260000,wait:260", false },
            { "molten-core-brands-uncured", "the seven carried brands of Molten Core with nobody answering them",
                "add 302252 n=1 ttl=260000 aura=205009,wait:260", false },

            // ---- Molten Core (build WP G1, HANDOFF section 4.4 rows 3 to 10) ----
            // As above, a driver each (kBossDriverFirst..kBossDriverLast; mod-dungeon-bosses
            // src/MoltenCore/DrillMoltenCoreBosses.cpp). Every one holds its own control phase, so there is no
            // aura=205009 mode.
            { "molten-core-shazzrah", "two portal pairs, half the raid to each end within the 8 s cast",
                "add 302259 n=1 ttl=250000,wait:250", false },
            { "molten-core-geddon", "bombs passed on every 8 s to a named catcher, two and the lava, then four",
                "add 302260 n=1 ttl=262000,wait:262", false },
            { "molten-core-ragnaros", "Wraths with clean floor behind, the Sons, two meteors and the aimed throw",
                "add 302261 n=1 ttl=433000,wait:433", false },
            { "molten-core-golemagg", "two held dogs, one let go at a time, and the burning chains to them",
                "add 302262 n=1 ttl=262000,wait:262", false },
            { "molten-core-majordomo", "eight guards in two parks trade their shields every 30 s; coal carriers",
                "add 302263 n=1 ttl=262000,wait:262", false },
            { "molten-core-gehennas", "a fire that burns below 5 stacks and cures from 5 on; a Drought's Fist",
                "add 302264 n=1 ttl=250000,wait:250", false },

            // ---- pass (Blackrock Spire WP-PS) ----
            // The hot potato (Solakar's Father Flame) on the drill auras: one member gets Marked (drill), the holder;
            // 40 egg circles (`pass-eggs`: 2 yd, 25 yd round the dummy, laid again every 20 s, three times) stand for
            // the Rookery's clutches. The holder bot throws once the dummy is within 8 yd or after 5 s (never before
            // 1.5 s); the two best catchers (far from the dummy, off the eggs) walk to a ready spot first. The ledger's
            // Zone/60 counts egg contacts. About 64 s; not in the loops.
            { "pass", "Marked is passed between members away from the dummy and 40 egg circles; the thrower is Baited "
                "8 s", "describe pass,debuff 205009 n=1,pass-eggs" },

            // ---- holds and the stacks rank key (Blackrock Depths WP-DS, shared doc BD3) ----
            // Spell Eater's shape: two Drill Adds above the dummy; at 6 s and 18 s they take the purgeable Magic buff
            // (the shell): no bot magic damage on a shelled add (`.mech bots`: "damage casts blocked", "stopped"),
            // physical goes on, and a purger takes the shell off. Not in the loops.
            { "hold-magic", "two adds shelled twice (the purgeable buff): no magic damage on a shelled add, purge it",
                "describe hold-magic,add 300405 n=2,wait:6,buff 300405 205021,wait:12,buff 300405 205021,wait:12" },
            // Commanding Aura's shape: two Drill Casters cast the listed high cast every 4 s; one has Aiming (the held
            // one): its casts go through, the other's are kicked (`.mech bots`: "stock kicks dropped ... (held n)").
            // Not in the loops.
            { "hold-kicks", "two casters cast high every 4 s; the one with Aiming is never kicked",
                "describe hold-kicks,add 300404 n=1 aura=205023,add 300404 n=1,cast 205012 unit=300404 every=4000,"
                "wait:24" },
            // Gerstahn's Doubt: one member takes three Taunt Swap (drill) stacks (the Doubt stand-in, 15 s); then Magic
            // Affliction on three members, and again 10 s later with the stacked member among them: it is cured first.
            // Not in the loops.
            { "dispel-stacks", "Magic Affliction on three members: the one with the most Taunt Swap stacks is cured "
                "first", "describe dispel-stacks,debuff 205024 n=1,debuff 205024 with=205024,debuff 205024 with=205024,"
                "wait:1,debuff 205014 n=3,wait:10,debuff 205014 n=3 with=205024,wait:10" },

            // ---- everything ----
            // The dummy's default loop and the sim slice: every list at once in 60 s, on the combined preset.
            { "descriptor", "every list at once (60 s): kicks, dispels, purges, targets, prisons, copies",
                "describe descriptor,add 300404 n=2,cast 205010 unit=300404 every=3000,add 300406 n=2,"
                "cast 205011 every=12000,debuff 205014,debuff 205018 apart=1,wait:3,cast 205013 every=12000,wait:3,"
                "cast 205012 every=12000,debuff 205019 apart=1,wait:9,add 300405 n=1 aura=205021,buff 300405 205022,"
                "debuff 205015 hp=40,debuff 205016,wait:10,add 300405 n=1 aura=205023,debuff 205017,"
                "debuff 205018 apart=1,wait:10,hold 300407 n=2 ttl=20000 pick=tank aura=205009,debuff 205019 apart=1,"
                "wait:25" },
            { "descriptor-drills", "every descriptor drill in turn (about 7 minutes)",
                "interrupts,dispels,purges,targets,ignore" },
        };
        return drills;
    }

    inline ProgramDef const* FindProgramDrill(std::string_view name)
    {
        for (ProgramDef const& d : ProgramDrills())
            if (name == d.name)
                return &d;
        return nullptr;
    }
}

#endif
