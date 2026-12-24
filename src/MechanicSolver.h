/*
 * mod-boss-mechanics: the bot solver (dungeon-mechanics STAGE-M2-HANDOFF §3.9).
 *
 * Pure header: no AzerothCore or playerbots includes (tests/solver_test.cpp compiles it with the host compiler). The
 * view (MechanicBotView) turns the registry into a Solver::Input for one bot; the brain (MechanicBotBrain) calls
 * Solve, PointSafe, LeaveBy and CheckPath; the lock calls CastAllowed. Bots use the registry's exact hitboxes (the
 * Shape and poses here), never the markers.
 *
 * Path validation checks every leg of the walked path, densified, against each hazard at the time the bot is there,
 * not only the corners or the end point; the target is then validated against the same safety band the brain
 * triggers on, so a bot never retreats into a spot it would immediately flee again. Both rules are adapted from
 * mod-dungeon-clear (Jared Wright, AGPL-3.0-or-later), Util/DcHazard.h, commit 7f67cb5.
 *
 * M3 (STAGE-M3-HANDOFF §3.2, §3.5) adds the player kinds on top of the hazards: regions (be inside), allies and
 * carried shapes (keep allies out of what the bot carries, picking a look-away facing), FarFrom, Freeze (HoldStill),
 * Sight and Reach (soft role terms), and Park (tank parking). TargetOk is the M3 notion of "safe"; with every M3 input
 * empty, Solve, Candidates and TargetOk give exactly the M2 results. Assignment (who soaks, the cluster leader, spread
 * slots) lives in MechanicAssign.h.
 *
 * Times are absolute GameTime milliseconds. Distances are yards; z only matters through a shape's zTolerance.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_SOLVER_H
#define MOD_BOSS_MECHANICS_MECHANIC_SOLVER_H

#include "MechanicAimOff.h"
#include "MechanicClearBehind.h"
#include "MechanicClearLine.h"
#include "MechanicDropSpot.h"
#include "MechanicGeometry.h"
#include "MechanicMath.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace BossMechanics::Solver
{
    using Ms = std::chrono::milliseconds;                  // absolute GameTime ms
    constexpr Ms kForever{ std::numeric_limits<std::int64_t>::max() / 4 };

    // How a hazard is hot over time (see the Make* helpers below for what each type means).
    enum class TimingType : std::uint8_t
    {
        Instant,        // [from, to]: resolves at from, held live to `to` (resolveAt + PostResolveHoldMs)
        Interval,       // [from, to]: persistent zone, tracked projectile; to may be kForever
        Projectile,     // computed projectile launched at `from`: per point, ProjectileHotWindows(projectile, s)
        MineArming,     // unarmed mine: detonates on anyone inside at `from` (armAt) or, when the arming update is
                        // late, at any moment up to `strictTo`; armed after, up to `to`
        MineArmed       // armed mine: [from, to], crossing allowed under `grace`
    };

    struct Timing
    {
        TimingType type = TimingType::Instant;
        Ms from{ 0 }, to{ 0 };
        ProjectileParams projectile;
        Ms grace{ 0 };
        Ms strictTo{ 0 };       // MineArming: the no-grace window is [from, max(from, strictTo)]
    };

    struct Hazard
    {
        std::uint32_t id = 0;
        Shape shape;
        std::vector<Geo::Pose> poses;       // one, or three for a turning anchor (facing -slack, 0, +slack)
        float marginYd = 0.f;               // SafetyMarginYd + drift of a moving anchor
        Timing timing;
        float driftYd = 0.f;                // the drift part of marginYd (kept by the reduced-margin pass)
        // Built by the view from other players' planned spots (M3: a carrier's circle, a Bait landing circle, an
        // avoided Soak, a Zone at its anchor's planned spot). RefreshAllies replaces these before every solve; the
        // solver treats them like any other hazard.
        bool synthetic = false;
        // Stratholme X4 (MechanicRef::Lethal, a lethal wall): never crossed. The reduced-margin pass keeps its full
        // margin, no grace crossing, and the Fallback, NoPath and FallbackHolds never take a way that enters it while
        // hot (Detail::CrossesLethal). The view makes it hot from its registration on (ViewRules::LethalTiming).
        bool lethal = false;
        // Blackrock Spire WP-RF: a rolling front (Mechanic::ConeFront / LineFront): a cone front's slice candidates
        // (Exits) and its pull toward the band's start (Detail::FrontPull) read it.
        bool front = false;
        // Blackrock Spire WP-SF: a cone front of a ring sequence whose next ring is coming (ConeFrontSpec::
        // nextTurnDeg): that ring's slice turned this far from this one's (radians, counterclockwise positive; 0: not
        // known). What a player learns of the sequence, for the bots before the next ring is shown (Detail::
        // PredictSlot).
        float nextTurn = 0.f;
        // Gnomeregan fallout fix (E, A): a standing ground zone (a persistent Zone on a fixed point: damage over time,
        // not an instant hit; never a mine, a projectile, a front, a lethal wall or a synthetic shape). A route to a
        // hard region or the melee ring (RouteParams::crossLastingMs) and the tank's drag-out (Params::dragClipMaxMs)
        // may walk through one at a cost when no clean way exists (Detail::Crossable). Every other check is unchanged.
        // Set by the view: since bot-pool-crossing A a zone whose only cost is damage is crossable by default
        // (ViewRules::CrossableByDefault); false here.
        bool crossable = false;
        // bot-pool-crossing B, a crossable zone only: the flat damage one tick deals this bot (Registry::
        // ResolveDamageFor: its role's share of the encounter's reference health; resistances and armor ignored) and
        // the tick (0: a zone that resolves once and then lingers). CrossDamage reads them.
        std::uint32_t crossTickDamage = 0;
        Ms crossTickMs{ 0 };
        // Maraudon BM-MA1 (F39, LiftForClaim): this hazard's timing before a claim window lifted it for this bot.
        // UnliftClaims restores it before the view's next player pass. Unset by default.
        std::optional<Timing> unlifted{};
    };

    struct LaneFrame
    {
        Frame frame;
        std::vector<LaneRect> rects, freeLanes;
    };

    // --------------------------------------------------------------------------------------------------------------
    // Player kinds (STAGE-M3-HANDOFF §3.2, §3.5). All empty or absent by default: M2 inputs solve as before.
    // --------------------------------------------------------------------------------------------------------------

    // Be inside `shape` at every pose in `poses`, `marginYd` inside its edge, over [from, to] (Stack, claimed Soak,
    // Spot, lane, Bait range). Hard unless `hard` is false (then a score term). The target must be reached by
    // from − marginMs; once that is out of reach (late, or a lasting region already open) the nearest way in is
    // accepted instead (arrival within the straight time to the region plus Detail::kLateSlackYd). A region whose
    // window ended (to + marginMs < now) or that has no pose is ignored.
    //
    // Uldaman BM-U (F34, the Ancient Stone Keeper's Veering Gale: two to four Hides 3 s apart, each behind its own
    // pillar): `ordered` regions are taken in turn. An ordered hard region waits while another live ordered hard
    // region's window ends before this one's opens (q.to < r.from): it is not live for the solve until then, so the
    // bot serves the earliest window, and once that one is gone (resolved, or its window over) it plans the next
    // from where it stands. Regions whose windows overlap still bind together; an unordered region never waits and
    // never makes another wait (every mechanic that does not opt in solves as before). Only regions of one
    // `orderGroup` (the view sets the mechanic's owner) order each other: one encounter's InTurn regions never wait
    // behind another's (R-2-FW n-5).
    struct Region
    {
        std::uint32_t id = 0;
        Shape shape;
        std::vector<Geo::Pose> poses;
        float marginYd = 0.f;
        Ms from{ 0 }, to{ 0 };
        bool hard = true;
        bool ordered = false;               // MechanicRef::InTurn (BM-U)
        std::uint64_t orderGroup = 0;       // ordered regions wait only within one group (the owner's guid)
        // Gnomeregan HEROIC-12 fix A (MechanicRef::MustMeet, opt-in, hard regions only): with nothing clean, the
        // Fallback ranks every candidate inside it ahead of hazard exposure, so the bot pays a fire crossing or a
        // hazard's margin band rather than miss a lethal Stack, but never sets a mine off on the way while any spot,
        // in it or out, does not; its circle also gets denser candidates (RegionCandidates). Only while it is the bot's
        // only kind of live hard region and the bot carries no live shape (Detail::MustMeetActive): a claimer of a
        // Soak without it and a RunOut or Spread carrier solve as without it; a MustMeet Soak's claim region is one
        // (Wailing Caverns CLEAR1). Off: a broken region ranks after the exposure, as it always did (Solve, the
        // Fallback).
        bool mustMeet = false;
    };

    // Another player's spot at a mechanic's judge time: a bot's planned spot, a human's current one.
    struct Ally
    {
        std::uint64_t guid = 0;
        Geo::Vec3 p;
        float slackYd = 0.f;
    };

    // A shape that moves with the bot. No counted ally may be inside it, posed at the bot's spot, at its windows
    // (allies count within marginYd + their slackYd). The target must be reached by timing.from − marginMs when that
    // is still possible. Ignored once its window ended.
    struct Carried
    {
        enum class Mode : std::uint8_t { OnBot, AimedAtBot };
        std::uint32_t id = 0;
        Shape shape;
        Mode mode = Mode::OnBot;
        Geo::Pose source;                   // AimedAtBot: the line's source; it points at the bot's spot
        bool chooseFacing = false;          // OnBot cone/line with followFacing: the solver picks the facing
        float preferredFacing = 0.f;        // ...nearest to this (radians, the bot's victim)
        float fixedFacing = 0.f;            // OnBot, !chooseFacing: the facing it will have
        float marginYd = 0.f;
        float angleMarginDeg = 10.f;        // LookAway.MarginDeg
        Timing timing;
        std::vector<std::uint32_t> allies;  // indices into Input::allies that count
    };

    struct FarFrom { bool present = false; Geo::Vec3 from; float weightPerYd = 0.5f; };
    struct Freeze { bool present = false; Ms from{ 0 }, to{ 0 }; Ms settle{ 250 }; };
    // Score: weights[i] (1 when missing) per point not in sight; only Sight::maxChecks rays per solve.
    struct Sight { std::vector<Geo::Vec3> points; std::vector<float> weights; std::uint32_t maxChecks = 8; };
    // Score: weightPerYd per yard beyond maxYd from each point.
    struct Reach { std::vector<Geo::Vec3> points; float maxYd = 0.f; float weightPerYd = 0.f; };
    // Tank parking (§3.7): the boss chases the tank from `boss` and stops `stopYd` short of it, once the tank is
    // beyond `triggerYd`; the stop must lie `depthYd` inside `zone` (inside = true) or that far outside every
    // `avoid` shape (inside = false, drag out).
    // together (WP-RF, a rolling front's safe slice: MechanicRef::ParkTogether): inside, and the tank stands in the
    // zone too (it leads the boss in) instead of outside it.
    struct Park
    {
        bool present = false, inside = true, together = false;
        Geo::Vec3 boss;
        float stopYd = 0.f, triggerYd = 0.f, depthYd = 1.f;
        Region zone;
        std::vector<Hazard> avoid;
        // Round 3 (HEROIC-3 fix 3): the group's centroid (the other members; hasGroup false: none). A drag-out's
        // candidates are scored by where the boss stops: near the group, clear of the bounds' edge (the walls) and on
        // open floor (Detail::DragScore), so the pool trail curls round the group instead of cutting it off.
        bool hasGroup = false;
        Geo::Vec3 group;
    };

    // Gnomeregan fallout fix B: the drag-out's hold cap (Park.HoldCapMs) per episode, not per hazard lifetime. A
    // fight-long pool (Viscous Fallout's Slough) used to get `cap` of drag-out per fight, ever. `since` maps each
    // lasting hazard the boss stood in (or next to) on the last drag-out step to when its episode began; `near` is
    // the ones he stands in now. Those he left drop out (his next drag-out of it is a new episode) and new ones start
    // now. Capped while the oldest live entry is more than `cap` old; once it is more than `cap` + `rearm` old the
    // episode is over and the next begins now (a drag that kept failing is tried again). `near` empty clears it all.
    inline bool DragOutCapped(std::unordered_map<std::uint32_t, Ms>& since, std::vector<std::uint32_t> const& near,
        Ms now, Ms cap, Ms rearm)
    {
        std::erase_if(since, [&near](auto const& kv)
        {
            return std::find(near.begin(), near.end(), kv.first) == near.end();
        });
        if (near.empty())
            return false;
        Ms start = now;
        for (std::uint32_t id : near)
            start = std::min(start, since.try_emplace(id, now).first->second);
        if (now - start <= cap)
            return false;
        if (rearm > Ms(0) && now - start > cap + rearm)
        {
            for (auto& kv : since)
                kv.second = now;
            return false;
        }
        return true;
    }

    struct Weights
    {
        float path = 1.f, role = 2.f, edge = 1.5f, crowd = 1.f, slackPerMs = 0.01f, stay = -1.f;
        float region = 1.5f;                // per yard short of 1 yd inside a region (RegionComfortWeight)
        // M5 CD (C3 B): per yard closer than Params::spacingYd to a standing member (Input::standing), for a bot with
        // no melee band while no hard region is live (BossMechanics.Bots.SpacingWeight; 0 = off).
        float spacing = 1.5f;
    };

    struct RoleBand
    {
        bool present = false;
        Geo::Vec3 anchor;
        float minYd = 0.f, maxYd = 0.f;
    };

    struct Params
    {
        Ms startDelay{ 150 }, marginMs{ 300 }, horizon{ 10000 }, graceMargin{ 250 }, holdCap{ 3000 };
        float gridStepYd = 2.f;
        std::uint32_t maxCandidates = 400, maxPathChecks = 8;
        Weights w;
        // Reduced-margin pass (tried after the clean pass at the full margin, before a grace crossing): every hazard
        // margin becomes its drift + this (never below kMinTightMarginYd), so a bot can slip through a gap narrower
        // than two full margins. Time margins (marginMs) are not reduced.
        float tightMarginYd = 0.25f;
        // Walkability probes (PathOracle::Walkable) per solve; past this the oracle is asked for paths unprobed.
        std::uint32_t maxProbes = 64;
        // Re-route: a target must be at least this much closer to the role anchor (the motion's end) than the bot,
        // so a clean pass never settles for a spot that makes no progress while a later pass could pass the hazard.
        float rerouteGainYd = 1.f;
        // The slot ring (M3): with a carried circle and a role band, 16 candidates on the band's outer radius. Only
        // a test switches it off (to prove it is needed).
        bool slotRing = true;
        // Entry points round a circle region's edge (M4 WP-Q, Detail::kRegionEdgeArcDeg). Only a test switches them
        // off (to prove they are needed).
        bool regionEdgeArcs = true;
        // The pocket pass (Stratholme SWEEP-2 D6): when the clean, reduced-margin and grace passes find nothing,
        // points round the free edge of every circle and donut hazard within reach (Detail::HazardEdgeCandidates)
        // get one more clean pass before the Fallback, on what the clean pass left of maxPathChecks. It finds the
        // small safe pocket between overlapping hazards (Jandice's decoy sigil) that the rings around the bot hit
        // only by chance. A test switches it off to reproduce the solver as it was.
        bool hazardEdgeArcs = true;
        // M5 CD (C3 B): the spacing term's radius. The barrage's largest circle and Spread are 6 yd, and a donut's
        // ring reaches its hole from 3-8 yd: two ranged bots inside this of each other are both caught by one shot.
        float spacingYd = 6.f;
        // Blackrock Spire F-3: the walk (Detail::WalkPath) checks each sample over [t - earlyMs, t], t its planned
        // time: a bot that leaves sooner than planned reaches it that much early. 0 = the planned time only. Only the
        // Fallback's exact walk sets it, with a wall in the view (Solve, Detail::kSweepLagMs).
        Ms earlyMs{ 0 };
        // Gnomeregan fallout fix A: the drag-out's wide pass (Detail::DragWideCandidates: the boss's stop on rings
        // round him out to the last of kDragWideRadii, clear of every lasting hazard) when the clean, reduced-margin,
        // grace and pocket passes found nothing for a drag-out. Only a test switches it off (the solver as it was).
        bool dragWide = true;
        // ...and, nothing clean there either, the drag-out clip: a clean tank spot whose boss stop is outside every
        // pool (it may graze the depthYd band), reached through crossable hazards for at most this long (the path's
        // time inside them). 0 = off (the default here, like RouteParams::crossLastingMs; the view sets
        // BossMechanics.Bots.Park.ClipMaxMs, 2000).
        Ms dragClipMaxMs{ 0 };
        // bot-pool-crossing B: with the gate on, a clip is taken only when its path's tick damage (CrossDamage) is at
        // most dragClipSpareHealth (the tank's health above Route.CrossMinHealthPct; negative: under it, so only a
        // zone that deals nothing may be crossed). Off here; the brain sets it before every solve.
        bool dragClipHealthGate = false;
        std::int64_t dragClipSpareHealth = 0;
        // Round 3 (HEROIC-3 fix 3): a drag-out's score term (Detail::DragScore). Only a test switches it off.
        bool dragSteer = true;
    };

    // Molten Core BM-MC1 (F17, MechanicClearBehind.h): a flight the bot is due: at landAt it goes spec.yards straight
    // away from `source`, from wherever it then stands. Never a hazard and never hard: a cost on where the bot stands
    // (Detail::ThrowCost, Detail::ScoreFlights). No mechanic with ClearBehind: Input::throws is empty and no term, no
    // candidate and no oracle call is added.
    struct Throw
    {
        std::uint32_t id = 0;
        Geo::Vec3 source;
        Ms landAt{ 0 };                 // when it leaves the ground (the mechanic's resolve)
        BossMechanics::ClearBehind::Spec spec;
        // Only a bot inside this shape then is sent; false: the bot is, wherever it stands (it carries the shape).
        bool shaped = false;
        Shape hit;
        Geo::Pose hitPose;
        std::vector<BossMechanics::ClearBehind::Circle> circles;    // pools, traps and patches there at the flight
        std::vector<Hazard> shapes;     // ...those that are no circle (their margin is not used)
    };

    struct Input
    {
        Geo::Vec3 bot;
        float speed = 7.f;                  // yd/s
        Ms now{ 0 };
        std::vector<Hazard> hazards;
        std::vector<LaneFrame> lanes;
        RoleBand role;
        std::vector<Geo::Vec3> crowd;       // other bots' targets
        // M5 CD (C3 B): where every other group member will stand: its plan target in Escape, Hold or Freeze, else
        // its position (a bot in Idle or Watch, a human). The spacing term (Weights::spacing) keeps a bot with no
        // melee band Params::spacingYd away from them; the crowd term (2.5 yd, escape targets only) stays.
        std::vector<Geo::Vec3> standing;
        Params params;
        // The bot's spot is safe but its current motion (follow, chase) is not: solve anyway, without the bot's own
        // spot as a candidate and only with targets params.rerouteGainYd closer to the role anchor (the motion's
        // end), so the anchor pulls it around the hazard.
        bool reroute = false;

        // Player kinds (M3).
        std::vector<Region> regions;
        std::vector<Ally> allies;
        std::vector<Carried> carried;
        // Stratholme X1: other players' carried shapes at their live spots (a Spread/RunOut carrier still walking to
        // its planned spot). Soft blockers for the route search only (MechanicRoute.h: a crossing cost per cell, never
        // a block) and SoftCrossed; Solve and every other check ignore them.
        std::vector<Hazard> softHazards;
        FarFrom far;
        Freeze freeze;
        Sight sight;
        Reach reach;
        Park park;
        // Stratholme X2: the drop spot rule of a carried shape (MechanicDropSpot.h): score terms and candidates.
        Drop drop;
        // Stratholme F-1b: hard spot bounds (MechanicDropSpot.h, Bounds): every set holds a moved-to target (and, with
        // pathInside, its path); a parked boss's stop too (ParkOk). Empty = anywhere.
        std::vector<Bounds> bounds;
        // Slot ring rotation: slot × 360° / slotCount (Assign::SlotOf among the carriers; 0 = no rotation).
        std::uint32_t slot = 0, slotCount = 0;
        // Solve even when the bot's spot passes TargetOk (a role move: healer sight, reach): the spot competes as an
        // ordinary candidate (with Weights::stay) and wins as Safe. Ignored while frozen and under `reroute`.
        bool roleSolve = false;
        // Gnomeregan BM-G (a MoveCostEntry holds for the bot: Static): the shortest way out. The score drops the role
        // band, spacing, sight and reach terms and weighs the walk Detail::kMoveCostPathWeight times; the hazards,
        // regions, carried shapes and every other term stay (Detail::Score, Solve).
        bool moveCost = false;
        // Molten Core BM-MC1 (F17): the flights the bot is due, the earliest first (at most ClearBehind::kMaxThrows).
        std::vector<Throw> throws;
    };

    // Walkable path from `from` to `to`: `out` gets the corner points, from the start (or its first corner) to the
    // end with its real z. The end may differ from `to` (the walkable point the oracle found for it): the solver
    // validates and scores the real end. false = no path (the candidate is skipped).
    //
    // Walkable is a cheap probe the solver runs before it spends a path check on a candidate: false = `p` is not on
    // walkable ground (inside a wall or a pillar; skipped, no path check spent); true may move `p` onto the walkable
    // surface (a snap, with its real z). The default knows no geometry: everything is walkable, unchanged.
    class PathOracle
    {
    public:
        virtual ~PathOracle() = default;
        virtual bool Find(Geo::Vec3 const& from, Geo::Vec3 const& to, std::vector<Geo::Vec3>& out) = 0;
        virtual bool Walkable(Geo::Vec3& /*p*/) { return true; }
        // The straight walk from `from` to `to` stays on the walkable ground (no gap, no drop); moves `to` onto it.
        // Only the NoPath escape asks (it has no real path to walk). The navmesh ray is far cheaper than Find.
        virtual bool Straight(Geo::Vec3 const& /*from*/, Geo::Vec3& to) { return Walkable(to); }
        // Line of sight between two points (the glue lifts both ends by their collision height). Only Sight asks.
        virtual bool InSight(Geo::Vec3 const& /*from*/, Geo::Vec3 const& /*to*/) { return true; }
        // Molten Core BM-MC1 (F20): where a flight from `from` straight away from `source` ends: how far it gets and on
        // what ground. The default knows no geometry: the whole way, on dry floor. Only ScoreFlights and the brain's
        // re-check ask, and only for a bot with a Throw.
        virtual BossMechanics::ClearBehind::Probe Fly(Geo::Vec3 const& from, Geo::Vec3 const& source,
            BossMechanics::ClearBehind::Spec const& spec)
        {
            BossMechanics::ClearBehind::Probe p;
            p.yards = spec.yards;
            p.end = BossMechanics::ClearBehind::Along(source, from, spec.yards);
            return p;
        }
    };

    enum class Outcome : std::uint8_t
    {
        Safe,           // the bot's spot is safe over the horizon
        Move,           // a clean path to a safe target
        GraceMove,      // as Move, but crossing armed mines under their grace
        Fallback,       // nothing clean: the least bad target, by the oracle's path
        NoPath          // nothing clean and no oracle path: straight to the nearest exit the ground reaches, else stay
    };

    // Why the validation passes rejected what they tried (counts per attempt; a later pass re-tries the paths an
    // earlier one found). Plain counters, kept on every solve; the brain logs them with BossMechanics.Bots.Debug = 1.
    struct SolveStats
    {
        std::uint32_t kept = 0;             // candidates past the straight-line pre-filter (full margin)
        std::uint32_t probes = 0;           // walkability probes run
        std::uint32_t offMesh = 0;          // ...that found no walkable ground (no path check spent)
        std::uint32_t snapped = 0;          // ...that moved the candidate onto the walkable surface
        std::uint32_t noPath = 0;           // oracle path calls that returned no path
        std::uint32_t endUnsafe = 0;        // the snapped point or the path's real end is not safe at its arrival
        std::uint32_t crossStart = 0;       // a path was found, it fails inside a hazard that holds the bot
        std::uint32_t crossOther = 0;       // ...inside another hazard
        std::uint32_t budgetStops = 0;      // validation passes cut short by maxPathChecks
        std::uint32_t outOfBounds = 0;      // F-1b: a target or its path outside the hard bounds (Input::bounds)
        std::uint32_t exitLines = 0;        // NoPath: straight lines to an exit (or the candidate) asked of the oracle
        std::uint32_t exitRefused = 0;      // ...refused: they leave the walkable ground or the hard bounds
        std::uint32_t lethalSkipped = 0;    // X4: Fallback/NoPath candidates or paths dropped for crossing a lethal
        // M4 cost (D9): lane-frame candidates in the candidate list, and the oracle path calls spent on them.
        std::uint32_t laneCandidates = 0;
        std::uint32_t lanePathChecks = 0;
        // Stratholme SWEEP-2 D6: the pocket pass's hazard-edge candidates (after the dedup and the cap) and the
        // oracle path calls it spent (part of Plan::pathChecks).
        std::uint32_t pocketCandidates = 0;
        std::uint32_t pocketPathChecks = 0;
        // Gnomeregan fallout fix A: the drag-out's wide-pass candidates (after the dedup) and the clip's oracle walks.
        std::uint32_t dragWideCandidates = 0;
        std::uint32_t dragClipTries = 0;
        std::uint32_t dragClipHealthRefused = 0;    // bot-pool-crossing B: clips dropped for their tick damage
        std::uint32_t flightChecks = 0;     // Molten Core BM-MC1: PathOracle::Fly calls (ScoreFlights)
        std::uint8_t pass = 0;              // what found the plan: 1 clean, 2 clean at the reduced margin, 3 grace,
                                            // 4 the pocket pass (clean, on the hazards' edges), 5 the drag-out's
                                            // wide pass (clean), 6 the drag-out clip (a Fallback, Plan::crossMs)

        void Add(SolveStats const& o)       // sums the counters (not `pass`)
        {
            kept += o.kept;
            probes += o.probes;
            offMesh += o.offMesh;
            snapped += o.snapped;
            noPath += o.noPath;
            endUnsafe += o.endUnsafe;
            crossStart += o.crossStart;
            crossOther += o.crossOther;
            budgetStops += o.budgetStops;
            outOfBounds += o.outOfBounds;
            exitLines += o.exitLines;
            exitRefused += o.exitRefused;
            lethalSkipped += o.lethalSkipped;
            laneCandidates += o.laneCandidates;
            lanePathChecks += o.lanePathChecks;
            pocketCandidates += o.pocketCandidates;
            pocketPathChecks += o.pocketPathChecks;
            dragWideCandidates += o.dragWideCandidates;
            dragClipTries += o.dragClipTries;
            dragClipHealthRefused += o.dragClipHealthRefused;
            flightChecks += o.flightChecks;
        }
    };

    struct Plan
    {
        Outcome outcome = Outcome::Safe;
        Geo::Vec3 target;
        std::vector<Geo::Vec3> path;
        Ms arriveAt{ 0 };
        Ms holdUntil{ 0 };
        float score = 0.f;
        std::vector<std::uint32_t> answers;
        std::uint32_t candidates = 0, pathChecks = 0;
        SolveStats stats;
        // M3: the facing a chooseFacing carried shape needs at the target (radians, (-pi, pi]).
        bool hasFacing = false;
        float facing = 0.f;
        std::vector<Geo::Vec3> waypoints;   // Route only (MechanicRoute.h)
        std::uint32_t violated = 0;         // hard regions + carried shapes the plan breaks (Fallback only)
        std::uint32_t sightChecks = 0;      // InSight rays spent
        // Fallback and NoPath only (M4 §3.7): time the path spends inside an exact hitbox (drift kept, no yard or time
        // margin) while one of its windows is open, from now. 0 = a "clear" fallback.
        Ms exposure{ 0 };
        // Blackrock Spire WP-RF: a Fallback chosen with a front in the view: when the target's first window opens
        // (the ranking's latest-first key). FallbackHolds judges the end up to this, not the horizon (the first slot
        // of two fronts is not clean through the second; it is the plan). kForever: not set.
        Ms clearUntil = kForever;
        // Gnomeregan fallout fix (E, A): a plan that walks through crossable hazards (Hazard::crossable) on purpose (a
        // crossing route, a drag-out clip): its time inside them while hot, exact hitboxes. 0 = a clean plan. The
        // brain re-checks the rest of such a plan without the crossable hazards (WithoutCrossable).
        Ms crossMs{ 0 };
    };

    struct PathCheck
    {
        bool ok = false;
        Ms arriveAt{ 0 };
        Ms timeInsideHot{ 0 };
        std::uint32_t firstHit = 0;
    };

    // --------------------------------------------------------------------------------------------------------------
    // Timing helpers (what the view builds)
    // --------------------------------------------------------------------------------------------------------------

    // Plain Zone: hot from resolveAt, held live for `hold` (PostResolveHoldMs) because it resolves on a later tick.
    inline Timing MakeInstant(Ms resolveAt, Ms hold)
    {
        Timing t;
        t.type = TimingType::Instant;
        t.from = resolveAt;
        t.to = resolveAt + std::max(Ms(0), hold);
        return t;
    }

    // Persistent zone or tracked projectile: hot over [from, to].
    inline Timing MakeInterval(Ms from, Ms to)
    {
        Timing t;
        t.type = TimingType::Interval;
        t.from = from;
        t.to = to;
        return t;
    }

    // Computed projectile launched at resolveAt.
    inline Timing MakeProjectile(ProjectileParams const& params, Ms resolveAt)
    {
        Timing t;
        t.type = TimingType::Projectile;
        t.from = resolveAt;
        t.projectile = params;
        t.to = resolveAt + ProjectileDuration(params);
        return t;
    }

    // Unarmed mine: anyone inside at armAt detonates it; afterwards it is an armed mine up to expireAt.
    inline Timing MakeMineArming(Ms armAt, Ms expireAt, Ms grace)
    {
        Timing t;
        t.type = TimingType::MineArming;
        t.from = armAt;
        t.to = expireAt;
        t.grace = grace;
        return t;
    }

    // Armed mine.
    inline Timing MakeMineArmed(Ms armAt, Ms expireAt, Ms grace)
    {
        Timing t;
        t.type = TimingType::MineArmed;
        t.from = armAt;
        t.to = expireAt;
        t.grace = grace;
        return t;
    }

    // --------------------------------------------------------------------------------------------------------------
    // Internals
    // --------------------------------------------------------------------------------------------------------------
    namespace Detail
    {
        constexpr float kInf = std::numeric_limits<float>::infinity();
        constexpr float kStepYd = 0.5f;             // path densification and candidate dedup
        constexpr float kExitPushYd = 0.5f;         // exits sit this far beyond marginYd
        constexpr float kArriveSlackMs = 400.f;     // slack term: penalise arriving closer than this to a window
        constexpr float kEdgeComfortYd = 2.f;
        constexpr float kCrowdComfortYd = 2.5f;
        constexpr float kNoPendingReachYd = 20.f;
        constexpr float kMinReachYd = 3.f;
        constexpr float kFreeLaneStepYd = 2.f;
        constexpr std::array<float, 6> kRingRadii{ 3.f, 6.f, 9.f, 12.f, 16.f, 20.f };
        constexpr std::uint32_t kRingBearings = 16;
        constexpr std::uint32_t kFallbackScans = 32;     // fallback: straight-line time-inside scans per solve
        // Blackrock Spire F-3: one map update. The registry hits a player the band passed over since the previous
        // update (MechanicRegistry.cpp StepProjectile, SweptBands), so a step in behind a passing band needs this much
        // more than the exact hitbox.
        constexpr Ms kSweepLagMs{ 100 };
        // Blackrock Spire F-3b (R-3 m-1): the wall Fallback's own-gap spots, this near the bot (Solve, step 4).
        constexpr float kWallGapNearYd = 20.f;
        // The pocket pass (Params::hazardEdgeArcs): bearings round each hazard edge (15 deg: 2.6 yd apart on a 10 yd
        // edge, inside a 2.3 yd pocket's width plus its margins), and at most this many points per solve, nearest
        // first.
        constexpr std::uint32_t kPocketBearings = 24;
        constexpr std::uint32_t kMaxPocketCandidates = 240;

        inline float Speed(Input const& in)
        {
            return std::max(0.1f, in.speed);
        }

        inline Ms TravelMs(float yd, float speed)
        {
            return Ms(static_cast<std::int64_t>(std::lround(yd / std::max(0.1f, speed) * 1000.f)));
        }

        inline float Dist2(Geo::Vec3 const& a, Geo::Vec3 const& b)
        {
            return Geo::Dist2d(a.x, a.y, b.x, b.y);
        }

        inline float Dist3(Geo::Vec3 const& a, Geo::Vec3 const& b)
        {
            return std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (b.z - a.z) * (b.z - a.z));
        }

        inline float SegmentDistance(float px, float py, float ax, float ay, float bx, float by)
        {
            float const vx = bx - ax;
            float const vy = by - ay;
            float const l2 = vx * vx + vy * vy;
            float u = l2 > 0.f ? ((px - ax) * vx + (py - ay) * vy) / l2 : 0.f;
            u = std::clamp(u, 0.f, 1.f);
            return std::hypot(px - (ax + u * vx), py - (ay + u * vy));
        }

        inline float PathLength(std::vector<Geo::Vec3> const& path)
        {
            float len = 0.f;
            for (std::size_t i = 1; i < path.size(); ++i)
                len += Dist3(path[i - 1], path[i]);
            return len;
        }

        // Projectile params as the solver sees them: the body is widened by the hazard's margin.
        inline ProjectileParams WidenedProjectile(Hazard const& h)
        {
            ProjectileParams p = h.timing.projectile;
            p.halfLength += h.marginYd;
            return p;
        }

        // Latest moment the hazard is hot anywhere (window end, before marginMs).
        inline Ms HazardEnd(Hazard const& h)
        {
            switch (h.timing.type)
            {
                case TimingType::Projectile:
                    return h.timing.from + ProjectileDuration(WidenedProjectile(h));
                default:
                    return std::max(h.timing.from, h.timing.to);
            }
        }

        // Persistent and armed hazards: their hold is capped by holdCap.
        inline bool IsLasting(Hazard const& h)
        {
            return h.timing.type == TimingType::Interval || h.timing.type == TimingType::MineArming
                || h.timing.type == TimingType::MineArmed;
        }

        inline bool Meets(HotWindow const& w, Ms widen, Ms lo, Ms hi)
        {
            return w.from - widen <= hi && w.to + widen >= lo;
        }
    }

    // --------------------------------------------------------------------------------------------------------------
    // Geometry
    // --------------------------------------------------------------------------------------------------------------

    // Signed horizontal distance from p to the shape's boundary: < 0 inside, > 0 outside. +inf when p is on another
    // floor (|dz| > zTolerance).
    inline float SignedDistance(Shape const& shape, Geo::Pose const& pose, Geo::Vec3 const& p)
    {
        if (std::fabs(p.z - pose.z) > shape.zTolerance + Geo::kEdgeEpsilon)
            return Detail::kInf;

        float const dx = p.x - pose.x;
        float const dy = p.y - pose.y;
        float const d = std::hypot(dx, dy);

        switch (shape.type)
        {
            case ShapeType::Circle:
                return d - shape.radius;
            case ShapeType::Donut:
            {
                if (d >= shape.radius)
                    return d - shape.radius;
                if (d <= shape.inner)
                    return shape.inner - d;
                return -std::min(d - shape.inner, shape.radius - d);
            }
            case ShapeType::Cone:
            {
                float const len = shape.length;
                if (shape.angleDeg >= 360.f)
                    return d - len;
                float const f = Geo::ShapeFacing(shape, pose);
                float const half = Geo::DegToRad(shape.angleDeg) * 0.5f;
                float const ax = std::cos(f + half) * len;
                float const ay = std::sin(f + half) * len;
                float const bx = std::cos(f - half) * len;
                float const by = std::sin(f - half) * len;
                float const edges = std::min(Detail::SegmentDistance(dx, dy, 0.f, 0.f, ax, ay),
                    Detail::SegmentDistance(dx, dy, 0.f, 0.f, bx, by));
                bool const withinAngle = d < 1e-6f || std::fabs(Geo::WrapPi(std::atan2(dy, dx) - f)) <= half;
                if (withinAngle && d <= len)
                    return -std::min(len - d, edges);
                if (withinAngle)
                    return std::min(edges, d - len);
                return edges;
            }
            case ShapeType::Line:
            {
                if (shape.length <= shape.excludeStart || shape.width <= 0.f)
                    return Detail::kInf;
                Geo::LineCoords const c = Geo::ToLineCoords(shape, pose, p);
                float const cs = (shape.excludeStart + shape.length) * 0.5f;
                float const hs = (shape.length - shape.excludeStart) * 0.5f;
                float const qs = std::fabs(c.s - cs) - hs;
                float const qt = std::fabs(c.t) - shape.width * 0.5f;
                float const outside = std::hypot(std::max(qs, 0.f), std::max(qt, 0.f));
                return outside + std::min(std::max(qs, qt), 0.f);
            }
        }
        return Detail::kInf;
    }

    namespace Detail
    {
        // A shape posed once with its trigonometry done (STAGE-M3-F: CheckPath and the route grid test many points
        // against the same pose). FrameSd equals SignedDistance up to float rounding; z is the caller's.
        struct PoseFrame
        {
            Geo::Pose pose;
            float ux = 1.f, uy = 0.f;           // cone and line axis (unit)
            float ax = 0.f, ay = 0.f;           // cone edge ends, relative to the apex
            float bx = 0.f, by = 0.f;
            float cosHalf = 1.f;
        };

        inline PoseFrame PrepareFrame(Shape const& s, Geo::Pose const& pose)
        {
            PoseFrame r;
            r.pose = pose;
            float const f = Geo::ShapeFacing(s, pose);
            r.ux = std::cos(f);
            r.uy = std::sin(f);
            if (s.type == ShapeType::Cone && s.angleDeg < 360.f)
            {
                float const half = Geo::DegToRad(s.angleDeg) * 0.5f;
                r.cosHalf = std::cos(half);
                r.ax = std::cos(f + half) * s.length;
                r.ay = std::sin(f + half) * s.length;
                r.bx = std::cos(f - half) * s.length;
                r.by = std::sin(f - half) * s.length;
            }
            return r;
        }

        // Squared distance from (px, py) to the segment (0, 0) - (bx, by).
        inline float SegmentDist2FromOrigin(float px, float py, float bx, float by)
        {
            float const l2 = bx * bx + by * by;
            float const u = l2 > 0.f ? std::clamp((px * bx + py * by) / l2, 0.f, 1.f) : 0.f;
            float const ex = px - u * bx;
            float const ey = py - u * by;
            return ex * ex + ey * ey;
        }

        inline float FrameSd(Shape const& s, PoseFrame const& r, float dx, float dy)
        {
            switch (s.type)
            {
                case ShapeType::Circle:
                    return std::sqrt(dx * dx + dy * dy) - s.radius;
                case ShapeType::Donut:
                {
                    float const d = std::sqrt(dx * dx + dy * dy);
                    if (d >= s.radius)
                        return d - s.radius;
                    if (d <= s.inner)
                        return s.inner - d;
                    return -std::min(d - s.inner, s.radius - d);
                }
                case ShapeType::Cone:
                {
                    float const d = std::sqrt(dx * dx + dy * dy);
                    if (s.angleDeg >= 360.f)
                        return d - s.length;
                    float const edges = std::sqrt(std::min(SegmentDist2FromOrigin(dx, dy, r.ax, r.ay),
                        SegmentDist2FromOrigin(dx, dy, r.bx, r.by)));
                    bool const withinAngle = d < 1e-6f || dx * r.ux + dy * r.uy >= d * r.cosHalf;
                    if (withinAngle && d <= s.length)
                        return -std::min(s.length - d, edges);
                    if (withinAngle)
                        return std::min(edges, d - s.length);
                    return edges;
                }
                case ShapeType::Line:
                {
                    if (s.length <= s.excludeStart || s.width <= 0.f)
                        return kInf;
                    float const ls = dx * r.ux + dy * r.uy;
                    float const lt = -dx * r.uy + dy * r.ux;
                    float const cs = (s.excludeStart + s.length) * 0.5f;
                    float const hs = (s.length - s.excludeStart) * 0.5f;
                    float const qs = std::fabs(ls - cs) - hs;
                    float const qt = std::fabs(lt) - s.width * 0.5f;
                    float const ox = std::max(qs, 0.f);
                    float const oy = std::max(qt, 0.f);
                    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qs, qt), 0.f);
                }
            }
            return kInf;
        }

        // Within (below) over prepared frames of h's poses.
        inline bool WithinFrames(Hazard const& h, PoseFrame const* frames, std::size_t count, Geo::Vec3 const& p,
            float* sdOut)
        {
            float const reach = Geo::Bounds(h.shape) + h.marginYd + 0.01f;
            float best = kInf;
            for (std::size_t k = 0; k < count; ++k)
            {
                Geo::Pose const& pose = frames[k].pose;
                if (std::fabs(p.z - pose.z) > h.shape.zTolerance + Geo::kEdgeEpsilon)
                    continue;
                float const dx = p.x - pose.x;
                float const dy = p.y - pose.y;
                if (dx * dx + dy * dy > reach * reach)
                    continue;
                best = std::min(best, FrameSd(h.shape, frames[k], dx, dy));
            }
            *sdOut = best;
            return best <= h.marginYd;
        }

        // Does any pose of h put p within marginYd? Returns the smallest signed distance (minus margin when inside).
        inline bool Within(Hazard const& h, Geo::Vec3 const& p, float* sdOut = nullptr)
        {
            float const reach = Geo::Bounds(h.shape) + h.marginYd;
            float best = kInf;
            for (Geo::Pose const& pose : h.poses)
            {
                float const dx = p.x - pose.x;
                float const dy = p.y - pose.y;
                if (dx * dx + dy * dy > (reach + 0.01f) * (reach + 0.01f))
                    continue;
                best = std::min(best, SignedDistance(h.shape, pose, p));
            }
            if (sdOut)
                *sdOut = best;
            return best <= h.marginYd;
        }

        // Calls f(HotWindow) for every window of h at p (absolute times, not widened). Nothing when p is not within
        // any pose (plus margin). A projectile gives the windows of every pose that holds p, each with its own s.
        // knownWithin: the caller already checked Within(h, p) (skips the repeat for non-projectiles).
        template <class F>
        void ForEachWindow(Hazard const& h, Geo::Vec3 const& p, F&& f, bool knownWithin = false)
        {
            Timing const& t = h.timing;
            if (t.type != TimingType::Projectile)
            {
                if (!knownWithin && !Within(h, p))
                    return;
                switch (t.type)
                {
                    case TimingType::Instant:
                    case TimingType::Interval:
                        f(HotWindow{ t.from, std::max(t.from, t.to), 0, false });
                        return;
                    case TimingType::MineArming:
                        f(HotWindow{ t.from, std::max(t.from, t.strictTo), 0, false });
                        if (t.to > t.from)
                            f(HotWindow{ t.from, t.to, 0, true });
                        return;
                    case TimingType::MineArmed:
                        f(HotWindow{ t.from, std::max(t.from, t.to), 0, true });
                        return;
                    default:
                        return;
                }
            }

            ProjectileParams const params = WidenedProjectile(h);
            float const reach = Geo::Bounds(h.shape) + h.marginYd;
            for (Geo::Pose const& pose : h.poses)
            {
                float const dx = p.x - pose.x;
                float const dy = p.y - pose.y;
                if (dx * dx + dy * dy > (reach + 0.01f) * (reach + 0.01f))
                    continue;
                if (SignedDistance(h.shape, pose, p) > h.marginYd)
                    continue;
                float const s = ProjectileS(h.shape, pose, p);     // WP-RF: radial for a rolling cone front
                for (HotWindow w : ProjectileHotWindows(params, s))
                {
                    w.from += t.from;
                    w.to += t.from;
                    f(w);
                }
            }
        }

        // Is h hot at p at some moment of [lo, hi] (windows widened by `widen`)? Sets *grace when every meeting window
        // allows a grace crossing, *openSince to the earliest meeting window's start.
        inline bool HotOver(Hazard const& h, Geo::Vec3 const& p, Ms lo, Ms hi, Ms widen, bool* graceOnly = nullptr,
            Ms* openSince = nullptr, bool knownWithin = false)
        {
            bool hot = false;
            bool onlyGrace = true;
            Ms since = kForever;
            ForEachWindow(h, p, [&](HotWindow const& w)
            {
                if (!Meets(w, widen, lo, hi))
                    return;
                hot = true;
                onlyGrace = onlyGrace && w.graceAllowed;
                since = std::min(since, w.from);
            }, knownWithin);
            if (graceOnly)
                *graceOnly = hot && onlyGrace;
            if (openSince)
                *openSince = since;
            return hot;
        }
    }

    // The windows of h at p, absolute, not widened. Empty = never hot there.
    inline std::vector<HotWindow> WindowsAt(Hazard const& h, Geo::Vec3 const& p)
    {
        std::vector<HotWindow> out;
        Detail::ForEachWindow(h, p, [&out](HotWindow const& w) { out.push_back(w); });
        return out;
    }

    // Is p safe over [from, to]? Unsafe when some hazard holds p (within its margin) during a window widened by
    // marginMs on both ends. `firstHit` gets the first offending hazard id.
    inline bool PointSafe(Input const& in, Geo::Vec3 const& p, Ms from, Ms to, std::uint32_t* firstHit = nullptr)
    {
        for (Hazard const& h : in.hazards)
        {
            if (Detail::HotOver(h, p, from, to, in.params.marginMs))
            {
                if (firstHit)
                    *firstHit = h.id;
                return false;
            }
        }
        if (firstHit)
            *firstHit = 0;
        return true;
    }

    // The latest moment the bot may start leaving p: for each hazard holding p with a window that has not ended, the
    // window start − marginMs − startDelay − the straight-line time to its edge (plus margin). kForever if none.
    // ≤ now means "leave now" (a window is already open or the escape no longer fits).
    inline Ms LeaveBy(Input const& in, Geo::Vec3 const& p)
    {
        Ms best = kForever;
        for (Hazard const& h : in.hazards)
        {
            float sd = Detail::kInf;
            if (!Detail::Within(h, p, &sd))
                continue;
            Ms const escape = in.params.startDelay
                + Detail::TravelMs(std::max(0.f, h.marginYd - sd) + Detail::kExitPushYd, Detail::Speed(in));
            Detail::ForEachWindow(h, p, [&](HotWindow const& w)
            {
                if (w.to + in.params.marginMs < in.now)
                    return;
                best = std::min(best, w.from - in.params.marginMs - escape);
            });
        }
        return best;
    }

    // Does a cast of castTime started at now finish before leaveBy − marginMs?
    inline bool CastAllowed(Ms now, Ms castTime, Ms leaveBy, Ms marginMs)
    {
        if (leaveBy >= kForever)
            return true;
        return now + castTime <= leaveBy - marginMs;
    }

    // --------------------------------------------------------------------------------------------------------------
    // Player kinds (M3): regions, carried shapes, freeze, parking
    // --------------------------------------------------------------------------------------------------------------
    namespace Detail
    {
        constexpr float kLateSlackYd = 3.f;         // a late region or carrier: arrival within the straight time + this
        constexpr float kFacingStep = 1e-3f;        // a free facing sits this far (radians) beyond a blocked arc

        inline bool HasPlayerKinds(Input const& in)
        {
            return !in.regions.empty() || !in.carried.empty() || in.freeze.present || in.park.present
                || BossMechanics::DropSpot::AnyStrict(in.bounds);   // WP-DS: strict bounds
        }

        // The hazard horizon: a pending freeze extends it to the window's end (a Zone landing while frozen counts).
        inline Ms EffectiveHorizon(Input const& in, Ms horizonEnd)
        {
            return in.freeze.present ? std::max(horizonEnd, in.freeze.to) : horizonEnd;
        }

        // Frozen: from freeze.from − settle on, Solve never moves the bot.
        inline bool Frozen(Input const& in)
        {
            return in.freeze.present && in.now >= in.freeze.from - in.freeze.settle && in.now <= in.freeze.to;
        }

        // Largest signed distance over the poses (≤ −margin = inside every pose by the margin). +inf without poses.
        inline float RegionSd(Shape const& shape, std::vector<Geo::Pose> const& poses, Geo::Vec3 const& p)
        {
            if (poses.empty())
                return kInf;
            float worst = -kInf;
            for (Geo::Pose const& pose : poses)
                worst = std::max(worst, SignedDistance(shape, pose, p));
            return worst;
        }

        // Smallest signed distance over the poses (> m = outside every pose by m).
        inline float MinSd(Shape const& shape, std::vector<Geo::Pose> const& poses, Geo::Vec3 const& p)
        {
            float best = kInf;
            for (Geo::Pose const& pose : poses)
                best = std::min(best, SignedDistance(shape, pose, p));
            return best;
        }

        // Live by its own window: posed, and not yet over (to + marginMs >= now).
        inline bool RegionOpen(Input const& in, Region const& r)
        {
            return !r.poses.empty() && r.to + in.params.marginMs >= in.now;
        }

        // BM-U (F34): an ordered hard region waits behind another open ordered hard region of its group whose window
        // ends before this one's opens.
        inline bool RegionWaits(Input const& in, Region const& r)
        {
            if (!r.ordered || !r.hard)
                return false;
            for (Region const& q : in.regions)
                if (&q != &r && q.ordered && q.hard && q.orderGroup == r.orderGroup && q.to < r.from
                    && RegionOpen(in, q))
                    return true;
            return false;
        }

        inline bool RegionLive(Input const& in, Region const& r)
        {
            return RegionOpen(in, r) && !RegionWaits(in, r);
        }

        inline bool InsideRegion(Region const& r, Geo::Vec3 const& p)
        {
            return RegionSd(r.shape, r.poses, p) <= -r.marginYd;
        }

        // The latest arrival a region accepts: from − marginMs, or, once that is out of reach, the straight time to
        // its margin edge from the bot plus kLateSlackYd.
        inline Ms RegionDue(Input const& in, Region const& r)
        {
            float const sd = RegionSd(r.shape, r.poses, in.bot);
            float const way = std::isfinite(sd) ? std::max(0.f, sd + r.marginYd) : 0.f;
            Ms const earliest = in.now + in.params.startDelay + TravelMs(way + kLateSlackYd, Speed(in));
            return std::max(r.from - in.params.marginMs, earliest);
        }

        inline bool RegionOk(Input const& in, Region const& r, Geo::Vec3 const& p, Ms arrival)
        {
            return InsideRegion(r, p) && arrival <= RegionDue(in, r);
        }

        inline Ms TimingEnd(Timing const& t)
        {
            return std::max(t.from, t.to);
        }

        inline bool CarriedLive(Input const& in, Carried const& c)
        {
            return TimingEnd(c.timing) + in.params.marginMs >= in.now;
        }

        inline bool ChoosesFacing(Carried const& c)
        {
            return c.mode == Carried::Mode::OnBot && c.chooseFacing
                && (c.shape.type == ShapeType::Cone || c.shape.type == ShapeType::Line);
        }

        // The latest arrival a carrier accepts: timing.from − marginMs, or once that is out of reach, the straight
        // time for the shape's reach plus margin plus kLateSlackYd.
        inline Ms CarriedDue(Input const& in, Carried const& c)
        {
            Ms const earliest = in.now + in.params.startDelay
                + TravelMs(Geo::Bounds(c.shape) + c.marginYd + kLateSlackYd, Speed(in));
            return std::max(c.timing.from - in.params.marginMs, earliest);
        }

        // The pose of a carried shape with the bot at `at` (OnBot: facing `facing`; AimedAtBot: from its source,
        // pointing at `at`).
        inline Geo::Pose CarriedPose(Carried const& c, Geo::Vec3 const& at, float facing)
        {
            if (c.mode == Carried::Mode::OnBot)
                return { at.x, at.y, at.z, facing };
            float const dx = at.x - c.source.x;
            float const dy = at.y - c.source.y;
            float const o = dx * dx + dy * dy > 1e-6f ? std::atan2(dy, dx) : c.source.o;
            return { c.source.x, c.source.y, c.source.z, o };
        }

        // No counted ally inside the shape posed with the bot at `at` (exact SignedDistance check).
        inline bool CarriedClear(Input const& in, Carried const& c, Geo::Vec3 const& at, float facing)
        {
            Geo::Pose const pose = CarriedPose(c, at, facing);
            for (std::uint32_t idx : c.allies)
            {
                if (idx >= in.allies.size())
                    continue;
                Ally const& a = in.allies[idx];
                if (SignedDistance(c.shape, pose, a.p) <= c.marginYd + a.slackYd)
                    return false;
            }
            return true;
        }

        // Blocked facings of one chooseFacing shape at `at`, as arcs in [0, 2pi] of the bot's facing (the shape's
        // facing offset taken out). false = every facing is blocked (an ally within the margin of the apex, or an
        // arc of a full turn).
        struct Arc
        {
            float lo, hi;
        };

        constexpr float kFacingEdgeDeg = 0.5f;

        inline bool BlockedArcs(Input const& in, Carried const& c, Geo::Vec3 const& at, std::vector<Arc>& arcs)
        {
            bool const line = c.shape.type == ShapeType::Line;
            float const offset = Geo::DegToRad(c.shape.facingOffsetDeg);
            // A hair over the margin (kFacingEdgeDeg): the allies see this cone at the reserved facing ± the same
            // margin (the view's planned pose), so an ally the carrier just clears sees itself clear too, never on
            // the edge (STAGE-M3-R-REPORT m-8).
            float const alpha = (line ? 0.f : Geo::DegToRad(c.shape.angleDeg) * 0.5f)
                + Geo::DegToRad(std::max(0.f, c.angleMarginDeg) + kFacingEdgeDeg);
            float const len = line ? Geo::Bounds(c.shape) : c.shape.length;
            if (!line && c.shape.angleDeg >= 360.f)
            {
                for (std::uint32_t idx : c.allies)
                    if (idx < in.allies.size()
                        && SignedDistance(c.shape, { at.x, at.y, at.z, 0.f }, in.allies[idx].p)
                            <= c.marginYd + in.allies[idx].slackYd)
                        return false;
                return true;
            }
            for (std::uint32_t idx : c.allies)
            {
                if (idx >= in.allies.size())
                    continue;
                Ally const& a = in.allies[idx];
                if (std::fabs(a.p.z - at.z) > c.shape.zTolerance + Geo::kEdgeEpsilon)
                    continue;
                float const pad = c.marginYd + a.slackYd;
                float const d = Dist2(at, a.p);
                if (d > len + pad)
                    continue;
                if (d <= pad)
                    return false;
                float const side = line ? c.shape.width * 0.5f + pad : pad;
                float const half = alpha + std::asin(std::min(1.f, side / d));
                if (half >= Geo::kPi)
                    return false;
                float const beta = std::atan2(a.p.y - at.y, a.p.x - at.x) - offset;
                float const lo = Geo::Wrap2Pi(beta - half);
                float const hi = lo + 2.f * half;
                if (hi > Geo::kTwoPi)
                {
                    arcs.push_back({ lo, Geo::kTwoPi });
                    arcs.push_back({ 0.f, hi - Geo::kTwoPi });
                }
                else
                    arcs.push_back({ lo, hi });
            }
            return true;
        }

        inline bool InArcs(std::vector<Arc> const& arcs, float f)
        {
            for (Arc const& a : arcs)
                if (f >= a.lo - 1e-6f && f <= a.hi + 1e-6f)
                    return true;
            return false;
        }

        // The free facing nearest `preferred` (ties: the smaller angle in [0, 2pi)). false = none.
        inline bool PickFacing(std::vector<Arc> const& arcs, float preferred, float& out)
        {
            float const pref = Geo::Wrap2Pi(preferred);
            if (!InArcs(arcs, pref))
            {
                out = Geo::WrapPi(pref);
                return true;
            }
            bool found = false;
            float best = kInf;
            float bestF = 0.f;
            for (Arc const& a : arcs)
                for (float e : { a.lo - kFacingStep, a.hi + kFacingStep })
                {
                    float const f = Geo::Wrap2Pi(e);
                    if (InArcs(arcs, f))
                        continue;
                    float const d = std::fabs(Geo::WrapPi(f - pref));
                    if (d < best - 1e-6f || (std::fabs(d - best) <= 1e-6f && f < bestF))
                    {
                        best = d;
                        bestF = f;
                        found = true;
                    }
                }
            if (found)
                out = Geo::WrapPi(bestF);
            return found;
        }

        // A shape's middle: circle or donut center, half way along a cone's axis or a line's centerline.
        inline Geo::Vec3 ShapeCenter(Shape const& s, Geo::Pose const& pose)
        {
            float const f = Geo::ShapeFacing(s, pose);
            float along = 0.f;
            if (s.type == ShapeType::Cone && s.angleDeg < 360.f)
                along = s.length * 0.5f;
            else if (s.type == ShapeType::Line)
                along = (s.excludeStart + s.length) * 0.5f;
            return { pose.x + std::cos(f) * along, pose.y + std::sin(f) * along, pose.z };
        }

        // Parking: where the boss stops when the tank stands at p (it does not move while p is within triggerYd).
        // Dire Maul BM-D1 (F18, MechanicRef::ParkClear): a Park (inside) with `avoid` filled needs both, inside the
        // zone and outside every avoided shape by depthYd; a plain Park leaves `avoid` empty and reads as before.
        inline bool ParkStopOk(Park const& pk, Geo::Vec3 const& s)
        {
            if (pk.inside && !(RegionSd(pk.zone.shape, pk.zone.poses, s) <= -pk.depthYd))
                return false;
            for (Hazard const& h : pk.avoid)
                if (MinSd(h.shape, h.poses, s) < pk.depthYd)
                    return false;
            return true;
        }

        inline bool ParkOk(Input const& in, Geo::Vec3 const& p)
        {
            Park const& pk = in.park;
            if (!pk.present)
                return true;
            float const d = Dist2(p, pk.boss);
            if (d <= pk.triggerYd)
                return ParkStopOk(pk, pk.boss);     // stay: the boss is already where it should be, in reach
            if (pk.inside && !pk.together && MinSd(pk.zone.shape, pk.zone.poses, p) <= pk.zone.marginYd)
                return false;                       // the tank stays outside the zone
            float const k = pk.stopYd / std::max(d, 1e-3f);
            Geo::Vec3 const stop{ p.x + (pk.boss.x - p.x) * k, p.y + (pk.boss.y - p.y) * k, pk.boss.z };
            // F-1b: the boss's stop keeps the bounds too (a door's keep-out circle: the stock leash).
            return ParkStopOk(pk, stop) && BossMechanics::DropSpot::InBounds(in.bounds, stop);
        }

        // Sunken Temple CLEAR1 (DIAG-SEAL shape 2b): a parking Park (inside) the bot's own spot does not meet. Only
        // then does the Park count as a broken player kind (Violations) and draw the Fallback toward its zone, so a
        // tank with no full path to any parking spot closes on it instead of holding 0.0 yd; a met Park, a
        // drag-out and a solve without a Park read as before.
        inline bool ParkUnmet(Input const& in)
        {
            return in.park.present && in.park.inside && !in.park.zone.poses.empty() && !ParkOk(in, in.bot);
        }

        inline bool FreezeOk(Input const& in, Ms arrival)
        {
            if (!in.freeze.present || Frozen(in) || in.now > in.freeze.to)
                return true;
            return arrival <= in.freeze.from - in.freeze.settle;
        }
    }

    // Every live hard region holds p (by its margin), reached in time (Region).
    inline bool RegionsOk(Input const& in, Geo::Vec3 const& p, Ms arrival)
    {
        for (Region const& r : in.regions)
            if (r.hard && Detail::RegionLive(in, r) && !Detail::RegionOk(in, r, p, arrival))
                return false;
        return true;
    }

    // Free facing for one carried shape at `at`: false = no facing clears the allies; true sets `facing`. Only an
    // OnBot cone or line with chooseFacing picks (the free arc nearest preferredFacing, §3.5 "Free facing"); any
    // other shape is checked at its own facing (fixedFacing, or aimed from its source), which `facing` gets.
    inline bool FreeFacing(Input const& in, Carried const& c, Geo::Vec3 const& at, float& facing)
    {
        if (!Detail::ChoosesFacing(c))
        {
            Geo::Pose const pose = Detail::CarriedPose(c, at, c.fixedFacing);
            facing = c.mode == Carried::Mode::OnBot ? c.fixedFacing : pose.o;
            return Detail::CarriedClear(in, c, at, c.fixedFacing);
        }
        std::vector<Detail::Arc> arcs;
        float f = 0.f;
        if (!Detail::BlockedArcs(in, c, at, arcs) || !Detail::PickFacing(arcs, c.preferredFacing, f))
            return false;
        if (!Detail::CarriedClear(in, c, at, f))
            return false;
        facing = f;
        return true;
    }

    // No counted ally inside any live carried shape with the bot at p. Every chooseFacing shape shares one facing
    // (the free arc of all of them nearest the first one's preferredFacing), written to *facing.
    inline bool CarriedOk(Input const& in, Geo::Vec3 const& p, float* facing)
    {
        std::vector<Detail::Arc> arcs;
        Carried const* first = nullptr;
        for (Carried const& c : in.carried)
        {
            if (!Detail::CarriedLive(in, c))
                continue;
            if (!Detail::ChoosesFacing(c))
            {
                if (!Detail::CarriedClear(in, c, p, c.fixedFacing))
                    return false;
                continue;
            }
            if (!first)
                first = &c;
            if (!Detail::BlockedArcs(in, c, p, arcs))
                return false;
        }
        if (!first)
            return true;
        float f = 0.f;
        if (!Detail::PickFacing(arcs, first->preferredFacing, f))
            return false;
        for (Carried const& c : in.carried)
            if (Detail::CarriedLive(in, c) && Detail::ChoosesFacing(c) && !Detail::CarriedClear(in, c, p, f))
                return false;
        if (facing)
            *facing = f;
        return true;
    }

    namespace Detail
    {
        // The hazard part of TargetOk: PointSafe over [arrival, the horizon (a pending freeze's end)].
        inline bool HazardsOk(Input const& in, Geo::Vec3 const& p, Ms arrival, Ms horizonEnd)
        {
            return PointSafe(in, p, arrival, std::max(arrival, EffectiveHorizon(in, horizonEnd)));
        }

        // The player-kind part of TargetOk.
        inline bool PlayerKindsOk(Input const& in, Geo::Vec3 const& p, Ms arrival, float* facing)
        {
            if (!HasPlayerKinds(in))
                return true;
            if (!FreezeOk(in, arrival) || !RegionsOk(in, p, arrival) || !ParkOk(in, p))
                return false;
            // WP-DS: strict bounds hold every spot, the bot's own included.
            if (BossMechanics::DropSpot::StrictBreaks(in.bounds, p))
                return false;
            for (Carried const& c : in.carried)
                if (CarriedLive(in, c) && arrival > CarriedDue(in, c))
                    return false;
            return CarriedOk(in, p, facing);
        }

        // HEROIC-12 fix A: MustMeet applies to this solve. Every live hard region of the bot's is a MustMeet one (at
        // least one), and it carries no live shape. A plate claimer (a Soak claim region besides the Stack) and a
        // RunOut or Spread carrier (a Sticky, a bomb mark) solve exactly as without the flag (R13 B1, S2): the claimer
        // keeps its plate until GN2 D drops the claim, the carrier keeps away from the stack.
        inline bool MustMeetActive(Input const& in)
        {
            bool any = false;
            for (Region const& r : in.regions)
            {
                if (!r.hard || !RegionLive(in, r))
                    continue;
                if (!r.mustMeet)
                    return false;
                any = true;
            }
            if (!any)
                return false;
            return std::none_of(in.carried.begin(), in.carried.end(), [&in](Carried const& c)
            {
                return CarriedLive(in, c);
            });
        }

        // HEROIC-12 fix A (with MustMeetActive): p misses a live MustMeet region (outside it by its margin; where, not
        // when: a late way in still meets it), or lies outside the hard bounds (R13 N2: the disc never outranks a
        // room's edge).
        inline bool MustMeetMisses(Input const& in, Geo::Vec3 const& p)
        {
            for (Region const& r : in.regions)
                if (r.mustMeet && r.hard && RegionLive(in, r) && !InsideRegion(r, p))
                    return true;
            return !BossMechanics::DropSpot::InBounds(in.bounds, p);
        }

        // Hard regions and carried shapes p breaks (the Fallback ranking and Plan::violated), and an unmet Park p
        // does not meet either (ParkUnmet).
        inline std::uint32_t Violations(Input const& in, Geo::Vec3 const& p, Ms arrival)
        {
            std::uint32_t n = ParkUnmet(in) && !ParkOk(in, p) ? 1 : 0;
            for (Region const& r : in.regions)
                if (r.hard && RegionLive(in, r) && !RegionOk(in, r, p, arrival))
                    ++n;
            for (Carried const& c : in.carried)
            {
                if (!CarriedLive(in, c))
                    continue;
                float f = 0.f;
                if (arrival > CarriedDue(in, c) || !FreeFacing(in, c, p, f))
                    ++n;
            }
            return n;
        }

        inline bool AnyChoosesFacing(Input const& in)
        {
            for (Carried const& c : in.carried)
                if (CarriedLive(in, c) && ChoosesFacing(c))
                    return true;
            return false;
        }
    }

    // PointSafe + RegionsOk + CarriedOk + Freeze + Park: what the brain calls "safe" from M3 on. The hazards are
    // checked over [arrival, horizonEnd] (extended to a pending freeze's end); before a freeze the arrival must be
    // by freeze.from − settle (while frozen that term always holds: Solve never moves a frozen bot). *facing gets
    // the facing a chooseFacing carried shape needs at p (unchanged when there is none).
    inline bool TargetOk(Input const& in, Geo::Vec3 const& p, Ms arrival, Ms horizonEnd, float* facing = nullptr)
    {
        return Detail::HazardsOk(in, p, arrival, horizonEnd) && Detail::PlayerKindsOk(in, p, arrival, facing);
    }

    // --------------------------------------------------------------------------------------------------------------
    // Path check
    // --------------------------------------------------------------------------------------------------------------

    namespace Detail
    {
        constexpr float kDeeperEpsYd = 0.05f;       // start-hazard exemption: "deeper" beyond this
        constexpr float kMinStepYd = 0.1f;          // the path walk's finest sample spacing
        constexpr float kExitSlackYd = 1.f;         // start-hazard exemption: dwell cap beyond the straight exit

        // The walk behind CheckPath. measure = keep walking after a failing sample and count its dwell too (the
        // Fallback ranks candidates by their full time inside, so the walk must not stop at the first hit).
        // measureCap (measure only, M4 WP-Q G7): stop once the time inside exceeds it; timeInsideHot is then some
        // value above the cap, not the full time (the Fallback ranking only needs to know the walk lost).
        // Params::earlyMs (F-3): each moving sample is checked from that much before its planned time.
        inline PathCheck WalkPath(Input const& in, std::vector<Geo::Vec3> const& path, Ms start, bool allowGrace,
            bool measure, Ms measureCap = kForever)
        {
            PathCheck res;
            res.ok = true;
            res.arriveAt = start + in.params.startDelay;
            if (path.empty())
                return res;

            float const speed = Speed(in);
            Ms const stepMs = TravelMs(kStepYd, speed);
            Ms const widen = in.params.marginMs + stepMs;
            Ms const moveStart = start + in.params.startDelay;
            Ms const early = std::max(Ms(0), in.params.earlyMs);
            std::size_t const n = in.hazards.size();

            // Start hazards (their region holds path[0]) are exempt only while the path is leaving them: the
            // exemption ends for good at the first sample that is deeper than the one before (by more than
            // kDeeperEpsYd), at the first sample outside, and once the walk has taken longer than the straight exit
            // from path[0] plus kExitSlackYd. A leg across or into a hot region is therefore never accepted.
            struct Track
            {
                bool near = true;           // the hazard's bounds reach the current leg
                bool inStart = false;       // start-hazard exemption still running
                float lastSd = kInf;
                Ms exemptUntil{ 0 };
                Ms graceUsed{ 0 };
                Ms hotFrom{ 0 }, hotTo{ 0 };    // the hazard's hot hull, widened (nearLeg's time test)
            };
            std::vector<Track> track(n);
            for (std::size_t i = 0; i < n; ++i)
            {
                // Every window of a non-projectile lies in [from, max(to, strictTo)]. A projectile's can reach past
                // HazardEnd in its margin band beyond the far end: never skipped.
                Hazard const& h = in.hazards[i];
                bool const projectile = h.timing.type == TimingType::Projectile;
                track[i].hotFrom = projectile ? -kForever : h.timing.from - widen;
                track[i].hotTo = projectile ? kForever : std::max(HazardEnd(h), h.timing.strictTo) + widen;
            }
            // Each hazard pose prepared once, when a sample first tests it (the samples then test it many times).
            std::vector<std::size_t> firstFrame(n + 1, 0);
            for (std::size_t i = 0; i < n; ++i)
                firstFrame[i + 1] = firstFrame[i] + in.hazards[i].poses.size();
            std::vector<PoseFrame> frames(firstFrame[n]);
            std::vector<std::uint8_t> prepared(n, 0);
            auto prepare = [&](std::size_t i)
            {
                if (prepared[i])
                    return;
                prepared[i] = 1;
                for (std::size_t k = 0; k < in.hazards[i].poses.size(); ++k)
                    frames[firstFrame[i] + k] = PrepareFrame(in.hazards[i].shape, in.hazards[i].poses[k]);
            };
            auto within = [&](std::size_t i, Geo::Vec3 const& p, float* sd)
            {
                prepare(i);
                return WithinFrames(in.hazards[i], frames.data() + firstFrame[i], firstFrame[i + 1] - firstFrame[i], p,
                    sd);
            };
            for (std::size_t i = 0; i < n; ++i)
            {
                float sd = kInf;
                if (!Within(in.hazards[i], path.front(), &sd))
                    continue;
                track[i].inStart = true;
                track[i].lastSd = sd;
                track[i].exemptUntil = moveStart
                    + TravelMs(std::max(0.f, in.hazards[i].marginYd - sd) + kExitPushYd + kExitSlackYd, speed);
            }

            // Hazards whose bounds reach the current leg, walked over [lo, hi] (the rest cannot hold any of its
            // samples), and (STAGE-M3-F) whose hot hull meets that time, widened as the samples' windows are: a hazard
            // hot only before or after the leg cannot fail it. A start hazard's exemption state is kept: it stays
            // near while its exemption runs. Returns the smallest margin of the hazards near (kInf: none).
            auto nearLeg = [&](Geo::Vec3 const& a, Geo::Vec3 const& b, Ms lo, Ms hi)
            {
                float smallest = kInf;
                for (std::size_t i = 0; i < n; ++i)
                {
                    Hazard const& h = in.hazards[i];
                    float const reach = Geo::Bounds(h.shape) + h.marginYd + 0.01f;
                    Track& tr = track[i];
                    tr.near = false;
                    for (Geo::Pose const& pose : h.poses)
                        if (SegmentDistance(pose.x, pose.y, a.x, a.y, b.x, b.y) <= reach)
                            tr.near = true;
                    if (tr.near && !tr.inStart)
                    {
                        Ms const end = std::max(HazardEnd(h), h.timing.strictTo);
                        tr.near = h.timing.from - widen <= hi && end + widen >= lo;
                    }
                    if (!tr.near)
                        tr.inStart = false;
                    else
                        smallest = std::min(smallest, h.marginYd);
                }
                return smallest;
            };

            auto visit = [&](Geo::Vec3 const& p, Ms lo, Ms hi, Ms dwell) -> bool
            {
                bool clean = true;
                for (std::size_t i = 0; i < n; ++i)
                {
                    Track& tr = track[i];
                    if (!tr.near)
                        continue;
                    // M4 WP-Q (G7): a sample outside the hazard's hot hull cannot fail on it, and outside its start
                    // exemption the spatial test would only find that out later (nearLeg's leg test, per sample: a
                    // lane set's lines reach every sample of a long leg but are hot for half a second of it).
                    if (!tr.inStart && (lo > tr.hotTo || hi < tr.hotFrom))
                        continue;
                    Hazard const& h = in.hazards[i];
                    float sd = kInf;
                    if (!within(i, p, &sd))
                    {
                        tr.inStart = false;
                        continue;
                    }
                    if (tr.inStart && (sd < tr.lastSd - kDeeperEpsYd || lo > tr.exemptUntil))
                        tr.inStart = false;
                    tr.lastSd = sd;
                    bool graceOnly = false;
                    Ms openSince{ 0 };
                    if (!HotOver(h, p, lo, hi, widen, &graceOnly, &openSince, true))
                        continue;
                    if (tr.inStart && openSince <= start)
                    {
                        res.timeInsideHot += dwell;
                        continue;
                    }
                    if (allowGrace && graceOnly && !h.lethal)
                    {
                        res.timeInsideHot += dwell;
                        tr.graceUsed += dwell;
                        if (tr.graceUsed <= h.timing.grace - in.params.graceMargin)
                            continue;
                    }
                    else if (measure)
                        res.timeInsideHot += dwell;
                    if (res.ok)
                        res.firstHit = h.id;
                    res.ok = false;
                    clean = false;
                    if (!measure)
                        return false;
                }
                if (measure && res.timeInsideHot > measureCap)
                    return false;
                return clean || measure;
            };

            // Sample 0: standing at the start through the start delay.
            if (!visit(path.front(), start, moveStart, in.params.startDelay + stepMs))
                return res;

            float dist = 0.f;
            for (std::size_t k = 1; k < path.size(); ++k)
            {
                Geo::Vec3 const& a = path[k - 1];
                Geo::Vec3 const& b = path[k];
                float const len = Dist3(a, b);
                Ms const legFrom = k == 1 ? start : moveStart + TravelMs(dist, speed) - early;
                Ms const legTo = moveStart + TravelMs(dist + len, speed);
                // Samples at most one margin apart (STAGE-M3-R-REPORT m-11): a straight leg past a corner then keeps
                // at least cos(30°) of the margin, never touching the hitbox; 0.5 yd as before for full margins.
                float const smallest = nearLeg(a, b, legFrom, legTo);
                float const step = std::clamp(smallest, kMinStepYd, kStepYd);
                std::uint32_t const steps = std::max<std::uint32_t>(1,
                    static_cast<std::uint32_t>(std::ceil(len / step)));
                Ms const dwell = TravelMs(len / steps, speed);
                for (std::uint32_t j = 1; j <= steps; ++j)
                {
                    float const u = static_cast<float>(j) / steps;
                    Geo::Vec3 const p{ a.x + (b.x - a.x) * u, a.y + (b.y - a.y) * u, a.z + (b.z - a.z) * u };
                    Ms const t = moveStart + TravelMs(dist + len * u, speed);
                    if (!visit(p, t - early, t, dwell))
                    {
                        res.arriveAt = moveStart + TravelMs(PathLength(path), speed);
                        return res;
                    }
                }
                dist += len;
            }
            res.arriveAt = moveStart + TravelMs(dist, speed);
            return res;
        }
    }

    // Walks `path` (corner points; path[0] = where the bot stands) from `start`: the bot stays at path[0] for
    // startDelay, then moves at in.speed. Every 0.5 yd sample at time t fails the path when a hazard holds it during
    // a window widened by marginMs plus one step of time. Exceptions: (1) start hazards: a hazard that holds path[0]
    // only adds timeInsideHot, for windows already open at `start`, while the path is leaving it (never deeper,
    // within the straight exit time plus a yard; see Detail::WalkPath); (2) allowGrace: armed-mine windows add up per
    // mine, ok while each sum ≤ grace − graceMargin.
    inline PathCheck CheckPath(Input const& in, std::vector<Geo::Vec3> const& path, Ms start, bool allowGrace)
    {
        return Detail::WalkPath(in, path, start, allowGrace, false);
    }

    // --------------------------------------------------------------------------------------------------------------
    // Candidates
    // --------------------------------------------------------------------------------------------------------------
    namespace Detail
    {
        // Earliest window start at the bot's spot among windows not yet over; kForever when nothing threatens it.
        inline Ms Deadline(Input const& in)
        {
            Ms best = kForever;
            Ms const horizonEnd = in.now + in.params.horizon;
            for (Hazard const& h : in.hazards)
                ForEachWindow(h, in.bot, [&](HotWindow const& w)
                {
                    if (w.to + in.params.marginMs >= in.now && w.from - in.params.marginMs <= horizonEnd)
                        best = std::min(best, w.from);
                });
            if (!HasPlayerKinds(in))
                return best;
            // M3: a hard region the bot is not in, a carried shape its spot breaks, a pending freeze.
            for (Region const& r : in.regions)
                if (r.hard && RegionLive(in, r) && r.from - in.params.marginMs <= horizonEnd
                    && !InsideRegion(r, in.bot))
                    best = std::min(best, r.from);
            for (Carried const& c : in.carried)
            {
                float f = 0.f;
                if (CarriedLive(in, c) && c.timing.from - in.params.marginMs <= horizonEnd
                    && !FreeFacing(in, c, in.bot, f))
                    best = std::min(best, c.timing.from);
            }
            if (in.freeze.present && !Frozen(in) && in.now <= in.freeze.to)
                best = std::min(best, in.freeze.from - in.freeze.settle);
            return best;
        }

        // How far the bot can get before its deadline (+2 yd), or 20 yd when nothing is pending or it is already
        // too late; at least 3 yd.
        inline float ReachRadius(Input const& in)
        {
            Ms const deadline = Deadline(in);
            Ms const budget = deadline - in.now - in.params.startDelay;
            if (deadline >= kForever || budget <= Ms(0))
                return kNoPendingReachYd;
            float const reach = Speed(in) * SecondsOf(budget) + 2.f;
            return std::max(kMinReachYd, reach);
        }

        inline float MaxMargin(Input const& in)
        {
            float m = 0.f;
            for (Hazard const& h : in.hazards)
                m = std::max(m, h.marginYd);
            return m > 0.f ? m : 0.75f;
        }

        inline void PushPolar(std::vector<Geo::Vec3>& out, Geo::Vec3 const& c, float bearing, float r, float z)
        {
            out.push_back({ c.x + std::cos(bearing) * r, c.y + std::sin(bearing) * r, z });
        }

        // Side exits (Exits) for the hazards of this view: none with a rolling front in it. Cone fronts are placed
        // by the ring orbit and the slice exits; line fronts (walls) by the F-3/F-3b wall Fallback, so a circle
        // against a wall in a line-front fight still has only its radial exit (the gate was measured on a cone case).
        inline bool SideExits(Input const& in)
        {
            return std::none_of(in.hazards.begin(), in.hazards.end(), [](Hazard const& h) { return h.front; });
        }

        // Exit points of hazard h at pose `pose` for a bot at p. sides: a circle's (and a donut's outer edge's) side
        // exits as well (off with a rolling front in the view, SideExits).
        inline void Exits(Hazard const& h, Geo::Pose const& pose, Geo::Vec3 const& p, std::vector<Geo::Vec3>& out,
            bool sides)
        {
            Shape const& s = h.shape;
            float const m = h.marginYd + kExitPushYd;
            Geo::Vec3 const c{ pose.x, pose.y, p.z };
            float const dx = p.x - pose.x;
            float const dy = p.y - pose.y;
            float const d = std::hypot(dx, dy);
            float const bearing = d > 0.01f ? std::atan2(dy, dx) : Geo::ShapeFacing(s, pose);

            auto radial = [&](float r)
            {
                if (d > 0.01f)
                {
                    PushPolar(out, c, bearing, r, p.z);
                    return;
                }
                for (std::uint32_t i = 0; i < 8; ++i)
                    PushPolar(out, c, Geo::kTwoPi * i / 8.f, r, p.z);
            };
            // Wailing Caverns CLEAR3 (Verdan's Earthshaker): the radial exit, then side exits at +-20 and +-40 degrees
            // at the same radius (nearest first). A lone radial past a wall was dropped as off the floor, and the
            // Fallback's distance tie-break then held the bot on its own spot inside the circle.
            auto outward = [&](float r)
            {
                radial(r);
                if (!sides || d <= 0.01f)
                    return;

                for (float deg : { 20.f, 40.f })
                {
                    PushPolar(out, c, bearing + Geo::DegToRad(deg), r, p.z);
                    PushPolar(out, c, bearing - Geo::DegToRad(deg), r, p.z);
                }
            };

            switch (s.type)
            {
                case ShapeType::Circle:
                    outward(s.radius + m);
                    return;
                case ShapeType::Donut:
                    if (s.inner - m > 0.f)
                        radial(s.inner - m);
                    outward(s.radius + m);
                    return;
                case ShapeType::Cone:
                {
                    if (s.angleDeg >= 360.f)
                    {
                        radial(s.length + m);
                        return;
                    }
                    float const f = Geo::ShapeFacing(s, pose);
                    float const half = Geo::DegToRad(s.angleDeg) * 0.5f;
                    PushPolar(out, c, bearing, s.length + m, p.z);         // beyond the arc
                    PushPolar(out, c, f + Geo::kPi, m, p.z);               // behind the apex
                    if (h.timing.type == TimingType::Projectile && d > m)
                    {
                        // WP-RF, a rolling cone front: into the safe slice at the bot's own distance from the apex
                        // (its middle and both edges, the margin inside), a little nearer (the turn is shorter there
                        // and the band passes sooner), and just outside the band's start (the nova's edge: once the
                        // band is past, the disc inside it is clean of every later ring of the pulse): the edges'
                        // exits above only reach the slice near the apex when the bot stands across from it.
                        ProjectileParams const& fp = h.timing.projectile;
                        float const inner = std::max(0.f, fp.start - fp.halfLength) + m + kExitPushYd;
                        for (float r : { d, std::max(m * 2.f, d - 3.f), inner, inner + 3.f })
                        {
                            float const in2 = (m + kExitPushYd) / std::max(r, 0.1f);
                            PushPolar(out, c, f + Geo::kPi, r, p.z);
                            if (Geo::kPi - half > in2)
                            {
                                PushPolar(out, c, f + half + in2, r, p.z);
                                PushPolar(out, c, f - half - in2, r, p.z);
                            }
                        }
                    }
                    for (float sign : { 1.f, -1.f })
                    {
                        float const e = f + sign * half;
                        float const ex = std::cos(e);
                        float const ey = std::sin(e);
                        float const proj = std::clamp(dx * ex + dy * ey, 0.f, s.length);
                        // Outward normal: +90 degrees from the left edge, -90 from the right one.
                        float const nx = -sign * ey;
                        float const ny = sign * ex;
                        out.push_back({ pose.x + ex * proj + nx * m, pose.y + ey * proj + ny * m, p.z });
                    }
                    return;
                }
                case ShapeType::Line:
                {
                    float const f = Geo::ShapeFacing(s, pose);
                    float const ux = std::cos(f);
                    float const uy = std::sin(f);
                    Geo::LineCoords const lc = Geo::ToLineCoords(s, pose, p);
                    auto at = [&](float ls, float lt)
                    {
                        out.push_back({ pose.x + ux * ls - uy * lt, pose.y + uy * ls + ux * lt, p.z });
                    };
                    at(lc.s, s.width * 0.5f + m);
                    at(lc.s, -(s.width * 0.5f + m));
                    at(s.excludeStart - m, lc.t);
                    at(s.length + m, lc.t);
                    return;
                }
            }
        }

        // Frame coordinates of a world point.
        inline void ToFrame(Frame const& f, Geo::Vec3 const& p, float& fx, float& fy)
        {
            float const c = std::cos(f.angle);
            float const s = std::sin(f.angle);
            float const dx = p.x - f.x;
            float const dy = p.y - f.y;
            fx = c * dx + s * dy;
            fy = -s * dx + c * dy;
        }

        // Gaps across one axis between the union of that axis's lanes: centres and points m inside each edge.
        inline std::vector<float> GapValues(std::vector<LaneRect> const& rects, Axis axis, float span, float m)
        {
            std::vector<std::pair<float, float>> covered;
            for (LaneRect const& r : rects)
                if (r.axis == axis)
                    covered.emplace_back(r.offset, r.offset + r.width);
            std::vector<float> out;
            if (covered.empty())
                return out;
            std::sort(covered.begin(), covered.end());
            float cursor = 0.f;
            auto gap = [&](float lo, float hi)
            {
                if (hi - lo <= 1e-3f)
                    return;
                out.push_back((lo + hi) * 0.5f);
                if (hi - lo > 2.f * m)
                {
                    out.push_back(lo + m);
                    out.push_back(hi - m);
                }
            };
            for (auto const& [lo, hi] : covered)
            {
                if (lo > cursor)
                    gap(cursor, std::min(lo, span));
                cursor = std::max(cursor, hi);
            }
            if (cursor < span)
                gap(cursor, span);
            return out;
        }

        // Analytic cells and free-lane points go to `out`, the grid to `bulk` (the cap fills `out` first).
        inline void FrameCandidates(Input const& in, LaneFrame const& lf, float reach, float m,
            std::vector<Geo::Vec3>& out, std::vector<Geo::Vec3>& bulk)
        {
            Frame const& f = lf.frame;
            float bfx = 0.f;
            float bfy = 0.f;
            ToFrame(f, in.bot, bfx, bfy);
            float const cfx = std::clamp(bfx, 0.f, f.sizeX);
            float const cfy = std::clamp(bfy, 0.f, f.sizeY);
            auto addTo = [&](std::vector<Geo::Vec3>& to, float fx, float fy)
            {
                Geo::Pose const w = FramePoint(f, fx, fy, 0.f);
                to.push_back({ w.x, w.y, f.z });
            };
            auto add = [&](float fx, float fy) { addTo(out, fx, fy); };

            // Analytic safe cells (X lanes leave gaps across Y; Y lanes across X).
            std::vector<float> const gy = GapValues(lf.rects, Axis::X, f.sizeY, m);
            std::vector<float> const gx = GapValues(lf.rects, Axis::Y, f.sizeX, m);
            for (float fy : gy)
                add(cfx, fy);
            for (float fx : gx)
                add(fx, cfy);
            for (float fx : gx)
                for (float fy : gy)
                    add(fx, fy);

            // Free-lane centrelines.
            for (LaneRect const& r : lf.freeLanes)
            {
                float const mid = r.offset + r.width * 0.5f;
                float const len = r.axis == Axis::X ? f.sizeX : f.sizeY;
                for (float a = 0.f; a <= len + 1e-3f; a += kFreeLaneStepYd)
                {
                    if (r.axis == Axis::X)
                        add(a, mid);
                    else
                        add(mid, a);
                }
            }

            // Grid over the frame within reach.
            float const step = std::max(0.5f, in.params.gridStepYd);
            for (float fx = step * 0.5f; fx < f.sizeX; fx += step)
                for (float fy = step * 0.5f; fy < f.sizeY; fy += step)
                    if (std::hypot(fx - bfx, fy - bfy) <= reach)
                        addTo(bulk, fx, fy);
        }

        constexpr float kRegionInsetYd = 0.5f;      // region candidates sit this far inside the margin
        constexpr float kRegionLineStepYd = 2.f;    // line region: centerline points this far apart
        // A circle region the bot is outside: entry points on its inset edge this far round from the nearest one,
        // both ways (M4 WP-Q, G1): when the straight way in is blocked (another player's landing circle on it), the
        // nearest point that is not lies round the edge, and the grid rings and the half-radius ring are too coarse
        // to hit the thin band between the edge and what the bot can reach in time.
        constexpr std::array<float, 6> kRegionEdgeArcDeg{ 15.f, 30.f, 45.f, 60.f, 90.f, 120.f };
        // Gnomeregan HEROIC-12 fix A: the spacing of a MustMeet circle's extra candidate grid (RegionCandidates).
        constexpr float kMustMeetGridYd = 1.f;
        constexpr std::uint32_t kMustMeetEdgePoints = 64;   // ...and its points on the usable edge
        constexpr float kMarchStepYd = 0.25f;       // parking: outward march step

        // The point of the shape nearest p, `inset` inside its edge (the shape's middle when it has no such room).
        inline Geo::Vec3 NearestInside(Shape const& s, Geo::Pose const& pose, Geo::Vec3 const& p, float inset)
        {
            float const dx = p.x - pose.x;
            float const dy = p.y - pose.y;
            float const d = std::hypot(dx, dy);
            float const f = Geo::ShapeFacing(s, pose);
            auto polar = [&](float bearing, float r) -> Geo::Vec3
            {
                return { pose.x + std::cos(bearing) * r, pose.y + std::sin(bearing) * r, pose.z };
            };
            float const bearing = d > 1e-3f ? std::atan2(dy, dx) : f;
            switch (s.type)
            {
                case ShapeType::Circle:
                    return polar(bearing, std::min(d, std::max(0.f, s.radius - inset)));
                case ShapeType::Donut:
                {
                    float const lo = s.inner + inset;
                    float const hi = s.radius - inset;
                    return polar(bearing, lo > hi ? (s.inner + s.radius) * 0.5f : std::clamp(d, lo, hi));
                }
                case ShapeType::Cone:
                {
                    if (s.angleDeg >= 360.f)
                        return polar(bearing, std::min(d, std::max(0.f, s.length - inset)));
                    float const half = Geo::DegToRad(s.angleDeg) * 0.5f;
                    float const lo = inset / std::max(1e-3f, std::sin(std::min(half, Geo::kPi * 0.5f)));
                    float const hi = s.length - inset;
                    if (lo > hi)
                        return ShapeCenter(s, pose);
                    float const r = std::clamp(d, lo, hi);
                    float const room = std::max(0.f, half - std::asin(std::min(1.f, inset / r)));
                    return polar(f + std::clamp(Geo::WrapPi(bearing - f), -room, room), r);
                }
                case ShapeType::Line:
                {
                    Geo::LineCoords const c = Geo::ToLineCoords(s, pose, p);
                    float const s0 = s.excludeStart + inset;
                    float const s1 = s.length - inset;
                    float const t1 = s.width * 0.5f - inset;
                    float const ls = s0 > s1 ? (s.excludeStart + s.length) * 0.5f : std::clamp(c.s, s0, s1);
                    float const lt = t1 < 0.f ? 0.f : std::clamp(c.t, -t1, t1);
                    float const ux = std::cos(f);
                    float const uy = std::sin(f);
                    return { pose.x + ux * ls - uy * lt, pose.y + uy * ls + ux * lt, pose.z };
                }
            }
            return { pose.x, pose.y, pose.z };
        }

        // Region candidates: its middle, the nearest point inside (margin + kRegionInsetYd in), and 8 spread points
        // (circle: a ring at half its usable radius; donut: mid-band; cone: two arcs; line: the bot's projection on
        // the centerline and points every kRegionLineStepYd along it).
        inline void RegionCandidates(Input const& in, Region const& r, std::vector<Geo::Vec3>& out)
        {
            Shape const& s = r.shape;
            Geo::Pose const& pose = r.poses[r.poses.size() / 2];
            float const inset = r.marginYd + kRegionInsetYd;
            Geo::Vec3 const c = ShapeCenter(s, pose);
            out.push_back(c);
            out.push_back(NearestInside(s, pose, in.bot, inset));
            float const f = Geo::ShapeFacing(s, pose);
            switch (s.type)
            {
                case ShapeType::Circle:
                case ShapeType::Donut:
                {
                    float const rr = s.type == ShapeType::Circle ? std::max(0.f, s.radius - r.marginYd) * 0.5f
                        : (s.inner + s.radius) * 0.5f;
                    for (std::uint32_t i = 0; i < 8; ++i)
                        PushPolar(out, { pose.x, pose.y, pose.z }, f + Geo::kTwoPi * i / 8.f, rr, pose.z);
                    // Entry points round the edge (kRegionEdgeArcDeg), for a bot outside a circle.
                    float const edge = s.radius - inset;
                    float const dx = in.bot.x - pose.x;
                    float const dy = in.bot.y - pose.y;
                    if (in.params.regionEdgeArcs && s.type == ShapeType::Circle && edge > 0.f
                        && dx * dx + dy * dy > edge * edge)
                    {
                        float const bearing = std::atan2(dy, dx);
                        for (float deg : kRegionEdgeArcDeg)
                            for (float sign : { 1.f, -1.f })
                                PushPolar(out, { pose.x, pose.y, pose.z }, bearing + sign * Geo::DegToRad(deg), edge,
                                    pose.z);
                    }
                    // Gnomeregan HEROIC-12 fix A: a MustMeet circle is met even when nothing in it is clean, so the
                    // Fallback needs the gaps between its hazards (and a way in past the mines, R13 S1): a square grid
                    // kMustMeetGridYd apart over its usable disc and kMustMeetEdgePoints on its usable edge (an 8 yd
                    // Stack: about 210 points), centered between the first and last poses (a moving anchor's live and
                    // drift poses: their overlap, R13 N1). Only while MustMeet applies (opt-in).
                    if (r.mustMeet && s.type == ShapeType::Circle && edge > 0.f && MustMeetActive(in))
                    {
                        Geo::Pose const& a = r.poses.front();
                        Geo::Pose const& b = r.poses.back();
                        Geo::Vec3 const mid{ (a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f };
                        int const n = static_cast<int>(std::floor(edge / kMustMeetGridYd));
                        for (int ix = -n; ix <= n; ++ix)
                            for (int iy = -n; iy <= n; ++iy)
                            {
                                float const dx = ix * kMustMeetGridYd;
                                float const dy = iy * kMustMeetGridYd;
                                if (dx * dx + dy * dy <= edge * edge)
                                    out.push_back({ mid.x + dx, mid.y + dy, mid.z });
                            }
                        for (std::uint32_t i = 0; i < kMustMeetEdgePoints; ++i)
                            PushPolar(out, mid, f + Geo::kTwoPi * (i + 0.5f) / kMustMeetEdgePoints, edge, mid.z);
                    }
                    return;
                }
                case ShapeType::Cone:
                {
                    float const half = s.angleDeg >= 360.f ? Geo::kPi : Geo::DegToRad(s.angleDeg) * 0.5f;
                    for (float k : { 1.f / 3.f, 2.f / 3.f })
                        for (float a : { -0.5f, -0.25f, 0.25f, 0.5f })
                            PushPolar(out, { pose.x, pose.y, pose.z }, f + a * half, s.length * k, pose.z);
                    return;
                }
                case ShapeType::Line:
                {
                    float const ux = std::cos(f);
                    float const uy = std::sin(f);
                    float const s0 = s.excludeStart + inset;
                    float const s1 = s.length - inset;
                    if (s0 > s1)
                        return;
                    float const bs = std::clamp(Geo::ToLineCoords(s, pose, in.bot).s, s0, s1);
                    out.push_back({ pose.x + ux * bs, pose.y + uy * bs, pose.z });
                    for (float a = s0; a <= s1 + 1e-3f; a += kRegionLineStepYd)
                        out.push_back({ pose.x + ux * a, pose.y + uy * a, pose.z });
                    return;
                }
            }
        }

        // Carried-shape candidates: 8 bearings in the half-plane away from the counted allies' centroid, at the
        // shape's reach + margin + {0.5, 3, 6} beyond the farthest of them (so each clears every counted ally). A
        // line aimed at the bot adds its arc around the source (±10..45°) and points beyond its length.
        inline void CarriedCandidates(Input const& in, Carried const& c, std::vector<Geo::Vec3>& out)
        {
            Geo::Vec3 const& bot = in.bot;
            float cx = 0.f;
            float cy = 0.f;
            std::uint32_t n = 0;
            for (std::uint32_t idx : c.allies)
                if (idx < in.allies.size())
                {
                    cx += in.allies[idx].p.x;
                    cy += in.allies[idx].p.y;
                    ++n;
                }
            if (n)
            {
                Geo::Vec3 const centroid{ cx / n, cy / n, bot.z };
                float spread = 0.f;
                for (std::uint32_t idx : c.allies)
                    if (idx < in.allies.size())
                        spread = std::max(spread, Dist2(centroid, in.allies[idx].p) + in.allies[idx].slackYd);
                float const base = Dist2(bot, centroid) > 1e-3f
                    ? std::atan2(bot.y - centroid.y, bot.x - centroid.x) : 0.f;
                float const reach = spread + Geo::Bounds(c.shape) + c.marginYd;
                for (std::uint32_t i = 0; i < 8; ++i)
                {
                    float const bearing = base - Geo::kPi * 0.5f + Geo::kPi * i / 7.f;
                    for (float extra : { 0.5f, 3.f, 6.f })
                        PushPolar(out, centroid, bearing, reach + extra, bot.z);
                }
            }
            if (c.mode != Carried::Mode::AimedAtBot)
                return;
            Geo::Vec3 const src{ c.source.x, c.source.y, bot.z };
            float const d = Dist2(src, bot);
            float const bearing = d > 1e-3f ? std::atan2(bot.y - src.y, bot.x - src.x) : c.source.o;
            for (float deg : { 10.f, 20.f, 30.f, 45.f })
                for (float sign : { 1.f, -1.f })
                    PushPolar(out, src, bearing + sign * Geo::DegToRad(deg), d, bot.z);
            float const beyond = Geo::Bounds(c.shape) + c.marginYd;
            for (float extra : { 0.5f, 3.f })
                PushPolar(out, src, bearing, beyond + extra, bot.z);
        }

        // From `c` along `bearing`, the first point more than `clear` outside every pose of the shape (0.25 yd
        // steps); false when none within the shape's reach + clear + 2 yd.
        inline bool MarchOut(Shape const& s, std::vector<Geo::Pose> const& poses, Geo::Vec3 const& c, float bearing,
            float clear, Geo::Vec3& out)
        {
            float const ux = std::cos(bearing);
            float const uy = std::sin(bearing);
            float const limit = 2.f * Geo::Bounds(s) + clear + 2.f;
            for (float r = 0.f; r <= limit; r += kMarchStepYd)
            {
                Geo::Vec3 const p{ c.x + ux * r, c.y + uy * r, c.z };
                if (MinSd(s, poses, p) > clear)
                {
                    out = p;
                    return true;
                }
            }
            return false;
        }

        // Parking candidates (§3.7): inside = points just outside the zone on 16 bearings around its middle, and on
        // its far side from the boss (+0, +1, +2 yd); drag out = points on 16 bearings around each avoided shape far
        // enough that the boss's stop clears it by depthYd (+0, +1.5 yd).
        // WP-RF (Park::together): spots inside the zone for the tank, deep enough that the boss stopping stopYd short
        // of it toward where it stands now is inside too. A cone zone (a front's slice): on rays from the apex at a
        // few bearings across the slice, at radii from the depth out to the zone's length; any other shape: a ring
        // round its middle. ParkOk keeps those whose stop lands inside.
        inline void TogetherCandidates(Input const& in, std::vector<Geo::Vec3>& out)
        {
            Park const& pk = in.park;
            if (pk.zone.poses.empty())
                return;
            Shape const& s = pk.zone.shape;
            Geo::Pose const& pose = pk.zone.poses[pk.zone.poses.size() / 2];
            float const inset = pk.zone.marginYd + kExitPushYd;
            if (s.type == ShapeType::Cone && s.angleDeg < 360.f)
            {
                float const f = Geo::ShapeFacing(s, pose);
                float const half = Geo::DegToRad(s.angleDeg) * 0.5f;
                for (float frac : { 0.f, -0.5f, 0.5f })
                {
                    float const b = f + frac * half;
                    for (float r = std::max(pk.stopYd + pk.depthYd, 2.f); r <= s.length - inset; r += 2.f)
                    {
                        // Inside by the margin across the slice at this radius (a narrow slice near the apex is not).
                        if (r * std::sin(half * (1.f - std::fabs(frac))) < inset)
                            continue;
                        PushPolar(out, { pose.x, pose.y, in.bot.z }, b, r, in.bot.z);
                    }
                }
                return;
            }
            Geo::Vec3 const c = ShapeCenter(s, pose);
            out.push_back({ c.x, c.y, in.bot.z });
            for (std::uint32_t i = 0; i < kRingBearings; ++i)
                for (float r : { 2.f, 4.f, 6.f })
                    PushPolar(out, { c.x, c.y, in.bot.z }, Geo::kTwoPi * i / kRingBearings, r, in.bot.z);
        }

        inline void ParkCandidates(Input const& in, std::vector<Geo::Vec3>& out)
        {
            Park const& pk = in.park;
            auto ring = [&](Shape const& s, std::vector<Geo::Pose> const& poses, float clear,
                std::initializer_list<float> extras, bool farSide)
            {
                if (poses.empty())
                    return;
                Geo::Vec3 const c = ShapeCenter(s, poses[poses.size() / 2]);
                auto push = [&](float bearing, std::initializer_list<float> list)
                {
                    Geo::Vec3 p;
                    if (!MarchOut(s, poses, c, bearing, clear, p))
                        return;
                    for (float extra : list)
                        out.push_back({ p.x + std::cos(bearing) * extra, p.y + std::sin(bearing) * extra, in.bot.z });
                };
                for (std::uint32_t i = 0; i < kRingBearings; ++i)
                    push(Geo::kTwoPi * i / kRingBearings, extras);
                if (farSide && Dist2(c, pk.boss) > 1e-3f)
                    push(std::atan2(c.y - pk.boss.y, c.x - pk.boss.x), { 0.f, 1.f, 2.f });
            };
            if (pk.inside && pk.together)
            {
                TogetherCandidates(in, out);
                return;
            }
            if (pk.inside)
            {
                ring(pk.zone.shape, pk.zone.poses, pk.zone.marginYd + kExitPushYd, { 0.f }, true);
                // Dire Maul BM-D1 (F18, ParkClear): on a long lane the ring's exits bunch near its middle, which a
                // pool may cover; with `avoid` filled, also every 2 yd along a Line on both sides, just outside it.
                if (!pk.avoid.empty() && pk.zone.shape.type == ShapeType::Line && !pk.zone.poses.empty())
                {
                    Shape const& s = pk.zone.shape;
                    Geo::Pose const& pose = pk.zone.poses[pk.zone.poses.size() / 2];
                    float const f = Geo::ShapeFacing(s, pose);
                    float const side = s.width * 0.5f + pk.zone.marginYd + kExitPushYd;
                    for (float t = s.excludeStart + 1.f; t <= s.length - 1.f; t += 2.f)
                    {
                        Geo::Vec3 const c{ pose.x + std::cos(f) * t, pose.y + std::sin(f) * t, in.bot.z };
                        PushPolar(out, c, f + Geo::kPi * 0.5f, side, in.bot.z);
                        PushPolar(out, c, f - Geo::kPi * 0.5f, side, in.bot.z);
                    }
                }
                return;
            }
            for (Hazard const& h : pk.avoid)
                ring(h.shape, h.poses, pk.depthYd + pk.stopYd + kExitPushYd, { 0.f, 1.5f }, false);
        }

        // ---- Gnomeregan fallout fix A: the drag-out's wide pass and clip ----
        // At 30+ pools (Viscous Fallout heroic) every ParkCandidates point round the pool the boss stands in lay in
        // another pool, and the Fallback kept the tank where it stood (0.0 yd) while the boss stayed Saturated.

        constexpr std::uint32_t kDragWideBearings = 24;
        constexpr std::array<float, 10> kDragWideRadii{ 4.f, 6.f, 8.f, 10.f, 12.f, 14.f, 17.f, 20.f, 24.f, 28.f };
        constexpr Ms kDragLastingMs{ 2000 };        // a lasting hazard: hot now and for this much more (FillPark's)
        constexpr float kDragClipGainYd = 1.f;      // a clip's stop must be this much shallower than the boss now
        constexpr std::uint32_t kDragClipTries = 8; // clip candidates walked by the oracle, at most
        constexpr std::size_t kDragClipScan = 48;   // clip candidates whose straight walk is measured, at most

        // A lasting hazard for the drag-out (the brain's FillPark rule without its "near the boss" part).
        inline bool DragLasting(Hazard const& h, Ms now)
        {
            return !h.synthetic && h.timing.type == TimingType::Interval && h.timing.from <= now
                && h.timing.to >= now + kDragLastingMs;
        }

        // How far short of depthYd outside every avoided and every lasting hazard the boss's stop `s` is (0 = clear).
        inline float DragStopShort(Input const& in, Geo::Vec3 const& s)
        {
            Park const& pk = in.park;
            float worst = 0.f;
            for (Hazard const& h : pk.avoid)
                worst = std::max(worst, pk.depthYd - MinSd(h.shape, h.poses, s));
            for (Hazard const& h : in.hazards)
                if (DragLasting(h, in.now))
                    worst = std::max(worst, pk.depthYd - MinSd(h.shape, h.poses, s));
            return worst;
        }

        // Where the boss stops when the tank stands at p (ParkOk's rule); false while p is within his trigger (he
        // does not move).
        inline bool DragStop(Park const& pk, Geo::Vec3 const& p, Geo::Vec3& stop)
        {
            float const d = Dist2(p, pk.boss);
            if (d <= pk.triggerYd)
                return false;
            float const k = pk.stopYd / std::max(d, 1e-3f);
            stop = { p.x + (pk.boss.x - p.x) * k, p.y + (pk.boss.y - p.y) * k, pk.boss.z };
            return true;
        }

        // Round 3 (HEROIC-3 fix 3): how far p lies inside the bounds' areas (the nearest edge of the area holding it,
        // the best one when several do): the walls of a fight that fenced its floor with Within. kInf with no areas.
        inline float BoundsClearance(std::vector<Bounds> const& all, Geo::Vec3 const& p)
        {
            float clear = kInf;
            for (Bounds const& b : all)
            {
                if (b.areas.empty())
                    continue;
                float best = 0.f;
                for (BoundsArea const& a : b.areas)
                {
                    if (!BossMechanics::DropSpot::InArea(a, p))
                        continue;
                    float c = kInf;
                    if (a.polygon.size() >= 3)
                        for (std::size_t i = 0; i < a.polygon.size(); ++i)
                            c = std::min(c, BossMechanics::DropSpot::SegmentDistance(p, a.polygon[i],
                                a.polygon[(i + 1) % a.polygon.size()]));
                    else
                        c = a.radius - Geo::Dist2d(a.center.x, a.center.y, p.x, p.y);
                    best = std::max(best, c);
                }
                clear = std::min(clear, best);
            }
            return clear;
        }

        constexpr float kDragGroupComfortYd = 8.f;     // a stop this near the group's centroid costs nothing
        // Review R2-M1 (c): per yard beyond it, at most kDragGroupCapYd of them: the pull toward the group is worth
        // at most that many yards of walk (path 1 / yd), never a long drag of its own.
        constexpr float kDragGroupWeight = 1.f;
        constexpr float kDragGroupCapYd = 5.f;
        // Review R2-M1 (b): the boss faces his tank; a stop whose tank spot lies within this of the bearing to the
        // group (the group in his front arc: frontals and cleaves at it) costs kDragFrontPenalty.
        constexpr float kDragFrontHalfDeg = 60.f;
        constexpr float kDragFrontPenalty = 25.f;
        constexpr float kDragGroupMaxYd = 40.f;        // R2-M1 (a): members farther from the boss do not count
        constexpr std::uint32_t kDragGroupMin = 2;     // ...and fewer than this counting: no group term
        constexpr float kDragWallComfortYd = 8.f;      // a stop this far inside the bounds costs nothing
        constexpr float kDragWallWeight = 1.f;         // per yard short of it
        constexpr float kDragOpenRingYd = 5.f;         // open floor: the stop and 8 points this far round it
        constexpr float kDragOpenWeight = 6.f;         // for all nine in a lasting pool

        // Round 3 (HEROIC-3 fix 3): the drag-out's score term for a tank spot p: where the boss then stops (his spot
        // when p is within his trigger), kDragGroupWeight per yard beyond kDragGroupComfortYd from the group's
        // centroid (at most kDragGroupCapYd of them), kDragFrontPenalty when the group lies in his front arc toward
        // the tank at p (review R2-M1), kDragWallWeight per yard short of kDragWallComfortYd inside the bounds, and
        // kDragOpenWeight times the share of the stop's floor (the stop and kDragOpenRingYd round it) under lasting
        // pools. 0 for any solve but a drag-out (Park, inside = false).
        inline float DragScore(Input const& in, Geo::Vec3 const& p)
        {
            Park const& pk = in.park;
            if (!pk.present || pk.inside || !in.params.dragSteer)
                return 0.f;
            Geo::Vec3 stop = pk.boss;
            DragStop(pk, p, stop);
            float s = 0.f;
            if (pk.hasGroup)
            {
                s += kDragGroupWeight * std::clamp(Dist2(stop, pk.group) - kDragGroupComfortYd, 0.f, kDragGroupCapYd);
                // Facing guard: he faces the tank at p from his stop.
                float const tx = p.x - stop.x;
                float const ty = p.y - stop.y;
                float const gx = pk.group.x - stop.x;
                float const gy = pk.group.y - stop.y;
                float const tl = std::hypot(tx, ty);
                float const gl = std::hypot(gx, gy);
                if (tl > 0.1f && gl > 1.f
                    && (tx * gx + ty * gy) / (tl * gl) > std::cos(Geo::DegToRad(kDragFrontHalfDeg)))
                    s += kDragFrontPenalty;
            }
            float const clear = BoundsClearance(in.bounds, stop);
            if (clear < kDragWallComfortYd)
                s += kDragWallWeight * (kDragWallComfortYd - clear);
            std::uint32_t covered = 0;
            for (std::uint32_t k = 0; k < 9; ++k)
            {
                float const b = Geo::kTwoPi * static_cast<float>(k) / 8.f;
                float const r = k == 8 ? 0.f : kDragOpenRingYd;
                Geo::Vec3 const q{ stop.x + std::cos(b) * r, stop.y + std::sin(b) * r, stop.z };
                bool pooled = false;
                for (Hazard const& h : in.hazards)
                    if (DragLasting(h, in.now) && MinSd(h.shape, h.poses, q) <= 0.f)
                    {
                        pooled = true;
                        break;
                    }
                for (std::size_t i = 0; !pooled && i < pk.avoid.size(); ++i)
                    pooled = MinSd(pk.avoid[i].shape, pk.avoid[i].poses, q) <= 0.f;
                covered += pooled ? 1 : 0;
            }
            s += kDragOpenWeight * static_cast<float>(covered) / 9.f;
            return s;
        }

        // The wide pass's candidates: the boss's stop on kDragWideBearings bearings round where he stands at each of
        // kDragWideRadii, the tank stopYd beyond it on the same bearing (he walks straight at it and stops there).
        // Kept: stops clear of every avoided and lasting hazard by depthYd (DragStopShort at most `maxShortYd`: 0 for
        // the wide pass, the clip's allowance for the clip) and inside the bounds; the tank's spot is the caller's
        // business. Points within kStepYd of `existing` are left out.
        inline std::vector<Geo::Vec3> DragWideCandidates(Input const& in, std::vector<Geo::Vec3> const& existing,
            float maxShortYd = 0.f)
        {
            Park const& pk = in.park;
            std::vector<Geo::Vec3> out;
            for (float r : kDragWideRadii)
            {
                if (r + pk.stopYd <= pk.triggerYd + kStepYd)
                    continue;
                for (std::uint32_t i = 0; i < kDragWideBearings; ++i)
                {
                    float const b = Geo::kTwoPi * i / kDragWideBearings;
                    Geo::Vec3 const stop{ pk.boss.x + std::cos(b) * r, pk.boss.y + std::sin(b) * r, pk.boss.z };
                    if (DragStopShort(in, stop) > maxShortYd || !BossMechanics::DropSpot::InBounds(in.bounds, stop))
                        continue;
                    Geo::Vec3 const p{ pk.boss.x + std::cos(b) * (r + pk.stopYd),
                        pk.boss.y + std::sin(b) * (r + pk.stopYd), in.bot.z };
                    bool const dup = std::any_of(existing.begin(), existing.end(), [&p](Geo::Vec3 const& e)
                    {
                        return Dist2(e, p) < kStepYd;
                    });
                    if (!dup)
                        out.push_back(p);
                }
            }
            return out;
        }
    }

    // ---- Gnomeregan fallout fix E (and A's clip): crossing a standing ground zone at a cost ----

    namespace Detail
    {
        // A standing ground zone a crossing plan may walk through: Hazard::crossable (the view's
        // ViewRules::CrossableByDefault), never lethal, synthetic or a front, an Interval.
        inline bool CrossableKind(Hazard const& h)
        {
            return h.crossable && !h.lethal && !h.synthetic && !h.front && h.timing.type == TimingType::Interval;
        }

        // ...that a new crossing plan may enter at `at`: hot by then and for kDragLastingMs more (a pool still
        // arming is not entered, one about to go is waited out). `anyTime` (the Escape's re-check of a crossing plan
        // under way, R m-1): the kind alone, so a crossable zone that warns or turns hot on the rest of the way is
        // priced by CrossTime instead of blocking it.
        inline bool Crossable(Hazard const& h, Ms at, bool anyTime = false)
        {
            return CrossableKind(h) && (anyTime || (h.timing.from <= at && h.timing.to >= at + kDragLastingMs));
        }

        // Inside (the exact hitbox, drift kept) a crossable zone of any timing.
        inline bool InCrossable(Input const& in, Geo::Vec3 const& p)
        {
            return std::any_of(in.hazards.begin(), in.hazards.end(), [&p](Hazard const& h)
            {
                return CrossableKind(h) && MinSd(h.shape, h.poses, p) <= std::max(0.f, h.driftYd);
            });
        }

        inline bool AnyCrossable(Input const& in, Ms at, bool anyTime = false)
        {
            return std::any_of(in.hazards.begin(), in.hazards.end(), [at, anyTime](Hazard const& h)
            {
                return Crossable(h, at, anyTime);
            });
        }
    }

    // The input without the hazards crossable at `at` (Detail::Crossable): what a crossing plan's path is checked
    // against (every other hazard, lethal walls included, still blocks it).
    inline Input WithoutCrossable(Input const& in, Ms at, bool anyTime = false)
    {
        Input out = in;
        std::erase_if(out.hazards, [at, anyTime](Hazard const& h) { return Detail::Crossable(h, at, anyTime); });
        return out;
    }

    // The time `path`, walked from `start` as CheckPath times it, spends inside the hazards crossable at `at` while
    // they are hot: exact hitboxes (drift kept, no yard or time margin), Plan::exposure's measure.
    inline Ms CrossTime(Input const& in, std::vector<Geo::Vec3> const& path, Ms start, Ms at, bool anyTime = false)
    {
        Input exact;
        exact.bot = path.empty() ? in.bot : path.front();
        exact.speed = in.speed;
        exact.now = in.now;
        exact.params = in.params;
        exact.params.marginMs = Ms(0);
        for (Hazard const& h : in.hazards)
            if (Detail::Crossable(h, at, anyTime))
            {
                exact.hazards.push_back(h);
                exact.hazards.back().marginYd = std::max(0.f, h.driftYd);
            }
        if (exact.hazards.empty() || path.size() < 2)
            return Ms(0);
        return Detail::WalkPath(exact, path, start, true, true).timeInsideHot;
    }

    // bot-pool-crossing B (review B1): the worst-case tick damage `path`, walked from `start` as CheckPath times it
    // (start delay included), takes in the hazards crossable at `at` (Hazard::crossTickDamage / crossTickMs). Each
    // zone keeps its own clock: every separate stay in one (an entry, a re-entry) costs a tick at once and one more
    // per tick inside, 1 + floor((stay + jitter) / tick); a linger (tick 0) one hit per stay. Overlapping zones each
    // charge their own ticks. Hazards sharing an id (a ZoneSet's circles, which hit once per pass) are one zone. Exact
    // hitboxes (drift kept, no margin), sampled every kCrossSampleYd, hot by their window only.
    // Re-review n1: a sample counts as inside within half a sample of the hitbox, so a pool edge clipped between two
    // samples is charged and the measured stay is never shorter than the true one; each stay is then padded by
    // kCrossTickJitter before flooring (the server's fixed-grid pass clock catches up after a late map update, so a
    // pass can land less than a tick after the last).
    // Re-review n3: with `paidOnEntry` (the re-check of a crossing under way, walked from where the bot stands), the
    // stay in a zone the bot is already inside has paid its entry tick: it costs ceil(stay / tick), a pass in every
    // tick-long window of it (the bot's view has no zone phase), nothing for a linger; a later re-entry into it is a
    // new stay.
    constexpr float kCrossSampleYd = 0.25f;
    constexpr Ms kCrossTickJitter{ 100 };
    inline std::uint64_t CrossDamage(Input const& in, std::vector<Geo::Vec3> const& path, Ms start, Ms at,
        bool anyTime = false, bool paidOnEntry = false)
    {
        struct Zone
        {
            std::uint32_t id = 0;
            std::uint32_t damage = 0;
            Ms tick{ 0 };
            std::vector<Hazard const*> parts;
            bool inside = false;
            Ms enteredAt{ 0 };
            Ms lastAt{ 0 };
            bool paid = false;
            std::uint64_t charged = 0;
        };
        std::vector<Zone> zones;
        for (Hazard const& h : in.hazards)
        {
            if (!Detail::Crossable(h, at, anyTime) || h.crossTickDamage == 0)
                continue;
            auto it = std::find_if(zones.begin(), zones.end(), [&h](Zone const& z) { return z.id == h.id; });
            if (it == zones.end())
            {
                zones.push_back({});
                it = std::prev(zones.end());
                it->id = h.id;
            }
            it->damage = std::max(it->damage, h.crossTickDamage);
            it->tick = it->parts.empty() ? h.crossTickMs : std::min(it->tick, h.crossTickMs);
            it->parts.push_back(&h);
        }
        if (zones.empty() || path.empty())
            return 0;

        float const speed = Detail::Speed(in);
        Ms const moveStart = start + in.params.startDelay;
        auto charge = [&](Zone& z)
        {
            Ms const stay = z.lastAt - z.enteredAt;
            std::uint64_t ticks = 1;
            if (z.paid)
                ticks = z.tick > Ms(0)
                    ? static_cast<std::uint64_t>((stay + z.tick - Ms(1)) / z.tick) : 0;
            else if (z.tick > Ms(0))
                ticks = 1 + static_cast<std::uint64_t>((stay + kCrossTickJitter) / z.tick);
            z.charged += ticks * z.damage;
            z.inside = false;
            z.paid = false;
        };
        float walked = 0.f;
        bool first = true;
        auto sample = [&](Geo::Vec3 const& p)
        {
            Ms const t = moveStart + Detail::TravelMs(walked, speed);
            for (Zone& z : zones)
            {
                bool hit = false;
                for (Hazard const* h : z.parts)
                    if (h->timing.from <= t && t <= Detail::HazardEnd(*h)
                        && Detail::MinSd(h->shape, h->poses, p) <= std::max(0.f, h->driftYd) + kCrossSampleYd / 2.f)
                    {
                        hit = true;
                        break;
                    }
                if (hit && !z.inside)
                {
                    z.inside = true;
                    z.enteredAt = t;
                    z.paid = first && paidOnEntry;
                }
                if (hit)
                    z.lastAt = t;
                else if (z.inside)
                    charge(z);
            }
            first = false;
        };
        sample(path.front());
        for (std::size_t i = 1; i < path.size(); ++i)
        {
            Geo::Vec3 const& a = path[i - 1];
            Geo::Vec3 const& b = path[i];
            float const len = Detail::Dist3(a, b);
            std::uint32_t const steps = std::max<std::uint32_t>(1, static_cast<std::uint32_t>(std::ceil(len
                / kCrossSampleYd)));
            for (std::uint32_t k = 1; k <= steps; ++k)
            {
                float const f = float(k) / float(steps);
                walked += len / float(steps);
                sample({ a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f });
            }
        }
        std::uint64_t total = 0;
        for (Zone& z : zones)
        {
            if (z.inside)
                charge(z);
            total += z.charged;
        }
        return total;
    }

    // Review R2-M1 (a): the group's center for the drag-out's steering: the members within kDragGroupMaxYd of the
    // boss (the caller passes the living, in-combat ones), false when fewer than kDragGroupMin count (no group term).
    inline bool DragGroupCenter(std::vector<Geo::Vec3> const& members, Geo::Vec3 const& boss, Geo::Vec3& out)
    {
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
        std::uint32_t n = 0;
        for (Geo::Vec3 const& m : members)
        {
            if (Detail::Dist2(m, boss) > Detail::kDragGroupMaxYd)
                continue;
            x += m.x;
            y += m.y;
            z += m.z;
            ++n;
        }
        if (n < Detail::kDragGroupMin)
            return false;
        out = { x / n, y / n, z / n };
        return true;
    }

    // Review R M-3: the ids the episode clock runs on: the avoided hazards the boss at `boss` is not yet `depthYd`
    // outside (ParkStopOk's rule per hazard). A satisfied drag leaves none, so its episode ends.
    inline std::vector<std::uint32_t> DragUnsatisfied(std::vector<Hazard> const& avoid, Geo::Vec3 const& boss,
        float depthYd)
    {
        std::vector<std::uint32_t> ids;
        for (Hazard const& h : avoid)
            if (Detail::MinSd(h.shape, h.poses, boss) < depthYd
                && std::find(ids.begin(), ids.end(), h.id) == ids.end())
                ids.push_back(h.id);
        return ids;
    }

    namespace Detail
    {

        // ---- Drop spot (Stratholme build X2; the terms and their order are in MechanicDropSpot.h) ----

        // The carried shape the drop rule is for, while it lives; nullptr otherwise.
        inline Carried const* DropCarried(Input const& in)
        {
            if (!in.drop.present)
                return nullptr;
            for (Carried const& c : in.carried)
                if (c.id == in.drop.id && CarriedLive(in, c))
                    return &c;
            return nullptr;
        }

        // The centroid of the allies the carried shape counts; false when it counts none.
        inline bool DropCentroid(Input const& in, Carried const& c, Geo::Vec3& out)
        {
            float x = 0.f;
            float y = 0.f;
            std::uint32_t n = 0;
            for (std::uint32_t idx : c.allies)
                if (idx < in.allies.size())
                {
                    x += in.allies[idx].p.x;
                    y += in.allies[idx].p.y;
                    ++n;
                }
            if (!n)
                return false;
            out = { x / n, y / n, in.bot.z };
            return true;
        }

        // Zul'Gurub BM-Z2 (AR10, MechanicAimOff.h): the lanes the bot carries aimed at it, posed with the bot at p,
        // each counted ally within the rule's pad of one costing AimOff::AllyCost.
        inline float AimOffScore(Input const& in, Geo::Vec3 const& p)
        {
            float s = 0.f;
            for (Carried const& c : in.carried)
            {
                if (c.mode != Carried::Mode::AimedAtBot || !CarriedLive(in, c))
                    continue;
                Geo::Pose const pose = CarriedPose(c, p, c.fixedFacing);
                for (std::uint32_t idx : c.allies)
                {
                    if (idx >= in.allies.size())
                        continue;
                    Ally const& a = in.allies[idx];
                    float const clear = SignedDistance(c.shape, pose, a.p) - c.marginYd - a.slackYd;
                    s += BossMechanics::AimOff::AllyCost(clear, in.drop.aimPadYd);
                }
            }
            return s;
        }

        // Dire Maul BM-D3 (F65, MechanicClearLine.h): the hazards the clear line counts: lasting (a persistent zone or
        // a mine, not an instant hit, a projectile, a front or another player's shape), still there at the landing,
        // and not holding the lane's source (no spot clears that one).
        inline bool ClearLineCounts(Input const& in, Hazard const& h, Geo::Vec3 const& source)
        {
            if (h.synthetic || h.front || h.poses.empty())
                return false;
            TimingType const t = h.timing.type;
            if (t != TimingType::Interval && t != TimingType::MineArming && t != TimingType::MineArmed)
                return false;
            if (h.timing.to < in.drop.landAt)
                return false;
            return MinSd(h.shape, h.poses, source) > 0.f;
        }

        // The clear line's cost with the bot at p: every lane it carries aimed at it, from its source to p, pays
        // ClearLine::CrossCost for each counted hazard its band (half width + clearPadYd + the hazard's margin)
        // reaches.
        inline float ClearLineScore(Input const& in, Geo::Vec3 const& p)
        {
            namespace CL = BossMechanics::ClearLine;
            float s = 0.f;
            for (Carried const& c : in.carried)
            {
                if (c.mode != Carried::Mode::AimedAtBot || !CarriedLive(in, c))
                    continue;
                Geo::Vec3 const src{ c.source.x, c.source.y, p.z };
                float const band = (c.shape.type == ShapeType::Line ? c.shape.width * 0.5f : 0.f) + in.drop.clearPadYd;
                for (Hazard const& h : in.hazards)
                {
                    if (!ClearLineCounts(in, h, src))
                        continue;
                    float const deepest = CL::Deepest(src, p, [&h](Geo::Vec3 const& q)
                    {
                        return MinSd(h.shape, h.poses, q);
                    });
                    s += CL::CrossCost(band + h.marginYd - deepest);
                }
            }
            return s;
        }

        // KeepFarthest (BM-D3): the cost of standing short of the farthest other member (Input::standing) from each
        // lane's source plus farLeadYd.
        inline float FarScore(Input const& in, Geo::Vec3 const& p)
        {
            namespace CL = BossMechanics::ClearLine;
            float s = 0.f;
            for (Carried const& c : in.carried)
            {
                if (c.mode != Carried::Mode::AimedAtBot || !CarriedLive(in, c))
                    continue;
                Geo::Vec3 const src{ c.source.x, c.source.y, p.z };
                s += CL::FarCost(CL::FarNeed(src, in.standing, in.drop.farLeadYd), Dist2(src, p));
            }
            return s;
        }

        // The drop rule's score with the bot at p (lower is better): avoid points, range and room always, behind the
        // group always, the aimed lanes (AimOff) always; then a preferred spot (a bonus, nothing else counts), or
        // staging next to an enterable one, else the room's edge and the distance from the group.
        inline float DropScore(Input const& in, Geo::Vec3 const& p)
        {
            namespace DS = BossMechanics::DropSpot;
            Carried const* c = DropCarried(in);
            if (!c)
                return 0.f;
            Drop const& d = in.drop;
            float s = 0.f;
            if (d.aimPadYd > 0.f)
                s += AimOffScore(in, p);
            if (d.clearLine)
                s += ClearLineScore(in, p);     // Dire Maul BM-D3 (F65)
            if (d.farLeadYd > 0.f)
                s += FarScore(in, p);
            Geo::Pose const pose = CarriedPose(*c, p, c->fixedFacing);
            for (DropCircle const& a : d.avoid)
            {
                float const gap = a.r + DS::kAvoidPadYd - SignedDistance(c->shape, pose, { a.c.x, a.c.y, pose.z });
                if (gap > 0.f)
                    s += DS::kAvoidBase + DS::kAvoidPerYd * gap;
            }
            if (d.maxRangeYd > 0.f)
                s += DS::kRangePerYd * std::max(0.f, Dist2(d.rangeFrom, p) - d.maxRangeYd);
            float const room = DS::RoomDistance(d, p);
            if (room < 0.f)
                s += DS::kOutsideBase + DS::kOutsidePerYd * -room;
            Geo::Vec3 centroid;
            bool const group = DropCentroid(in, *c, centroid);
            if (d.behind && group)
            {
                float const reach = c->mode == Carried::Mode::OnBot ? Geo::Bounds(c->shape) : 0.f;
                s += DS::kBehindPerYd * std::max(0.f, DS::Ahead(centroid, d.travelFacing, p, reach));
            }
            if (DS::InsidePrefer(d, p))
                return s - DS::kPreferBonus;
            if (float const stage = DS::StageBonus(d, p); stage > 0.f)
                return s - stage;
            if (d.edge && std::isfinite(room))
                s += DS::kEdgePerYd * std::max(0.f, room - DS::kEdgeInsetYd);
            if (d.away && group)
                s -= DS::kAwayPerYd * std::min(Dist2(centroid, p), DS::kAwayCapYd);
            return s;
        }

        // Drop rule candidates within the walk before the landing: in and around each preferred spot (staging points
        // just outside an enterable one), along the room's edge, and away from the group.
        inline void DropCandidates(Input const& in, std::vector<Geo::Vec3>& out)
        {
            namespace DS = BossMechanics::DropSpot;
            Carried const* c = DropCarried(in);
            if (!c)
                return;
            Drop const& d = in.drop;
            Geo::Vec3 const& bot = in.bot;
            float const reach = Speed(in) * SecondsOf(std::max(Ms(0), d.landAt - in.now)) + 2.f;
            auto push = [&](Geo::Vec3 const& q)
            {
                if (Dist2(bot, q) <= reach)
                    out.push_back({ q.x, q.y, bot.z });
            };
            auto polar = [](Geo::Vec3 const& from, float bearing, float r)
            {
                return Geo::Vec3{ from.x + std::cos(bearing) * r, from.y + std::sin(bearing) * r, from.z };
            };
            for (DropCircle const& pr : d.prefer)
            {
                float const base = Dist2(bot, pr.c) > 1e-3f ? std::atan2(bot.y - pr.c.y, bot.x - pr.c.x) : 0.f;
                push(pr.c);
                for (float off : { 0.f, 0.5f, -0.5f, 1.f, -1.f })
                {
                    for (float r : { pr.r - 1.f, pr.r * 0.5f })
                        if (r > 0.f)
                            push(polar(pr.c, base + off, r));
                    if (pr.enterable)
                        push(polar(pr.c, base + off, pr.r + c->marginYd + DS::kStageGapYd));
                }
            }
            if (d.edge)
                for (Geo::Vec3 const& q : DS::EdgePoints(d, DS::kEdgeInsetYd * 0.5f, bot.z))
                    push(q);
            // Zul'Gurub BM-Z2 (AR10): spots turning each aimed lane away from the group it counts.
            if (d.aimPadYd > 0.f)
            {
                std::vector<Geo::Vec3> aims;
                for (Carried const& lane : in.carried)
                {
                    Geo::Vec3 groupAt;
                    if (lane.mode != Carried::Mode::AimedAtBot || !CarriedLive(in, lane)
                        || !DropCentroid(in, lane, groupAt))
                        continue;
                    BossMechanics::AimOff::Candidates({ lane.source.x, lane.source.y, bot.z }, groupAt, bot, aims);
                }
                for (Geo::Vec3 const& q : aims)
                    push(q);
            }
            // Dire Maul BM-D3 (F65): spots round each aimed lane's source, at the bot's distance (or the farthest
            // member's plus the lead) and a little farther, turned off its bearing.
            if (d.clearLine || d.farLeadYd > 0.f)
            {
                std::vector<Geo::Vec3> round;
                for (Carried const& lane : in.carried)
                {
                    if (lane.mode != Carried::Mode::AimedAtBot || !CarriedLive(in, lane))
                        continue;
                    Geo::Vec3 const src{ lane.source.x, lane.source.y, bot.z };
                    float const need = d.farLeadYd > 0.f
                        ? BossMechanics::ClearLine::FarNeed(src, in.standing, d.farLeadYd) : 0.f;
                    BossMechanics::ClearLine::Candidates(src, bot, need, round);
                }
                for (Geo::Vec3 const& q : round)
                    push(q);
            }
            Geo::Vec3 centroid;
            if (d.away && DropCentroid(in, *c, centroid))
            {
                float const base = Dist2(bot, centroid) > 1e-3f ? std::atan2(bot.y - centroid.y, bot.x - centroid.x)
                    : 0.f;
                for (std::uint32_t i = 0; i < DS::kAwayBearings; ++i)
                    for (float r : DS::kAwayRings)
                        push(polar(centroid, base - Geo::kPi * 0.5f
                            + Geo::kPi * static_cast<float>(i) / static_cast<float>(DS::kAwayBearings - 1), r));
            }
        }

        // ---- Clean ground behind the bot (Molten Core BM-MC1, F17; the costs are in MechanicClearBehind.h) ----

        // How far the bot can walk before the flight leaves.
        inline float ThrowWalkYd(Input const& in, Throw const& t)
        {
            return Speed(in) * SecondsOf(std::max(Ms(0), t.landAt - in.now - in.params.startDelay));
        }

        // Where a bot on its way to c (dist yd off) stands when the flight leaves: c, or as far as it got.
        inline Geo::Vec3 ThrowFrom(Input const& in, Throw const& t, Geo::Vec3 const& c, float dist)
        {
            float const walk = ThrowWalkYd(in, t);
            if (dist <= walk || dist < 1e-3f)
                return c;
            float const u = walk / dist;
            return { in.bot.x + (c.x - in.bot.x) * u, in.bot.y + (c.y - in.bot.y) * u,
                in.bot.z + (c.z - in.bot.z) * u };
        }

        inline bool ThrowTakes(Throw const& t, Geo::Vec3 const& from)
        {
            return !t.shaped || SignedDistance(t.hit, t.hitPose, from) <= 0.f;
        }

        // What a flight of `flown` yd from `from` meets.
        inline BossMechanics::ClearBehind::Met ThrowMeets(Throw const& t, Geo::Vec3 const& from, float flown)
        {
            namespace CB = BossMechanics::ClearBehind;
            CB::Track const track = CB::TrackOf(t.spec, t.source, from, flown);
            CB::Met met = CB::Meets(t.circles, track, t.spec.padYd);
            for (Hazard const& h : t.shapes)
                met.Add(t.spec.padYd - BossMechanics::ClearLine::Deepest(track.a, track.b, [&h](Geo::Vec3 const& q)
                {
                    return MinSd(h.shape, h.poses, q);
                }));
            return met;
        }

        // The pools the flights meet with the bot sent to c, the whole way flown (ScoreFlights reads the walls).
        inline float ThrowCost(Input const& in, Geo::Vec3 const& c, float dist)
        {
            float s = 0.f;
            for (Throw const& t : in.throws)
            {
                if (t.landAt < in.now)
                    continue;
                Geo::Vec3 const from = ThrowFrom(in, t, c, dist);
                if (ThrowTakes(t, from))
                    s += BossMechanics::ClearBehind::Cost(ThrowMeets(t, from, t.spec.yards));
            }
            return s;
        }

        inline void ThrowCandidates(Input const& in, std::vector<Geo::Vec3>& out)
        {
            for (Throw const& t : in.throws)
                if (t.landAt >= in.now)
                    BossMechanics::ClearBehind::Candidates(t.source, in.bot, ThrowWalkYd(in, t), out);
        }

        // Blackrock Depths WP-DS: a strict set the bot stands outside offers, per area, the point kStrictInsetYd inside
        // its edge nearest the bot and the area's middle (a polygon's vertex mean, a circle's center), at the bot's
        // height kept in the area's z band (the navmesh probe snaps them). The role ring covers spots near the target.
        constexpr float kStrictInsetYd = 1.5f;

        inline void StrictCandidates(Input const& in, std::vector<Geo::Vec3>& out)
        {
            for (Bounds const& b : in.bounds)
            {
                if (!b.strict || BossMechanics::DropSpot::InBounds(b, in.bot))
                    continue;
                for (BoundsArea const& a : b.areas)
                {
                    float const z = std::clamp(in.bot.z, a.zMin, a.zMax);
                    if (a.polygon.size() >= 3)
                    {
                        Geo::Vec3 mid{ 0.f, 0.f, z };
                        for (Geo::Vec3 const& v : a.polygon)
                        {
                            mid.x += v.x / static_cast<float>(a.polygon.size());
                            mid.y += v.y / static_cast<float>(a.polygon.size());
                        }
                        Geo::Vec3 best = mid;
                        float bestD = kInf;
                        for (std::size_t i = 0; i < a.polygon.size(); ++i)
                        {
                            Geo::Vec3 const& p = a.polygon[i];
                            Geo::Vec3 const& q = a.polygon[(i + 1) % a.polygon.size()];
                            float const ex = q.x - p.x;
                            float const ey = q.y - p.y;
                            float const len2 = ex * ex + ey * ey;
                            float const u = len2 > 1e-6f ? std::clamp(((in.bot.x - p.x) * ex + (in.bot.y - p.y) * ey)
                                / len2, 0.f, 1.f) : 0.f;
                            Geo::Vec3 const e{ p.x + ex * u, p.y + ey * u, z };
                            float const d = Geo::Dist2d(e.x, e.y, in.bot.x, in.bot.y);
                            if (d < bestD)
                            {
                                bestD = d;
                                best = e;
                            }
                        }
                        float const toMid = Geo::Dist2d(best.x, best.y, mid.x, mid.y);
                        float const step = std::min(kStrictInsetYd, toMid * 0.5f);
                        if (toMid > 1e-3f)
                            out.push_back({ best.x + (mid.x - best.x) / toMid * step,
                                best.y + (mid.y - best.y) / toMid * step, z });
                        out.push_back(mid);
                    }
                    else if (a.radius > 0.f)
                    {
                        float const d = Geo::Dist2d(a.center.x, a.center.y, in.bot.x, in.bot.y);
                        float const r = std::max(0.f, a.radius - kStrictInsetYd);
                        if (d > 1e-3f)
                            out.push_back({ a.center.x + (in.bot.x - a.center.x) / d * r,
                                a.center.y + (in.bot.y - a.center.y) / d * r, z });
                        out.push_back({ a.center.x, a.center.y, z });
                    }
                }
            }
        }

        // All M3 candidates (targeted: they go before the blanket rings).
        inline void PlayerKindCandidates(Input const& in, float reach, std::vector<Geo::Vec3>& out)
        {
            StrictCandidates(in, out);  // WP-DS
            for (Region const& r : in.regions)
                if (RegionLive(in, r))
                    RegionCandidates(in, r, out);
            bool carriedCircle = false;
            for (Carried const& c : in.carried)
            {
                if (!CarriedLive(in, c))
                    continue;
                CarriedCandidates(in, c, out);
                carriedCircle = carriedCircle || (c.mode == Carried::Mode::OnBot && c.shape.type == ShapeType::Circle);
            }
            DropCandidates(in, out);   // Stratholme X2: the drop rule's spots
            ThrowCandidates(in, out);  // Molten Core BM-MC1: spots round each flight's source
            // Slot ring: 16 bearings on the role band's outer radius, rotated by the bot's slot among the carriers
            // (M2's role ring sits at mid-band, too tight for a spread around a target at reach).
            if (carriedCircle && in.role.present && in.params.slotRing)
            {
                float const r = std::max(in.role.minYd, in.role.maxYd - 0.05f);
                float const rot = in.slotCount ? Geo::kTwoPi * (in.slot % in.slotCount) / in.slotCount : 0.f;
                for (std::uint32_t i = 0; i < kRingBearings; ++i)
                    PushPolar(out, in.role.anchor, rot + Geo::kTwoPi * i / kRingBearings, r, in.role.anchor.z);
            }
            if (in.far.present)
            {
                float const base = Dist2(in.bot, in.far.from) > 1e-3f
                    ? std::atan2(in.bot.y - in.far.from.y, in.bot.x - in.far.from.x) : 0.f;
                for (std::uint32_t i = 0; i < 8; ++i)
                    for (float k : { 0.5f, 1.f })
                        PushPolar(out, in.bot, base - Geo::kPi * 0.5f + Geo::kPi * i / 7.f, reach * k, in.bot.z);
            }
            if (in.park.present)
                ParkCandidates(in, out);
        }

        // The pocket pass's candidates (Params::hazardEdgeArcs, Stratholme SWEEP-2 D6): kPocketBearings points round
        // the free edge of every circle and donut hazard (each pose), marginYd + kExitPushYd outside it (a donut's
        // hole: inside the hole), within reach of the bot. Exits only leave the hazards that hold the bot, radially,
        // and the rings around it are blanket; neither aims at a pocket between hazards that do not hold it. Points
        // within kStepYd of `existing` (the candidates already tried) or of each other are left out; nearest first,
        // at most kMaxPocketCandidates. Points inside another hazard drop out in the pre-filter, as usual.
        inline std::vector<Geo::Vec3> HazardEdgeCandidates(Input const& in, float reach,
            std::vector<Geo::Vec3> const& existing)
        {
            Geo::Vec3 const& bot = in.bot;
            float const r = std::max(reach, kMinReachYd);
            std::vector<std::pair<float, Geo::Vec3>> pts;
            auto edge = [&](Geo::Pose const& pose, float radius)
            {
                if (radius <= 0.f)
                    return;
                Geo::Vec3 const c{ pose.x, pose.y, bot.z };
                if (Dist2(bot, c) > r + radius)
                    return;     // no point of this edge is within reach
                for (std::uint32_t i = 0; i < kPocketBearings; ++i)
                {
                    float const b = Geo::kTwoPi * static_cast<float>(i) / static_cast<float>(kPocketBearings);
                    Geo::Vec3 const p{ c.x + std::cos(b) * radius, c.y + std::sin(b) * radius, bot.z };
                    float const d = Dist2(bot, p);
                    if (d <= r)
                        pts.push_back({ d, p });
                }
            };
            for (Hazard const& h : in.hazards)
            {
                if (h.shape.type != ShapeType::Circle && h.shape.type != ShapeType::Donut)
                    continue;
                float const push = h.marginYd + kExitPushYd;
                for (Geo::Pose const& pose : h.poses)
                {
                    edge(pose, h.shape.radius + push);
                    if (h.shape.type == ShapeType::Donut)
                        edge(pose, h.shape.inner - push);
                }
            }
            std::sort(pts.begin(), pts.end(), [](auto const& a, auto const& b)
            {
                if (a.first != b.first)
                    return a.first < b.first;
                if (a.second.x != b.second.x)
                    return a.second.x < b.second.x;
                return a.second.y < b.second.y;
            });
            std::vector<Geo::Vec3> out;
            if (pts.empty())
                return out;
            out.reserve(std::min<std::size_t>(pts.size(), kMaxPocketCandidates));
            // Dedup on a kStepYd hash grid (3x3 neighborhood), as Candidates does.
            std::unordered_map<std::int64_t, std::vector<Geo::Vec3>> cells;
            cells.reserve((existing.size() + kMaxPocketCandidates) * 2);
            auto key = [](std::int64_t cx, std::int64_t cy) { return (cx << 32) ^ (cy & 0xffffffffll); };
            auto cellOf = [](float v) { return static_cast<std::int64_t>(std::floor(v / kStepYd)); };
            auto near = [&](Geo::Vec3 const& p)
            {
                std::int64_t const cx = cellOf(p.x);
                std::int64_t const cy = cellOf(p.y);
                for (std::int64_t ix = cx - 1; ix <= cx + 1; ++ix)
                    for (std::int64_t iy = cy - 1; iy <= cy + 1; ++iy)
                    {
                        auto it = cells.find(key(ix, iy));
                        if (it == cells.end())
                            continue;
                        for (Geo::Vec3 const& q : it->second)
                            if (Dist2(q, p) < kStepYd)
                                return true;
                    }
                return false;
            };
            for (Geo::Vec3 const& q : existing)
                cells[key(cellOf(q.x), cellOf(q.y))].push_back(q);
            for (auto const& [d, p] : pts)
            {
                if (out.size() >= kMaxPocketCandidates)
                    break;
                if (near(p))
                    continue;
                out.push_back(p);
                cells[key(cellOf(p.x), cellOf(p.y))].push_back(p);
            }
            return out;
        }
    }

    // Stratholme X2: the Zones of the drop's enterable preferred spots (`ids`: their mechanic ids) stop being hot at
    // drop.enterAt - marginMs (a plain or lasting window; a projectile or mine is left alone), so a target inside one
    // is safe from an arrival at enterAt on and the way in is free after it. A window that would end before it starts
    // is emptied. Idempotent: the view calls it after every player pass, and BuildInput rebuilds the hazards (whole)
    // once the drop's mechanic is gone.
    inline void LiftEnterable(Input& in, std::vector<std::uint32_t> const& ids)
    {
        if (!in.drop.present || ids.empty())
            return;
        Ms const end = in.drop.enterAt - in.params.marginMs;
        for (Hazard& h : in.hazards)
        {
            if (std::find(ids.begin(), ids.end(), h.id) == ids.end())
                continue;
            if (h.timing.type != TimingType::Interval && h.timing.type != TimingType::Instant)
                continue;
            if (end <= h.timing.from)
                h.timing.from = h.timing.to = Ms(0);
            else
                h.timing.to = std::min(h.timing.to, end);
        }
    }

    // Maraudon BM-MA1 (F39, MechanicRef::ClaimWindow + LiftForClaimer): the Zones an open claim window lifts for its
    // claimer (`ids`: their mechanic ids) stop being hot at `from` (the window opens, the walk in starts): each such
    // hazard's end is cut to from - marginMs - 1, so nothing of it reaches `from` once widened, or it is emptied
    // (from = to = 0) when it starts later. The window's end is the view's: it passes the lift only while the claim
    // region is open, so the Zones are whole again (hot, the claimer walks out) at the first pass after it (the solver
    // checks a target over the whole horizon, so a hazard coming back later would make the spot unsafe at once).
    // Interval and Instant timings only (a projectile or a mine is left alone). One lift per hazard (the first); the
    // original timing is kept in `unlifted`, so UnliftClaims undoes it.
    struct ClaimLift
    {
        std::vector<std::uint32_t> ids;
        Ms from{ 0 };
    };

    inline void LiftForClaim(Input& in, std::vector<ClaimLift> const& lifts)
    {
        if (lifts.empty())
            return;
        for (Hazard& h : in.hazards)
        {
            if (h.unlifted || h.synthetic)
                continue;
            if (h.timing.type != TimingType::Interval && h.timing.type != TimingType::Instant)
                continue;
            ClaimLift const* lift = nullptr;
            for (ClaimLift const& l : lifts)
                if (std::find(l.ids.begin(), l.ids.end(), h.id) != l.ids.end())
                {
                    lift = &l;
                    break;
                }
            if (!lift)
                continue;
            Ms const cut = lift->from - in.params.marginMs - Ms(1);
            if (h.timing.to <= cut)
                continue;       // over before the window: nothing to lift
            h.unlifted = h.timing;
            if (h.timing.from > cut)
                h.timing.from = h.timing.to = Ms(0);
            else
                h.timing.to = cut;
        }
    }

    // BM-MA1 (F39): undoes LiftForClaim on the base hazards (the synthetic copies go with the view's other synthetic
    // hazards).
    inline void UnliftClaims(Input& in)
    {
        for (Hazard& h : in.hazards)
            if (h.unlifted)
            {
                h.timing = *h.unlifted;
                h.unlifted.reset();
            }
    }

    // Candidate targets: the bot's spot, exits, rings, the role ring, lane-frame points and the M3 points (regions,
    // carried shapes, the slot ring, FarFrom, parking: Detail::PlayerKindCandidates); deduplicated at 0.5 yd,
    // at most maxCandidates, returned nearest first (ties on x, y) with the bot's spot at [0]. The cap keeps the
    // targeted points (exits, role ring, analytic lane cells, free-lane centrelines) before the blanket ones (rings,
    // frame grid), each nearest first: a large frame grid must not crowd out a free lane 25 yd away.
    // fromLanes (M4 cost, optional): (*fromLanes)[i] = 1 when candidate i came from a lane frame.
    inline std::vector<Geo::Vec3> Candidates(Input const& in, std::vector<std::uint8_t>* fromLanes = nullptr)
    {
        std::vector<Geo::Vec3> raw;
        std::vector<Geo::Vec3> bulk;
        raw.reserve(256);
        bulk.reserve(512);
        Geo::Vec3 const& bot = in.bot;
        float const reach = Detail::ReachRadius(in);

        // Exits from every hazard that holds the bot.
        bool const sides = Detail::SideExits(in);
        for (Hazard const& h : in.hazards)
            for (Geo::Pose const& pose : h.poses)
                if (SignedDistance(h.shape, pose, bot) <= h.marginYd)
                    Detail::Exits(h, pose, bot, raw, sides);

        // Rings around the bot.
        for (float r : Detail::kRingRadii)
        {
            if (r > std::max(reach, Detail::kMinReachYd))
                break;
            for (std::uint32_t i = 0; i < Detail::kRingBearings; ++i)
                Detail::PushPolar(bulk, bot, Geo::kTwoPi * i / Detail::kRingBearings, r, bot.z);
        }

        // Role ring.
        if (in.role.present)
        {
            float const r = (in.role.minYd + in.role.maxYd) * 0.5f;
            for (std::uint32_t i = 0; i < Detail::kRingBearings; ++i)
                Detail::PushPolar(raw, in.role.anchor, Geo::kTwoPi * i / Detail::kRingBearings, r, in.role.anchor.z);
        }

        // Lane frames (D9).
        float const m = Detail::MaxMargin(in) + Detail::kExitPushYd;
        std::size_t const rawLane0 = raw.size();
        std::size_t const bulkLane0 = bulk.size();
        for (LaneFrame const& lf : in.lanes)
            Detail::FrameCandidates(in, lf, reach, m, raw, bulk);
        std::size_t const rawLane1 = raw.size();
        std::size_t const bulkLane1 = bulk.size();

        // Player kinds (M3): regions, carried shapes, the slot ring, FarFrom, parking.
        Detail::PlayerKindCandidates(in, reach, raw);

        // `lane` (M4 cost) rides along and never takes part in the order: the result is the same with or without it.
        struct Item
        {
            float d;
            Geo::Vec3 p;
            bool lane = false;
        };
        auto nearer = [](Item const& a, Item const& b)
        {
            if (a.d != b.d)
                return a.d < b.d;
            if (a.p.x != b.p.x)
                return a.p.x < b.p.x;
            return a.p.y < b.p.y;
        };
        auto items = [&bot, &nearer](std::vector<Geo::Vec3> const& pts, std::size_t lane0, std::size_t lane1)
        {
            std::vector<Item> v;
            v.reserve(pts.size());
            for (std::size_t i = 0; i < pts.size(); ++i)
                v.push_back({ Detail::Dist2(bot, pts[i]), pts[i], i >= lane0 && i < lane1 });
            std::sort(v.begin(), v.end(), nearer);
            return v;
        };
        std::vector<Item> ordered = items(raw, rawLane0, rawLane1);
        std::vector<Item> const blanket = items(bulk, bulkLane0, bulkLane1);
        ordered.insert(ordered.end(), blanket.begin(), blanket.end());

        std::vector<Item> out;
        std::uint32_t const cap = std::max<std::uint32_t>(1, in.params.maxCandidates);
        out.reserve(std::min<std::size_t>(cap, ordered.size() + 1));
        out.push_back({ 0.f, bot, false });

        // Dedup with a 0.5 yd hash grid (3x3 neighbourhood).
        std::unordered_map<std::int64_t, std::vector<std::uint32_t>> cells;
        cells.reserve(cap * 2);
        auto key = [](std::int64_t cx, std::int64_t cy) { return (cx << 32) ^ (cy & 0xffffffffll); };
        auto cellOf = [](float v) { return static_cast<std::int64_t>(std::floor(v / Detail::kStepYd)); };
        auto insert = [&](Geo::Vec3 const& p) -> bool
        {
            std::int64_t const cx = cellOf(p.x);
            std::int64_t const cy = cellOf(p.y);
            for (std::int64_t ix = cx - 1; ix <= cx + 1; ++ix)
                for (std::int64_t iy = cy - 1; iy <= cy + 1; ++iy)
                {
                    auto it = cells.find(key(ix, iy));
                    if (it == cells.end())
                        continue;
                    for (std::uint32_t idx : it->second)
                        if (Detail::Dist2(out[idx].p, p) < Detail::kStepYd)
                            return false;
                }
            cells[key(cx, cy)].push_back(static_cast<std::uint32_t>(out.size() - 1));
            return true;
        };
        insert(bot);
        for (Item const& item : ordered)
        {
            if (out.size() >= cap)
                break;
            out.push_back(item);
            if (!insert(item.p))
                out.pop_back();
        }
        std::sort(out.begin() + 1, out.end(), nearer);
        std::vector<Geo::Vec3> pts;
        pts.reserve(out.size());
        for (Item const& item : out)
            pts.push_back(item.p);
        if (fromLanes)
        {
            fromLanes->assign(out.size(), 0);
            for (std::size_t i = 0; i < out.size(); ++i)
                (*fromLanes)[i] = out[i].lane ? 1 : 0;
        }
        return pts;
    }

    // --------------------------------------------------------------------------------------------------------------
    // Solve
    // --------------------------------------------------------------------------------------------------------------
    namespace Detail
    {
        struct Scored
        {
            std::uint32_t index = 0;
            float straight = 0.f;
            float score = 0.f;
            Geo::Vec3 p;
        };

        inline bool ScoredLess(Scored const& a, Scored const& b)
        {
            if (a.score != b.score)
                return a.score < b.score;
            if (a.p.x != b.p.x)
                return a.p.x < b.p.x;
            return a.p.y < b.p.y;
        }

        // M5 CD (C3 B): the spacing term is for bots with no melee band (melee share the boss), and off while a hard
        // region (a Stack, Cluster, Bait or Soak) is live: grouping mechanics stay as they are.
        inline bool SpacingApplies(Input const& in)
        {
            if (in.role.present && in.role.minYd <= 0.f)
                return false;
            for (Region const& r : in.regions)
                if (r.hard && RegionLive(in, r))
                    return false;
            return true;
        }

        // WP-RF (Blackrock Spire, Emberseer's rings): the rings of one pulse all start at the nova's edge, so the disc
        // inside it is clean of every later ring once the first has launched, while a spot farther out in the first
        // ring's slice is in the next ring's way with no time to reach its slice. Each live cone front pulls a spot
        // inside its reach toward the band's start: kFrontPullPerYd per yard beyond kFrontPullSlackYd past it (half
        // a yard of walking per yard; a soft term, the hazards still decide what is safe).
        constexpr float kFrontPullPerYd = 0.5f;
        constexpr float kFrontPullSlackYd = 2.f;

        inline float FrontPull(Input const& in, Geo::Vec3 const& c, Ms arrival)
        {
            float pull = 0.f;
            for (Hazard const& h : in.hazards)
            {
                if (!h.front || h.shape.type != ShapeType::Cone || h.timing.type != TimingType::Projectile
                    || h.poses.empty() || HazardEnd(h) + in.params.marginMs < arrival)
                    continue;
                Geo::Pose const& apex = h.poses.front();
                float const r = Geo::Dist2d(apex.x, apex.y, c.x, c.y);
                if (r > h.shape.length + h.marginYd)
                    continue;
                ProjectileParams const& p = h.timing.projectile;
                float const inner = std::max(0.f, p.start - p.halfLength);
                pull = std::max(pull, kFrontPullPerYd * std::max(0.f, r - inner - h.marginYd - kFrontPullSlackYd));
            }
            return pull;
        }

        // Gnomeregan BM-G: a move-cost bot's walk weighs this many times Weights::path (Input::moveCost).
        constexpr float kMoveCostPathWeight = 3.f;

        inline float Score(Input const& in, Geo::Vec3 const& c, float dist, Ms arrival, Ms deadline, bool isBot)
        {
            Weights const& w = in.params.w;
            float score = (in.moveCost ? w.path * kMoveCostPathWeight : w.path) * dist;
            // Stratholme X2: a carrier with a drop rule leaves its role band for the drop (the rule's terms decide).
            bool const dropping = DropCarried(in) != nullptr;
            if (dropping)
                score += DropScore(in, c);
            else if (in.role.present && !in.moveCost)
            {
                float const d = Dist2(in.role.anchor, c);
                score += w.role * std::max({ 0.f, in.role.minYd - d, d - in.role.maxYd });
            }
            float edge = kInf;
            for (Hazard const& h : in.hazards)
            {
                if (HazardEnd(h) + in.params.marginMs < arrival)
                    continue;
                float const reach = Geo::Bounds(h.shape) + h.marginYd + kEdgeComfortYd;
                for (Geo::Pose const& pose : h.poses)
                {
                    float const dx = c.x - pose.x;
                    float const dy = c.y - pose.y;
                    if (dx * dx + dy * dy > reach * reach)
                        continue;
                    edge = std::min(edge, SignedDistance(h.shape, pose, c));
                }
            }
            if (edge < kEdgeComfortYd)
                score += w.edge * (kEdgeComfortYd - edge);
            if (!in.crowd.empty())
            {
                float nearest = kInf;
                for (Geo::Vec3 const& q : in.crowd)
                    nearest = std::min(nearest, Dist2(q, c));
                score += w.crowd * std::max(0.f, kCrowdComfortYd - nearest);
            }
            if (w.spacing > 0.f && !in.moveCost && !in.standing.empty() && SpacingApplies(in))
            {
                float nearest = kInf;
                for (Geo::Vec3 const& q : in.standing)
                    nearest = std::min(nearest, Dist2(q, c));
                score += w.spacing * std::max(0.f, in.params.spacingYd - nearest);
            }
            if (deadline < kForever && deadline > in.now)
            {
                float const slack = static_cast<float>((deadline - arrival).count());
                score += w.slackPerMs * std::max(0.f, kArriveSlackMs - slack);
            }
            if (isBot)
                score += w.stay;

            // M3: region comfort (per yard short of 1 yd inside), FarFrom, Reach.
            for (Region const& r : in.regions)
            {
                if (!RegionLive(in, r))
                    continue;
                float const sd = RegionSd(r.shape, r.poses, c);
                if (std::isfinite(sd))
                    score += w.region * std::max(0.f, 1.f - (-sd - r.marginYd));
            }
            if (in.far.present)
                score -= in.far.weightPerYd * Dist2(in.far.from, c);
            if (in.reach.weightPerYd > 0.f && !in.moveCost)
                for (Geo::Vec3 const& q : in.reach.points)
                    score += in.reach.weightPerYd * std::max(0.f, Dist2(q, c) - in.reach.maxYd);
            score += FrontPull(in, c, arrival);
            score += DragScore(in, c);  // Round 3 fix 3: 0 unless a drag-out
            if (!in.throws.empty())
                score += ThrowCost(in, c, dist);    // Molten Core BM-MC1 (F17)
            return score;
        }

        // Hazards that threaten the bot's spot or whose region the path crosses, still live at `now`.
        inline std::vector<std::uint32_t> Answers(Input const& in, std::vector<Geo::Vec3> const& path)
        {
            std::vector<std::uint32_t> out;
            Ms const horizonEnd = in.now + in.params.horizon;
            for (Hazard const& h : in.hazards)
            {
                if (HazardEnd(h) + in.params.marginMs < in.now)
                    continue;
                bool hit = HotOver(h, in.bot, in.now, horizonEnd, in.params.marginMs);
                for (std::size_t k = 0; !hit && k < path.size(); ++k)
                {
                    Geo::Vec3 const& a = k ? path[k - 1] : path[k];
                    Geo::Vec3 const& b = path[k];
                    float const len = Dist3(a, b);
                    std::uint32_t const steps = std::max<std::uint32_t>(1,
                        static_cast<std::uint32_t>(std::ceil(len / kStepYd)));
                    for (std::uint32_t j = 0; !hit && j <= steps; ++j)
                    {
                        float const u = static_cast<float>(j) / steps;
                        hit = Within(h, { a.x + (b.x - a.x) * u, a.y + (b.y - a.y) * u, a.z + (b.z - a.z) * u });
                    }
                }
                if (hit)
                    out.push_back(h.id);
            }
            // M3: the live hard regions and carried shapes (the bot's own mechanics).
            for (Region const& r : in.regions)
                if (r.hard && RegionLive(in, r) && std::find(out.begin(), out.end(), r.id) == out.end())
                    out.push_back(r.id);
            for (Carried const& c : in.carried)
                if (CarriedLive(in, c) && std::find(out.begin(), out.end(), c.id) == out.end())
                    out.push_back(c.id);
            return out;
        }

        // Hold: through the windows of the hazards answered, and (M3) of the live hard regions and carried shapes
        // the target satisfies (capped at now + horizon).
        inline Ms HoldUntil(Input const& in, std::vector<std::uint32_t> const& answers, Ms arriveAt,
            Geo::Vec3 const& target)
        {
            Ms until = arriveAt;
            Ms const cap = in.now + in.params.horizon;
            for (Region const& r : in.regions)
                if (r.hard && RegionLive(in, r) && InsideRegion(r, target))
                    until = std::max(until, std::min(cap, r.to + in.params.marginMs));
            for (Carried const& c : in.carried)
            {
                float f = 0.f;
                if (CarriedLive(in, c) && FreeFacing(in, c, target, f))
                    until = std::max(until, std::min(cap, TimingEnd(c.timing) + in.params.marginMs));
            }
            for (Hazard const& h : in.hazards)
            {
                if (std::find(answers.begin(), answers.end(), h.id) == answers.end())
                    continue;
                Ms end = HazardEnd(h);
                end = end >= kForever ? kForever : end + in.params.marginMs;
                if (IsLasting(h))
                    end = std::min(end, in.now + in.params.holdCap);
                until = std::max(until, end);
            }
            return until;
        }

        // Does hazard `id` hold the bot's spot (within its margin)?
        inline bool HoldsBot(Input const& in, std::uint32_t id)
        {
            for (Hazard const& h : in.hazards)
                if (h.id == id)
                    return Within(h, in.bot);
            return false;
        }

        // Keeps the oracle's polyline starting at the bot.
        inline void AnchorPath(Geo::Vec3 const& from, std::vector<Geo::Vec3>& path)
        {
            if (path.empty() || Dist3(path.front(), from) > 0.1f)
                path.insert(path.begin(), from);
        }
    }

    namespace Detail
    {
        constexpr float kSightShadowYd = 2.f;       // a candidate this close to a blocked ray's line is cast late

        // Is q in the shadow of `blocked` as seen from the sight point `from`: on the far half of the ray from `from`
        // through `blocked` (the occluder lies somewhere on it), within kSightShadowYd of its line?
        inline bool InShadow(Geo::Vec3 const& from, Geo::Vec3 const& blocked, Geo::Vec3 const& q)
        {
            float const bx = blocked.x - from.x;
            float const by = blocked.y - from.y;
            float const len = std::sqrt(bx * bx + by * by);
            if (len < 1e-3f)
                return false;
            float const qx = q.x - from.x;
            float const qy = q.y - from.y;
            float const along = (qx * bx + qy * by) / len;
            if (along < 0.5f * len)
                return false;
            return std::fabs(qx * by - qy * bx) / len <= kSightShadowYd;
        }

        // Sight (STAGE-M3-R-REPORT M-3): at most Sight::maxChecks rays, the primary point (the heaviest weight: the
        // tank) first, one ray per candidate. (1) Best score first, skipping a candidate in the shadow of one already
        // found blocked, up to the first that sees the primary point: the rays spread out over the candidates instead
        // of all landing behind the same pillar. (2) The shadowed candidates that score better than that one, best
        // first (the shadow is a guess: one may see the point after all). (3) The rays left check the other points of
        // the candidates that see the primary point, best first. Penalties: a candidate that does not see the primary
        // point, or whose primary ray was not cast, counts every point (it ranks after every checked one that sees
        // it); one that sees it counts the other points found blocked (unchecked ones count as seen). Adds each kept
        // candidate's penalty to its score; `penalty` (indexed by candidate) gets it too, for a real path end the
        // oracle moved.
        inline void ScoreSight(Input const& in, PathOracle& oracle, std::vector<Scored>& kept,
            std::size_t candidates, std::vector<float>& penalty, std::uint32_t& raysOut)
        {
            std::sort(kept.begin(), kept.end(), ScoredLess);
            std::size_t const np = in.sight.points.size();
            auto weightOf = [&](std::size_t j) { return j < in.sight.weights.size() ? in.sight.weights[j] : 1.f; };
            std::size_t primary = 0;
            float total = 0.f;
            for (std::size_t j = 0; j < np; ++j)
            {
                total += weightOf(j);
                if (weightOf(j) > weightOf(primary))
                    primary = j;
            }
            Geo::Vec3 const& p0 = in.sight.points[primary];
            std::uint32_t const budget = in.sight.maxChecks;
            std::uint32_t rays = 0;
            std::vector<float> pen(kept.size(), total);
            std::vector<std::uint8_t> cast(kept.size(), 0);
            std::vector<Geo::Vec3> blocked;
            std::vector<std::size_t> seen;
            auto castPrimary = [&](std::size_t i)
            {
                ++rays;
                cast[i] = 1;
                if (oracle.InSight(kept[i].p, p0))
                {
                    pen[i] = 0.f;
                    seen.push_back(i);
                    return true;
                }
                blocked.push_back(kept[i].p);
                return false;
            };
            // (1)
            std::size_t firstSeen = kept.size();
            for (std::size_t i = 0; i < kept.size() && rays < budget; ++i)
            {
                bool shadowed = false;
                for (Geo::Vec3 const& b : blocked)
                    shadowed = shadowed || InShadow(p0, b, kept[i].p);
                if (!shadowed && castPrimary(i))
                {
                    firstSeen = i;
                    break;
                }
            }
            // (2)
            for (std::size_t i = 0; i < firstSeen && i < kept.size() && rays < budget; ++i)
                if (!cast[i])
                    castPrimary(i);
            std::sort(seen.begin(), seen.end());
            // (3)
            for (std::size_t i : seen)
                for (std::size_t j = 0; j < np && rays < budget; ++j)
                {
                    if (j == primary)
                        continue;
                    ++rays;
                    if (!oracle.InSight(kept[i].p, in.sight.points[j]))
                        pen[i] += weightOf(j);
                }
            penalty.assign(candidates, total);
            for (std::size_t i = 0; i < kept.size(); ++i)
            {
                kept[i].score += pen[i];
                penalty[kept[i].index] = pen[i];
            }
            raysOut = rays;
        }

        // Molten Core BM-MC1 (F17): the flights' geometry for the best kept candidates, at most
        // ClearBehind::kMaxFlightChecks PathOracle::Fly calls a solve. A candidate's score holds the pools of the whole
        // way; a wall cuts the way short (cheaper), lava or no floor at the end costs. The bot's own spot first, then
        // best score first; one whose landing lies near a bad one already found is asked later (kNearBadYd). With
        // ClearBehind::kEnoughDry dry ones found (the best may prove unreachable), only one that could still rank first
        // with a wall right behind it is asked. A candidate never asked is taken to end in lava, so a known good one
        // ranks ahead. Adds what it learned to each score; `penalty` (indexed by candidate, shared with ScoreSight)
        // gets it too.
        inline void ScoreFlights(Input const& in, PathOracle& oracle, std::vector<Scored>& kept,
            std::size_t candidates, std::vector<float>& penalty, std::uint32_t& checksOut)
        {
            namespace CB = BossMechanics::ClearBehind;
            if (kept.empty())
                return;
            std::sort(kept.begin(), kept.end(), ScoredLess);
            std::vector<std::uint8_t> asked(kept.size(), 0);
            std::vector<float> pools(kept.size(), 0.f);
            std::vector<float> delta(kept.size(), 0.f);
            for (std::size_t i = 0; i < kept.size(); ++i)
                pools[i] = ThrowCost(in, kept[i].p, kept[i].straight);
            std::vector<Geo::Vec3> bad;
            std::uint32_t checks = 0;
            std::uint32_t dry = 0;
            float best = kInf;
            auto ask = [&](std::size_t i)
            {
                asked[i] = 1;
                float real = 0.f;
                std::size_t const badBefore = bad.size();
                for (Throw const& t : in.throws)
                {
                    if (t.landAt < in.now)
                        continue;
                    Geo::Vec3 const from = ThrowFrom(in, t, kept[i].p, kept[i].straight);
                    if (!ThrowTakes(t, from))
                        continue;
                    ++checks;
                    CB::Probe const probe = oracle.Fly(from, t.source, t.spec);
                    real += CB::Cost(ThrowMeets(t, from, std::min(probe.yards, t.spec.yards)))
                        + CB::GroundCost(probe.ground);
                    if (probe.ground != CB::Ground::Floor)
                        bad.push_back(CB::Along(t.source, from, probe.yards));
                }
                if (bad.size() == badBefore)
                    ++dry;
                delta[i] = real - pools[i];
                best = std::min(best, kept[i].score + delta[i]);
            };
            auto nearBad = [&](std::size_t i, float yd)
            {
                for (Throw const& t : in.throws)
                {
                    Geo::Vec3 const end = CB::Along(t.source, ThrowFrom(in, t, kept[i].p, kept[i].straight),
                        t.spec.yards);
                    for (Geo::Vec3 const& b : bad)
                        if (Dist2(end, b) < yd)
                            return true;
                }
                return false;
            };
            for (std::size_t i = 0; i < kept.size(); ++i)
                if (kept[i].index == 0)
                    ask(i);
            for (float const apart : CB::kNearBadYd)
                for (std::size_t i = 0; i < kept.size() && checks < CB::kMaxFlightChecks; ++i)
                {
                    if (asked[i] || (dry >= CB::kEnoughDry && kept[i].score - pools[i] >= best)
                        || nearBad(i, apart))
                        continue;
                    ask(i);
                }
            if (penalty.size() < candidates)
                penalty.resize(candidates, 0.f);
            for (std::size_t i = 0; i < kept.size(); ++i)
            {
                float const add = asked[i] ? delta[i] : CB::kLavaCost;
                kept[i].score += add;
                penalty[kept[i].index] += add;
            }
            checksOut += checks;
        }
    }

    namespace Detail
    {
        constexpr float kMinTightMarginYd = 0.1f;       // the reduced-margin pass never goes below this
        constexpr float kMovedYd = 0.05f;               // a probe or a path end moved the point by more than this
        constexpr std::uint32_t kFallbackProbes = 8;    // fallback: walkability probes down its ranking
        // ...so at most this many of its top entries are read (the probes, then one with a known path)
        constexpr std::uint32_t kFallbackRanked = kFallbackProbes + 1;
        constexpr float kFallbackEndYd = 3.f;           // a later candidate's path ends this near it (3D: not below it)
        // Stormwind Stockade CLEAR2: in the Fallback ranking, a candidate outside strict bounds weighs this many
        // broken rules, more than every player kind a spot inside can break together (a Spread overlap inside the
        // hall ranks ahead of the bot's own spot outside it). Non-strict bounds keep their one rule.
        constexpr std::uint32_t kStrictOutsideRules = 1u << 16;
        constexpr std::uint32_t kExitLines = 12;        // NoPath: straight lines asked of the oracle per solve
        constexpr std::uint32_t kStraightChecks = 64;   // straight-line checks per validation pass (cost cap)

        // The bounded Fallback ranking (M4 WP-Q G7, exact since STAGE-M4-R-REPORT m-3): with the top
        // kFallbackRanked entries full and `last` its worst, how far a candidate (`violated` broken kinds, `dist`
        // away) must be walked to tell whether it ranks ahead of `last` (time inside, then broken kinds, then
        // distance). `cap`: the most time inside that still ranks ahead; `walk` false when nothing can (it would
        // need less than no time inside). The distance is compared, not assumed: the candidates come sorted by 2D
        // distance and the ranking reads 3D, so a later one can be nearer on stairs or slopes.
        struct FallbackCap
        {
            Ms cap = kForever;
            bool walk = true;
        };

        inline FallbackCap FallbackWalkCap(Ms lastInside, std::uint32_t lastViolated, float lastDist,
            std::uint32_t violated, float dist)
        {
            FallbackCap out;
            if (violated < lastViolated || (violated == lastViolated && dist < lastDist))
                out.cap = lastInside;               // a tie on time inside ranks it ahead
            else if (lastInside > Ms(0))
                out.cap = lastInside - Ms(1);
            else
                out.walk = false;
            return out;
        }

        // Blackrock Spire WP-SF: a rolling ring sequence (Emberseer's rings: cone fronts from one apex with one slice
        // width, a fixed spacing apart, each slice turned by the same angle, each shown as the one before it
        // launches). RingFront: a cone front with a slice.
        inline bool RingFront(Hazard const& h)
        {
            return h.front && h.shape.type == ShapeType::Cone && h.shape.angleDeg < 360.f
                && h.timing.type == TimingType::Projectile && !h.poses.empty();
        }

        // The slot of the ring after the newest one: its own hint (Hazard::nextTurn), else the turn of the last two
        // rings of the sequence repeated (the newest earlier ring from the same apex with the same width, at most
        // kNextSlotSpacingMs before it).
        constexpr Ms kNextSlotSpacingMs{ 5000 };

        struct NextSlot
        {
            bool present = false;
            float bearing = 0.f;        // the slice's middle seen from the apex (radians)
        };

        inline NextSlot PredictSlot(Input const& in)
        {
            NextSlot out;
            Hazard const* last = nullptr;
            for (Hazard const& h : in.hazards)
                if (RingFront(h) && (!last || h.timing.from > last->timing.from))
                    last = &h;
            if (!last)
                return out;
            Geo::Pose const& a = last->poses.front();
            float const facing = Geo::ShapeFacing(last->shape, a);
            if (last->nextTurn != 0.f)
            {
                out.present = true;
                out.bearing = Geo::WrapPi(facing + last->nextTurn + Geo::kPi);
                return out;
            }
            Hazard const* prev = nullptr;
            for (Hazard const& h : in.hazards)
            {
                if (!RingFront(h) || h.timing.from >= last->timing.from
                    || std::fabs(h.shape.angleDeg - last->shape.angleDeg) > 0.5f
                    || Geo::Dist2d(a.x, a.y, h.poses.front().x, h.poses.front().y) > 0.5f)
                    continue;
                if (!prev || h.timing.from > prev->timing.from)
                    prev = &h;
            }
            if (!prev || last->timing.from - prev->timing.from > kNextSlotSpacingMs)
                return out;
            out.present = true;
            out.bearing = Geo::WrapPi(2.f * facing - Geo::ShapeFacing(prev->shape, prev->poses.front()) + Geo::kPi);
            return out;
        }

        // The ring orbit. Out in the hall a bot cannot follow such a sequence (heroic Emberseer: 60 degrees every
        // 1.5 s, 12.6 yd at 12 yd from the apex), and each slot is reachable only in the 1.0 s between one band
        // passing and the next arriving. Near the apex both are easy: walk inside the coming slot to its side nearest
        // the slot after (known, or predicted), cross behind the passing band, repeat. RingOrbit plans that step: the
        // furthest ring of the sequence whose band has not passed the orbit radius (its gate) that the bot can reach,
        // at a spot in its slot at the side toward the next slot (the smallest radius that works), else at the side
        // toward the bot (the way in from out in the hall: the bot's own distance and just outside a ring's start
        // too; the earliest arrival), with the earliest departure from which the straight way there is clean and the
        // spot stays clean until the gate has passed, standing where the bot is until then (window algebra over the
        // hot windows of every hazard in the view). Orbit margins: each hazard's drift plus at most
        // Params::tightMarginYd, and kOrbitMarginMs (the full margins leave nothing of the 1.0 s); a lethal hazard
        // keeps its full margin.
        constexpr std::array<float, 4> kOrbitRadii{ 4.f, 5.5f, 7.f, 8.5f };
        constexpr Ms kOrbitMarginMs{ 150 };
        constexpr Ms kOrbitGoMs{ 100 };             // a departure this soon is now; a later one is a hold
        // Blackrock Spire F-3 (STAGE-SWEEP-DIAG Finding 1): the step starts from a standing bot (a Hold), and the
        // brain's MoveTo launches the spline at once, so the step is planned with no start delay. Params::startDelay
        // is the right assumption for an escape ahead of a hazard, the wrong one behind a passing band: it sent the
        // bots out of their slot early, into the trailing edge of the band the live judge sweeps.
        constexpr Ms kOrbitStartDelay{ 0 };
        constexpr float kOrbitMaxYd = 20.f;         // a bot this far from the apex or nearer is also tried at its own
        constexpr float kOrbitDetourYd = 1.f;       // Solve: the oracle's way to the step may be this much longer

        struct Orbit
        {
            bool ok = false;
            Geo::Vec3 target;
            Ms depart{ 0 }, arrive{ 0 }, gateEnd{ 0 };
        };

        inline Orbit RingOrbit(Input const& in)
        {
            Orbit best;
            std::size_t newest = in.hazards.size();
            for (std::size_t i = 0; i < in.hazards.size(); ++i)
                if (RingFront(in.hazards[i])
                    && (newest == in.hazards.size() || in.hazards[i].timing.from > in.hazards[newest].timing.from))
                    newest = i;
            if (newest == in.hazards.size())
                return best;
            Hazard const& last = in.hazards[newest];
            Geo::Pose const apex = last.poses.front();
            std::vector<std::size_t> rings;
            for (std::size_t i = 0; i < in.hazards.size(); ++i)
            {
                Hazard const& h = in.hazards[i];
                if (RingFront(h) && std::fabs(h.shape.angleDeg - last.shape.angleDeg) <= 0.5f
                    && Geo::Dist2d(apex.x, apex.y, h.poses.front().x, h.poses.front().y) <= 0.5f)
                    rings.push_back(i);
            }
            // Only a sequence the orbit is for: one ring of it starting inside the orbit (rings that all start farther
            // out leave the disc inside them clean once they are past: the haven the generic solver finds), or a ring
            // that says where the next one turns (ConeFrontSpec::nextTurnDeg).
            bool reaches = false;
            for (std::size_t i : rings)
            {
                ProjectileParams const& p = in.hazards[i].timing.projectile;
                reaches = reaches || p.start - p.halfLength < kOrbitRadii.front();
            }
            if (last.nextTurn == 0.f && (rings.size() < 2 || !reaches))
                return best;
            std::sort(rings.begin(), rings.end(), [&in](std::size_t a, std::size_t b)
            {
                return in.hazards[a].timing.from < in.hazards[b].timing.from;
            });
            NextSlot const next = PredictSlot(in);
            Input m;
            m.bot = in.bot;
            m.speed = in.speed;
            m.now = in.now;
            m.params = in.params;
            m.params.marginMs = kOrbitMarginMs;
            m.hazards = in.hazards;
            for (Hazard& h : m.hazards)
                if (!h.lethal)
                    h.marginYd = std::max(h.driftYd, std::min(h.marginYd, h.driftYd + in.params.tightMarginYd));
            auto windows = [&](Geo::Vec3 const& p, auto&& f)
            {
                for (Hazard const& h : m.hazards)
                    ForEachWindow(h, p, f);
            };
            float const speed = Speed(in);
            Ms const stepMs = TravelMs(kStepYd, speed);
            Ms const widen = kOrbitMarginMs + stepMs;
            Ms const delay = kOrbitStartDelay;
            // Standing where it is until the departure: clean until its first window there.
            Ms spotFirst = kForever;
            windows(in.bot, [&](HotWindow const& w)
            {
                if (w.to + widen >= in.now)
                    spotFirst = std::min(spotFirst, w.from);
            });
            Ms const lastDepart = spotFirst >= kForever ? kForever : spotFirst - widen - delay - stepMs;
            if (lastDepart < in.now)
                return best;
            std::vector<std::pair<Ms, Ms>> bad;
            // One step toward ring k (an index into `rings`) at radius rho: false when it does not fit.
            float const botBearing = std::atan2(in.bot.y - apex.y, in.bot.x - apex.x);
            auto step = [&](float rho, std::size_t k, bool far, Orbit& out)
            {
                Hazard const& g = m.hazards[rings[k]];
                float const f = Geo::ShapeFacing(g.shape, g.poses.front());
                Geo::Vec3 const probe{ apex.x + std::cos(f) * rho, apex.y + std::sin(f) * rho, in.bot.z };
                bool got = false;
                HotWindow gw;
                ForEachWindow(g, probe, [&](HotWindow const& w)
                {
                    if (!got || w.to > gw.to)
                        gw = w;
                    got = true;
                });
                if (!got || gw.to + widen < in.now)
                    return false;
                float const mid = Geo::WrapPi(f + Geo::kPi);
                float const half = Geo::DegToRad(360.f - g.shape.angleDeg) * 0.5f;
                // The far side: toward the next slot (the next ring of the sequence, else the predicted one); the near
                // side: toward the bot.
                float side = 0.f;
                if (!far)
                    side = Geo::WrapPi(botBearing - mid);
                else if (k + 1 < rings.size())
                {
                    Hazard const& n = m.hazards[rings[k + 1]];
                    side = Geo::WrapPi(Geo::ShapeFacing(n.shape, n.poses.front()) + Geo::kPi - mid);
                }
                else if (next.present)
                    side = Geo::WrapPi(next.bearing - mid);
                float const inset = (g.marginYd + kExitPushYd) / rho;
                float const theta = side != 0.f && half > inset ? mid + (side > 0.f ? 1.f : -1.f) * (half - inset)
                    : mid;
                Geo::Vec3 const t{ apex.x + std::cos(theta) * rho, apex.y + std::sin(theta) * rho, in.bot.z };
                if (!BossMechanics::DropSpot::InBounds(in.bounds, t))
                    return false;
                float const len = Dist3(in.bot, t);
                Ms const legMs = delay + TravelMs(len, speed);
                Ms const gateEnd = gw.to + widen;
                bad.clear();
                std::uint32_t const steps = std::max<std::uint32_t>(1,
                    static_cast<std::uint32_t>(std::ceil(len / kStepYd)));
                for (std::uint32_t j = 1; j <= steps; ++j)
                {
                    float const u = static_cast<float>(j) / static_cast<float>(steps);
                    Geo::Vec3 const p{ in.bot.x + (t.x - in.bot.x) * u, in.bot.y + (t.y - in.bot.y) * u,
                        in.bot.z + (t.z - in.bot.z) * u };
                    Ms const off = delay + TravelMs(len * u, speed);
                    windows(p, [&](HotWindow const& w)
                    {
                        bad.emplace_back(w.from - widen - off, w.to + widen - off);
                    });
                }
                // The spot stays clean from the arrival until the gate has passed.
                windows(t, [&](HotWindow const& w)
                {
                    if (w.from - widen <= gateEnd)
                        bad.emplace_back(-kForever, w.to + widen - legMs);
                });
                std::sort(bad.begin(), bad.end());
                Ms depart = in.now;
                for (auto const& [from, to] : bad)
                {
                    if (from > depart)
                        break;
                    depart = std::max(depart, to + Ms(1));
                }
                if (depart > lastDepart)
                    return false;
                out.ok = true;
                out.target = t;
                out.depart = depart;
                out.arrive = depart + legMs;
                out.gateEnd = gateEnd;
                return true;
            };
            // The furthest ring a step reaches (a later slot is clean of the earlier rings by construction): its far
            // side at the smallest radius, else its near side (the way in from out in the hall: the bot's own
            // distance too) at the earliest arrival.
            std::vector<float> radii(kOrbitRadii.begin(), kOrbitRadii.end());
            float const botRho = Geo::Dist2d(apex.x, apex.y, in.bot.x, in.bot.y);
            if (botRho > radii.back() && botRho <= kOrbitMaxYd)
                radii.push_back(botRho);
            // Just outside a ring's start beyond the orbit (Emberseer's first ring starts at the nova's edge).
            for (std::size_t i : rings)
            {
                ProjectileParams const& p = m.hazards[i].timing.projectile;
                float const r = std::max(0.f, p.start - p.halfLength) + m.hazards[i].marginYd + 2.f * kExitPushYd;
                if (r > kOrbitRadii.back() && r <= kOrbitMaxYd)
                    radii.push_back(r);
            }
            std::sort(radii.begin(), radii.end());
            auto const same = [](float a, float b) { return std::fabs(a - b) < 0.25f; };
            radii.erase(std::unique(radii.begin(), radii.end(), same), radii.end());
            for (std::size_t k = rings.size(); k-- > 0;)
            {
                for (float rho : radii)
                    if (step(rho, k, true, best))
                        return best;
                for (float rho : radii)
                {
                    Orbit o;
                    if (step(rho, k, false, o) && (!best.ok || o.arrive < best.arrive))
                        best = o;
                }
                if (best.ok)
                    return best;
            }
            return best;
        }

        // The input of the reduced-margin pass: every margin cut to its drift + tightMarginYd. false = no margin
        // changes (the pass would repeat the first one).
        inline bool ReducedMargins(Input const& in, Input& out)
        {
            out = in;
            float const tight = std::max(kMinTightMarginYd, in.params.tightMarginYd);
            bool changed = false;
            for (Hazard& h : out.hazards)
            {
                if (h.lethal)
                    continue;       // X4: a lethal wall keeps its full margin in every pass
                float const m = std::min(h.marginYd, std::max(0.f, h.driftYd) + tight);
                changed = changed || m < h.marginYd - 1e-4f;
                h.marginYd = m;
            }
            return changed;
        }

        // Does any hazard allow a grace crossing (an armed or arming mine with a grace)? Without one the grace pass
        // could only repeat the clean pass.
        inline bool AnyGrace(Input const& in)
        {
            for (Hazard const& h : in.hazards)
                if ((h.timing.type == TimingType::MineArmed || h.timing.type == TimingType::MineArming)
                    && h.timing.grace > in.params.graceMargin && !h.lethal)
                    return true;
            return false;
        }

        // Stratholme X4: is any hazard lethal (MechanicRef::Lethal)? Without one the Fallback runs as before.
        inline bool AnyLethal(Input const& in)
        {
            for (Hazard const& h : in.hazards)
                if (h.lethal)
                    return true;
            return false;
        }

        // The input CrossesLethal checks against: the lethal hazards alone, each at its drift + tightMarginYd (never
        // below kMinTightMarginYd, never above its own margin). The Fallback already gave up on the full margins, so a
        // lethal wall is passed as close as the reduced-margin pass would pass anything, and never entered.
        inline Input LethalOnly(Input const& in)
        {
            Input out;
            out.bot = in.bot;
            out.speed = in.speed;
            out.now = in.now;
            out.params = in.params;
            float const tight = std::max(kMinTightMarginYd, in.params.tightMarginYd);
            for (Hazard const& h : in.hazards)
            {
                if (!h.lethal)
                    continue;
                Hazard c = h;
                c.marginYd = std::min(h.marginYd, std::max(0.f, h.driftYd) + tight);
                out.hazards.push_back(std::move(c));
            }
            return out;
        }

        // Does `path`, walked from `start` as CheckPath times it, enter a lethal hazard of `lethal` (LethalOnly)
        // while it is hot, or end inside one hot from its arrival to `until`? Leaving one the path starts in does not
        // count while the path is leaving (CheckPath's start exemption); its end must still lie outside.
        inline bool CrossesLethal(Input const& lethal, std::vector<Geo::Vec3> const& path, Ms start, Ms until)
        {
            if (lethal.hazards.empty() || path.empty())
                return false;
            PathCheck const pc = CheckPath(lethal, path, start, false);
            if (!pc.ok)
                return true;
            return !PointSafe(lethal, path.back(), pc.arriveAt, std::max(pc.arriveAt, until));
        }
    }

    // The input with every hazard margin cut to its drift + Params::tightMarginYd (what Solve's reduced-margin pass
    // checks paths against). The brain re-checks the rest of a pass-2 plan with it.
    inline Input ReducedMargins(Input const& in)
    {
        Input out;
        Detail::ReducedMargins(in, out);
        return out;
    }

    // The Escape's re-check of a crossing plan under way (Plan::crossMs > 0; review R m-1): the rest of the way
    // (`rest`, from where the bot stands, no start delay) passes every hazard but the crossable kind (at the reduced
    // margins when the plan needed them), and its time inside the crossable ones, those that warn or turned hot since
    // the plan included, stays within max(the plan's own, `capMs`) plus one densification step of travel. `pc` gets
    // the walk's check (its arrival for the end check).
    // Review R2-m3: `spentMs`, the time the walk already spent inside crossable zones, comes off the budget.
    constexpr Ms kCrossRecheckSlack{ 300 };
    inline bool CrossRestOk(Input const& in, std::vector<Geo::Vec3> const& rest, Ms planCrossMs, Ms capMs,
        bool reduced, PathCheck* pc = nullptr, Ms spentMs = Ms(0))
    {
        Input check = WithoutCrossable(in, in.now, true);
        if (reduced)
        {
            check = ReducedMargins(check);
        }
        check.params.startDelay = Ms(0);
        PathCheck const walk = CheckPath(check, rest, in.now, false);
        if (pc)
            *pc = walk;
        if (!walk.ok)
            return false;
        Input timed = in;
        timed.params.startDelay = Ms(0);
        // The slack covers the sampling of `spentMs` (a brain step or so) and the rest's own densification.
        Ms const allowed = std::max(planCrossMs, capMs) - spentMs + kCrossRecheckSlack;
        return CrossTime(timed, rest, in.now, in.now, true) <= allowed;
    }

    // bot-pool-crossing B (review m1): the tick damage of the rest of a crossing under way, walked as CrossRestOk walks
    // it (from where the bot stands, now, no start delay). The zone it stands in has paid its entry tick (re-review
    // n3).
    inline std::uint64_t CrossRestDamage(Input const& in, std::vector<Geo::Vec3> const& rest)
    {
        return CrossDamage(in, rest, in.now - in.params.startDelay, in.now, true, true);
    }

    // ...and whether the bot may walk it on. The committed rest is finished when its ticks leave the bot at or above
    // the floor (`floorHp`, CrossHealthFloor). Below that: never when they would kill it (health - damage <= 0), and
    // otherwise only when turning back the way it came (`backDamage`, its walk so far reversed) costs more; else the
    // re-check fails and the Escape re-solves to the nearest way out. A rest that deals nothing always passes.
    inline bool CrossRestHealthOk(std::uint64_t restDamage, std::uint64_t backDamage, std::int64_t health,
        std::int64_t floorHp)
    {
        if (restDamage == 0)
            return true;

        std::int64_t const left = health - static_cast<std::int64_t>(restDamage);
        if (left >= floorHp)
            return true;

        if (left <= 0)
            return false;

        return backDamage > restDamage;
    }

    // bot-pool-crossing B: a crossing whose ticks cost `damage` is affordable with `spareHealth` (the health above the
    // floor; negative: under it) when it deals nothing or leaves the bot at or above the floor.
    inline bool CrossAffordable(std::uint64_t damage, std::int64_t spareHealth)
    {
        return damage == 0 || static_cast<std::int64_t>(damage) <= spareHealth;
    }

    // Picks where the bot goes (§3.9 "Solve"). Deterministic for a given input and oracle.
    //
    // Validation order (each pass in score order, its own maxPathChecks budget of new oracle calls; paths, probes and
    // unreachable candidates are shared): (1) a clean path at the full margin -> Move; (2) a clean path at the reduced
    // margin (Params::tightMarginYd; the target itself stays safe at the full margin, so the bot only passes through
    // the narrow gap and never holds in it) -> Move, stats.pass 2; (3) armed-mine grace crossings at the full margin
    // -> GraceMove (only when a hazard allows grace); (4) Fallback. Before a candidate costs an oracle call it is
    // probed (PathOracle::Walkable): off the walkable ground it is dropped for free, snapped onto it it is re-checked
    // at its new place.
    //
    // M3: a frozen bot (Freeze, from freeze.from − settle to freeze.to) gets Safe at its spot, always. "Safe" is
    // TargetOk (the pre-filter and both end checks of the validation use it; regions' arrival rule at the real path
    // end). Sight rays (at most Sight::maxChecks) re-rank the best kept candidates. The Fallback ranks exact-hitbox
    // Zone exposure, then the hard regions and carried shapes broken (Plan::violated), then distance. A plan owing a
    // look-away facing carries it (hasFacing, facing), Safe ones included.
    inline Plan Solve(Input const& in, PathOracle& oracle)
    {
        Plan plan;
        plan.target = in.bot;
        plan.arriveAt = in.now;
        plan.holdUntil = in.now;
        Ms const horizonEnd = in.now + in.params.horizon;
        bool const facingOwed = Detail::AnyChoosesFacing(in);

        // 0. Frozen (HoldStill window, decision §7.4): never move, whatever else holds (a look-away facing still
        // comes with it when one is free).
        if (Detail::Frozen(in))
        {
            float f = 0.f;
            if (facingOwed && CarriedOk(in, in.bot, &f))
            {
                plan.hasFacing = true;
                plan.facing = f;
            }
            return plan;
        }

        // 1. Already safe (unless re-routing a motion; a role solve goes on and lets the spot compete).
        float spotFacing = 0.f;
        bool const spotOk = !in.reroute && TargetOk(in, in.bot, in.now, horizonEnd, &spotFacing);
        auto safeHere = [&](Plan p)
        {
            p.outcome = Outcome::Safe;
            p.target = in.bot;
            p.path.clear();
            p.arriveAt = in.now;
            p.holdUntil = in.now;
            p.hasFacing = facingOwed;
            p.facing = spotFacing;
            return p;
        };
        if (spotOk && !in.roleSolve)
            return safeHere(plan);

        // Blackrock Spire WP-SF: a rolling ring sequence in the view (Detail::RingOrbit): the orbit's step, for a bot
        // with no player kind to keep (a hard region, a carried shape, a park). A Fallback: it is planned at the orbit
        // margins, and its end is never clean over the horizon (the next ring comes). A later departure holds the bot
        // where it is until then; the step itself needs walkable ground and an oracle path that keeps to the straight
        // line the orbit planned (within kOrbitDetourYd), else the solve goes on as before.
        if (!in.reroute && !Detail::HasPlayerKinds(in))
            if (Detail::Orbit const orbit = Detail::RingOrbit(in); orbit.ok)
            {
                bool const go = orbit.depart <= in.now + Detail::kOrbitGoMs;
                std::vector<Geo::Vec3> path{ in.bot };
                bool walkable = true;
                if (go)
                {
                    Geo::Vec3 q = orbit.target;
                    plan.pathChecks = 1;
                    walkable = oracle.Walkable(q) && oracle.Find(in.bot, q, path) && !path.empty();
                    if (walkable)
                    {
                        Detail::AnchorPath(in.bot, path);
                        walkable = Detail::Dist3(path.back(), orbit.target) <= Detail::kOrbitDetourYd
                            && Detail::PathLength(path) <= Detail::Dist3(in.bot, orbit.target) + Detail::kOrbitDetourYd;
                    }
                }
                if (walkable)
                {
                    plan.outcome = Outcome::Fallback;
                    plan.path = std::move(path);
                    plan.target = plan.path.back();
                    plan.arriveAt = go ? orbit.arrive : in.now;
                    Input exact = in;
                    exact.params.marginMs = Ms(0);
                    for (Hazard& h : exact.hazards)
                        h.marginYd = std::max(0.f, h.driftYd);
                    plan.exposure = Detail::WalkPath(exact, plan.path, in.now, true, true).timeInsideHot;
                    plan.clearUntil = go ? orbit.gateEnd : orbit.depart;
                    plan.answers = Detail::Answers(in, plan.path);
                    plan.holdUntil = std::max(plan.arriveAt, plan.clearUntil);
                    return plan;
                }
            }

        // M4 cost (D9): which candidates the lane frames made (only asked when there is a lane frame).
        std::vector<std::uint8_t> fromLanes;
        // Not const: the pocket pass appends its points (and takes them off again when it finds nothing).
        std::vector<Geo::Vec3> cands = Candidates(in, in.lanes.empty() ? nullptr : &fromLanes);
        plan.candidates = static_cast<std::uint32_t>(cands.size());
        for (std::uint8_t f : fromLanes)
            plan.stats.laneCandidates += f;
        auto fromLane = [&fromLanes](std::uint32_t i) { return i < fromLanes.size() && fromLanes[i]; };
        float const speed = Detail::Speed(in);
        Ms const deadline = Detail::Deadline(in);
        Ms const moveStart = in.now + in.params.startDelay;

        // 2. Straight-line pre-filter and score. Targets are always safe at the full margin (every pass) and pass
        // the player kinds (TargetOk); hazardFree remembers the hazard part alone for the Fallback.
        std::vector<Detail::Scored> kept;
        kept.reserve(cands.size());
        std::vector<std::int8_t> hazardFree(cands.size(), 0);
        float const rerouteMax = in.reroute && in.role.present
            ? Detail::Dist2(in.bot, in.role.anchor) - in.params.rerouteGainYd : Detail::kInf;
        auto prefilter = [&](std::uint32_t i, std::vector<Detail::Scored>& out, SolveStats& stats)
        {
            if (i == 0 && in.reroute)
                return;
            Geo::Vec3 const& c = cands[i];
            if (in.reroute && Detail::Dist2(c, in.role.anchor) > rerouteMax)
                return;
            float const dist = Detail::Dist3(in.bot, c);
            Ms const arrival = moveStart + Detail::TravelMs(dist, speed);
            if (!Detail::HazardsOk(in, c, arrival, horizonEnd))
                return;
            hazardFree[i] = 1;
            if (!Detail::PlayerKindsOk(in, c, arrival, nullptr))
                return;
            // F-1b: a moved-to target keeps the hard bounds (the bot's own spot never fails them).
            if (i != 0 && !BossMechanics::DropSpot::InBounds(in.bounds, c))
            {
                ++stats.outOfBounds;
                return;
            }
            out.push_back({ i, dist, Detail::Score(in, c, dist, arrival, deadline, i == 0), c });
        };
        for (std::uint32_t i = 0; i < cands.size(); ++i)
            prefilter(i, kept, plan.stats);

        // Sight (M3, soft; STAGE-M3-R-REPORT M-3): at most Sight::maxChecks rays per solve, the primary point (the
        // heaviest weight: the tank) first. One ray per candidate, best score first, skipping a candidate in the
        // shadow of one already found blocked (Detail::InShadow), until kSightSeen candidates see the primary point;
        // the rays left then check the other points of those, best first. Penalties: a candidate that does not see
        // the primary point, or whose primary ray was not cast, counts every point (so it ranks after every checked
        // one that sees it); one that sees it counts the other points found blocked (unchecked ones count as seen).
        std::vector<float> sightPenalty;
        if (!in.sight.points.empty() && !in.moveCost && !kept.empty())
            Detail::ScoreSight(in, oracle, kept, cands.size(), sightPenalty, plan.sightChecks);
        // Molten Core BM-MC1 (F17): the walls and the lava behind the best ones.
        if (!in.throws.empty())
            Detail::ScoreFlights(in, oracle, kept, cands.size(), sightPenalty, plan.stats.flightChecks);
        std::sort(kept.begin(), kept.end(), Detail::ScoredLess);
        plan.stats.kept = static_cast<std::uint32_t>(kept.size());

        // 3. Validate in score order. Shared across the passes: oracle paths, unreachable candidates and the probes
        // (point[i] is candidate i after its probe).
        std::unordered_map<std::uint32_t, std::vector<Geo::Vec3>> paths;
        std::unordered_set<std::uint32_t> unreachable;
        std::vector<std::int8_t> probed(cands.size(), 0);      // 0 not yet, 1 walkable
        std::vector<Geo::Vec3> point = cands;
        std::uint32_t probes = 0;
        // Oracle calls are capped (maxPathChecks), so candidates whose straight line already fails the path check
        // (across a start hazard towards a role anchor on its far side, STAGE-M2-REVIEW B1; or across a neighbouring
        // hazard that will be hot by then, the common case under a barrage) are tried only when no candidate whose
        // straight line passes validated: the cap must not be spent on them while a clean way out exists. Tier 0 runs
        // in score order with the exact early stop; a tier-1 candidate could only beat its result by a path that bends
        // around the hazard its straight line crosses, which is not worth up to maxPathChecks more oracle calls.
        // Straight lines that passed the clean full-margin check pass the reduced-margin one too (a smaller region).
        std::vector<std::int8_t> cleanStraight(cands.size(), -1);
        // pin: the input the paths are checked against (the reduced margins in pass 2); targets use `in`. `order`:
        // the pre-filtered candidates in score order; at most `budget` new oracle calls, `used` gets how many ran.
        auto validate = [&](Input const& pin, bool allowGrace, int pass, Plan& out,
            std::vector<Detail::Scored> const& order, std::uint32_t budget, std::uint32_t& used) -> bool
        {
            bool found = false;
            float bestScore = 0.f;
            Detail::Scored best;
            std::uint32_t checks = 0;
            // -1 unknown, 0 fails, 1 passes. Past kStraightChecks the tier-0 scan ends and the unknown ones are
            // tried in tier 1, in score order like the rest.
            std::vector<std::int8_t> straight(cands.size(), -1);
            if (pass == 2)
                for (std::size_t i = 0; i < cands.size(); ++i)
                    if (cleanStraight[i] == 1 && Detail::Dist3(point[i], cands[i]) <= Detail::kMovedYd)
                        straight[i] = 1;
            std::uint32_t straightRuns = 0;
            auto tierOf = [&](std::uint32_t i) -> int
            {
                if (straight[i] < 0 && straightRuns < Detail::kStraightChecks)
                {
                    ++straightRuns;
                    straight[i] = CheckPath(pin, { in.bot, point[i] }, in.now, allowGrace).ok ? 1 : 0;
                }
                return straight[i] == 1 ? 0 : (straight[i] == 0 ? 1 : -1);
            };
            for (int tier = 0; tier < 2 && !found; ++tier)
            {
                for (Detail::Scored const& s : order)
                {
                    std::uint32_t const i = s.index;
                    if (found && bestScore <= s.score)
                        break;
                    if (unreachable.count(i))
                        continue;
                    auto it = paths.find(i);
                    if (it == paths.end() && checks >= budget)
                    {
                        ++out.stats.budgetStops;
                        break;
                    }
                    int const t = tierOf(i);
                    if (t < 0 && tier == 0)
                        break;
                    if (t >= 0 && t != tier)
                        continue;
                    if (it == paths.end())
                    {
                        // Probe first: a candidate inside a wall costs no path check.
                        if (!probed[i] && probes < in.params.maxProbes)
                        {
                            ++probes;
                            ++out.stats.probes;
                            Geo::Vec3 q = point[i];
                            if (!oracle.Walkable(q))
                            {
                                ++out.stats.offMesh;
                                unreachable.insert(i);
                                continue;
                            }
                            probed[i] = 1;
                            if (Detail::Dist3(q, point[i]) > Detail::kMovedYd)
                            {
                                ++out.stats.snapped;
                                point[i] = q;
                                straight[i] = -1;
                                if (tier == 0 && tierOf(i) != 0)
                                    continue;   // tier 1 retries it
                            }
                        }
                        if (Detail::Dist3(point[i], cands[i]) > Detail::kMovedYd)
                        {
                            Ms const at = moveStart + Detail::TravelMs(Detail::Dist3(in.bot, point[i]), speed);
                            if (!TargetOk(in, point[i], at, horizonEnd))
                            {
                                ++out.stats.endUnsafe;
                                continue;
                            }
                        }
                        ++checks;
                        ++out.pathChecks;
                        if (fromLane(i))
                            ++out.stats.lanePathChecks;
                        std::vector<Geo::Vec3> path;
                        if (!oracle.Find(in.bot, point[i], path) || path.empty())
                        {
                            ++out.stats.noPath;
                            unreachable.insert(i);
                            continue;
                        }
                        Detail::AnchorPath(in.bot, path);
                        it = paths.emplace(i, std::move(path)).first;
                    }
                    std::vector<Geo::Vec3> const& path = it->second;
                    float const len = Detail::PathLength(path);
                    Ms const arrival = moveStart + Detail::TravelMs(len, speed);
                    if (!TargetOk(in, path.back(), arrival, horizonEnd))
                    {
                        ++out.stats.endUnsafe;
                        continue;
                    }
                    // F-1b: the real end (a snap or the oracle may move it) and, with pathInside, the walk.
                    if (!in.bounds.empty() && Detail::Dist3(path.back(), in.bot) > Detail::kMovedYd
                        && (!BossMechanics::DropSpot::InBounds(in.bounds, path.back())
                            || !BossMechanics::DropSpot::PathInBounds(in.bounds, path)))
                    {
                        ++out.stats.outOfBounds;
                        continue;
                    }
                    PathCheck const pc = CheckPath(pin, path, in.now, allowGrace);
                    if (!pc.ok)
                    {
                        ++(Detail::HoldsBot(pin, pc.firstHit) ? out.stats.crossStart : out.stats.crossOther);
                        continue;
                    }
                    // The real end is scored where it is when the probe or the oracle moved it.
                    float const real = Detail::Dist3(path.back(), s.p) > Detail::kMovedYd
                        ? Detail::Score(in, path.back(), len, arrival, deadline, false)
                            + (sightPenalty.empty() ? 0.f : sightPenalty[i])
                        : s.score + in.params.w.path * (len - s.straight);
                    Detail::Scored cand = s;
                    cand.score = real;
                    cand.p = path.back();
                    if (!found || Detail::ScoredLess(cand, best))
                    {
                        found = true;
                        best = cand;
                        bestScore = real;
                        out.path = path;
                        out.target = path.back();
                        out.arriveAt = pc.arriveAt;
                        out.score = real;
                    }
                }
            }
            if (pass == 1)
                cleanStraight = straight;
            used = checks;
            return found;
        };

        Plan work = plan;
        Input tightIn;
        bool found = false;
        std::uint32_t const budget = in.params.maxPathChecks;
        std::uint32_t cleanChecks = 0;
        std::uint32_t otherChecks = 0;
        if (validate(in, false, 1, work, kept, budget, cleanChecks))
        {
            work.outcome = Outcome::Move;
            work.stats.pass = 1;
            found = true;
        }
        else if (Detail::ReducedMargins(in, tightIn) && validate(tightIn, false, 2, work, kept, budget, otherChecks))
        {
            work.outcome = Outcome::Move;
            work.stats.pass = 2;
            found = true;
        }
        else if (Detail::AnyGrace(in) && validate(in, true, 3, work, kept, budget, otherChecks))
        {
            work.outcome = Outcome::GraceMove;
            work.stats.pass = 3;
            found = true;
        }
        // 3b. The pocket pass (Params::hazardEdgeArcs, Stratholme SWEEP-2 D6): nothing clean among the candidates, so
        // the free edges of the circle and donut hazards within reach (Detail::HazardEdgeCandidates) get one clean
        // full-margin pass, on what the clean pass left of maxPathChecks (the two share one budget: the oracle calls
        // of a solve stay within the passes' old bound) and its own maxProbes. A pocket found is a Move (stats.pass
        // 4). Found nothing, its points are taken off again, so the Fallback ranks exactly what it ranked before (its
        // probes too). Not for a re-route (no fallback there) or a role solve that holds a safe spot. Its cost per
        // solve: at most kMaxPocketCandidates pre-filtered points, maxProbes probes and no new oracle call past the
        // clean pass's budget (stats.pocketCandidates, stats.pocketPathChecks; tests/scholo_shapes_test.cpp times it).
        if (!found && in.params.hazardEdgeArcs && !in.reroute && !(in.roleSolve && spotOk) && cleanChecks < budget)
        {
            std::size_t const before = cands.size();
            std::vector<Geo::Vec3> const pocket = Detail::HazardEdgeCandidates(in, Detail::ReachRadius(in), cands);
            if (!pocket.empty())
            {
                cands.insert(cands.end(), pocket.begin(), pocket.end());
                hazardFree.resize(cands.size(), 0);
                probed.resize(cands.size(), 0);
                point.insert(point.end(), pocket.begin(), pocket.end());
                cleanStraight.resize(cands.size(), -1);
                if (!sightPenalty.empty())
                    sightPenalty.resize(cands.size(), 0.f);
                std::vector<Detail::Scored> pocketKept;
                for (std::uint32_t i = static_cast<std::uint32_t>(before); i < cands.size(); ++i)
                    prefilter(i, pocketKept, work.stats);
                std::sort(pocketKept.begin(), pocketKept.end(), Detail::ScoredLess);
                work.stats.pocketCandidates += static_cast<std::uint32_t>(pocket.size());
                // The pocket's own maxProbes walkability probes: the pass's points sit on the hazards' far edges, often
                // off the walkable ground (a wall past the aisle), and a probe drops one for free where an oracle call
                // would spend the shared budget on it.
                std::uint32_t const probesBefore = probes;
                probes = 0;
                std::uint32_t pocketChecks = 0;
                if (!pocketKept.empty()
                    && validate(in, false, 4, work, pocketKept, budget - cleanChecks, pocketChecks))
                {
                    work.outcome = Outcome::Move;
                    work.stats.pass = 4;
                    found = true;
                }
                work.stats.pocketPathChecks += pocketChecks;
                if (!found)
                {
                    cands.resize(before);
                    hazardFree.resize(before);
                    probed.resize(before);
                    point.resize(before);
                    cleanStraight.resize(before);
                    if (!sightPenalty.empty())
                        sightPenalty.resize(before);
                    probes = probesBefore;
                    // Review R M-2: the oracle paths and the unreachable marks are keyed by candidate index; a later
                    // pass (the drag-out's wide pass) appends its own points at the same indices.
                    std::erase_if(paths, [before](auto const& kv) { return kv.first >= before; });
                    std::erase_if(unreachable, [before](std::uint32_t i) { return i >= before; });
                }
            }
        }
        // 3c. Gnomeregan fallout fix A (the heroic Viscous Fallout wipe, DIAG-2 cause 1): a drag-out (Park, inside =
        // false) that found nothing so far. The wide pass: the boss's stop on rings round him out to 28 yd, clear of
        // every lasting hazard (Detail::DragWideCandidates), clean and then at the reduced margins, on a fresh
        // maxPathChecks budget and its own maxProbes (a pass-5 Move; pass 2 at the reduced margins). Nothing there:
        // the clip (Params::dragClipMaxMs): a tank spot that is clean, whose boss stop lies outside every pool (it
        // may graze the depthYd band) and at least kDragClipGainYd shallower than he stands now, reached through
        // crossable hazards (Hazard::crossable) and
        // nothing else for at most dragClipMaxMs, least deep stop first, then the least time inside, then nearest: a
        // Fallback with crossMs (pass 6), at most kDragClipTries oracle walks. Found nothing, the wide points are
        // taken off again and the Fallback ranks exactly what it ranked before. A solve with no drag-out, or one an
        // earlier pass answered, never gets here.
        bool clipped = false;
        if (!found && in.params.dragWide && in.park.present && !in.park.inside && !in.reroute && !in.roleSolve)
        {
            std::size_t const before = cands.size();
            std::vector<Geo::Vec3> const wide = Detail::DragWideCandidates(in, cands);
            work.stats.dragWideCandidates += static_cast<std::uint32_t>(wide.size());
            if (!wide.empty())
            {
                cands.insert(cands.end(), wide.begin(), wide.end());
                hazardFree.resize(cands.size(), 0);
                probed.resize(cands.size(), 0);
                point.insert(point.end(), wide.begin(), wide.end());
                cleanStraight.resize(cands.size(), -1);
                if (!sightPenalty.empty())
                    sightPenalty.resize(cands.size(), 0.f);
                std::vector<Detail::Scored> wideKept;
                for (std::uint32_t i = static_cast<std::uint32_t>(before); i < cands.size(); ++i)
                    prefilter(i, wideKept, work.stats);
                std::sort(wideKept.begin(), wideKept.end(), Detail::ScoredLess);
                std::uint32_t const probesBefore = probes;
                probes = 0;
                std::uint32_t wideChecks = 0;
                Input wideTight;
                if (!wideKept.empty() && validate(in, false, 5, work, wideKept, budget, wideChecks))
                {
                    work.outcome = Outcome::Move;
                    work.stats.pass = 5;
                    found = true;
                }
                else if (!wideKept.empty() && Detail::ReducedMargins(in, wideTight)
                    && validate(wideTight, false, 5, work, wideKept, budget, wideChecks))
                {
                    work.outcome = Outcome::Move;
                    work.stats.pass = 2;    // the brain re-checks it at the reduced margins
                    found = true;
                }
                if (!found)
                {
                    cands.resize(before);
                    hazardFree.resize(before);
                    probed.resize(before);
                    point.resize(before);
                    cleanStraight.resize(before);
                    if (!sightPenalty.empty())
                        sightPenalty.resize(before);
                    probes = probesBefore;
                    // Review R M-2: the oracle paths and the unreachable marks are keyed by candidate index; a later
                    // pass (the drag-out's wide pass) appends its own points at the same indices.
                    std::erase_if(paths, [before](auto const& kv) { return kv.first >= before; });
                    std::erase_if(unreachable, [before](std::uint32_t i) { return i >= before; });
                }
            }
            // The clip. Regions, carried shapes and a freeze are not weighed by it (a tank that also owes one of those
            // keeps the Fallback).
            if (!found && in.params.dragClipMaxMs > Ms(0) && in.regions.empty() && in.carried.empty()
                && !in.freeze.present && Detail::AnyCrossable(in, moveStart, true)
                && Detail::DragStopShort(in, in.park.boss) - Detail::kDragClipGainYd >= 0.f)
            {
                // The stop may graze the depth band (outside every pool's edge, under depthYd from it), never lie
                // in a pool: he is Saturated or not.
                float const bossShort = Detail::DragStopShort(in, in.park.boss);
                float const maxShort = std::min(in.park.depthYd, bossShort - Detail::kDragClipGainYd);
                // Round 3 (HEROIC-3 fix 1): a crossable pool still arming or about to go is priced (CrossTime counts
                // it while hot), not a wall.
                Input const nonCross = WithoutCrossable(in, moveStart, true);
                Input nonCrossTight;
                bool const tightDiffers = Detail::ReducedMargins(nonCross, nonCrossTight);
                struct Clip
                {
                    float shortYd = 0.f;
                    Ms cross{ 0 };
                    float dist = 0.f;
                    Geo::Vec3 p;
                };
                std::vector<Clip> clips;
                for (Geo::Vec3 const& p : Detail::DragWideCandidates(in, {}, maxShort))
                {
                    float const dist = Detail::Dist3(in.bot, p);
                    Geo::Vec3 stop;
                    if (!Detail::DragStop(in.park, p, stop)
                        || !Detail::HazardsOk(in, p, moveStart + Detail::TravelMs(dist, speed), horizonEnd)
                        || !BossMechanics::DropSpot::InBounds(in.bounds, p)
                        || BossMechanics::DropSpot::StrictBreaks(in.bounds, p))
                        continue;
                    clips.push_back({ Detail::DragStopShort(in, stop), Ms(0), dist, p });
                }
                // The straight walk's time inside is measured for the kDragClipScan least deep, nearest ones only (a
                // walk per candidate cost about 0.7 ms on the host for 240 of them).
                std::stable_sort(clips.begin(), clips.end(), [](Clip const& a, Clip const& b)
                {
                    if (a.shortYd != b.shortYd)
                        return a.shortYd < b.shortYd;
                    return a.dist < b.dist;
                });
                if (clips.size() > Detail::kDragClipScan)
                    clips.resize(Detail::kDragClipScan);
                for (Clip& cl : clips)
                    cl.cross = CrossTime(in, { in.bot, cl.p }, in.now, moveStart, true);
                std::erase_if(clips, [&in](Clip const& cl) { return cl.cross > in.params.dragClipMaxMs; });
                // bot-pool-crossing B: never a straight walk whose ticks would take the tank under its floor.
                if (in.params.dragClipHealthGate)
                    std::erase_if(clips, [&](Clip const& cl)
                    {
                        bool const refused = !CrossAffordable(CrossDamage(in, { in.bot, cl.p }, in.now, moveStart,
                            true), in.params.dragClipSpareHealth);
                        work.stats.dragClipHealthRefused += refused ? 1 : 0;
                        return refused;
                    });
                std::stable_sort(clips.begin(), clips.end(), [](Clip const& a, Clip const& b)
                {
                    if (a.shortYd != b.shortYd)
                        return a.shortYd < b.shortYd;
                    if (a.cross != b.cross)
                        return a.cross < b.cross;
                    return a.dist < b.dist;
                });
                for (Clip const& cl : clips)
                {
                    if (work.stats.dragClipTries >= Detail::kDragClipTries)
                        break;
                    ++work.stats.dragClipTries;
                    Geo::Vec3 q = cl.p;
                    if (!oracle.Walkable(q))
                    {
                        ++work.stats.offMesh;
                        continue;
                    }
                    std::vector<Geo::Vec3> path;
                    ++work.pathChecks;
                    if (!oracle.Find(in.bot, q, path) || path.empty())
                    {
                        ++work.stats.noPath;
                        continue;
                    }
                    Detail::AnchorPath(in.bot, path);
                    Geo::Vec3 const end = path.back();
                    Ms const arrival = moveStart + Detail::TravelMs(Detail::PathLength(path), speed);
                    Geo::Vec3 stop;
                    if (!Detail::HazardsOk(in, end, arrival, horizonEnd) || !Detail::DragStop(in.park, end, stop)
                        || Detail::DragStopShort(in, stop) > maxShort
                        || !BossMechanics::DropSpot::InBounds(in.bounds, stop)
                        || !BossMechanics::DropSpot::InBounds(in.bounds, end)
                        || !BossMechanics::DropSpot::PathInBounds(in.bounds, path))
                    {
                        ++work.stats.endUnsafe;
                        continue;
                    }
                    // Nothing but the crossable hazards may be entered (a lethal wall, a mine, a landing circle).
                    PathCheck pc = CheckPath(nonCross, path, in.now, false);
                    if (!pc.ok && tightDiffers)
                        pc = CheckPath(nonCrossTight, path, in.now, false);
                    if (!pc.ok)
                    {
                        ++work.stats.crossOther;
                        continue;
                    }
                    Ms const cross = CrossTime(in, path, in.now, moveStart, true);
                    if (cross > in.params.dragClipMaxMs)
                        continue;
                    if (in.params.dragClipHealthGate && !CrossAffordable(CrossDamage(in, path, in.now, moveStart,
                        true), in.params.dragClipSpareHealth))
                    {
                        ++work.stats.dragClipHealthRefused;
                        continue;
                    }
                    work.outcome = Outcome::Fallback;
                    work.path = std::move(path);
                    work.target = end;
                    work.arriveAt = pc.arriveAt;
                    work.score = 0.f;
                    work.exposure = cross;
                    work.crossMs = std::max(cross, Ms(1));  // a crossing plan, even one that only grazes the margins
                    work.stats.pass = 6;
                    clipped = true;
                    break;
                }
            }
        }
        // 2D: a plan's point can sit a few tenths of a yard above the bot's own z (navmesh vs model), and a 3D test
        // read "stay" as a 0.0 yd move, so a healer's sight solve escaped every second (Maraudon CLEAR1 Noxxion).
        if (in.roleSolve && spotOk && (!found || Detail::Dist2(work.target, in.bot) <= Detail::kMovedYd))
        {
            // A role solve that found nothing better than the spot it already holds.
            plan.candidates = work.candidates;
            plan.pathChecks = work.pathChecks;
            plan.stats = work.stats;
            plan.sightChecks = work.sightChecks;
            return safeHere(plan);
        }
        if (!found && in.reroute)
        {
            // No clean way around: the caller keeps the bot where it is (no fallback for a motion).
            plan.candidates = work.candidates;
            plan.pathChecks = work.pathChecks;
            plan.stats = work.stats;
            return plan;
        }
        if (!found && !clipped)
        {
            // 4. Fallback: fewest hazards hot from the straight-line arrival, then least time inside on the straight
            // line (scanned for the kFallbackScans nearest such candidates only), then nearest. Candidates known to
            // have no path are skipped; down that ranking, the first walkable one is taken (an oracle path already
            // found for it is reused).
            // The pre-filter's hazard-free candidates are exactly the ones with no hazard hot from their arrival on,
            // so the counts are only needed when there is none (or none of them has a path). M3: among equals, the
            // fewest broken hard regions and carried shapes come before the distance (decision §7.2: Zones first).
            // Stratholme X4: a candidate whose straight line enters a lethal hazard while it is hot (or that ends in
            // one) is out of the ranking altogether, like one known to have no path. Screened lazily (lethalBad): only
            // the candidates the ranking reaches pay for the walk.
            bool const lethalOn = Detail::AnyLethal(in);
            Input const lethalIn = lethalOn ? Detail::LethalOnly(in) : Input();
            std::vector<std::int8_t> lethalMemo(lethalOn ? cands.size() : 0, -1);
            auto lethalBad = [&](std::uint32_t i)
            {
                if (!lethalOn)
                    return false;
                if (lethalMemo[i] < 0)
                {
                    lethalMemo[i] = Detail::CrossesLethal(lethalIn, { in.bot, cands[i] }, in.now, horizonEnd) ? 1 : 0;
                    if (lethalMemo[i])
                    {
                        unreachable.insert(i);
                        ++work.stats.lethalSkipped;
                    }
                }
                return lethalMemo[i] == 1;
            };
            // Blackrock Spire WP-RF: with a front in the view (it sweeps a whole room: every spot outside the room is
            // "hazard-free"), a candidate outside the hard bounds never sets the ranking's floor, so the Fallback
            // ranks the spots in the room (the gap, the slice) rather than walking into a wall.
            bool const fronts = std::any_of(in.hazards.begin(), in.hazards.end(), [](Hazard const& h)
            {
                return h.front;
            });
            if (fronts && !in.bounds.empty())
                for (std::uint32_t i = 1; i < cands.size(); ++i)
                    if (!BossMechanics::DropSpot::InBounds(in.bounds, cands[i]))
                        unreachable.insert(i);
            // Gnomeregan GN2 fix C (Crowd Pummeler heroic), opt-in (Bounds::insideFirst): a candidate outside such
            // bounds (the glass, the air, past a wall) ranks after every one inside, the bot's own spot too (a bot on
            // the glass strip goes back onto the floor rather than stay). A fight's shapes are sized to its room, so
            // with nothing clean the hazard-free spots lay outside it: they set the floor, took the top of the ranking
            // and spent every walkability probe off the mesh (87% NoPath). Each side keeps its own floor (fewest hot
            // hazards) and its own order as before, side 0 (inside) first; with no insideFirst set, or every candidate
            // inside them, there is one side and nothing changes (R10 BM-I1: on for every bounds it moved Ragefire's
            // drills). A front (above) already drops the ones outside but the bot's own spot.
            // Gnomeregan HEROIC-12 fix A (Thermaplugg's Big One), opt-in (Region::mustMeet): while MustMeet applies
            // (Detail::MustMeetActive: the bot's only live hard regions are MustMeet ones and it carries no live shape;
            // a plate claimer or a Sticky carrier solves as before, R13 B1 and S2), a candidate that misses it
            // (Detail::MustMeetMisses: outside it or outside the hard bounds) ranks after every one that meets it, the
            // bot's own spot too. The Big One is 100% to each player unshared, and a disc mostly under a fire patch
            // and mine triggers left the hazard-free spots outside it: they set the floor and the bots held still
            // 11-26 yd out (r12: 154 of 168 solves). A spot whose straight walk would set a mine off (more than its
            // grace in an armed trigger, or ending in one, R13 S1) ranks after every one that would not, inside the
            // disc or out: a mine in the disc hits the whole stack, so the bot rather holds outside until a way in
            // opens (the next solves). Among the rest, the fewest real hitboxes on the spot set the floor (the recount
            // below), then the least time inside on the way, so the bot takes the least-hazardous spot in the disc.
            // Sides: bit 2 outside insideFirst bounds (fix C, decides first), bit 1 sets a mine off, bit 0 misses the
            // MustMeet region; each side keeps its own floor and order. Neither opted in: sides 0 and 4 only, exactly
            // as before.
            constexpr std::uint8_t kSideOut = 4, kSideTrip = 2, kSideMiss = 1;
            std::vector<std::uint8_t> side(cands.size(), 0);
            bool anyOutside = false;
            bool anyMiss = false;
            bool anyTrip = false;
            bool mustMeet = Detail::MustMeetActive(in);
            // R13 S1: the input's mines alone, at their exact hitboxes (the walk's grace check, WalkPath).
            Input mines;
            if (mustMeet)
            {
                mines.bot = in.bot;
                mines.speed = in.speed;
                mines.now = in.now;
                mines.params = in.params;
                mines.params.marginMs = Ms(0);
                for (Hazard const& h : in.hazards)
                    if (h.timing.type == TimingType::MineArmed || h.timing.type == TimingType::MineArming)
                    {
                        mines.hazards.push_back(h);
                        mines.hazards.back().marginYd = std::max(0.f, h.driftYd);
                    }
            }
            // A spot that ends inside a live mine's exact trigger (standing there sets it off: the pre-filter's
            // "hazard-free" lets a mine's grace through), or whose straight walk stays longer than the grace, less
            // graceMargin, in one armed trigger at a stretch, or is in an arming one when it arms. A trigger that holds
            // the bot's start is exempt while the walk leaves it (WalkPath's start-hazard rule, RF13 S1-b): no sample
            // deeper than the one before (kDeeperEpsYd) and within the straight exit plus kExitPushYd and
            // kExitSlackYd. A deeper sample, or one past that time, ends the exemption and counts the whole stay
            // from the start (startDelay included). So a bot deep in a trigger steps out first (that spot does not
            // trip) instead of crossing the mine to the disc, and a bot that grazed an edge steps on without a
            // fresh startDelay charge on every re-solve (RF13 N-a).
            Ms const graceLeft = in.params.graceMargin;
            auto tripsMine = [&](Geo::Vec3 const& c)
            {
                if (mines.hazards.empty())
                    return false;
                for (Hazard const& h : mines.hazards)
                    if (Detail::HazardEnd(h) >= in.now && Detail::MinSd(h.shape, h.poses, c) <= h.marginYd)
                        return true;
                float const len = Detail::Dist3(in.bot, c);
                std::uint32_t const steps = std::max<std::uint32_t>(1,
                    static_cast<std::uint32_t>(std::ceil(len / Detail::kStepYd)));
                Ms const dwell = Detail::TravelMs(len / steps, speed);
                for (Hazard const& h : mines.hazards)
                {
                    Ms stay{ 0 };
                    float const startSd = Detail::MinSd(h.shape, h.poses, in.bot);
                    bool exempt = startSd <= h.marginYd;
                    float lastSd = startSd;
                    Ms const exemptUntil = moveStart + Detail::TravelMs(std::max(0.f, h.marginYd - startSd)
                        + Detail::kExitPushYd + Detail::kExitSlackYd, speed);
                    for (std::uint32_t j = 0; j <= steps; ++j)
                    {
                        float const u = static_cast<float>(j) / steps;
                        Geo::Vec3 const q{ in.bot.x + (c.x - in.bot.x) * u, in.bot.y + (c.y - in.bot.y) * u,
                            in.bot.z + (c.z - in.bot.z) * u };
                        Ms const t = moveStart + Detail::TravelMs(len * u, speed);
                        float const sd = Detail::MinSd(h.shape, h.poses, q);
                        if (sd > h.marginYd || t > h.timing.to)
                        {
                            stay = Ms(0);
                            exempt = false;
                            continue;
                        }
                        if (exempt && (sd < lastSd - Detail::kDeeperEpsYd || t > exemptUntil))
                            exempt = false;
                        lastSd = sd;
                        if (h.timing.type == TimingType::MineArming && t <= std::max(h.timing.from, h.timing.strictTo)
                            && t + dwell >= h.timing.from)
                            return true;
                        if (t < h.timing.from)
                            continue;
                        stay += j == 0 ? in.params.startDelay + dwell : dwell;
                        if (!exempt && stay > h.timing.grace - graceLeft)
                            return true;
                    }
                }
                return false;
            };
            for (std::uint32_t i = 0; i < cands.size(); ++i)
            {
                if (!in.bounds.empty() && BossMechanics::DropSpot::InsideFirstBreaks(in.bounds, cands[i]))
                {
                    side[i] = kSideOut;
                    anyOutside = true;
                }
                if (!mustMeet)
                    continue;
                if (Detail::MustMeetMisses(in, cands[i]))
                {
                    side[i] |= kSideMiss;
                    anyMiss = true;
                }
                if (tripsMine(cands[i]))
                {
                    side[i] |= kSideTrip;
                    anyTrip = true;
                }
            }
            // RF13 S1-b: every spot sets a mine off (a bot on an arming mine that arms before it is out, or deep in an
            // armed one): the bit ranks nothing, and the meet bit would send it across a mine to the disc. MustMeet
            // stands down for this solve, which is then the solve without it (the least time inside on the way).
            if (anyTrip && std::all_of(side.begin(), side.end(), [](std::uint8_t sd) { return (sd & kSideTrip) != 0; }))
            {
                for (std::uint8_t& sd : side)
                    sd &= kSideOut;
                anyMiss = false;
                anyTrip = false;
                mustMeet = false;
            }
            constexpr std::size_t kSides = 8;
            constexpr std::uint32_t kNoFloor = std::numeric_limits<std::uint32_t>::max();
            // A side no candidate can be on starts with its floor set (it never holds the scans below up).
            std::array<std::uint32_t, kSides> minCount{};
            for (std::size_t si = 0; si < kSides; ++si)
                minCount[si] = (!(si & kSideOut) || anyOutside) && (!(si & kSideMiss) || anyMiss)
                    && (!(si & kSideTrip) || anyTrip) ? kNoFloor : 0u;
            auto floorOpen = [&minCount]()
            {
                return std::any_of(minCount.begin(), minCount.end(), [](std::uint32_t c) { return c != 0; });
            };
            std::vector<std::uint32_t> counts(cands.size(), 1);
            for (std::uint32_t i = 0; i < cands.size(); ++i)
                if (hazardFree[i] && !unreachable.count(i))
                    counts[i] = 0;
            // The ranking's floor: a hazard-free candidate (X4: one that is lethal-free too).
            for (std::uint32_t i = 0; i < cands.size() && floorOpen(); ++i)
                if (minCount[side[i]] != 0 && hazardFree[i] && !unreachable.count(i) && !lethalBad(i))
                    minCount[side[i]] = 0;
            // Blackrock Spire F-3 (Rend's heroic walls, the live sweep's Zone/11): with a wall in the view (a line
            // front), the spot the bot stands on joins that floor. A spot in the first gap is never hazard-free (the
            // second wall comes through it), while a spot in the second gap is, from an arrival behind the first
            // wall: without its own spot in the ranking the bot left the first gap at once on a way through the first
            // wall (the ranking's time inside on the way, then the latest first window, is what keeps it there until
            // that way is clean). Cone fronts keep the floor as it was (the ring orbit's sequences).
            bool const walls = std::any_of(in.hazards.begin(), in.hazards.end(), [](Hazard const& h)
            {
                return h.front && h.shape.type == ShapeType::Line;
            });
            if (walls && minCount[side[0]] == 0 && !unreachable.count(0))
            {
                counts[0] = 0;
                // F-3b (R-3 m-1): the bot's own spot is on the floor whatever else lands on it there, and its walk is
                // zero-length, so it outranked every way that crosses anything: a bot waiting in the first gap held
                // its spot under a shape dropped on it (Gyth's mark cone, Shadowflame) until a step out no longer fit.
                // When a non-wall hazard will be hot on its spot, the spots near it in the same gap join the floor too:
                // the first wall that reaches them is the one that reaches the bot's spot, the straight way there
                // touches no wall's exact hitbox, and no non-wall hazard is hot there from the arrival on. The
                // ranking (time inside on the way, then the latest first window) then steps the bot aside within the
                // gap. Brain model (tests/front_test.cpp, "rend walls + circle"): a circle on every bot 3.5 s after
                // the call, 3 s warning, live timing: 2 yd 11 circle / 1 wall hits -> 0 / 1, 5 yd 21 / 6 -> 0 / 4.
                // Kept narrow: the own spot alone stays on the floor (dropping it, or every spot clean of non-wall
                // hazards, brought back 22-48 wall hits in R-3's tries), and no other spot joins it without such a
                // hazard (no change to the walls alone).
                auto isWall = [](Hazard const& h)
                {
                    return h.front && h.shape.type == ShapeType::Line;
                };
                auto nonWallHot = [&](Geo::Vec3 const& c, Ms arrival)
                {
                    return std::any_of(in.hazards.begin(), in.hazards.end(), [&](Hazard const& h)
                    {
                        return !isWall(h) && Detail::HotOver(h, c, arrival, std::max(arrival, horizonEnd),
                            in.params.marginMs);
                    });
                };
                // The id of the wall whose window opens first at `c` from `arrival` on (0: none in the horizon).
                auto firstWallId = [&](Geo::Vec3 const& c, Ms arrival)
                {
                    Ms first = kForever;
                    std::uint32_t id = 0;
                    for (Hazard const& h : in.hazards)
                        if (isWall(h))
                            Detail::ForEachWindow(h, c, [&](HotWindow const& w)
                            {
                                if (Detail::Meets(w, in.params.marginMs, arrival, std::max(arrival, horizonEnd))
                                    && w.from < first)
                                {
                                    first = w.from;
                                    id = h.id;
                                }
                            });
                    return id;
                };
                if (nonWallHot(in.bot, moveStart))
                {
                    std::uint32_t const ownWall = firstWallId(in.bot, moveStart);
                    Input wallsOnly;
                    wallsOnly.bot = in.bot;
                    wallsOnly.speed = in.speed;
                    wallsOnly.now = in.now;
                    wallsOnly.params = in.params;
                    wallsOnly.params.marginMs = Ms(0);
                    for (Hazard const& h : in.hazards)
                        if (isWall(h))
                        {
                            wallsOnly.hazards.push_back(h);
                            wallsOnly.hazards.back().marginYd = std::max(0.f, h.driftYd);
                        }
                    for (std::uint32_t i = 1; i < cands.size(); ++i)
                    {
                        if (counts[i] == 0 || unreachable.count(i) || minCount[side[i]] != 0)
                            continue;
                        Geo::Vec3 const& c = cands[i];
                        float const d = Detail::Dist3(in.bot, c);
                        if (d > Detail::kWallGapNearYd)
                            continue;
                        Ms const arrival = moveStart + Detail::TravelMs(d, speed);
                        if (firstWallId(c, arrival) != ownWall || nonWallHot(c, arrival) || lethalBad(i))
                            continue;
                        if (Detail::WalkPath(wallsOnly, { in.bot, c }, in.now, true, true).timeInsideHot > Ms(0))
                            continue;
                        counts[i] = 0;
                    }
                }
            }
            // A side with no hazard-free floor: every candidate on it counted (the other sides keep their floor 0).
            std::array<bool, kSides> recount{};
            for (std::size_t si = 0; si < kSides; ++si)
                recount[si] = minCount[si] != 0;
            if (std::find(recount.begin(), recount.end(), true) != recount.end())
            {
                // Fix A: with a MustMeet region live the count is of the exact hitboxes (drift kept, no yard or time
                // margin), so a spot in a fire patch's margin band counts less than one on a mine trigger: a disc
                // with nothing clean at the margins still has spots clear of every real hitbox (r12: 18%).
                std::vector<Hazard> exactHazards;
                if (mustMeet)
                {
                    exactHazards = in.hazards;
                    for (Hazard& h : exactHazards)
                        h.marginYd = std::max(0.f, h.driftYd);
                }
                std::vector<Hazard> const& counted = mustMeet ? exactHazards : in.hazards;
                Ms const countWiden = mustMeet ? Ms(0) : in.params.marginMs;
                for (std::uint32_t i = 0; i < cands.size(); ++i)
                {
                    if (unreachable.count(i) || !recount[side[i]])
                        continue;
                    Geo::Vec3 const& c = cands[i];
                    Ms const arrival = moveStart + Detail::TravelMs(Detail::Dist3(in.bot, c), speed);
                    counts[i] = 0;
                    for (Hazard const& h : counted)
                        if (Detail::HotOver(h, c, arrival, std::max(arrival, horizonEnd), countWiden))
                            ++counts[i];
                    if (!lethalOn)
                        minCount[side[i]] = std::min(minCount[side[i]], counts[i]);
                }
                if (lethalOn)
                {
                    // The fewest hot hazards among the lethal-free candidates, screened fewest first.
                    std::vector<std::uint32_t> order;
                    order.reserve(cands.size());
                    for (std::uint32_t i = 0; i < cands.size(); ++i)
                        if (!unreachable.count(i) && recount[side[i]])
                            order.push_back(i);
                    std::stable_sort(order.begin(), order.end(),
                        [&counts](std::uint32_t a, std::uint32_t b) { return counts[a] < counts[b]; });
                    std::array<bool, kSides> set{};
                    for (std::size_t si = 0; si < kSides; ++si)
                        set[si] = !recount[si];
                    for (std::uint32_t i : order)
                        if (!set[side[i]] && !lethalBad(i))
                        {
                            minCount[side[i]] = counts[i];
                            set[side[i]] = true;
                            if (std::find(set.begin(), set.end(), false) == set.end())
                                break;
                        }
                }
            }
            struct Ranked
            {
                Ms inside;
                std::uint32_t violated;
                float dist;
                std::uint32_t index;
                Ms firstHot = kForever;     // WP-RF, with a front in the view: when the target's first window opens
                std::uint8_t side = 0;      // fix C (bit 2), HEROIC-12 fix A (bits 1, 0): lower sides first
            };
            bool const kinds = Detail::HasPlayerKinds(in);
            // Sunken Temple CLEAR1 (DIAG-SEAL shape 2b): with an unmet Park, `dist` ranks by the way left to the
            // Park's zone, not by the step from the bot, so a Fallback that breaks it anyway walks toward it.
            bool const parkUnmet = kinds && Detail::ParkUnmet(in);
            Geo::Vec3 const parkGoal = parkUnmet
                ? Detail::ShapeCenter(in.park.zone.shape, in.park.zone.poses[in.park.zone.poses.size() / 2])
                : in.bot;
            // Blackrock Spire WP-RF: two rolling fronts whose safe slots do not overlap (Emberseer's rings with their
            // slices turned past their width, Rend's heroic walls with gaps on opposite sides) leave nothing clean
            // over the horizon, though each alone can be dodged: stand in the first slot as the first front passes,
            // then cross behind it to the next. With a front in the view the ranking puts, after the time inside on
            // the way, the target whose first window opens latest first (the first slot outlasts the second), and
            // the bot's next solves move it on once the first front has passed. Without a front nothing changes.
            auto firstHotAt = [&](Geo::Vec3 const& c, Ms arrival)
            {
                Ms first = kForever;
                for (Hazard const& h : in.hazards)
                    Detail::ForEachWindow(h, c, [&](HotWindow const& w)
                    {
                        if (Detail::Meets(w, in.params.marginMs, arrival, std::max(arrival, horizonEnd)))
                            first = std::min(first, std::max(arrival, w.from - in.params.marginMs));
                    });
                return first;
            };
            // Ranked by the time inside the exact hitboxes (drift kept, no yard or time margin): nothing clean
            // exists at the margins, so the least real exposure wins, not the least time in the margin band.
            Input exact = in;
            exact.params.marginMs = Ms(0);
            for (Hazard& h : exact.hazards)
                h.marginYd = std::max(0.f, h.driftYd);
            // F-3: with a wall in the view, the way from the first gap steps in right behind the first wall. The live
            // bot leaves at once (not startDelay later), and the registry sweeps the band since the previous update:
            // the exact walk checks each sample from that much before its planned time, so a way that clips the
            // wall's trailing edge live is not a clean one.
            if (walls)
                exact.params.earlyMs = in.params.startDelay + Detail::kSweepLagMs;
            auto rankedLess = [](Ranked const& a, Ranked const& b)
            {
                if (a.side != b.side)
                    return a.side < b.side;             // fix C, then fix A: inside insideFirst bounds, meeting first
                if (a.inside != b.inside)
                    return a.inside < b.inside;
                if (a.firstHot != b.firstHot)
                    return a.firstHot > b.firstHot;     // WP-RF: kForever for every candidate without a front
                if (a.violated != b.violated)
                    return a.violated < b.violated;
                return a.dist < b.dist;
            };
            std::vector<Ranked> ranked;
            ranked.reserve(Detail::kFallbackScans);
            // M4 WP-Q (G7, the lane-set Fallbacks of the sweep): only the top kFallbackRanked entries of the ranking
            // are ever read (the probes down it, then one with a known path). Once the top is full, a candidate's walk
            // stops as soon as it cannot rank ahead of the top's worst (WalkPath's measureCap), or is skipped when it
            // cannot at all (Detail::FallbackWalkCap). The top, all this solve reads, stays exact.
            std::vector<Ranked> top;    // the kFallbackRanked best so far, in ranking order
            top.reserve(Detail::kFallbackRanked + 1);
            // Fix C and fix A: the lower sides are scanned first, so the scans go to them, and a higher side only takes
            // what they leave (the candidates' own order, as before, with every candidate on one side).
            std::vector<std::uint32_t> scan(cands.size());
            for (std::uint32_t i = 0; i < cands.size(); ++i)
                scan[i] = i;
            if (anyOutside || anyMiss || anyTrip)
                std::stable_sort(scan.begin(), scan.end(),
                    [&side](std::uint32_t a, std::uint32_t b) { return side[a] < side[b]; });
            for (std::uint32_t k = 0; k < scan.size() && ranked.size() < Detail::kFallbackScans; ++k)
            {
                std::uint32_t const i = scan[k];
                if (counts[i] != minCount[side[i]] || unreachable.count(i) || lethalBad(i))
                    continue;
                Geo::Vec3 const& c = cands[i];
                float const dist = Detail::Dist3(in.bot, c);
                float const rankYd = parkUnmet ? Detail::Dist2(c, parkGoal) : dist;
                // F-1b: a target outside the hard bounds ranks like one more broken rule (WP-DS: the bot's own spot
                // too, outside strict bounds). Stockade CLEAR2: outside strict bounds it ranks after every spot
                // inside that breaks only player kinds (kStrictOutsideRules), so a bot outside the hall walks in
                // rather than keep a Spread-clean spot outside it (the tie went to distance: the bot stayed).
                bool const strictOut = BossMechanics::DropSpot::StrictBreaks(in.bounds, c) != 0;
                std::uint32_t const violated = (kinds
                    ? Detail::Violations(in, c, moveStart + Detail::TravelMs(dist, speed)) : 0)
                    + (strictOut ? Detail::kStrictOutsideRules
                        : i != 0 && !BossMechanics::DropSpot::InBounds(in.bounds, c) ? 1u : 0u);
                Ms cap = kForever;
                bool walk = true;
                // WP-RF: the target's first window (kForever without a front: every candidate ties on it).
                Ms const firstHot = fronts ? firstHotAt(c, moveStart + Detail::TravelMs(dist, speed)) : kForever;
                if (top.size() >= Detail::kFallbackRanked)
                {
                    Ranked const& last = top.back();
                    Detail::FallbackCap fc = Detail::FallbackWalkCap(last.inside, last.violated, last.dist,
                        violated, rankYd);
                    if (firstHot > last.firstHot)
                        fc = Detail::FallbackCap{ last.inside, true };     // a tie on time inside ranks it ahead
                    else if (firstHot < last.firstHot)
                        fc = last.inside > Ms(0) ? Detail::FallbackCap{ last.inside - Ms(1), true }
                            : Detail::FallbackCap{ kForever, false };
                    if (side[i] != last.side)   // fix C, fix A: the side decides before anything else
                        fc = side[i] > last.side ? Detail::FallbackCap{ kForever, false }
                            : Detail::FallbackCap{ kForever, true };
                    cap = fc.cap;
                    walk = fc.walk;
                }
                Ms const inside = walk
                    ? Detail::WalkPath(exact, { in.bot, c }, in.now, true, true, cap).timeInsideHot : kForever;
                Ranked const r{ inside, violated, rankYd, i, firstHot, side[i] };
                ranked.push_back(r);
                if (walk && inside <= cap)
                {
                    top.insert(std::upper_bound(top.begin(), top.end(), r, rankedLess), r);
                    if (top.size() > Detail::kFallbackRanked)
                        top.pop_back();
                }
            }
            std::stable_sort(ranked.begin(), ranked.end(), rankedLess);

            // Default: the top of the ranking (as before the probes), also when every probe down it fails.
            Geo::Vec3 target = !ranked.empty() ? point[ranked.front().index] : (cands.empty() ? in.bot : cands[0]);
            std::uint32_t targetIdx = !ranked.empty() ? ranked.front().index : 0;
            std::vector<Geo::Vec3> path;
            bool havePath = false;
            std::uint32_t tries = 0;
            if (lethalOn)
            {
                // X4: down the ranking, the first candidate whose real path (known, else the oracle's, at most
                // kFallbackProbes new ones) keeps out of every lethal hazard. None: NoPath below, on a clear line.
                for (Ranked const& r : ranked)
                {
                    std::uint32_t const i = r.index;
                    std::vector<Geo::Vec3> p;
                    if (auto it = paths.find(i); it != paths.end())
                        p = it->second;
                    else
                    {
                        if (tries >= Detail::kFallbackProbes)
                            break;
                        ++tries;
                        Geo::Vec3 q = point[i];
                        if (!probed[i])
                        {
                            ++work.stats.probes;
                            if (!oracle.Walkable(q))
                            {
                                ++work.stats.offMesh;
                                continue;
                            }
                            if (Detail::Dist3(q, point[i]) > Detail::kMovedYd)
                                ++work.stats.snapped;
                        }
                        ++work.pathChecks;
                        if (fromLane(i))
                            ++work.stats.lanePathChecks;
                        if (!oracle.Find(in.bot, q, p) || p.empty())
                        {
                            ++work.stats.noPath;
                            continue;
                        }
                        Detail::AnchorPath(in.bot, p);
                    }
                    if (Detail::CrossesLethal(lethalIn, p, in.now, horizonEnd))
                    {
                        ++work.stats.lethalSkipped;
                        continue;
                    }
                    path = std::move(p);
                    target = path.back();
                    targetIdx = i;
                    havePath = true;
                    break;
                }
                // No lethal-free path down the ranking: NoPath's exits only (a candidate whose path was refused, or
                // never asked for, is not walked to blind).
                if (!havePath)
                    target = in.bot;
            }
            // The first candidate with a known path or on walkable ground is taken as it always was. When the oracle
            // has no path to it, the next ones down the ranking are asked too (a bot beside a pit has ground
            // elsewhere), within kFallbackProbes and the old worst case of path calls (three passes and one), and only
            // a path that keeps the hard bounds and ends at its candidate (a partial path may end below a rim).
            std::uint32_t const findCap = 3 * in.params.maxPathChecks + 1;
            bool const anyInside = anyOutside && !ranked.empty() && (ranked.front().side & kSideOut) == 0;  // fix C
            bool const anyMeet = anyMiss && !ranked.empty() && (ranked.front().side & kSideMiss) == 0;     // fix A
            std::uint32_t finds = 0;
            auto laterOk = [&](Geo::Vec3 const& q, std::vector<Geo::Vec3> const& p)
            {
                return Detail::Dist3(p.back(), q) <= Detail::kFallbackEndYd
                    && BossMechanics::DropSpot::InBounds(in.bounds, p.back())
                    && BossMechanics::DropSpot::PathInBounds(in.bounds, p);
            };
            for (Ranked const& r : ranked)
            {
                if (lethalOn)
                    break;
                std::uint32_t const i = r.index;
                if (auto it = paths.find(i); it != paths.end())
                {
                    if (finds != 0 && !laterOk(point[i], it->second))
                    {
                        if (tries >= Detail::kFallbackProbes)
                            break;      // only the top kFallbackRanked entries are exact
                        ++tries;
                        continue;
                    }
                    path = it->second;
                    havePath = true;
                    break;
                }
                if (tries >= Detail::kFallbackProbes || (finds != 0 && work.pathChecks >= findCap))
                    break;
                ++tries;
                Geo::Vec3 q = point[i];
                if (!probed[i])
                {
                    ++work.stats.probes;
                    if (!oracle.Walkable(q))
                    {
                        ++work.stats.offMesh;
                        continue;
                    }
                    if (Detail::Dist3(q, point[i]) > Detail::kMovedYd)
                        ++work.stats.snapped;
                }
                bool const later = finds != 0;
                // Fix C (insideFirst): with a candidate inside those bounds in the ranking, the first find keeps them
                // too (its probed point: a snap may move it out; the bot's own spot only when strict). None found
                // inside: the last try below, on the top. Otherwise the first find is taken as it always was.
                // Fix A (mustMeet): likewise, with a candidate that meets it on top, a probe snapped out of it.
                if (later ? !BossMechanics::DropSpot::InBounds(in.bounds, q)
                    : (anyInside && BossMechanics::DropSpot::InsideFirstBreaks(in.bounds, q)
                        && (i != 0 || BossMechanics::DropSpot::StrictBreaks(in.bounds, q)))
                        || (anyMeet && Detail::MustMeetMisses(in, q)))
                    continue;
                if (!later)
                {
                    target = q;
                    targetIdx = i;
                }
                ++finds;
                ++work.pathChecks;
                if (fromLane(i))
                    ++work.stats.lanePathChecks;
                std::vector<Geo::Vec3> p;
                if (!oracle.Find(in.bot, q, p) || p.empty())
                {
                    ++work.stats.noPath;
                    continue;
                }
                Detail::AnchorPath(in.bot, p);
                if (later && !laterOk(q, p))
                    continue;
                // Stockade CLEAR2: the first find's path may not end outside strict bounds the bot stands in either
                // (a snapped probe or a partial path past the hall's edge); the next ones down are asked instead.
                if (!later && BossMechanics::DropSpot::LeavesStrict(in.bounds, in.bot, p.back()))
                {
                    ++work.stats.noPath;
                    continue;
                }
                path = std::move(p);
                havePath = true;
                break;
            }
            // Maraudon CLEAR6 (DIAG-NOPATH): the probes above may all go to off-mesh points (a circle at a rim: the
            // points just past the rim rank first) while validation already holds real paths further down. Take
            // the best-ranked one that keeps the bounds and ends at its candidate before the blind last try.
            if (!havePath && !lethalOn && finds == 0)
            {
                for (Ranked const& r : ranked)
                {
                    auto it = paths.find(r.index);
                    if (it == paths.end() || it->second.empty() || !laterOk(point[r.index], it->second))
                        continue;
                    path = it->second;
                    target = point[r.index];
                    targetIdx = r.index;
                    havePath = true;
                    break;
                }
            }
            if (!havePath && !lethalOn && finds == 0)
            {
                ++work.pathChecks;
                if (fromLane(targetIdx))
                    ++work.stats.lanePathChecks;
                havePath = oracle.Find(in.bot, target, path) && !path.empty();
                // Stockade CLEAR2: the last try's path end is checked too. A path that ends outside strict bounds the
                // bot stands in (every probe off the mesh, then a path whose end moved past the hall's edge) is
                // refused: NoPath's exits below keep the bounds, else the bot stays inside.
                if (havePath)
                {
                    Detail::AnchorPath(in.bot, path);
                    if (BossMechanics::DropSpot::LeavesStrict(in.bounds, in.bot, path.back()))
                    {
                        path.clear();
                        havePath = false;
                    }
                }
                if (!havePath)
                    ++work.stats.noPath;
            }
            if (havePath)
            {
                Detail::AnchorPath(in.bot, path);
                work.outcome = Outcome::Fallback;
            }
            else
            {
                // NoPath: straight to the nearest exit point (else the chosen candidate), only along ground and inside
                // the hard bounds. Walked blind, the way led over ledges (Ragefire Chasm: two bots beside a notch in
                // the plateau went over its rim into the lava). None: the bot stays where it is.
                std::vector<Geo::Vec3> exits;
                bool const sides = Detail::SideExits(in);
                for (Hazard const& h : in.hazards)
                    for (Geo::Pose const& pose : h.poses)
                        if (SignedDistance(h.shape, pose, in.bot) <= h.marginYd)
                            Detail::Exits(h, pose, in.bot, exits, sides);
                // X4: with a lethal hazard about, only a line that keeps out of it; the chosen candidate's too, and
                // when none does the bot stays where it is (a wall is never walked into, whatever else is hot).
                auto lethalFree = [&](Geo::Vec3 const& to)
                {
                    return !lethalOn || !Detail::CrossesLethal(lethalIn, { in.bot, to }, in.now, horizonEnd);
                };
                std::erase_if(exits, [&](Geo::Vec3 const& e)
                {
                    bool const crosses = !lethalFree(e);
                    work.stats.lethalSkipped += crosses ? 1 : 0;
                    return crosses;
                });
                std::stable_sort(exits.begin(), exits.end(), [&in](Geo::Vec3 const& a, Geo::Vec3 const& b)
                {
                    float const da = Detail::Dist2(in.bot, a);
                    float const db = Detail::Dist2(in.bot, b);
                    if (da != db)
                        return da < db;
                    return a.x != b.x ? a.x < b.x : a.y < b.y;
                });
                // The nearest ones, and last the chosen candidate.
                if (exits.size() > Detail::kExitLines - 1)
                    exits.resize(Detail::kExitLines - 1);
                if (!lethalOn)
                    exits.push_back(target);
                Geo::Vec3 to = in.bot;
                for (Geo::Vec3 q : exits)
                {
                    Geo::Vec3 const asked = q;
                    ++work.stats.exitLines;
                    // BFD CLEAR2 (2026-12-13) bug 3: outside strict bounds already, an exit outside them is taken.
                    if (oracle.Straight(in.bot, q) && BossMechanics::DropSpot::ExitInBounds(in.bounds, in.bot, q)
                        && BossMechanics::DropSpot::PathInBounds(in.bounds, { in.bot, q })
                        && (Detail::Dist3(asked, q) <= Detail::kMovedYd || lethalFree(q)))
                    {
                        to = q;
                        break;
                    }
                    ++work.stats.exitRefused;
                }
                path = { in.bot, to };
                work.outcome = Outcome::NoPath;
            }
            work.path = path;
            work.target = path.back();
            work.arriveAt = moveStart + Detail::TravelMs(Detail::PathLength(path), speed);
            if (fronts && havePath)
                work.clearUntil = firstHotAt(work.target, work.arriveAt);
            work.score = 0.f;
            // M4 §3.7: the exposure of the path taken, at the exact hitboxes (a clear or a hot fallback). R-3 m-2: at
            // the planned times only, as everywhere else (FallbackHolds compares it with a walk without the early
            // window): F-3's early window ranks a wall Fallback's way, it does not make a clear one read hot.
            exact.params.earlyMs = Ms(0);
            work.exposure = Detail::WalkPath(exact, path, in.now, true, true).timeInsideHot;
            if (kinds)
                work.violated = Detail::Violations(in, work.target, work.arriveAt);
        }

        // 5. The facing a chooseFacing carried shape needs at the target (M3, look away).
        if (facingOwed)
        {
            float f = 0.f;
            bool ok = CarriedOk(in, work.target, &f);
            if (!ok)
            {
                // Fallback: the free facing of the first such shape alone, else its preferred one.
                for (Carried const& c : in.carried)
                    if (Detail::CarriedLive(in, c) && Detail::ChoosesFacing(c))
                    {
                        if (!FreeFacing(in, c, work.target, f))
                            f = Geo::WrapPi(c.preferredFacing);
                        break;
                    }
            }
            work.hasFacing = true;
            work.facing = f;
        }

        // 6. What the plan answers and how long to hold.
        work.answers = Detail::Answers(in, work.path);
        work.holdUntil = Detail::HoldUntil(in, work.answers, work.arriveAt, work.target);
        return work;
    }

    // A NoPath that stays: no ground leads out, the target is the bot's own spot. Held, not walked to.
    inline bool IsNoWayOut(Plan const& plan, Geo::Vec3 const& bot)
    {
        return plan.outcome == Outcome::NoPath && Detail::Dist3(plan.target, bot) <= Detail::kMovedYd;
    }

    namespace Detail
    {
        // FallbackHolds and FallbackKeeps: the rest of `plan`'s way (`rest`) spends at most `maxExposure` inside the
        // exact hitboxes while hot, never enters a lethal hazard, and its end stays outside every exact hitbox from
        // the arrival on to `horizonEnd` (a front-staged plan: up to its clearUntil).
        inline bool FallbackRestOk(Input const& in, Plan const& plan, std::vector<Geo::Vec3> const& rest,
            Ms horizonEnd, Ms maxExposure)
        {
            // X4: the rest of the way enters a lethal hazard (it armed, or moved, since the plan): solve again.
            if (AnyLethal(in))
            {
                Input lethal = LethalOnly(in);
                lethal.params.startDelay = Ms(0);
                if (CrossesLethal(lethal, rest, in.now, horizonEnd))
                    return false;
            }
            Input exact;
            exact.bot = in.bot;
            exact.speed = in.speed;
            exact.now = in.now;
            exact.params = in.params;
            exact.params.marginMs = Ms(0);
            exact.params.startDelay = Ms(0);
            exact.hazards = in.hazards;
            for (Hazard& h : exact.hazards)
                h.marginYd = std::max(0.f, h.driftYd);
            PathCheck const pc = WalkPath(exact, rest, in.now, true, true);
            if (pc.timeInsideHot > maxExposure)
                return false;
            // WP-RF: a front-staged Fallback (Plan::clearUntil) holds while its end stays clear until its first window.
            Ms const until = plan.clearUntil < kForever ? std::min(horizonEnd, plan.clearUntil - Ms(1)) : horizonEnd;
            if (until < pc.arriveAt)
                return false;
            return PointSafe(exact, plan.target, pc.arriveAt, std::max(pc.arriveAt, until));
        }

        // FallbackKeeps: a fresh fallback this close to the one under way is the same place (no flip to stop).
        float constexpr kFallbackFlipYd = 3.f;
    }

    // M4 §3.7 (the barrage's Fallback share): may a Fallback or NoPath escape walk on although the rest of its way
    // fails the margins? Such a path never passed them (that is what made it a Fallback), so the escape re-check
    // measured it against a bar it could not clear and solved again on every view rebuild, nearly always to another
    // Fallback (STAGE-M4-P-REPORT §3). It holds when the rest of the way from where the bot stands now (`rest`, the
    // motion under way: no start delay) spends no more time inside the exact hitboxes while they are hot (drift
    // kept, no yard or time margin: Plan::exposure's measure) than the plan did, and its end lies outside every
    // exact hitbox while hot from the arrival on to `horizonEnd`. `clearOnly`: only a clear plan (exposure 0)
    // holds; a hot one is solved again (a re-solve may still find it a clean way). A plan that breaks a hard region
    // (violated > 0: a Stack, a Cluster, the Bait's others range) never holds (STAGE-M4-R-REPORT m-4): it is solved
    // again on every view change, so a Move that became possible (an ally moved away) is found, and the solve asks
    // for its region route again.
    inline bool FallbackHolds(Input const& in, Plan const& plan, std::vector<Geo::Vec3> const& rest, Ms horizonEnd,
        bool clearOnly)
    {
        if (plan.outcome != Outcome::Fallback && plan.outcome != Outcome::NoPath)
            return false;
        if (plan.violated > 0)
            return false;
        if (rest.empty() || (clearOnly && plan.exposure > Ms(0)))
            return false;
        // One densification step of travel: the rest is sampled from another phase than the plan was.
        return Detail::FallbackRestOk(in, plan, rest, horizonEnd,
            plan.exposure + Detail::TravelMs(Detail::kStepYd, Detail::Speed(in)));
    }

    // Wailing Caverns CLEAR6 (DIAG-SKUM bug 3, Skum's Live Floor): with no clean escape, each re-solve of a hot
    // fallback picked another fallback, often more than 10 yd from the last (75 flips within 2 s in 11 pulls, all but
    // one in a floor), and the bot walked back and forth: CLEAR6's healer went 34.8, 13.2, 13.7, 33.6, 13.4 yd in 3 s
    // and discharged twice. Hysteresis: a fresh Fallback or NoPath (`fresh`) more than kFallbackFlipYd from the
    // fallback under way (`current`) replaces it only when it is better. The one under way is kept while it breaks no
    // hard region, the rest of its way spends no more time in the exact hitboxes than the fresh plan does (one
    // densification step of slack, FallbackHolds' measure) and its end stays clear. A clean answer (Safe, Move,
    // GraceMove) always wins.
    inline bool FallbackKeeps(Input const& in, Plan const& current, std::vector<Geo::Vec3> const& rest,
        Plan const& fresh, Ms horizonEnd)
    {
        if (fresh.outcome != Outcome::Fallback && fresh.outcome != Outcome::NoPath)
            return false;
        if (current.outcome != Outcome::Fallback && current.outcome != Outcome::NoPath)
            return false;
        if (current.violated > 0 || rest.empty())
            return false;
        if (Detail::Dist2(current.target, fresh.target) <= Detail::kFallbackFlipYd)
            return false;
        return Detail::FallbackRestOk(in, current, rest, horizonEnd,
            fresh.exposure + Detail::TravelMs(Detail::kStepYd, Detail::Speed(in)));
    }
}

#endif
