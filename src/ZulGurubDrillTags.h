/*
 * mod-boss-mechanics: the ledger tags of the Zul'Gurub drills (`zul-gurub-shapes` for the wave 1 shapes, G1, and
 * `zul-gurub-shapes-2` for the wave 2 shapes, G2; HANDOFF §3.9) and of the live Zul'Gurub fights that run the same
 * shapes (Zul'Gurub BM-Z1, LESSONS Z18).
 *
 * No AzerothCore includes. One table for both sides (Uldaman LESSONS A.3 #4, U10; T1 world bosses
 * WorldBossesDrillTags.h): src/MechanicDrill.h's drill rows post these tags, and the boss Logic headers in
 * mod-dungeon-bosses (src/ZulGurub/<Boss>Logic.h) register their live shapes under the same numbers, so a live hit and
 * a drill hit read the same sweep key (`<Kind>/<tag>`, e.g. `Quiet/211` for an Acted failure in a Shriek window;
 * mechanics_sweep.py key_tag reads the tag alone). A live shape with a tag not listed here has no bar: add it here
 * and to the bar arrays in MechanicDrill.h (and DRILL_BARS) in the same change, and to kZgTags.
 *
 * Blocks (200-449, above the world bosses' 1-89 and the dungeon drills' tags, which stop at 123): the drill-only
 * stand-ins 200-209, then one block of 20 per boss in encounter order (Hakkar 40 with his aspects), then more
 * drill-only stand-ins 430-449 (G1 owns this file from wave 0's G1 on: STAGE-G1 report). The names are the
 * build handoff's mechanic ids (JK1-JK14, VX1-VX14, ML1-ML20, TK1-TK21, AR1-AR18, MK1-MK14, GZ1-GZ13, EM1-EM17,
 * JD1-JD8, HK1-HK18). A boss work package claims its tags inside its own block here (a shared-file request until the
 * orchestrator owns this file).
 */

#ifndef MOD_BOSS_MECHANICS_ZUL_GURUB_DRILL_TAGS_H
#define MOD_BOSS_MECHANICS_ZUL_GURUB_DRILL_TAGS_H

#include <array>
#include <cstdint>

namespace BossMechanics::Drill
{
    // The drill-only stand-ins of §3.9 (no live shape). 200-209 are G1's; 430-449 hold the stand-ins that did not
    // fit there (G1 430, G2 431-433; 434-449 free).
    constexpr std::uint32_t kZgTagBaseSpread = 200;     // row 1: the baseline at 20 (2 tanks, 4 healers), 6 yd spread
    constexpr std::uint32_t kZgTagBaseCircle = 201;     // row 1: a 6 yd circle under one member
    constexpr std::uint32_t kZgTagTogether = 202;       // row 8: a kill-together member that lost health while held at
                                                        // its floor (group failure, the program drill's watcher)
    constexpr std::uint32_t kZgTagVehicle = 203;        // row 10: a moving vehicle that reached its point (reserved:
                                                        // row 10 is not a BM drill, STAGE-G1 report)
    constexpr std::uint32_t kZgTagSpreadOnEggs = 204;   // row 12: a Spread's bystander inside the 390-circle field
    // 205: free (G1 row 3's search posts D5's live kZgTagHunt 291 since D5 named it).
    constexpr std::uint32_t kZgTagStrikeStack = 206;    // row 3: Ravage, a Stack of 8 on the Mark (MissedStack). Live
                                                        // AR3 (292) is telegraph only: the script deals the damage
    constexpr std::uint32_t kZgTagStrikeRunOut = 207;   // row 3: Scatter the Herd, RunOut 10 on the Mark (AR4, 293)
    constexpr std::uint32_t kZgTagStrikeLine = 208;     // row 3: Pounce, an 8 yd lane through the Mark (AR5, 294)
    constexpr std::uint32_t kZgTagScreenCatch = 209;    // row 4: the screen ring and a 3 yd prowler stand-in (a hunt
                                                        // chaser) that reached the Mark (AR6; live prowlers are adds)
    constexpr std::uint32_t kZgTagTogetherSpread = 430; // row 8: the three died more than 10 s apart (group)
    // G2's stand-ins (wave 2 rows; STAGE-G2 report): the rows whose live shape has no registry tag of its own.
    constexpr std::uint32_t kZgTagGhostCatch = 431;     // row 14: a moving 3 yd circle (an evil spirit's stand-in, a
                                                        // hunt chaser) caught the runner (MK14; live 324 is the
                                                        // script's stun, no registry Hit)
    constexpr std::uint32_t kZgTagPledge = 432;         // row 15: the pledge dropped early (Acted) or kept late (Hit)
                                                        // (HK5: D10 names no tag for it yet)
    constexpr std::uint32_t kZgTagFloe = 433;           // row 13: a member off the floe cone during the flood (GZ10;
                                                        // live 339 is a drawn decoy)

    // The blocks.
    constexpr std::uint32_t kZgFirstJeklikTag = 210;
    constexpr std::uint32_t kZgFirstVenoxisTag = 230;
    constexpr std::uint32_t kZgFirstMarliTag = 250;
    constexpr std::uint32_t kZgFirstThekalTag = 270;
    constexpr std::uint32_t kZgFirstArlokkTag = 290;
    constexpr std::uint32_t kZgFirstMandokirTag = 310;
    constexpr std::uint32_t kZgFirstGahzrankaTag = 330;
    constexpr std::uint32_t kZgFirstEdgeTag = 350;
    constexpr std::uint32_t kZgFirstJindoTag = 370;
    constexpr std::uint32_t kZgFirstHakkarTag = 390;
    constexpr std::uint32_t kZgFirstExtraStandInTag = 430;

    // ---- the live tags, by boss (the n of each id is the spec's mechanic number; JK n = 209 + n, VX n = 229 + n,
    // ML n = 249 + n, TK n = 269 + n). Each has a bar in MechanicDrill.h kZg* and DRILL_BARS (gated where a G1 row
    // posts it, else reported until a drill or a live sweep sets one). The hard modes' (VX12-VX13, ML16, TK19-TK20)
    // are the STAGE-D2H, D3H and D4H reports'; G2 added D5H-D9's from those boss reports and Logic headers. ----

    // High Priestess Jeklik (D1, D1H).
    constexpr std::uint32_t kZgTagShriek = 211;         // JK2 Deafening Shriek: Quiet, the whole room, 2.5 s warning
    constexpr std::uint32_t kZgTagDive = 212;           // JK3 Dive: Line 10 x 60 through a random player
    constexpr std::uint32_t kZgTagLiquidFire = 214;     // JK5 Liquid Fire: ZoneSet, 6 yd lasting patches
    constexpr std::uint32_t kZgTagScream = 219;         // JK10 Psychic Scream: Circle 10 yd on her
    constexpr std::uint32_t kZgTagBurningWake = 221;    // JK12 Burning Wake: ZoneSet, lane patches (heroic)
    constexpr std::uint32_t kZgTagLandGather = 228;     // BR-VJ the landing gather: a Stack, no hit (normal)

    // High Priest Venoxis (D2, D2H).
    constexpr std::uint32_t kZgTagHolyNova = 232;       // VX3 Holy Nova: the Stack on him (4 or more Venom)
    constexpr std::uint32_t kZgTagPoisonCloud = 233;    // VX4 Poison Cloud: the cloud ZoneSet (and the pools)
    constexpr std::uint32_t kZgTagHolyFire = 234;       // VX5 Holy Fire: the carried circle and its landing
    constexpr std::uint32_t kZgTagCausticFire = 237;    // VX8 Caustic Fire: the RunOut
    constexpr std::uint32_t kZgTagConsecrated = 238;    // VX9 Consecrated: the holy ground ZoneSet (heroic)
    constexpr std::uint32_t kZgTagAcidSplash = 241;     // VX12 Acid Splash (hard mode; its pool joins the 233 set)
    constexpr std::uint32_t kZgTagBlessing = 242;       // VX13 the Stack on the blessed player (hard mode)
    constexpr std::uint32_t kZgTagBlessingOut = 245;    // VX13 the carried circle the rest keep out of (hard mode)
    constexpr std::uint32_t kZgTagHolyNovaOut = 246;    // VX3 Holy Nova: the Zone on him for the rest
    constexpr std::uint32_t kZgTagVenoxisTankSpot = 247;    // the tank's spot (Park, bots only, no failure)
    constexpr std::uint32_t kZgTagCobraPen = 248;       // the off tank's pen (Park, bots only, no failure)

    // High Priestess Mar'li (D3, D3H).
    constexpr std::uint32_t kZgTagWebSpray = 253;       // ML4 Web Spray: the lanes
    constexpr std::uint32_t kZgTagPoisonShock = 255;    // ML6 Poison Shock (and ML19 in the nest): the Spread
    constexpr std::uint32_t kZgTagEggCarrier = 258;     // ML9 egg carriers (heroic): the RunOut to the off tank
    constexpr std::uint32_t kZgTagBurster = 260;        // ML11 Bursters (heroic): the zone on the walking Burster
    constexpr std::uint32_t kZgTagMarliPark = 265;      // ML16 the Avatar's tank spot (hard mode; Park, no failure)
    constexpr std::uint32_t kZgTagEggs = 267;           // ML18 the egg ring: small lasting Zones (hard mode)

    // High Priest Thekal (D4, D4H).
    constexpr std::uint32_t kZgTagBloodOath = 270;      // TK1 the kill-together floor (no registry failure; G1 row 8's
                                                        // drill posts kZgTagTogether and kZgTagTogetherSpread)
    constexpr std::uint32_t kZgTagBladestorm = 273;     // TK4 Bladestorm: the Zone on him
    constexpr std::uint32_t kZgTagShadowstrike = 275;   // TK6 Shadowstrike: the cone on the struck player
    constexpr std::uint32_t kZgTagPounce = 280;         // TK11 the tiger's Pounce: RunOut 8
    constexpr std::uint32_t kZgTagForcePunch = 281;     // TK12 Force Punch: Circle 10 on the tiger
    constexpr std::uint32_t kZgTagGuardianLeap = 284;   // TK15 a Guardian's leap (heroic): Circle 6
    constexpr std::uint32_t kZgTagScentOfBlood = 287;   // TK20 Scent of Blood (hard mode)
    constexpr std::uint32_t kZgTagBloodletting = 288;   // TK19 Bloodletting (hard mode)
    constexpr std::uint32_t kZgTagThekalPark = 289;     // the tank spots (Park, bots only, no failure)

    // High Priestess Arlokk (D5; STAGE-D5 report). Only the hunt lands in the BM ledger (Search/291 NotFound): the
    // strikes and lanes are telegraph-only shapes whose damage the script deals, so G1 row 3 keeps its own damage
    // stand-ins 206-208 for them. D5H owns 302-309 (AR13-AR18): its tags join here, kZgTags and the bars.
    constexpr std::uint32_t kZgTagHunt = 291;           // AR2 the hunt: Search, NotFound key Search/291 (group)
    constexpr std::uint32_t kZgTagRavage = 292;         // AR3 Ravage: Stack 8 on the Mark (telegraph only)
    constexpr std::uint32_t kZgTagScatter = 293;        // AR4 Scatter the Herd: Circle 10 on the Mark (telegraph only)
    constexpr std::uint32_t kZgTagArlokkPounce = 294;   // AR5 Pounce: her lane through the Mark (telegraph only)
    constexpr std::uint32_t kZgTagScreen = 295;         // AR6 the screen ring round the Mark (Screen, bots only)
    constexpr std::uint32_t kZgTagShadowPounce = 299;   // AR10 a clone's lane (heroic, telegraph only)
    constexpr std::uint32_t kZgTagLeap = 300;           // AR11 Leap to the Mark (heroic): Circle, damage
    constexpr std::uint32_t kZgTagShadowBurst = 301;    // AR12 Shadow Burst on a dead prowler (heroic): Circle, damage

    // D5H Bethekk (STAGE-D5H report; 302-304, 306 and 307 stay unused: AR13-AR15, AR17, AR18 are no registry shapes).
    constexpr std::uint32_t kZgTagShroud = 305;         // AR16 the Shroud: a lasting Zone for everyone not marked
    constexpr std::uint32_t kZgTagShroudBait = 308;     // AR16 the Shroud's 2 s carry (a carried Circle, telegraph)
    constexpr std::uint32_t kZgTagShroudCover = 309;    // AR16 the Marks' cover (Stack, Persistent; its MissedStack is
                                                        // expected noise: a Mark outside it chose the Gaze)

    // Bloodlord Mandokir (D6; STAGE-D6 report: tag = 310 + MK - 1).
    constexpr std::uint32_t kZgTagGaze = 314;           // MK5 Threatening Gaze: Quiet NoAttack AllowMove, 6 s
    constexpr std::uint32_t kZgTagWhirlwind = 315;      // MK6 Whirlwind: Circle on him, damage
    constexpr std::uint32_t kZgTagCharge = 316;         // MK7 Charge: the Line to the farthest (AimOff), damage
    constexpr std::uint32_t kZgTagRaptorLeap = 321;     // MK12 Raptor's Leap: Circle 6 on a player's spot, damage
    constexpr std::uint32_t kZgTagSpiritRun = 323;      // MK14 (H) a ghost's Spot at its spirit (OffSpot; G2 row 14)
    constexpr std::uint32_t kZgTagEvilSpirit = 324;     // MK14 (H) an evil spirit's moving 3 yd circle (ghosts only,
                                                        // telegraph only: the script stuns)
    constexpr std::uint32_t kZgTagLandingSpin = 325;    // MK7 from level 5: the Whirlwind where the Charge lands

    // Gahz'ranka (D7; STAGE-D7 report: tag = 329 + GZ).
    constexpr std::uint32_t kZgTagTide = 330;           // GZ1 the flooded bands (drawn decoys)
    constexpr std::uint32_t kZgTagGeyser = 333;         // GZ4 the 5 yd circle, damage
    constexpr std::uint32_t kZgTagPuddle = 334;         // GZ5 the puddle set (a bot hazard, no damage)
    constexpr std::uint32_t kZgTagFrostBreath = 336;    // GZ7 Frost Breath: the cone (a Frontal: the tank is exempt)
    constexpr std::uint32_t kZgTagDeep = 338;           // GZ9 the land edges (drawn decoys)
    constexpr std::uint32_t kZgTagFloeDecoy = 339;      // GZ10 (H) the floe's drawn decoy cone (G2 row 13 judges 433)
    constexpr std::uint32_t kZgTagTideKept = 340;       // GZ11 (H) the kept low-water strip (drawn decoy)
    constexpr std::uint32_t kZgTagDryGround = 345;      // the bots' Strict bounds: the dry ground and the floes
    constexpr std::uint32_t kZgTagBreathSpot = 346;     // (H) the tank's spot for the 30 s Breath (ParkTogether)

    // The Edge of Madness (D8; STAGE-D8 report).
    constexpr std::uint32_t kZgTagAvatar = 351;         // EM2 the moving Zone on Gri'lek (his prey keeps out)
    constexpr std::uint32_t kZgTagTremor = 353;         // EM4 Ground Tremor: Circle 15 on the caster
    constexpr std::uint32_t kZgTagLucid = 355;          // EM6 a sleeper: Stack 3 for the Lucid (G2 row 11)
    constexpr std::uint32_t kZgTagBlades = 358;         // EM9 Thousand Blades: the Spread
    constexpr std::uint32_t kZgTagAmbush = 359;         // EM10 Ambush: the mark's RunOut of 8 yd
    constexpr std::uint32_t kZgTagLightningCloud = 361; // EM12 Lightning Cloud: the ZoneSet
    constexpr std::uint32_t kZgTagForked = 362;         // EM13 Forked Lightning: the cone
    constexpr std::uint32_t kZgTagPreyRun = 367;        // EM2 the prey's RunOut (bots only, no damage)
    constexpr std::uint32_t kZgTagEdgePark = 369;       // the tanks' spots (Park, bots only, no failure)

    // Jin'do (D9; STAGE-D9 report: tag = 370 + JD - 1).
    constexpr std::uint32_t kZgTagShadeSpot = 371;      // JD2 the carrier's Spot at an unseen Shade (OffSpot; row 7)
    constexpr std::uint32_t kZgTagWardBurst = 372;      // JD3 a false ward's burst: Circle 8, damage
    constexpr std::uint32_t kZgTagReturn = 374;         // JD5 a volunteer's walk back from the pit (Spot, bots)
    constexpr std::uint32_t kZgTagVanishSpot = 375;     // JD6 the carrier's Spot at a vanished Jin'do (OffSpot, row 7)
    constexpr std::uint32_t kZgTagWhammy = 376;         // JD7 a whammy: Circle 6, damage and Shrunk

    // Hakkar (D10; HakkarLogic.h as D10 is building it, 2026-12-04: tag = 390 + 2 x HK, the odd tag after it a second
    // shape of the same mechanic). D10's later tags join here; G2 row 15 (HK5) posts its stand-in 432 meanwhile.
    constexpr std::uint32_t kZgTagHakkarKillSpot = 394; // HK2 the off tank's kill spot for a Son (Park, bots only)
    constexpr std::uint32_t kZgTagHakkarPools = 396;    // HK3 the pool ledger (HK1's soak window): Pools/396 Hit and
                                                        // MissedStack, and its kill spot verdicts (group OffSpot, Hit);
                                                        // G2 rows 5 and 6
    constexpr std::uint32_t kZgTagCorrupted = 398;      // HK4 the RunOut on every carrier (bots only, no telegraph)
    constexpr std::uint32_t kZgTagHireekShriek = 408;   // HK9 Hir'eek's Shriek: Quiet (Hakkar's hard mode)
    // Hakkar's hard mode (D10H; STAGE-D10H report, HakkarHardModeLogic.h TAG_DIVE / TAG_WAKE / TAG_BURST): live only,
    // no drill row posts them (reported).
    constexpr std::uint32_t kZgTagHakkarDive = 410;     // HK10 the two dive Lines and the targets' Spot (Line Hit)
    constexpr std::uint32_t kZgTagHakkarWake = 411;     // HK10 the Burning Wake: persistent Line Hits
    constexpr std::uint32_t kZgTagProwlerBurst = 424;   // HK17 a dead Prowler of Bethekk's burst: Circle Hits

    constexpr std::uint32_t kZgFirstTag = 200;
    constexpr std::uint32_t kZgLastTag = 449;

    // Every tag above (tests/zg_bmz1_test.cpp, tests/zg_drill_test.cpp: unique, inside the block).
    inline constexpr std::array<std::uint32_t, 93> kZgTags = { {
        kZgTagBaseSpread, kZgTagBaseCircle, kZgTagTogether, kZgTagVehicle, kZgTagSpreadOnEggs,
        kZgTagStrikeStack, kZgTagStrikeRunOut, kZgTagStrikeLine, kZgTagScreenCatch, kZgTagTogetherSpread,
        kZgTagGhostCatch, kZgTagPledge, kZgTagFloe,
        kZgTagShriek, kZgTagDive, kZgTagLiquidFire, kZgTagScream, kZgTagBurningWake, kZgTagLandGather,
        kZgTagHolyNova, kZgTagPoisonCloud, kZgTagHolyFire, kZgTagCausticFire, kZgTagConsecrated, kZgTagAcidSplash,
        kZgTagBlessing, kZgTagBlessingOut, kZgTagHolyNovaOut, kZgTagVenoxisTankSpot, kZgTagCobraPen,
        kZgTagWebSpray, kZgTagPoisonShock, kZgTagEggCarrier, kZgTagBurster, kZgTagMarliPark, kZgTagEggs,
        kZgTagBloodOath, kZgTagBladestorm, kZgTagShadowstrike, kZgTagPounce, kZgTagForcePunch, kZgTagGuardianLeap,
        kZgTagScentOfBlood, kZgTagBloodletting, kZgTagThekalPark,
        kZgTagHunt, kZgTagRavage, kZgTagScatter, kZgTagArlokkPounce, kZgTagScreen, kZgTagShadowPounce, kZgTagLeap,
        kZgTagShadowBurst,
        kZgTagShroud, kZgTagShroudBait, kZgTagShroudCover,
        kZgTagGaze, kZgTagWhirlwind, kZgTagCharge, kZgTagRaptorLeap, kZgTagSpiritRun, kZgTagEvilSpirit,
        kZgTagLandingSpin,
        kZgTagTide, kZgTagGeyser, kZgTagPuddle, kZgTagFrostBreath, kZgTagDeep, kZgTagFloeDecoy, kZgTagTideKept,
        kZgTagDryGround, kZgTagBreathSpot,
        kZgTagAvatar, kZgTagTremor, kZgTagLucid, kZgTagBlades, kZgTagAmbush, kZgTagLightningCloud, kZgTagForked,
        kZgTagPreyRun, kZgTagEdgePark,
        kZgTagShadeSpot, kZgTagWardBurst, kZgTagReturn, kZgTagVanishSpot, kZgTagWhammy,
        kZgTagHakkarKillSpot, kZgTagHakkarPools, kZgTagCorrupted, kZgTagHireekShriek, kZgTagHakkarDive,
        kZgTagHakkarWake, kZgTagProwlerBurst,
    } };
}

#endif
