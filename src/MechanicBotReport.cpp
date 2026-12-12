/*
 * mod-boss-mechanics: the `.mech bots [all]` report (STAGE-M2-HANDOFF §3.10, §3.11, WP-C), registered with
 * SetBotReport by AddSC_boss_mechanics_bots. Runs on the world thread while no map updates, like every `.mech`.
 *
 * Per bot in the GM's group on the GM's map (`all`: every bot on the map, to check the gate on bot-only groups): the
 * gate status (strategies installed), mode, target and distance, leaveBy - now, the counters, and the bot's failures
 * in the registry's ledger (every encounter on the map). M3 adds the player-kind, tank and route counters, the bot's
 * tasks, its live reservations, its look-away facing and its remembered Frontal sources.
 */

#include "MechanicBotGuard.h"

#if BOSS_MECHANICS_WITH_BOTS

#include "MechanicBotGate.h"
#include "MechanicBotDispel.h"
#include "MechanicBotControl.h"
#include "MechanicBotInterrupt.h"
#include "MechanicBotTargets.h"
#include "MechanicBotTauntSwap.h"
#include "MechanicBotPass.h"
#include "MechanicBotRaid.h"
#include "Chat.h"
#include "GameTime.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "MechanicBotBrain.h"
#include "MechanicBotView.h"
#include "MechanicRegistry.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "StringFormat.h"
#include <string>
#include <vector>

namespace BossMechanics
{
    namespace
    {
        char const* YesNo(bool b)
        {
            return b ? "yes" : "no";
        }

        uint32 LedgerFailures(Registry const* reg, ObjectGuid guid)
        {
            uint32 total = 0;
            if (!reg)
                return total;
            reg->ForEachEncounter([&](Encounter const& e)
            {
                auto it = e.ledger.find(guid);
                if (it != e.ledger.end())
                    total += it->second.total;
            });
            return total;
        }

        std::string LeaveByText(Milliseconds leaveBy, Milliseconds now)
        {
            if (leaveBy >= Solver::kForever)
                return "-";
            return std::to_string((leaveBy - now).count()) + " ms";
        }

        void ReportOne(ChatHandler* handler, Player* bot, Registry const* reg, Milliseconds now)
        {
            PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
            if (!botAI)
                return;
            bool const combat = botAI->HasStrategy("boss mechanics", BOT_STATE_COMBAT);
            bool const nonCombat = botAI->HasStrategy("boss mechanics", BOT_STATE_NON_COMBAT);
            bool const avoidAoe = botAI->HasStrategy("avoid aoe", BOT_STATE_COMBAT);
            uint32 const failures = LedgerFailures(reg, bot->GetGUID());
            MechanicBotState const* st = (combat || nonCombat) ? BotBrain::StateOf(botAI) : nullptr;
            if (!st)
            {
                handler->PSendSysMessage("{}: boss mechanics combat {} non-combat {}, avoid aoe {}; no state; "
                    "ledger {}", bot->GetName(), YesNo(combat), YesNo(nonCombat), YesNo(avoidAoe), failures);
                return;
            }

            Geo::Vec3 const& t = st->plan.target;
            bool const planned = st->mode == MechanicBotMode::Escape || st->mode == MechanicBotMode::Hold;
            std::string const target = planned ? Acore::StringFormat("({:.1f}, {:.1f}) {:.1f} yd", t.x, t.y,
                Geo::Dist2d(bot->GetPositionX(), bot->GetPositionY(), t.x, t.y)) : std::string("-");
            handler->PSendSysMessage("{}: boss mechanics combat {} non-combat {}, avoid aoe {} | {} | target {} | "
                "leave in {} | ledger {}", bot->GetName(), YesNo(combat), YesNo(nonCombat), YesNo(avoidAoe),
                ModeName(st->mode), target, LeaveByText(st->leaveBy, now), failures);

            MechanicBotCounters const& c = st->counters;
            auto outcome = [&c](Solver::Outcome o) { return c.outcomes[static_cast<std::size_t>(o)]; };
            uint64 const mean = c.solves ? c.solveUsTotal / c.solves : 0;
            uint64 const refreshMean = c.solveRefreshes ? c.refreshUsTotal / c.solveRefreshes : 0;
            handler->PSendSysMessage("  solves {} (safe {}, move {} (reduced margin {}, pocket {}), grace {}, "
                "fallback {}, no path {}), path checks {} (pocket {}), late {} (fallback {}), stuck {}, released {}, "
                "motion stops {} (rerouted {}), lock {} (moves {}, casts {}), cast breaks {}, wakes {} (descriptor "
                "{}), solve us last {} max {} mean {}, refresh before solve us last {} max {} mean {}",
                c.solves, outcome(Solver::Outcome::Safe), outcome(Solver::Outcome::Move), c.tightMoves, c.pocketMoves,
                outcome(Solver::Outcome::GraceMove), outcome(Solver::Outcome::Fallback),
                outcome(Solver::Outcome::NoPath), c.pathChecks, c.pocketPathChecks, c.lateArrivals, c.lateFallbacks,
                c.stuckResolves, c.releases, c.motionStops, c.reroutes, c.lockBlocks, c.lockMoves, c.lockCasts,
                c.castBreaks, c.wakes, c.descriptorWakes, c.solveUsLast, c.solveUsMax, mean, c.refreshUsLast,
                c.refreshUsMax, refreshMean);
            // M3: the player kinds, the tank tasks and the route search (STAGE-M3-HANDOFF §3.8 telemetry).
            handler->PSendSysMessage("  m3: carrier solves {}, claim solves {}, pick solves {}, role solves {}, "
                "violated {}, freezes {}, facings {}, facing blocks {} (in escape {}), facing breaks {}, tank "
                "re-facings {} (stopped by a warning or a hold {}, held {}), parks {}, routes {} ({} found, {} "
                "failed, us last {} max {}), sight rays {}",
                c.carrierSolves, c.claimSolves, c.pickSolves, c.roleSolves, c.violatedPlans, c.freezes,
                c.facingsApplied, c.facingBlocks, c.escapeFacingBlocks, c.facingBreaks, c.tankRefacings,
                c.refacingStops, c.tankFacingHeld, c.parks,
                c.routesFound + c.routesFailed, c.routesFound, c.routesFailed, c.routeUsLast, c.routeUsMax,
                c.sightRays);
            // M4 (STAGE-M4-HANDOFF §3.5-§3.7, WP-C): mode time, lock leaks (spell x count), the Fallback split by
            // exposure, route loops; then the cost counters (us; p50 and p95 are log2 bucket upper bounds).
            auto secs = [](uint32 ms) { return ms / 1000.0; };
            std::string leakSpells;
            for (auto const& [spell, n] : c.leakSpells)
                leakSpells += Acore::StringFormat("{}{} x{}", leakSpells.empty() ? "" : ", ", spell, n);
            handler->PSendSysMessage("  m4: time (s) idle {:.1f} watch {:.1f} escape {:.1f} hold {:.1f} freeze {:.1f} "
                "released {:.1f} | leaks: moves {}, casts {}, turns {} (spells {}) | fallback clear {} hot {} kept {} "
                "flips kept {} | route loops {}", secs(c.msIdle), secs(c.msWatch), secs(c.msEscape), secs(c.msHold),
                secs(c.msFreeze), secs(c.msReleased), c.leakMoves, c.leakCasts, c.leakTurns,
                leakSpells.empty() ? "-" : leakSpells, c.fallbackClear, c.fallbackHot, c.fallbackKept,
                c.fallbackFlipsKept, c.routeLoops);
            CostStats const& k = st->cost;
            uint32 mechanics = 0;
            uint32 mechanicMax = 0;
            double mechanicMean = 0.0;
            k.PerMechanic(mechanics, mechanicMax, mechanicMean);
            handler->PSendSysMessage("  cost: path calls {} (us mean {} p95 {} max {}), probes {} (us max {}), sight "
                "rays {} (us max {}), lanes: {} candidates, {} path calls in {} solves, path calls per mechanic max {} "
                "mean {:.1f} over {} (+{} unattributed)", k.pathUs.count, k.pathUs.Mean(), k.pathUs.Quantile(0.95),
                k.pathUs.max, k.probeUs.count, k.probeUs.max, k.sightUs.count, k.sightUs.max, k.laneCandidates,
                k.lanePathCalls, k.laneSolves, mechanicMax, mechanicMean, mechanics, k.pathCallsUnattributed);
            handler->PSendSysMessage("  cost us: solve p50 {} p95 {} max {} | route p50 {} p95 {} max {} | brain mean "
                "{} max {} | map update (all bots) mean {} max {} over {}", k.solveUs.Quantile(0.5),
                k.solveUs.Quantile(0.95), k.solveUs.max, k.routeUs.Quantile(0.5), k.routeUs.Quantile(0.95),
                k.routeUs.max, k.brainUs.Mean(), k.brainUs.max,
                k.mapUpdates ? k.mapBrainUsTotal / k.mapUpdates : 0, k.mapBrainUsMax, k.mapUpdates);
            // M4: the lock's by-name gate and id-less casts (STAGE-M4-HANDOFF §3.5, WP-X); X8 pulls refused and the
            // BossMechanics.Bots.ForceLeaks debug passes (WP-X2).
            handler->PSendSysMessage("  m4 lock: by-name blocks {}, chat do let through {}, casts with no spell id {}, "
                "pulls refused {}, pulls ended {}, forced leak passes (moves/casts/turns) {}/{}/{}", c.specificBlocks,
                c.doBypasses, c.unknownCasts, c.pullBlocks, c.pullsEnded, c.forcedMoves, c.forcedCasts, c.forcedTurns);
            // M4 WP-Q's counters (STAGE-M4-R-REPORT nit 7): region routes and the out-of-band clocks.
            handler->PSendSysMessage("  m4 routes and bands: region routes {} ({} found), out of band {} ms ({} ms "
                "with a task)", c.regionRoutes, c.regionRoutesFound, c.msOutOfBand, c.msOutOfBandTask);
            // WP-Q2: unsafe landings refused (gap closers, the melee chase) and Watch motions stopped for their end;
            // WP-F2: the time out of reach with the chase refused, the safety valve (its walk-ins since M5 CD) and the
            // recovery solves; M5 CD: the stranding clock and its routes; WP-Q3: the mover auras cancelled.
            handler->PSendSysMessage("  m4 landings: gap closers and chases refused {}, motions stopped for their end "
                "{}, out of reach with the chase refused {} ms, chase walk-ins {}, recovery solves {}, stranded {} "
                "ms (strand routes {}), inner routes {}, range routes {}, sight routes {} ({} refused), own walks "
                "held for a look {}, escapes stopped for a look {}, mover auras cancelled {}", c.landingBlocks,
                c.motionEndStops, c.msChaseRefused, c.chaseReleases, c.chaseSolves, c.msChaseStranded, c.strandRoutes,
                c.chaseInnerRoutes, c.rangeRoutes, c.sightRoutes, c.sightRoutesRefused, c.lookWalkStops,
                c.lookEscapeStops, c.moverBreaks);
            // Stratholme X3: the Jump kind's hops (MechanicBotBrain.cpp StepJump). The resolve's own count of who was
            // in the air (and how) is the registry's debug line "Jump <id> (tag <n>): ...".
            handler->PSendSysMessage("  x3 jumps: hops {} ({} along the walk), refused {}, could not hop {}, too late "
                "{}{}", c.hops, c.hopsAlong, c.hopsRefused, c.hopsBlocked, c.hopsLate,
                BotBrain::Hopping(bot, *st, now) ? " (in the air)" : "");
            // Blackfathom Deeps BM-B1: the hop links (MechanicLinks.h, MechanicBotBrain.cpp StepLinkHop).
            handler->PSendSysMessage("  bm-b1 links: jumps {}, landed {}, refused {}{}", c.linkHops, c.linkLanded,
                c.linkRefused, BotBrain::Hopping(bot, *st, now) && st->linkSplineId ? " (jumping)" : "");
            // Gnomeregan BM-G: the move cost (Static) and the preferred band (MechanicBotBrain.cpp, the lock).
            handler->PSendSysMessage("  bm-g move cost: {}, motions stopped {}, escapes stopped {}, movers refused {}; "
                "band {}, walks into it {}", st->moveCost ? "on" : "off", c.moveCostMotionStops, c.moveCostEscapeStops,
                c.moveCostLockBlocks, st->rangeBand.present ? Acore::StringFormat("{:.1f}-{:.1f} yd",
                st->rangeBand.minYd, st->rangeBand.maxYd) : std::string("none"), c.bandWalks);
            // M5 WP-T: the focus and the ignore list (MechanicBotTargets.cpp).
            handler->PSendSysMessage("  {}", BotTargets::ReportLine(*st));
            // M5 WP-P: dispels and purges, and which `party member to dispel` the bot holds (MechanicBotDispel.cpp).
            handler->PSendSysMessage("{}", BotDispel::ReportLine(botAI, *st));
            // M5 WP-I: kicks, holds, misses and the current kick plan (MechanicBotInterrupt.cpp).
            handler->PSendSysMessage("{}", BotKick::ReportLine(*st));
            // Dire Maul BM-D2: controls by kind, the hold's drops and the current plan (MechanicBotControl.cpp).
            handler->PSendSysMessage("  {}", BotControl::ReportLine(*st));
            // Blackrock Spire WP-TS: the taunt swap (MechanicBotTauntSwap.cpp).
            handler->PSendSysMessage("  {}", BotTauntSwap::ReportLine(*st));
            // Blackrock Spire WP-PS: the pass (MechanicBotPass.cpp).
            handler->PSendSysMessage("  {}", BotPass::ReportLine(botAI, *st));
            // Zul'Gurub BM-Z1: the Quiet windows and the pledge (MechanicBotRaid.cpp).
            handler->PSendSysMessage("  {}", BotRaid::ReportLine(*st));
            std::string tasks;
            for (BotTask const& t : st->viewInfo.tasks)
                tasks += Acore::StringFormat("{}{} {} {} ({} .. {} ms)", tasks.empty() ? "" : "; ", t.mechanicId,
                    KindName(t.kind), BotTaskRoleName(t.role), (t.from - now).count(), (t.to - now).count());
            std::string board;
            if (reg)
                reg->ForEachActive(now, [&](ActiveMechanic const& m)
                {
                    for (Reservation const& r : m.reservations)
                        if (r.bot == bot->GetGUID())
                            board += Acore::StringFormat("{}{} at ({:.1f}, {:.1f}) facing {:.0f} slot {}{} until {} ms",
                                board.empty() ? "" : "; ", m.id, r.point.GetPositionX(), r.point.GetPositionY(),
                                r.facing * 180.f / static_cast<float>(M_PI), r.slot, r.claim ? " claim" : "",
                                (r.until - now).count());
                });
            std::string const look = st->lookOwed ? Acore::StringFormat("{:.0f} deg{}", st->lookFacing * 180.f
                / static_cast<float>(M_PI), st->lookWindow ? " (window)" : "") : std::string("-");
            handler->PSendSysMessage("  tasks: {} | reservations: {} | look-away {} | frontal sources {}{}",
                tasks.empty() ? "-" : tasks, board.empty() ? "-" : board, look, st->frontalSources.size(),
                st->parking ? " | parking" : "");
            // Debug = 1 only (BossMechanics.Bots.Debug): why candidates and navmesh calls failed, summed.
            if (c.debugNav.probes || c.debugNav.calls)
            {
                handler->PSendSysMessage("  debug solve: {}", FormatSolveStats(c.debugSolve));
                handler->PSendSysMessage("  debug nav: {}", FormatNavStats(c.debugNav));
            }
        }
    }

    bool BotReport(ChatHandler* handler, Player* gm, bool allOnMap)
    {
        if (!handler || !gm || !gm->IsInWorld())
            return false;
        if (!BotGate::IsEnabled())
        {
            handler->PSendSysMessage("Bot support is compiled in but disabled (BossMechanics.Bots.Enable was 0 at "
                "startup).");
            return true;
        }

        Map* map = gm->GetMap();
        std::vector<Player*> bots;
        if (allOnMap)
        {
            for (MapReference const& ref : map->GetPlayers())
                if (Player* p = ref.GetSource(); p && p->IsInWorld() && GET_PLAYERBOT_AI(p))
                    bots.push_back(p);
        }
        else
        {
            Group* group = gm->GetGroup();
            if (!group)
            {
                handler->SendErrorMessage("You are not in a group; use .mech bots all for every bot on the map.");
                return false;
            }
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* p = ref->GetSource(); p && p->IsInWorld() && p->GetMap() == map && GET_PLAYERBOT_AI(p))
                    bots.push_back(p);
        }

        Registry const* reg = Registry::Get(map);
        Milliseconds const now = GameTime::GetGameTimeMS();
        handler->PSendSysMessage("Boss-mechanics bots on map {} ({}): {}; registry {} (revision {}, {} mechanics).",
            map->GetId(), allOnMap ? "all" : "group", bots.size(), reg ? "yes" : "no", reg ? reg->Revision() : 0,
            reg ? reg->Size() : 0);
        for (Player* bot : bots)
            ReportOne(handler, bot, reg, now);
        return true;
    }

    // Wailing Caverns CLEAR6 (DIAG-SKUM bug 2): the run logs had no per-bot BM counters, so a melee bot stranded out
    // of reach for 10-36 s could not be told apart (chase refused, the valve waiting, out of band). At a boss
    // encounter's death or evade, one INFO line per bot on the map with the counters that pin it. Counters are the
    // bot's running totals: subtract the previous dump for one pull. Log only, once per encounter end.
    void BotEncounterEndLog(Map* map, Unit const* owner, char const* why)
    {
        if (!map || !owner)
            return;

        for (MapReference const& ref : map->GetPlayers())
        {
            Player* bot = ref.GetSource();
            if (!bot || !bot->IsInWorld())
                continue;

            PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
            MechanicBotState const* st = botAI ? BotBrain::StateOf(botAI) : nullptr;
            if (!st)
                continue;

            MechanicBotCounters const& c = st->counters;
            LOG_INFO("module.bossmechanics", "Bot report at {} {} ({}): {} alive={} mode={} | out of reach, chase "
                "refused {} ms, stranded {} ms (strand routes {}), chase walk-ins {}, recovery solves {} | out of band "
                "{} ms ({} with a task) | time (s) watch {:.1f} escape {:.1f} hold {:.1f} released {:.1f} | solves {} "
                "fallback clear {} hot {} kept {} flips kept {}, late {}, stuck {} | move cost {}: motions stopped {}, "
                "escapes stopped {}, movers refused {} | landings refused {}, lock blocks {}",
                owner->GetName(), why, owner->GetGUID().ToString(), bot->GetName(), bot->IsAlive() ? 1 : 0,
                ModeName(st->mode), c.msChaseRefused, c.msChaseStranded, c.strandRoutes, c.chaseReleases,
                c.chaseSolves, c.msOutOfBand, c.msOutOfBandTask, c.msWatch / 1000.0, c.msEscape / 1000.0,
                c.msHold / 1000.0, c.msReleased / 1000.0,
                c.solves, c.fallbackClear, c.fallbackHot, c.fallbackKept, c.fallbackFlipsKept, c.lateArrivals,
                c.stuckResolves, st->moveCost ? "on" : "off", c.moveCostMotionStops, c.moveCostEscapeStops,
                c.moveCostLockBlocks, c.landingBlocks, c.lockBlocks);
        }
    }
}

#endif
