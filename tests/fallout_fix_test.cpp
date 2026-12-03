// Standalone tests for the Gnomeregan heroic Viscous Fallout fixes (gnomeregan-build STAGE-HEROIC-2 DIAG, fixes A, B,
// E): the tank's drag-out wide pass and clip (src/MechanicSolver.h Solve 3c), the drag-out hold cap per episode
// (Solver::DragOutCapped) and routes that cross a standing ground zone at a cost (src/MechanicRoute.h Route,
// RouteParams::crossLastingMs).
// Build: tests/run.sh.

#include "check.h"
#include "MechanicRoute.h"
#include "MechanicSolver.h"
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

int main()
{
    TestDragWide();
    TestDragClip();
    TestUnchanged();
    TestDragEpisode();
    TestRouteCross();
    TestRegionRouteCross();
    TestCrossHelpers();
    return Report("fallout_fix_test");
}
