// Standalone tests for the Gnomeregan heroic Viscous Fallout fixes (gnomeregan-build STAGE-HEROIC-2 DIAG, fixes A, B,
// E): the tank's drag-out wide pass and clip (src/MechanicSolver.h Solve 3c), the drag-out hold cap per episode
// (Solver::DragOutCapped) and routes that cross a standing ground zone at a cost (src/MechanicRoute.h Route,
// RouteParams::crossLastingMs).
// Build: tests/run.sh.

#include "check.h"
#include "brain_model.h"
#include "MechanicRoute.h"
#include "MechanicSolver.h"
#include "MechanicZoneSet.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <unordered_map>
#include <vector>

using namespace BossMechanics;
using Geo::Pose;
using Geo::Vec3;
using Solver::Hazard;
using Solver::Input;
using Solver::Outcome;
using Solver::Plan;
using Solver::Region;
using Solver::RouteParams;
using Solver::RouteStats;
using Ms = std::chrono::milliseconds;

namespace
{
    constexpr float kMargin = 0.75f;
    Ms const kNow{ 100000 };

    struct StraightOracle : Solver::PathOracle
    {
        std::uint32_t calls = 0;

        bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
        {
            ++calls;
            out = { from, to };
            return true;
        }
    };

    struct Lcg
    {
        std::uint64_t state = 0;

        float Next01()
        {
            state = state * 6364136223846793005ull + 1442695040888963407ull;
            return static_cast<float>(state >> 40) / 16777216.f;
        }
    };

    Input MakeInput(Vec3 bot)
    {
        Input in;
        in.bot = bot;
        in.now = kNow;
        in.speed = 7.f;
        return in;
    }

    // A standing pool (a persistent Zone on a point): lasting and crossable.
    Hazard Pool(std::uint32_t id, Shape const& shape, float x, float y)
    {
        Hazard h;
        h.id = id;
        h.shape = shape;
        h.poses = { Pose{ x, y, 0.f, 0.f } };
        h.marginYd = kMargin;
        h.timing = Solver::MakeInterval(kNow - Ms(1000), kNow + Ms(60000));
        h.crossable = true;
        return h;
    }

    float Dist(Vec3 const& a, Vec3 const& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    Vec3 PredictedStop(Solver::Park const& pk, Vec3 const& t)
    {
        float const d = Dist(t, pk.boss);
        float const k = pk.stopYd / d;
        return { t.x + (pk.boss.x - t.x) * k, t.y + (pk.boss.y - t.y) * k, 0.f };
    }

    void DragOut(Input& in, Hazard const& under)
    {
        Solver::Park& pk = in.park;
        pk.present = true;
        pk.inside = false;
        pk.boss = { 0.f, 0.f, 0.f };
        pk.stopYd = 2.5f;
        pk.triggerYd = 5.f;
        pk.depthYd = 1.f;
        pk.avoid = { under };
        in.params.dragClipMaxMs = Ms(2000);     // the live Park.ClipMaxMs (the header default is 0)
    }

    // The stop clears every pool by depthYd.
    bool StopClear(Input const& in, Vec3 const& stop)
    {
        for (Hazard const& h : in.hazards)
            if (Solver::SignedDistance(h.shape, h.poses[0], stop) < in.park.depthYd - 1e-3f)
                return false;
        return true;
    }

    bool TargetClean(Input const& in, Vec3 const& p)
    {
        for (Hazard const& h : in.hazards)
            if (Solver::SignedDistance(h.shape, h.poses[0], p) <= h.marginYd)
                return false;
        return true;
    }

    // ------------------------------------------------------------------------------------------------------------
    // A. The drag-out's wide pass and clip
    // ------------------------------------------------------------------------------------------------------------

    // The boss in a 7 yd Slough under him, 60 pools of 2-4 yd round it out to 25 yd (seed 6: about the heroic
    // Fallout's density at F+78), the tank 9 yd east of him, standing in one.
    Input DenseField()
    {
        Lcg g{ 6 * 7919 };
        Input in = MakeInput({ 9.f, 0.f, 0.f });
        Hazard const slough = Pool(1, Shape::Circle(7.f), 0.f, 0.f);
        in.hazards.push_back(slough);
        for (std::uint32_t i = 0; i < 60; ++i)
        {
            float const r = 2.f + 2.f * g.Next01();
            float const ang = 6.2832f * g.Next01();
            float const d = 9.f + 16.f * g.Next01();
            in.hazards.push_back(Pool(10 + i, Shape::Circle(r), d * std::cos(ang), d * std::sin(ang)));
        }
        DragOut(in, slough);
        return in;
    }

    void TestDragWide()
    {
        StraightOracle oracle;
        Input in = DenseField();
        Input old = in;
        old.params.dragWide = false;
        Plan const before = Solver::Solve(old, oracle);
        // As it was: no clean drag-out among the rings round the Slough and the tank (a Fallback through pools).
        CHECK(before.outcome == Outcome::Fallback);
        CHECK(before.exposure > Ms(0));

        Plan const after = Solver::Solve(in, oracle);
        CHECK(after.outcome == Outcome::Move);
        CHECK(after.stats.pass == 5);
        CHECK(after.stats.dragWideCandidates > 0);
        CHECK(after.crossMs == Ms(0));
        CHECK(TargetClean(in, after.target));
        CHECK(Dist(after.target, in.park.boss) > in.park.triggerYd);
        // The boss's stop clears every lasting pool, not just the Slough he stands in.
        CHECK(StopClear(in, PredictedStop(in.park, after.target)));
        CHECK(Solver::CheckPath(in, after.path, kNow, false).ok);

        // Its candidates: every stop clear by depthYd, every one inside the bounds.
        for (Vec3 const& p : Solver::Detail::DragWideCandidates(in, {}))
            CHECK(StopClear(in, PredictedStop(in.park, p)));
        Input bounded = in;
        Solver::Bounds keep;
        Solver::BoundsArea area;
        area.center = { 0.f, 0.f, 0.f };
        area.radius = 14.f;
        keep.areas.push_back(area);
        bounded.bounds.push_back(keep);
        CHECK(!Solver::Detail::DragWideCandidates(bounded, {}).empty());
        for (Vec3 const& p : Solver::Detail::DragWideCandidates(bounded, {}))
            CHECK(Dist(PredictedStop(in.park, p), in.park.boss) <= 14.f + 1e-3f);
    }

    // The boss in a 7 yd Slough, the tank on the clean floor east of him, the two walled in by a ring of pool from
    // 10 to 15 yd: no clean drag-out spot within the ring (a tank spot clear of it puts the boss in the Slough), and
    // every spot outside it is reached through it (5 yd of pool, about 0.7 s).
    Input Walled(Shape const& ring)
    {
        Input in = MakeInput({ 8.5f, 0.f, 0.f });
        Hazard const slough = Pool(1, Shape::Circle(7.f), 0.f, 0.f);
        in.hazards.push_back(slough);
        in.hazards.push_back(Pool(2, ring, 0.f, 0.f));
        DragOut(in, slough);
        return in;
    }

    void TestDragClip()
    {
        StraightOracle oracle;
        Shape const ring = Shape::Donut(10.f, 15.f);
        Input in = Walled(ring);
        Input old = in;
        old.params.dragWide = false;
        Plan const before = Solver::Solve(old, oracle);
        // As it was (DIAG-2 cause 1): `solve -> fallback ..., 0.0 yd`, the boss left in the Slough.
        CHECK(before.outcome == Outcome::Fallback);
        CHECK(Dist(before.target, in.bot) < 0.1f);

        Plan const after = Solver::Solve(in, oracle);
        CHECK(after.outcome == Outcome::Fallback);
        CHECK(after.stats.pass == 6);
        CHECK(after.crossMs > Ms(0));
        CHECK(after.crossMs <= in.params.dragClipMaxMs);
        CHECK(after.exposure == after.crossMs);
        CHECK(TargetClean(in, after.target));
        CHECK(Dist(after.target, in.park.boss) > 15.f);
        CHECK(StopClear(in, PredictedStop(in.park, after.target)));
        // The way crosses the ring and nothing else.
        CHECK(!Solver::CheckPath(in, after.path, kNow, false).ok);
        CHECK(Solver::CheckPath(Solver::WithoutCrossable(in, kNow + in.params.startDelay), after.path, kNow, false).ok);
        CHECK(after.crossMs == Solver::CrossTime(in, after.path, kNow, kNow + in.params.startDelay));

        // Never through a lethal wall, a zone that is not a standing pool, or for longer than ClipMaxMs.
        Input lethal = in;
        lethal.hazards[1].lethal = true;
        CHECK(Solver::Solve(lethal, oracle).stats.pass != 6);
        Input instant = in;
        instant.hazards[1].crossable = false;
        CHECK(Solver::Solve(instant, oracle).stats.pass != 6);
        Input brief = in;
        brief.params.dragClipMaxMs = Ms(300);
        CHECK(Solver::Solve(brief, oracle).stats.pass != 6);
        Input off = in;
        off.params.dragClipMaxMs = Ms(0);
        Plan const offPlan = Solver::Solve(off, oracle);
        CHECK(offPlan.outcome == before.outcome && Dist(offPlan.target, before.target) < 1e-3f);
        // A thick ring (25 yd of pool, over 3 s): refused.
        Input thick = Walled(Shape::Donut(10.f, 35.f));
        CHECK(Solver::Solve(thick, oracle).stats.pass != 6);

        // bot-pool-crossing B: the health gate. The ring ticks 300 a second; one stay of under a second is one tick.
        Input priced = in;
        priced.hazards[1].crossTickDamage = 300;
        priced.hazards[1].crossTickMs = Ms(1000);
        priced.params.dragClipHealthGate = true;
        priced.params.dragClipSpareHealth = 300;
        Plan const affords = Solver::Solve(priced, oracle);
        // Clips whose walk through the ring runs long enough to price a second tick (re-review n1's padding) are
        // refused; the straight one through is taken.
        CHECK(affords.stats.pass == 6);
        CHECK(Solver::CrossDamage(priced, affords.path, kNow, kNow + priced.params.startDelay, true) == 300);
        priced.params.dragClipSpareHealth = 299;
        Plan const refused = Solver::Solve(priced, oracle);
        CHECK(refused.stats.pass != 6 && refused.stats.dragClipHealthRefused > 0);
        // The gate off (the header default): as before.
        priced.params.dragClipHealthGate = false;
        CHECK(Solver::Solve(priced, oracle).stats.pass == 6);
    }

    // Unaffected: a drag-out the old passes answered, a solve with no drag-out and a Park zone (inside) solve the
    // same with or without the fix.
    void TestUnchanged()
    {
        StraightOracle oracle;
        auto same = [&](Input const& in)
        {
            Input old = in;
            old.params.dragWide = false;
            Plan const a = Solver::Solve(old, oracle);
            Plan const b = Solver::Solve(in, oracle);
            return a.outcome == b.outcome && a.stats.pass == b.stats.pass && Dist(a.target, b.target) < 1e-4f
                && a.path.size() == b.path.size() && b.stats.dragWideCandidates == 0 && b.stats.dragClipTries == 0;
        };
        // solver_m3_test's drag-out: one 6 yd fire under the boss.
        Input drag = MakeInput({ 1.5f, 0.f, 0.f });
        Hazard const fire = Pool(82, Shape::Circle(6.f), 0.f, 0.f);
        drag.hazards.push_back(fire);
        DragOut(drag, fire);
        CHECK(same(drag));
        CHECK(Solver::Solve(drag, oracle).stats.pass == 1);
        // No park: a plain escape from a pool, and one walled in (a Fallback either way).
        Input plain = MakeInput({ 0.5f, 0.f, 0.f });
        plain.hazards.push_back(Pool(3, Shape::Circle(4.f), 0.f, 0.f));
        CHECK(same(plain));
        Input walled = Walled(Shape::Donut(10.f, 15.f));
        walled.park = Solver::Park();
        walled.bot = { 3.f, 0.f, 0.f };
        CHECK(same(walled));
        // A Park zone (the script's spot, inside = true).
        Input park = MakeInput({ 1.5f, 0.f, 0.f });
        park.park.present = true;
        park.park.boss = { 0.f, 0.f, 0.f };
        park.park.stopYd = 2.5f;
        park.park.triggerYd = 5.f;
        park.park.zone.id = 80;
        park.park.zone.shape = Shape::Circle(5.f);
        park.park.zone.poses = { Pose{ 8.f, 0.f, 0.f, 0.f } };
        park.park.zone.marginYd = 0.5f;
        park.park.zone.from = kNow;
        park.park.zone.to = kNow + Ms(8000);
        CHECK(same(park));
    }

    // ------------------------------------------------------------------------------------------------------------
    // B. The drag-out hold cap per episode
    // ------------------------------------------------------------------------------------------------------------

    void TestDragEpisode()
    {
        Ms const cap{ 8000 };
        Ms const rearm{ 4000 };
        std::unordered_map<std::uint32_t, Ms> since;
        std::vector<std::uint32_t> const slough{ 55 };
        auto at = [](std::int64_t ms) { return kNow + Ms(ms); };
        // One episode: capped past 8 s in the pool.
        CHECK(!Solver::DragOutCapped(since, slough, at(0), cap, rearm));
        CHECK(!Solver::DragOutCapped(since, slough, at(8000), cap, rearm));
        CHECK(Solver::DragOutCapped(since, slough, at(8001), cap, rearm));
        CHECK(Solver::DragOutCapped(since, slough, at(11000), cap, rearm));
        // He left the pool: the next time he stands in it is a new episode with its own 8 s (it used to stay capped
        // for the pool's whole life, the fight-long Slough's 8 s per fight).
        CHECK(!Solver::DragOutCapped(since, {}, at(11500), cap, rearm));
        CHECK(since.empty());
        CHECK(!Solver::DragOutCapped(since, slough, at(30000), cap, rearm));
        CHECK(!Solver::DragOutCapped(since, slough, at(38000), cap, rearm));
        CHECK(Solver::DragOutCapped(since, slough, at(38001), cap, rearm));
        // A drag that kept failing (he never left): it rests `rearm`, then a new episode.
        CHECK(Solver::DragOutCapped(since, slough, at(42000), cap, rearm));
        CHECK(!Solver::DragOutCapped(since, slough, at(42001), cap, rearm));
        CHECK(!Solver::DragOutCapped(since, slough, at(50001), cap, rearm));
        CHECK(Solver::DragOutCapped(since, slough, at(50002), cap, rearm));

        // Two pools: the episode runs from the oldest; leaving one keeps the other's clock.
        std::unordered_map<std::uint32_t, Ms> two;
        CHECK(!Solver::DragOutCapped(two, { 1 }, at(0), cap, rearm));
        CHECK(!Solver::DragOutCapped(two, { 1, 2 }, at(5000), cap, rearm));
        CHECK(Solver::DragOutCapped(two, { 2, 1 }, at(8500), cap, rearm));
        CHECK(!Solver::DragOutCapped(two, { 2 }, at(9000), cap, rearm));     // 2's own clock: 4 s
        CHECK(Solver::DragOutCapped(two, { 2 }, at(13001), cap, rearm));
        CHECK(two.size() == 1);

        // Cap 0 (the config's floor): capped from the first millisecond, as before.
        std::unordered_map<std::uint32_t, Ms> zero;
        CHECK(!Solver::DragOutCapped(zero, slough, at(0), Ms(0), Ms(0)));
        CHECK(Solver::DragOutCapped(zero, slough, at(1), Ms(0), Ms(0)));
        CHECK(Solver::DragOutCapped(zero, slough, at(60000), Ms(0), Ms(0)));
    }

    // ------------------------------------------------------------------------------------------------------------
    // E. Routes across a standing pool
    // ------------------------------------------------------------------------------------------------------------

    RouteParams CrossOn()
    {
        RouteParams rp;
        rp.crossLastingMs = 2000;
        return rp;
    }

    void TestRouteCross()
    {
        StraightOracle oracle;
        Vec3 const goal{ 0.f, 0.f, 0.f };
        // The goal walled in by a 3 yd ring of pool (4 to 7 yd): no clean route (`route none`, the rogue's ring point).
        Input in = MakeInput({ -15.f, 0.f, 0.f });
        in.hazards.push_back(Pool(7, Shape::Donut(4.f, 7.f), 0.f, 0.f));
        RouteStats rs;
        Plan const clean = Solver::Route(in, goal, oracle, RouteParams(), &rs);
        CHECK(!rs.found && clean.outcome == Outcome::Safe);
        CHECK(!rs.crossTried);

        Plan const cross = Solver::Route(in, goal, oracle, CrossOn(), &rs);
        CHECK(rs.found && cross.outcome == Outcome::Move);
        CHECK(rs.crossTried);
        CHECK(!cross.waypoints.empty());
        CHECK(cross.crossMs > Ms(0) && cross.crossMs <= Ms(1000));
        CHECK(rs.crossMs == static_cast<std::uint32_t>(cross.crossMs.count()));
        CHECK(Dist(cross.target, goal) < 0.5f);
        // Straight through (3 yd of pool, under half a second): not round it (there is no round).
        CHECK(cross.crossMs <= Ms(700));
        // The rest of the walk passes the brain's re-check without the crossable zones, not with them.
        CHECK(Solver::CheckPath(Solver::WithoutCrossable(in, kNow), cross.path, kNow, false).ok);
        CHECK(!Solver::CheckPath(in, cross.path, kNow, false).ok);

        // A clean way exists (a gap in the walls): taken, no crossing search.
        Input gap = MakeInput({ -15.f, 0.f, 0.f });
        gap.hazards.push_back(Pool(8, Shape::Line(20.f, 3.f), -6.f, -2.f));
        gap.hazards.back().poses[0].o = Geo::kPi * 0.5f;    // a 20 yd wall north from (-6, -2)
        RouteStats gs;
        Plan const round = Solver::Route(gap, goal, oracle, CrossOn(), &gs);
        CHECK(gs.found && round.outcome == Outcome::Move);
        CHECK(round.crossMs == Ms(0));
        CHECK(!gs.crossTried);
        CHECK(Solver::CheckPath(gap, round.path, kNow, false).ok);

        // Never through a lethal wall, a zone that is not a standing pool, a mine, or for longer than the cap.
        Input lethal = in;
        lethal.hazards[0].lethal = true;
        CHECK(!Solver::Route(lethal, goal, oracle, CrossOn(), &rs).waypoints.size());
        Input instant = in;
        instant.hazards[0].timing = Solver::MakeInstant(kNow + Ms(200), Ms(60000));
        CHECK(Solver::Route(instant, goal, oracle, CrossOn(), &rs).outcome != Outcome::Move);
        Input notPool = in;
        notPool.hazards[0].crossable = false;
        CHECK(Solver::Route(notPool, goal, oracle, CrossOn(), &rs).outcome != Outcome::Move);
        Input thick = MakeInput({ -30.f, 0.f, 0.f });
        thick.hazards.push_back(Pool(9, Shape::Donut(4.f, 24.f), 0.f, 0.f));   // 20 yd: about 2.9 s inside
        Plan const refused = Solver::Route(thick, goal, oracle, CrossOn(), &rs);
        CHECK(refused.outcome != Outcome::Move);
        CHECK(rs.crossTried && rs.crossRefusedMs > 2000);
        RouteParams longer = CrossOn();
        longer.crossLastingMs = 4000;
        CHECK(Solver::Route(thick, goal, oracle, longer, &rs).outcome == Outcome::Move);
        // A pool about to go (under 2 s left) is waited out, not crossed.
        Input going = in;
        going.hazards[0].timing.to = kNow + Ms(1500);
        CHECK(!Solver::Detail::AnyCrossable(going, kNow + going.params.startDelay));
    }

    // The healer's Stack (DIAG-2 cause 2): a 3 yd Stack inside the ring of pool. RegionRoute reaches it through the
    // ring when the crossing is on, and its end passes TargetOk.
    void TestRegionRouteCross()
    {
        StraightOracle oracle;
        Input in = MakeInput({ -15.f, 0.f, 0.f });
        in.hazards.push_back(Pool(7, Shape::Donut(4.f, 7.f), 0.f, 0.f));
        Region stack;
        stack.id = 40;
        stack.shape = Shape::Circle(3.f);
        stack.poses = { Pose{ 0.f, 0.f, 0.f, 0.f } };
        stack.marginYd = 0.5f;
        stack.from = kNow + Ms(3000);
        stack.to = kNow + Ms(6000);
        in.regions.push_back(stack);
        RouteStats rs;
        CHECK(Solver::RegionRoute(in, oracle, RouteParams(), &rs).outcome != Outcome::Move);
        Plan const plan = Solver::RegionRoute(in, oracle, CrossOn(), &rs);
        CHECK(plan.outcome == Outcome::Move);
        CHECK(plan.crossMs > Ms(0));
        CHECK(rs.crossTried && rs.crossMs > 0);
        Ms const horizonEnd = kNow + in.params.horizon;
        CHECK(Solver::TargetOk(in, plan.target, plan.arriveAt, std::max(plan.arriveAt, horizonEnd)));
    }

    void TestCrossHelpers()
    {
        Input in = MakeInput({ 0.f, 0.f, 0.f });
        in.hazards.push_back(Pool(1, Shape::Circle(3.f), 10.f, 0.f));
        Hazard mine = Pool(2, Shape::Circle(3.f), 20.f, 0.f);
        mine.crossable = false;
        in.hazards.push_back(mine);
        Hazard lethal = Pool(3, Shape::Circle(3.f), 30.f, 0.f);
        lethal.lethal = true;
        in.hazards.push_back(lethal);
        Hazard synthetic = Pool(4, Shape::Circle(3.f), 40.f, 0.f);
        synthetic.synthetic = true;
        in.hazards.push_back(synthetic);
        Input const without = Solver::WithoutCrossable(in, kNow);
        CHECK(without.hazards.size() == 3);
        CHECK(without.hazards[0].id == 2);
        // 6 yd across pool 1 at 7 yd/s, exact hitboxes: about 857 ms.
        Ms const t = Solver::CrossTime(in, { Vec3{ 0.f, 0.f, 0.f }, Vec3{ 16.f, 0.f, 0.f } }, kNow, kNow);
        CHECK(t >= Ms(780) && t <= Ms(940));
        CHECK(Solver::CrossTime(without, { Vec3{ 0.f, 0.f, 0.f }, Vec3{ 16.f, 0.f, 0.f } }, kNow, kNow) == Ms(0));
    }
}

namespace
{
    // Review R M-2: the wide pass never reuses a failed pocket pass's oracle answers (keyed by candidate index). An
    // oracle that finds a path only to the wide pass's points: the pocket points are all unreachable, and the wide
    // pass's answer is the one it gives with the pocket pass off.
    struct WideOnlyOracle : Solver::PathOracle
    {
        std::vector<Vec3> ok;

        bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
        {
            for (Vec3 const& p : ok)
                if (std::hypot(p.x - to.x, p.y - to.y) < 0.05f)
                {
                    out = { from, to };
                    return true;
                }
            return false;
        }
    };

    void TestWideAfterPocket()
    {
        // The Slough under him, four small pools round it: their free edges are pocket points the tank may take.
        Input in = MakeInput({ 9.f, 0.f, 0.f });
        Hazard const slough = Pool(1, Shape::Circle(7.f), 0.f, 0.f);
        in.hazards.push_back(slough);
        in.hazards.push_back(Pool(2, Shape::Circle(2.f), 14.f, 0.f));
        in.hazards.push_back(Pool(3, Shape::Circle(2.f), 0.f, 14.f));
        in.hazards.push_back(Pool(4, Shape::Circle(2.f), 0.f, -14.f));
        in.hazards.push_back(Pool(5, Shape::Circle(2.f), 12.f, 8.f));
        DragOut(in, slough);
        in.params.maxPathChecks = 200;      // the clean pass leaves budget, so the pocket pass runs (and fails)
        // The indices the pocket pass takes after the candidates (Solve appends both lists there), and the wide
        // points at the indices of the pocket points it validates (pass TargetOk): the only ones given a path, so a
        // stale "unreachable" mark at those indices would leave the wide pass with nothing.
        std::vector<Vec3> const cands = Solver::Candidates(in);
        std::vector<Vec3> const pocket = Solver::Detail::HazardEdgeCandidates(in, Solver::Detail::ReachRadius(in),
            cands);
        std::vector<Vec3> const wide = Solver::Detail::DragWideCandidates(in, cands);
        Ms const horizonEnd = kNow + in.params.horizon;
        WideOnlyOracle oracle;
        for (std::size_t j = 0; j < pocket.size() && j < wide.size(); ++j)
        {
            Ms const arrival = kNow + in.params.startDelay + Solver::Detail::TravelMs(Dist(in.bot, pocket[j]), 7.f);
            if (Solver::TargetOk(in, pocket[j], arrival, horizonEnd))
                oracle.ok.push_back(wide[j]);
        }
        CHECK(!oracle.ok.empty());
        Plan const with = Solver::Solve(in, oracle);
        Input noPocket = in;
        noPocket.params.hazardEdgeArcs = false;
        Plan const without = Solver::Solve(noPocket, oracle);
        CHECK(with.stats.pocketCandidates > 0);
        CHECK(with.outcome == without.outcome && Dist(with.target, without.target) < 1e-3f);
        CHECK(with.stats.pass == 5);
        CHECK(std::any_of(oracle.ok.begin(), oracle.ok.end(), [&with](Vec3 const& p)
        {
            return Dist(p, with.target) < 0.05f;
        }));
    }

    // Review R M-3: the episode clock runs only while the drag is not done.
    void TestDragUnsatisfied()
    {
        Hazard const slough = Pool(55, Shape::Circle(7.f), 0.f, 0.f);
        std::vector<Hazard> const avoid{ slough, slough };
        CHECK(Solver::DragUnsatisfied(avoid, { 2.f, 0.f, 0.f }, 1.f) == std::vector<std::uint32_t>{ 55 });
        CHECK(Solver::DragUnsatisfied(avoid, { 7.5f, 0.f, 0.f }, 1.f) == std::vector<std::uint32_t>{ 55 });
        CHECK(Solver::DragUnsatisfied(avoid, { 8.5f, 0.f, 0.f }, 1.f).empty());   // dragged out, still within 3 yd
        // Dragged out of Slough 55 at 5 s and held there to 20 s, then a new pool lands under him: a fresh 8 s.
        std::unordered_map<std::uint32_t, Ms> since;
        Ms const cap{ 8000 };
        Ms const rearm{ 4000 };
        CHECK(!Solver::DragOutCapped(since, Solver::DragUnsatisfied(avoid, { 2.f, 0.f, 0.f }, 1.f), kNow, cap, rearm));
        CHECK(!Solver::DragOutCapped(since, Solver::DragUnsatisfied(avoid, { 8.5f, 0.f, 0.f }, 1.f), kNow + Ms(5000),
            cap, rearm));
        std::vector<Hazard> const both{ slough, Pool(56, Shape::Circle(4.f), 9.f, 0.f) };
        std::vector<std::uint32_t> const under = Solver::DragUnsatisfied(both, { 8.5f, 0.f, 0.f }, 1.f);
        CHECK(under == std::vector<std::uint32_t>{ 56 });
        CHECK(!Solver::DragOutCapped(since, under, kNow + Ms(20000), cap, rearm));
        CHECK(!Solver::DragOutCapped(since, under, kNow + Ms(28000), cap, rearm));
        CHECK(Solver::DragOutCapped(since, under, kNow + Ms(28001), cap, rearm));
    }

    // Review R m-1: the re-check of a crossing plan under way.
    void TestCrossRestOk()
    {
        Input in = MakeInput({ -10.f, 0.f, 0.f });
        in.hazards.push_back(Pool(7, Shape::Donut(4.f, 7.f), 0.f, 0.f));
        std::vector<Vec3> const rest{ { -10.f, 0.f, 0.f }, { 0.f, 0.f, 0.f } };
        Ms const plan = Solver::CrossTime(in, rest, kNow, kNow);
        CHECK(plan > Ms(300) && plan < Ms(600));
        Solver::PathCheck pc;
        CHECK(Solver::CrossRestOk(in, rest, plan, Ms(2000), false, &pc));
        CHECK(pc.ok && pc.arriveAt > kNow);
        // A crossable pool that warns now and lands on the way: priced, not a block; within the budget it holds.
        Input warned = in;
        Hazard fresh = Pool(8, Shape::Circle(2.f), -2.f, 0.f);    // 4 yd more: about 570 ms
        fresh.timing = Solver::MakeInterval(kNow + Ms(500), kNow + Ms(30000));
        warned.hazards.push_back(fresh);
        CHECK(Solver::CrossRestOk(warned, rest, plan, Ms(2000), false));
        // ...beyond it (a 0 budget beside the plan's own), it does not.
        CHECK(!Solver::CrossRestOk(warned, rest, plan, Ms(0), false));
        // Review R2-m3: time already spent inside comes off the budget.
        CHECK(Solver::CrossRestOk(in, rest, plan, Ms(0), false, nullptr, Ms(0)));
        CHECK(!Solver::CrossRestOk(in, rest, plan, Ms(0), false, nullptr, plan));
        CHECK(Solver::CrossRestOk(in, rest, plan * 2 + Ms(400), Ms(0), false, nullptr, plan));
        // Anything else on the way blocks it.
        Input other = in;
        Hazard landing = Pool(9, Shape::Circle(1.5f), -2.f, 0.f);
        landing.crossable = false;
        other.hazards.push_back(landing);
        CHECK(!Solver::CrossRestOk(other, rest, plan, Ms(2000), false));
    }

    // Review R m-6: a crossing route never hands off to stock follow inside the pool.
    void TestCrossHandoff()
    {
        StraightOracle oracle;
        Input in = MakeInput({ -15.f, 0.f, 0.f });
        in.hazards.push_back(Pool(7, Shape::Donut(4.f, 7.f), 0.f, 0.f));
        RouteParams rp;
        rp.crossLastingMs = 2000;
        Plan plan = Solver::Route(in, { 0.f, 0.f, 0.f }, oracle, rp);
        CHECK(plan.outcome == Outcome::Move && plan.crossMs > Ms(0));
        for (Vec3 const& w : plan.waypoints)
            if (Solver::Detail::InCrossable(in, w))
                CHECK(Solver::RouteHandoff(in, plan, { 0.f, 0.f, 0.f })
                    != static_cast<std::size_t>(&w - plan.waypoints.data()));
        Solver::TrimToHandoff(in, plan, { 0.f, 0.f, 0.f });
        CHECK(!Solver::Detail::InCrossable(in, plan.target));
    }

    // M-1: the solver crosses nothing the view did not mark (Hazard::crossable stays false by default). Since
    // bot-pool-crossing A the view marks every damage-only standing zone (ViewRules::CrossableByDefault,
    // pool_crossing_test); a zone it leaves unmarked (NoCross, a rider, Weakened) stays a wall.
    void TestOptIn()
    {
        Hazard h;
        CHECK(!h.crossable);
        StraightOracle oracle;
        Input in = MakeInput({ -15.f, 0.f, 0.f });
        Hazard ring = Pool(7, Shape::Donut(4.f, 7.f), 0.f, 0.f);
        ring.crossable = false;
        in.hazards.push_back(ring);
        RouteParams rp;
        rp.crossLastingMs = 2000;
        RouteStats rs;
        CHECK(Solver::Route(in, { 0.f, 0.f, 0.f }, oracle, rp, &rs).outcome != Outcome::Move);
        CHECK(!rs.crossTried);
        CHECK(Solver::Params().dragClipMaxMs == Ms(0) && RouteParams().crossLastingMs == 0);
    }

    // The brain model (tests/brain_model.h, crossing as live): a melee bot 12 yd out, the boss walled in by a ring of
    // Crossable pool from 6 to 9 yd. Its chase line crosses the ring, the follow re-route never crosses, so it strands;
    // its strand route (its own walk) crosses the ring and it reaches melee. With crossing off (or the ring not
    // Crossable) it stays stranded, as the rogue did (DIAG-2 3.6).
    BrainModel::Counters RunStranded(std::uint32_t crossMs, bool crossable, float& endYd)
    {
        BrainModel::World w;
        w.cfg.chaseLanding = true;
        w.cfg.routeCrossLastingMs = crossMs;
        BrainModel::Bot b;
        b.pos = { -12.f, 0.f, 0.f };
        w.bots.push_back(b);
        float const meleeYd = 3.8f;
        w.isTank = [](std::size_t) { return false; };
        w.isHealer = [](std::size_t) { return false; };
        w.follow = [&w, meleeYd](std::size_t i, Vec3& to)
        {
            Vec3 const p = w.bots[i].pos;
            float const d = std::hypot(p.x, p.y);
            if (d <= meleeYd + 0.5f)
                return false;
            to = { p.x * 3.5f / d, p.y * 3.5f / d, 0.f };
            return true;
        };
        w.kinds = [meleeYd](std::size_t, Solver::Input& in, Ms, std::vector<BrainModel::Task>&)
        {
            in.role.present = true;
            in.role.anchor = Vec3{};
            in.role.minYd = 0.f;
            in.role.maxYd = meleeYd;
        };
        Hazard ring = Pool(5, Shape::Donut(6.f, 9.f), 0.f, 0.f);
        ring.crossable = crossable;
        ring.timing = Solver::MakeInterval(kNow - Ms(1000), kNow + Ms(120000));
        w.AddHazard(std::move(ring));
        for (Ms now = kNow; now < kNow + Ms(20000); now += w.cfg.step)
            w.Step(now);
        endYd = std::hypot(w.bots[0].pos.x, w.bots[0].pos.y);
        return w.Total();
    }

    void TestBrainModelStrand()
    {
        float on = 0.f;
        float off = 0.f;
        float plain = 0.f;
        BrainModel::Counters const c = RunStranded(2000, true, on);
        BrainModel::Counters const d = RunStranded(0, true, off);
        BrainModel::Counters const e = RunStranded(2000, false, plain);
        std::printf("brain model strand: crossing on %.1f yd (%u crossing routes, %u ms stranded), off %.1f yd "
            "(%u ms), not Crossable %.1f yd (%u ms)\n", on, c.crossRoutes, c.msChaseStranded, off, d.msChaseStranded,
            plain, e.msChaseStranded);
        CHECK(c.crossRoutes > 0);
        CHECK(on <= 4.5f);
        CHECK(off > 9.f && d.crossRoutes == 0);
        CHECK(plain > 9.f && e.crossRoutes == 0);
        CHECK(c.msChaseStranded < d.msChaseStranded);
    }
}

namespace
{
    // ------------------------------------------------------------------------------------------------------------
    // Round 3 (gnomeregan-build STAGE-HEROIC-3 DIAG fixes 1-3)
    // ------------------------------------------------------------------------------------------------------------

    // Fix 1: the job route's crossing cap and its clock.
    void TestCrossCap()
    {
        Ms const after{ 4000 };
        Ms const forget{ 3000 };
        auto at = [](std::int64_t ms) { return kNow + Ms(ms); };
        Ms since{ 0 };
        Ms last{ 0 };
        CHECK(Solver::CrossCapFor(since, last, at(0), 2000, 5000, after, forget) == 2000);
        Solver::NoteJobRoute(since, last, at(0), false, forget);
        CHECK(since == at(0) && last == at(0));
        Solver::NoteJobRoute(since, last, at(1000), false, forget);
        Solver::NoteJobRoute(since, last, at(2000), false, forget);
        Solver::NoteJobRoute(since, last, at(3000), false, forget);
        CHECK(Solver::CrossCapFor(since, last, at(3500), 2000, 5000, after, forget) == 2000);
        Solver::NoteJobRoute(since, last, at(4000), false, forget);
        CHECK(Solver::CrossCapFor(since, last, at(4000), 2000, 5000, after, forget) == 5000);
        // Not failing for `forget`: the clock starts over.
        CHECK(Solver::CrossCapFor(since, last, at(7001), 2000, 5000, after, forget) == 2000);
        Solver::NoteJobRoute(since, last, at(7500), false, forget);
        CHECK(since == at(7500));
        // Found: stopped.
        Solver::NoteJobRoute(since, last, at(8000), true, forget);
        CHECK(since == Ms(0) && last == Ms(0));
        // Crossing off stays off; a lower stranded cap never lowers the base.
        CHECK(Solver::CrossCapFor(at(0), at(9000), at(9000), 0, 5000, after, forget) == 0);
        CHECK(Solver::CrossCapFor(at(0), at(9000), at(9000), 2000, 1000, after, forget) == 2000);
    }

    // Fix 1: a crossable pool still arming (or about to go) is priced, not a wall (`crossing none` in DIAG-3).
    void TestArmingPoolCrossable()
    {
        StraightOracle oracle;
        Vec3 const goal{ 0.f, 0.f, 0.f };
        Input in = MakeInput({ -15.f, 0.f, 0.f });
        Hazard ring = Pool(7, Shape::Donut(4.f, 7.f), 0.f, 0.f);
        ring.timing = Solver::MakeInterval(kNow + Ms(600), kNow + Ms(30000));   // arming: hot when the bot gets there
        in.hazards.push_back(ring);
        RouteParams rp;
        rp.crossLastingMs = 2000;
        RouteStats rs;
        Plan const plan = Solver::Route(in, goal, oracle, rp, &rs);
        CHECK(plan.outcome == Outcome::Move && plan.crossMs > Ms(0) && plan.crossMs <= Ms(1000));
        Input going = in;
        going.hazards[0].timing = Solver::MakeInterval(kNow - Ms(5000), kNow + Ms(1500));   // under 2 s left
        CHECK(Solver::Route(going, goal, oracle, rp, &rs).outcome == Outcome::Move);
        // A thick wall (about 2.6 s inside): refused at 2 s, crossed at the stranded cap.
        Input thick = MakeInput({ -30.f, 0.f, 0.f });
        thick.hazards.push_back(Pool(9, Shape::Donut(4.f, 22.f), 0.f, 0.f));
        CHECK(Solver::Route(thick, goal, oracle, rp, &rs).outcome != Outcome::Move && rs.crossRefusedMs > 2000);
        rp.crossLastingMs = 5000;
        CHECK(Solver::Route(thick, goal, oracle, rp, &rs).outcome == Outcome::Move);
    }

    // The brain model with one bot: `melee` (band 0-3.8 yd) or ranged (band 8-28 yd), the boss at the origin, the
    // follow (chase / stock reach) to 3.5 yd or 24 yd from him.
    struct OneBot
    {
        BrainModel::World w;
        bool melee = true;

        explicit OneBot(Vec3 pos, bool meleeBot) : melee(meleeBot)
        {
            w.cfg.chaseLanding = true;
            BrainModel::Bot b;
            b.pos = pos;
            w.bots.push_back(b);
            w.isTank = [](std::size_t) { return false; };
            w.isHealer = [](std::size_t) { return false; };
            bool const m = meleeBot;
            w.follow = [this, m](std::size_t i, Vec3& to)
            {
                Vec3 const p = w.bots[i].pos;
                float const d = std::hypot(p.x, p.y);
                float const want = m ? 3.5f : 24.f;
                if (d <= (m ? 4.3f : 28.f))
                    return false;
                to = { p.x * want / d, p.y * want / d, 0.f };
                return true;
            };
            w.kinds = [m](std::size_t, Solver::Input& in, Ms, std::vector<BrainModel::Task>&)
            {
                in.role.present = true;
                in.role.anchor = Vec3{};
                in.role.minYd = m ? 0.f : 8.f;
                in.role.maxYd = m ? 3.8f : 28.f;
            };
        }

        float Run(Ms length)
        {
            for (Ms now = kNow; now < kNow + length; now += w.cfg.step)
                w.Step(now);
            return std::hypot(w.bots[0].pos.x, w.bots[0].pos.y);
        }
    };

    // Fix 1 in the brain model: a melee bot walled off by a ring of pool 2.6 s thick. Its strand routes are
    // refused at 2 s; after 4 s of failing the cap rises to 5 s and it crosses.
    void TestBrainModelEscalation()
    {
        OneBot on({ -26.f, 0.f, 0.f }, true);
        on.w.AddHazard(Pool(5, Shape::Donut(6.f, 24.f), 0.f, 0.f));
        float const onYd = on.Run(Ms(25000));
        OneBot flat({ -26.f, 0.f, 0.f }, true);
        flat.w.cfg.routeCrossStrandedMs = 2000;     // no escalation (the round-2 rule)
        flat.w.AddHazard(Pool(5, Shape::Donut(6.f, 24.f), 0.f, 0.f));
        float const flatYd = flat.Run(Ms(25000));
        std::printf("brain model escalation: %.1f yd (%u crossing routes), without %.1f yd\n", onYd,
            on.w.Total().crossRoutes, flatYd);
        CHECK(onYd <= 4.5f && on.w.Total().crossRoutes > 0);
        CHECK(flatYd > 24.f && flat.w.Total().crossRoutes == 0);
    }

    // Fix 2 in the brain model: a ranged bot 60 yd out behind a ring of pool round the boss (36-42 yd). The stock
    // reach walk crosses the ring, so the brain holds it; after 3 s out of cast range it routes back in, through the
    // ring. Off (RangeStrandMs 0) it stays out. Unchanged: in its band, or out of it with nothing in the way.
    void TestBrainModelRangeStrand()
    {
        OneBot on({ -60.f, 0.f, 0.f }, false);
        on.w.AddHazard(Pool(6, Shape::Donut(36.f, 42.f), 0.f, 0.f));
        float const onYd = on.Run(Ms(15000));
        OneBot off({ -60.f, 0.f, 0.f }, false);
        off.w.cfg.rangeStrand = Ms(0);
        off.w.AddHazard(Pool(6, Shape::Donut(36.f, 42.f), 0.f, 0.f));
        float const offYd = off.Run(Ms(15000));
        std::printf("brain model range strand: %.1f yd (%u range routes), off %.1f yd\n", onYd,
            on.w.Total().rangeRoutes, offYd);
        CHECK(onYd <= 28.f && on.w.Total().rangeRoutes > 0);
        CHECK(offYd > 42.f && off.w.Total().rangeRoutes == 0);
        // Review R2-m1: a keep-out on the ring point on its side: the route ends elsewhere on the ring.
        OneBot kept({ -60.f, 0.f, 0.f }, false);
        kept.w.AddHazard(Pool(6, Shape::Donut(36.f, 42.f), 0.f, 0.f));
        auto const inner = kept.w.kinds;
        kept.w.kinds = [inner](std::size_t i, Solver::Input& in, Ms now, std::vector<BrainModel::Task>& t)
        {
            inner(i, in, now, t);
            Solver::Bounds b;
            b.keepOut.push_back({ Vec3{ -27.7f, 0.f, 0.f }, 8.f, false });
            in.bounds = { b };
        };
        kept.Run(Ms(15000));
        // The route's goal (the stock follow then walks on from the handoff, as live, bounds or not).
        Vec3 const kg = kept.w.bots[0].routeGoal;
        CHECK(kept.w.Total().rangeRoutes > 0);
        CHECK(std::hypot(kg.x + 27.7f, kg.y) >= 8.f);
        // In its band (20 yd): never.
        OneBot band({ -20.f, 0.f, 0.f }, false);
        band.w.AddHazard(Pool(6, Shape::Circle(3.f), 10.f, 10.f));
        band.Run(Ms(10000));
        CHECK(band.w.Total().rangeRoutes == 0);
        // Out of range with a clean way in (a pool elsewhere): the stock walk goes, no route of ours.
        OneBot clear({ -50.f, 0.f, 0.f }, false);
        clear.w.AddHazard(Pool(6, Shape::Circle(3.f), 10.f, 30.f));
        float const clearYd = clear.Run(Ms(10000));
        CHECK(clear.w.Total().rangeRoutes == 0 && clearYd <= 28.f);
        // A melee bot's strand is unchanged by it (the escalation test's melee bot never counts a range route).
        OneBot melee({ -12.f, 0.f, 0.f }, true);
        melee.w.AddHazard(Pool(5, Shape::Donut(6.f, 9.f), 0.f, 0.f));
        melee.Run(Ms(10000));
        CHECK(melee.w.Total().rangeRoutes == 0);
    }

    // The angle at the boss's stop between his tank (he faces it) and the group, degrees.
    float FrontAngleDeg(Vec3 const& stop, Vec3 const& tank, Vec3 const& group)
    {
        float const tx = tank.x - stop.x;
        float const ty = tank.y - stop.y;
        float const gx = group.x - stop.x;
        float const gy = group.y - stop.y;
        float const cosA = (tx * gx + ty * gy) / (std::hypot(tx, ty) * std::hypot(gx, gy));
        return Geo::RadToDeg(std::acos(std::clamp(cosA, -1.f, 1.f)));
    }

    // Fix 3: the drag-out prefers the group's side, open floor and room from the walls.
    Input SteerScene(Vec3 group, bool hasGroup)
    {
        Input in = MakeInput({ 8.5f, 0.f, 0.f });   // the tank east of him
        Hazard const slough = Pool(1, Shape::Circle(7.f), 0.f, 0.f);
        in.hazards.push_back(slough);
        DragOut(in, slough);
        in.park.hasGroup = hasGroup;
        in.park.group = group;
        return in;
    }

    void TestDragSteer()
    {
        StraightOracle oracle;
        Vec3 const west{ -5.f, 25.f, 0.f };    // the group north-west of him; the tank east
        Input in = SteerScene(west, true);
        Input plain = in;
        plain.params.dragSteer = false;
        Plan const steered = Solver::Solve(in, oracle);
        Plan const near = Solver::Solve(plain, oracle);
        CHECK(steered.outcome == Outcome::Move && near.outcome == Outcome::Move);
        Vec3 const s1 = PredictedStop(in.park, steered.target);
        Vec3 const s0 = PredictedStop(in.park, near.target);
        std::printf("drag steer: stop (%.1f, %.1f) %.1f yd from the group, unsteered (%.1f, %.1f) %.1f yd\n", s1.x,
            s1.y, Dist(s1, west), s0.x, s0.y, Dist(s0, west));
        CHECK(Dist(s1, west) <= Dist(s0, west) + 1e-3f);
        CHECK(StopClear(in, s1));
        CHECK(FrontAngleDeg(s1, steered.target, west) >= 60.f);
        // Review R2-M1 (b): the group beyond the tank (east): the natural drag east would face him at the group. The
        // steered stop keeps the group out of his front arc.
        Vec3 const east{ 25.f, 2.f, 0.f };
        Input front = SteerScene(east, true);
        Plan const guarded = Solver::Solve(front, oracle);
        Input unguarded = front;
        unguarded.params.dragSteer = false;
        Plan const naive = Solver::Solve(unguarded, oracle);
        float const a1 = FrontAngleDeg(PredictedStop(front.park, guarded.target), guarded.target, east);
        float const a0 = FrontAngleDeg(PredictedStop(front.park, naive.target), naive.target, east);
        std::printf("drag facing: group %.0f deg off his front, unsteered %.0f deg\n", a1, a0);
        CHECK(guarded.outcome == Outcome::Move && a1 >= 60.f && a0 < 60.f);
        // Review R2-M1 (c): the group term is worth at most kDragGroupCapYd yards of walk: a group 100 yd off, no
        // pools, no bounds: every tank spot whose stop keeps the group out of his front scores at most that.
        Input bare = MakeInput({ 8.5f, 0.f, 0.f });
        bare.park.present = true;
        bare.park.inside = false;
        bare.park.boss = {};
        bare.park.stopYd = 2.5f;
        bare.park.triggerYd = 5.f;
        bare.park.depthYd = 1.f;
        bare.park.hasGroup = true;
        bare.park.group = { -100.f, 0.f, 0.f };
        for (float deg = 0.f; deg < 360.f; deg += 15.f)
        {
            Vec3 const t{ 12.f * std::cos(Geo::DegToRad(deg)), 12.f * std::sin(Geo::DegToRad(deg)), 0.f };
            if (FrontAngleDeg(PredictedStop(bare.park, t), t, bare.park.group) >= 60.f)
                CHECK(Solver::Detail::DragScore(bare, t) <= Solver::Detail::kDragGroupWeight
                    * Solver::Detail::kDragGroupCapYd + 1e-3f);
            else
                CHECK(Solver::Detail::DragScore(bare, t) >= Solver::Detail::kDragFrontPenalty);
        }
        // Review R2-M1 (a): one member far off (120 yd: re-entering after a res) does not move the center; under two
        // members near the boss, no group term.
        Vec3 c;
        CHECK(Solver::DragGroupCenter({ { -10.f, 0.f, 0.f }, { -6.f, 4.f, 0.f }, { 120.f, 0.f, 0.f } }, {}, c));
        CHECK(Dist(c, Vec3{ -8.f, 2.f, 0.f }) < 1e-3f);
        CHECK(!Solver::DragGroupCenter({ { -10.f, 0.f, 0.f }, { 120.f, 0.f, 0.f } }, {}, c));
        CHECK(!Solver::DragGroupCenter({}, {}, c));
        // Open floor: a field of old pools south of him; the stop goes north.
        Input field = SteerScene({}, false);
        for (std::uint32_t i = 0; i < 6; ++i)
            field.hazards.push_back(Pool(20 + i, Shape::Circle(3.f), -10.f + 4.f * i, -12.f));
        Plan const open = Solver::Solve(field, oracle);
        CHECK(open.outcome == Outcome::Move);
        CHECK(PredictedStop(field.park, open.target).y > -4.f);
        // Walls: bounds 16 yd round (6, 0); the stop keeps away from their edge.
        Input walled = SteerScene({}, false);
        Solver::Bounds b;
        Solver::BoundsArea area;
        area.center = { 6.f, 0.f, 0.f };
        area.radius = 16.f;
        b.areas.push_back(area);
        walled.bounds.push_back(b);
        Plan const room = Solver::Solve(walled, oracle);
        Input wallsOff = walled;
        wallsOff.params.dragSteer = false;
        Plan const edge = Solver::Solve(wallsOff, oracle);
        float const c1 = Solver::Detail::BoundsClearance(walled.bounds, PredictedStop(walled.park, room.target));
        float const c0 = Solver::Detail::BoundsClearance(walled.bounds, PredictedStop(walled.park, edge.target));
        CHECK(room.outcome == Outcome::Move && c1 >= c0);
        CHECK(Solver::Detail::BoundsClearance({}, Vec3{}) > 1e6f);
        // DragScore is 0 for anything but a drag-out: the same plans with the term on and off.
        auto same = [&oracle](Input const& x)
        {
            Input y = x;
            y.params.dragSteer = false;
            Plan const a = Solver::Solve(x, oracle);
            Plan const c = Solver::Solve(y, oracle);
            return a.outcome == c.outcome && Dist(a.target, c.target) < 1e-4f && a.score == c.score;
        };
        Input escape = MakeInput({ 0.5f, 0.f, 0.f });
        escape.hazards.push_back(Pool(3, Shape::Circle(4.f), 0.f, 0.f));
        CHECK(same(escape));
        Input zone = MakeInput({ 1.5f, 0.f, 0.f });
        zone.park.present = true;
        zone.park.boss = { 0.f, 0.f, 0.f };
        zone.park.stopYd = 2.5f;
        zone.park.triggerYd = 5.f;
        zone.park.zone.id = 80;
        zone.park.zone.shape = Shape::Circle(5.f);
        zone.park.zone.poses = { Pose{ 8.f, 0.f, 0.f, 0.f } };
        zone.park.zone.marginYd = 0.5f;
        zone.park.zone.from = kNow;
        zone.park.zone.to = kNow + Ms(8000);
        zone.park.hasGroup = true;
        zone.park.group = west;
        CHECK(same(zone));
        CHECK(Solver::Detail::DragScore(escape, { 3.f, 3.f, 0.f }) == 0.f);
        CHECK(Solver::Detail::DragScore(zone, { 3.f, 3.f, 0.f }) == 0.f);
    }

    // Zul'Gurub BR-VJ (Jeklik's Liquid Fire): a ZoneSet's circles are crossable only when the view passes
    // `crossable` (ZoneSets::Hazards; since bot-pool-crossing A ViewRules::CrossableByDefault: a damage-only set, or
    // one the script made Crossable). The boss walled in by a ring of 4 yd patches 8 yd out (12 patches, overlapping:
    // 4 to 12 yd): off, a melee bot's route to her has no way in (the run's "route ... none ... blocked"); on, it
    // crosses about 8 yd of fire. Standing in it stays unsafe either way.
    void TestZoneSetCrossable()
    {
        ZoneSets::State set;
        for (std::uint32_t i = 0; i < 12; ++i)
        {
            float const a = 6.2832f * float(i) / 12.f;
            ZoneSets::Circle c;
            c.id = i + 1;
            c.x = 8.f * std::cos(a);
            c.y = 8.f * std::sin(a);
            c.radius = 4.f;
            c.from = kNow - Ms(1000);
            c.until = kNow + Ms(20000);
            set.circles.push_back(c);
        }
        StraightOracle oracle;
        Vec3 const goal{ 0.f, 0.f, 0.f };
        Vec3 const bot{ -20.f, 0.f, 0.f };
        Vec3 const inFire{ 8.f, 0.f, 0.f };

        Input off = MakeInput(bot);
        CHECK(ZoneSets::Hazards(set, 356, bot.x, bot.y, 40.f, 64, kMargin, kNow, off.hazards) == 12);
        for (Hazard const& h : off.hazards)
            CHECK(!h.crossable);
        RouteStats rs;
        CHECK(Solver::Route(off, goal, oracle, CrossOn(), &rs).outcome != Outcome::Move);
        CHECK(!rs.found && !rs.crossTried);
        CHECK(!Solver::PointSafe(off, inFire, kNow, kNow + Ms(5000)));

        Input on = MakeInput(bot);
        CHECK(ZoneSets::Hazards(set, 356, bot.x, bot.y, 40.f, 64, kMargin, kNow, on.hazards, true) == 12);
        for (Hazard const& h : on.hazards)
            CHECK(h.crossable);
        Plan const cross = Solver::Route(on, goal, oracle, CrossOn(), &rs);
        CHECK(rs.found && rs.crossTried && cross.outcome == Outcome::Move);
        CHECK(cross.crossMs > Ms(0) && cross.crossMs <= Ms(2000));
        CHECK(Dist(cross.target, goal) < 0.5f);
        // Avoidance stays: a spot in the fire is still unsafe to stand on, and the walk fails the brain's check with
        // the fire in it (only the crossing search walks through).
        CHECK(!Solver::PointSafe(on, inFire, kNow, kNow + Ms(5000)));
        CHECK(!Solver::CheckPath(on, cross.path, kNow, false).ok);
        // The crossing search stays off without the route's own cap (a follow re-route never crosses).
        CHECK(Solver::Route(on, goal, oracle, RouteParams(), &rs).outcome != Outcome::Move);
    }
}

int main()
{
    TestDragWide();
    TestDragClip();
    TestUnchanged();
    TestDragEpisode();
    TestRouteCross();
    TestRegionRouteCross();
    TestCrossHelpers();
    TestBrainModelStrand();
    TestWideAfterPocket();
    TestDragUnsatisfied();
    TestCrossRestOk();
    TestCrossHandoff();
    TestOptIn();
    TestCrossCap();
    TestArmingPoolCrossable();
    TestBrainModelEscalation();
    TestBrainModelRangeStrand();
    TestDragSteer();
    TestZoneSetCrossable();
    return Report("fallout_fix_test");
}
