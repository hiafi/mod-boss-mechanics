/*
 * mod-boss-mechanics: per-bot state of the boss-mechanics strategy and its playerbots value (STAGE-M2-HANDOFF §3.4,
 * §3.10, WP-C).
 *
 * One MechanicBotState per bot, owned by the bot's AiObjectContext as the value "boss mechanic state". Written by the
 * brain (from the strategy's triggers), the waker and the gate; read by the actions, the lock multiplier, the other
 * bots of the group (crowd) and `.mech bots`. All of them run on the bot's map thread, or on the world thread while
 * no map updates (gate, `.mech`). Nothing here keeps a Player/Unit/Creature pointer: positions are copies, units are
 * resolved every tick.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_BOT_STATE_H
#define MOD_BOSS_MECHANICS_MECHANIC_BOT_STATE_H

#include "MechanicBotGuard.h"

#if BOSS_MECHANICS_WITH_BOTS

#include "Define.h"
#include "Duration.h"
#include "MechanicBotCounters.h"
#include "MechanicBotView.h"
#include "MechanicControlRules.h"
#include "MechanicCost.h"
#include "MechanicDescriptorView.h"
#include "MechanicFallibility.h"
#include "MechanicGeometry.h"
#include "MechanicKickRules.h"
#include "MechanicLeaks.h"
#include "MechanicLockRules.h"
#include "MechanicPass.h"
#include "MechanicQuiet.h"
#include "MechanicSolver.h"
#include "MechanicTauntSwap.h"
#include "MechanicTargetRules.h"
#include "ObjectGuid.h"
#include "Value.h"
#include <array>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class PlayerbotAI;

namespace BossMechanics
{
    enum class MechanicBotMode : uint8
    {
        Idle,       // nothing relevant: the strategy costs a revision compare per tick
        Watch,      // a hazard is relevant, the spot and the current motion are safe: the brain polices motion
        Escape,     // moving to plan.target (our move action; foreign movers and casts blocked)
        Hold,       // at a safe spot until plan.holdUntil (foreign movers blocked; casts that end in time allowed)
        Freeze      // HoldStill window (M3): no move at all, ours included; casts and facing allowed
    };

    char const* ModeName(MechanicBotMode mode);

    struct MechanicBotState
    {
        MechanicBotMode mode = MechanicBotMode::Idle;
        Solver::Plan plan;                                  // target, path, arriveAt, holdUntil, outcome
        Milliseconds leaveBy = Solver::kForever;            // latest time to start leaving the current spot
        Milliseconds lastBrainAt{ 0 };
        Milliseconds lastSolveAt{ 0 };
        Milliseconds lastViewAt{ 0 };
        Milliseconds outOfRoleSince{ 0 };                   // 0 = in the role band (or no band)
        Milliseconds escapeIssuedAt{ 0 };                   // 0 = the escape move is not issued yet
        uint32 seenRevision = 0;                            // Registry::Revision() of the current view
        std::vector<uint32> planFor;                        // mechanic ids the plan answers
        bool movingAnchors = false;                         // a hazard in the view is anchored on a unit
        std::unordered_map<uint32, Fallibility::Perception> perception;     // per mechanic, pruned with the registry
        MechanicBotCounters counters;

        // ---- brain internals ----
        bool brainRan = false;                              // lastBrainAt is valid
        bool viewValid = false;                             // `input` holds a view built from a registry
        bool viewRebuilt = false;                           // the last brain update rebuilt the view
        bool solveBypass = false;                           // next solve ignores MinSolveIntervalMs (new revision)
        Solver::Input input;                                // the view: hazards, lanes, role band, crowd
        Milliseconds nextPerceptionAt = Solver::kForever;   // fallibility: a hidden mechanic becomes visible
        Milliseconds escapeDeadline = Solver::kForever;     // first window start at the spot the escape left
        bool lateCounted = false;                           // this escape was already counted late
        bool planReduced = false;                           // the plan came from the reduced-margin pass
        // Fallout fix E / A: the plan walks through crossable zones on purpose (Plan::crossMs > 0): its rest is
        // re-checked without them (Solver::WithoutCrossable).
        bool planCrossing = false;
        Milliseconds crossSpent{ 0 };                       // R2-m3: time inside crossable zones on this plan
        Milliseconds crossSampledAt{ 0 };
        // Round 3 (HEROIC-3 fix 1): the bot's job routes (region, melee ring, cast range) fail since / last failed
        // (0: none failing; Solver::NoteJobRoute).
        Milliseconds jobRouteFailSince{ 0 };
        Milliseconds jobRouteFailAt{ 0 };
        Geo::Vec3 stuckRef;                                 // escape: where the bot was at stuckSince (set when the
        Milliseconds stuckSince{ 0 };                       // escape begins and on progress only, never on a send)
        Geo::Vec3 issuedTarget;                             // the point the move action last tried
        Milliseconds escapeSentAt{ 0 };                     // the last move attempt, sent or refused (0 = none yet)
        Milliseconds escapeCeilingAt = Solver::kForever;    // this escape is given up here (released)
        Milliseconds escapeChainSince{ 0 };                 // start of an unbroken run of escapes (hard ceiling)
        Milliseconds releaseUntil{ 0 };                     // released: an unsafe spot is not solved until then
        bool releaseForRoot = false;                        // ...and the release ends as soon as the bot can move
        Milliseconds noWayOutSince{ 0 };                    // start of an unbroken run of NoPath holds (0 = none)
        bool pendingEscape = false;                         // Watch, spot unsafe, solve deferred: lock as in Escape
        Milliseconds noCastUntil{ 0 };                      // after a cast break: cast-time spells, item uses blocked
        Milliseconds lastCastBreakAt{ 0 };
        std::unordered_set<uint32> loggedFallback;          // mechanics a Fallback/NoPath was logged for
        // Gnomeregan HEROIC-13 G: the bot's exclusive Soak claims at its last claim line and whether its plan reached
        // each ("" = none); a line prints only when this changes (LogClaimService).
        std::string claimLog;

        // ---- M3 (STAGE-M3-HANDOFF §3.7, §3.8) ----
        BotViewInfo viewInfo;                               // tasks, self-trigger auras, tank frontals, parks
        uint32 seenReservationRevision = 0;                 // Registry::ReservationRevision() of the current view
        uint64 auraSignature = 0;                           // stacks of the self-trigger auras at the last view
        bool reserved = false;                              // the bot may hold reservations (drop them on leaving)
        Milliseconds freezeUntil{ 0 };                      // Freeze: left at freeze.to + SafetyMarginMs
        Milliseconds freezeTo{ 0 };                         // ...the window's own end (before it: the mechanic must
                                                            // still be there, STAGE-M3-R-REPORT m-1)
        // Look-away (a cone or line carried with followFacing): the facing to hold over [lookFrom, lookTo].
        bool lookOwed = false;                              // a chooseFacing carried shape is live
        bool lookWindow = false;                            // ...and its window (+- SafetyMarginMs) is open now
        float lookFacing = 0.f;
        Milliseconds lookFrom{ 0 };
        Milliseconds lookTo{ 0 };
        bool lookPublished = false;                         // lookFacing went onto the reservation board
        float lookPublishedFacing = 0.f;
        // The face action's job: turn to faceAngle (look-away, or the tank back to its source after a re-facing).
        bool faceOwed = false;
        float faceAngle = 0.f;
        // Tank facing: Frontal sources (creatures) this bot tanked a tank-exempt cone or line from, this fight, with
        // every distinct shape of theirs that faces the victim (ViewRules::RememberFrontShape; rear and side shapes
        // need no facing, STAGE-M3-R-REPORT M-1).
        struct FrontalSource
        {
            ObjectGuid source;
            std::vector<Shape> shapes;
            float marginYd = 0.f;
            // Sunken Temple F-1b (D5 F75): the group members the active descriptor aims the frontal at (raw guids of
            // frontalAims unit entries, `when` holding): never a block (ViewRules::BlockingMembers).
            std::vector<std::uint64_t> aimedMembers;
        };
        std::vector<FrontalSource> frontalSources;
        bool tankWarning = false;                           // a remembered source's Frontal is pending: hold
        bool refacing = false;                              // the Escape is a tank re-facing walk (stopped by a
                                                            // warning, decision §7.5)
        Milliseconds lastTankCheckAt{ 0 };
        // Parking: when the bot started parking for each zone (Park.HoldCapMs).
        std::unordered_map<uint32, Milliseconds> parkSince;
        // Drag-out (Gnomeregan fallout fix B): when the current drag-out episode began, per lasting hazard the victim
        // stands in (Solver::DragOutCapped).
        std::unordered_map<uint32, Milliseconds> dragSince;
        bool parking = false;                               // Input::park is filled this step
        Milliseconds parkLogAt{ 0 };                        // the last unmet-Park scan (BotBrain::LogParks, Debug)
        // Route search (§3.8): asked by a failed, non-deferred re-route; run on a later brain step.
        bool routePending = false;
        Geo::Vec3 routeGoal;
        Milliseconds routeAskedAt{ 0 };
        Milliseconds lastRouteAt{ 0 };
        // Scarlet Monastery F-4a: the pending route is the bot's own walk (a strand route, the route in past a refused
        // chase), and the Escape walks one: a gaze's look window defers or stops it (Gaze::OwnWalkAt).
        bool ownRouteAsked = false;
        bool ownWalk = false;
        bool ownWalkDeferred = false;                       // ...one was held back last step (counted once per run)
        // SM HEROIC-1 fix 3: the focus action's ask for a walk into sight of its unseen pick while held
        // (TargetRules::SightWalkFor): the sight point and when it asked (0 = none). The brain takes it on its next
        // step as its own route (TargetRules::SightRouteWanted) and clears it.
        Geo::Vec3 sightGoal;
        Milliseconds sightAskAt{ 0 };
        std::size_t waypointIdx = 0;                        // plan.waypoints: the leg the move action walks
        Milliseconds lastTrackAt{ 0 };                      // region tracking re-solves (MovingAnchorRecheckMs)
        Milliseconds lastSightAt{ 0 };                      // healer line-of-sight checks
        Milliseconds nextSightAt{ 0 };                      // ...none before this (a role solve that stayed backs off)
        bool reachWalk = false;                             // the Escape walks a healer back within reach of its
                                                            // tank (STAGE-HEALER-RANGE; ends with the Escape)
        // Stratholme X2: the drop rule's solves (the carried shape's id solved for, and the last one's time).
        uint32 dropSolvedFor = 0;
        Milliseconds lastDropSolveAt{ 0 };
        // Molten Core BM-MC1 (F17): the flight (mechanic id) the bot last solved its spot for, when and where it looked
        // at the ground behind it, and what that spot costs (what a solve that stayed accepts).
        uint32 throwSolvedFor = 0;
        Milliseconds lastThrowSolveAt{ 0 };
        Milliseconds throwLookAt{ 0 };
        Geo::Vec3 throwKeptAt;
        float throwKeptCost = 0.f;

        // ---- M4 (STAGE-M4-HANDOFF §3.5-§3.7, WP-C) ----
        Leaks::Tracker leak;                                // leak detectors: references and our own tokens
        CostStats cost;                                     // cost counters (zeroed with the counters)
        uint64 costRegistryKey = 0;                         // (map id << 32 | instance id) cost.livePathCalls is for
        // ---- Stratholme X3: the Jump kind's hop (MechanicJump.h; MechanicBotBrain.cpp StepJump) ----
        std::vector<uint32> hopDoneFor;                     // Jumps hopped for or given up (pruned with the tasks)
        uint32 hopFor = 0;                                  // the Jump the hop in flight answers (0: none)
        uint32 hopSplineId = 0;                             // ...its spline
        Milliseconds hopUntil{ 0 };                         // ...its planned landing
        Milliseconds nextHopAt = Solver::kForever;          // the next hop's planned start: the lock keeps cast-time
                                                            // spells that would end after it out (Watch, Hold)
        // ---- Blackfathom Deeps BM-B1: hop links (MechanicLinks.h; MechanicBotBrain.cpp StepLinkHop) ----
        // The bot's map's links (Links::ForMap, a static table; nullptr: none, or BossMechanics.Bots.Links.Enable 0),
        // set every brain step.
        Links::LinkMap const* linkMap = nullptr;
        // The escape's jumps, in path order (Links::HopLegs of plan.path at BeginEscape), and the one under way.
        std::vector<uint32> linkHops;
        std::size_t linkIdx = 0;
        uint8 linkStage = 0;                                // LinkStage: 0 approach, 1 run-up, 2 in the air
        uint32 linkSplineId = 0;                            // the jump's spline while in the air
        Milliseconds linkUntil{ 0 };                        // ...its planned landing
        bool linkReSolve = false;                           // a jump was refused at the take-off: solve again now
        Milliseconds clockAt{ 0 };                          // the mode clocks' last sample (0 = none yet)
        Milliseconds routeHandoffAt{ 0 };                   // a route's escape arrived: stock follow took over
        Geo::Vec3 routeHandoffGoal;                         // ...towards this goal
        // M4 WP-Q (G2): a Fallback broke a hard region; Solver::RegionRoute runs on a later brain step.
        bool regionRoutePending = false;
        Milliseconds regionRouteAskedAt{ 0 };
        Milliseconds lastRegionRouteAt{ 0 };
        uint32 regionRouteGoal = 0;                         // the RegionRoute goal to try next (m-10: one per step)
        bool regionRoute = false;                           // the escape walks a RegionRoute (its end: TargetOk)
        // Stratholme X1: the pending region route was asked by a Move that crosses a soft blocker (a walking carrier),
        // not by a Fallback: it is taken only when it crosses none.
        bool softDetour = false;
        // STAGE-M4-R-REPORT M-3: the brain left Idle and checked for a pending pull (BotBrain::EndPullOnWake); cleared
        // when it goes back to Idle.
        bool pullEndChecked = false;
        Milliseconds bandClockAt{ 0 };                      // G5: the out-of-band clock's last sample (0 = none)
        // ---- M4 WP-F2 (STAGE-M4-R2-REPORT M-1, m-2, m-6) ----
        LockRules::ChaseClock chase;                        // the lock's melee-chase refusals and the safety valve
        Milliseconds lastChaseSolveAt{ 0 };                 // the brain's recovery solve for a refused chase
        Milliseconds nextChaseSolveAt{ 0 };                 // ...none before this (one that stayed backs off)
        Milliseconds bandBlockedUntil{ 0 };                 // m-6: no band re-route found; hold, no release before
        uint32 bandBlockedBy = 0;                           // ...the hazard the motion's end failed on
        // M5 CD (C3 A): the chase valve's walk-in runs until this (0 = none): Watch, horizon capped
        // (LockRules::WalkInHorizonMs), no valve and no recovery solve meanwhile. Not a release.
        Milliseconds walkInUntil{ 0 };
        // M5 CD (C5): the last brain step the bot was within melee range of its target (band + kMeleeBandSlackYd), or
        // had no melee band (msChaseStranded, the strand route).
        Milliseconds lastInRangeAt{ 0 };
        Milliseconds lastInReachAt{ 0 };                    // Round 3 fix 2: last in cast range (ranged, healers)
        Milliseconds wakeAt{ 0 };                           // m-2: the waker's last wake (0 = none pending)
        int64 wakeLeadMs = -1;                              // ...the smallest wake-to-brain delay seen (-1 = none)

        // ---- M5 (STAGE-M5-HANDOFF §3.2, WP-D) ----
        // The active boss descriptor, its units, prisons and cast notes; WP-I/P/T bring it up to date with
        // RefreshDescriptorView (a revision compare when nothing changed) and read facts through FactsOf.
        DescriptorView descriptor;
        // WP-T: the last focus, the lower-priority and break-out clocks (MechanicBotTargets.cpp).
        TargetRules::State targets;
        // WP-I: the kick plan, the hold's inputs and the miss tracking (MechanicBotInterrupt.cpp).
        Kick::KickState kick;
        // Dire Maul BM-D2: the control plan and its counters (MechanicBotControl.cpp).
        Control::State control;
        // M5 CD (E): the waker's descriptor signatures at its last look (LockRules::SignatureWakeDue).
        uint64 kickWakeSignature = 0;
        uint64 dispelWakeSignature = 0;
        // M5 WP-F (R m-6): `boss dispel urgent` plans nothing before this (a cast it planned was refused).
        Milliseconds dispelRetryAt{ 0 };
        // Blackrock Spire WP-TS: the taunt swap decision and its counters (MechanicBotTauntSwap.cpp).
        TauntSwap::State tauntSwap;
        // Blackrock Spire WP-PS: the pass decision (throw, ready spot) and its counters (MechanicBotPass.cpp).
        Pass::BotState pass;
        // Zul'Gurub BM-Z1: the Quiet windows binding the bot and the Quiet and pledge counters (MechanicBotRaid.cpp).
        Quiet::BotState quiet;

        // ---- Gnomeregan BM-G (HANDOFF §7 #12 A, F19, F20; MechanicBotBrain.cpp ReadMoveCost) ----
        bool moveCost = false;                              // a descriptor MoveCostEntry holds for the bot this step
        Solver::RoleBand rangeBand;                         // the descriptor's preferred band for it (present: one)
        std::vector<RangeBandEntry::KeepOutCircle> rangeBandKeepOut;    // ...its clipped floor (F-2, RF-1 Minor-4)
        Milliseconds outOfBandSince{ 0 };                   // out of rangeBand since (0 = in it, or no band)
        Milliseconds lastBandAt{ 0 };                       // the last band check's role solve (0 = none)
        Milliseconds nextBandAt{ 0 };                       // ...none before this (one that found nothing backs off)
        Milliseconds moveCostDodgeUntil{ 0 };               // the lock let a stock dodge through under the move cost:
                                                            // its walk is not stopped before this

        // ---- gate ----
        bool avoidAoeByGate = false;                        // `avoid aoe` is the gate's (strip it when leaving)

        // Back to Idle; keeps the counters, the cost counters and the gate flag.
        void Reset();
    };

    // The value: one state per bot, never recalculated (ManualSetValue over a member, as LastMovementValue does).
    class MechanicBotStateValue : public ManualSetValue<MechanicBotState&>
    {
    public:
        explicit MechanicBotStateValue(PlayerbotAI* botAI)
            : ManualSetValue<MechanicBotState&>(botAI, _data, "boss mechanic state") { }

        std::string const Format() override { return ModeName(_data.mode); }

    private:
        MechanicBotState _data;
    };
}

#endif

#endif
