// Standalone tests for the Zul'Gurub raid additions of BM-Z2 (HANDOFF §3.2.4, §7 #8 A): the search sweep
// (src/MechanicSearch.h: cover grid, plan, sweep, finds, stalls, the bots' goal, and a model of the whole hunt in
// Arlokk's plaza at 20 and 10), the screen ring (src/MechanicScreen.h: capacity, assignment, coverage) and the Mark's
// lane aims (src/MechanicAimOff.h and the solver's DropScore / DropCandidates / Solve with an AimOff rule).
// Build: tests/run.sh.

#include "check.h"
#include "MechanicAimOff.h"
#include "MechanicDropSpot.h"
#include "MechanicScreen.h"
#include "MechanicSearch.h"
#include "MechanicSolver.h"
#include "ZulGurubDrillTags.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace BossMechanics;
using Geo::Vec3;
using Ms = std::chrono::milliseconds;

namespace
{
    // A small deterministic generator (the model runs are repeatable).
    struct Rng
    {
        std::uint64_t s;
        explicit Rng(std::uint64_t seed) : s(seed * 2862933555777941757ull + 3037000493ull) { }
        float Next()
        {
            s = s * 6364136223846793005ull + 1442695040888963407ull;
            return static_cast<float>((s >> 33) & 0xFFFFFF) / static_cast<float>(0x1000000);
        }
        float Range(float a, float b) { return a + (b - a) * Next(); }
    };

    float D(Vec3 const& a, Vec3 const& b)
    {
        return Geo::Dist2d(a.x, a.y, b.x, b.y);
    }

    // Arlokk's plaza (NAVMESH-REPORT 5, [navmesh estimate]): the body x -11555 to -11505 by y -1657 to -1600, the
    // spur x -11570 to -11555 by y -1636 to -1621 (the home spot 8 yd from its tip), the nook narrowing from 40 to 14
    // yd over x -11505 to -11490. About 3,480 sq yd (the report: 3,426).
    std::vector<Vec3> Plaza()
    {
        float const z = 41.4f;
        return { { -11570.f, -1636.f, z }, { -11555.f, -1636.f, z }, { -11555.f, -1657.f, z },
            { -11505.f, -1657.f, z }, { -11505.f, -1648.5f, z }, { -11490.f, -1635.5f, z },
            { -11490.f, -1621.5f, z }, { -11505.f, -1608.5f, z }, { -11505.f, -1600.f, z },
            { -11555.f, -1600.f, z }, { -11555.f, -1621.f, z }, { -11570.f, -1621.f, z } };
    }

    std::vector<Vec3> Rect(float x0, float y0, float w, float h)
    {
        return { { x0, y0, 0.f }, { x0 + w, y0, 0.f }, { x0 + w, y0 + h, 0.f }, { x0, y0 + h, 0.f } };
    }

    Vec3 RandomInside(std::vector<Vec3> const& room, Rng& rng)
    {
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        for (Vec3 const& v : room)
        {
            minX = std::min(minX, v.x);
            minY = std::min(minY, v.y);
            maxX = std::max(maxX, v.x);
            maxY = std::max(maxY, v.y);
        }
        while (true)
        {
            Vec3 const p{ rng.Range(minX, maxX), rng.Range(minY, maxY), room.front().z };
            if (DropSpot::InsidePolygon(room, p))
                return p;
        }
    }

    float Nearest(std::vector<Vec3> const& points, Vec3 const& p)
    {
        float best = 1e9f;
        for (Vec3 const& q : points)
            best = std::min(best, D(p, q));
        return best;
    }

    // ---- the cover grid ---------------------------------------------------------------------------------------------

    void TestCoverGrid()
    {
        CHECK_NEAR(Searches::CoverSpacing(8.f, 2.f), std::sqrt(2.f) * 6.f * Searches::kCoverShare, 1e-4);
        CHECK(Searches::CoverSpacing(2.f, 2.f) >= 1.f);

        // Every floor spot lies within findYd - sweptYd of a point, so a searcher sweeping its points finds anything:
        // a 50 by 55 room (drill row 3), the plaza, a thin corridor, a triangle with a sharp tip, an L.
        float const spacing = Searches::CoverSpacing();
        std::vector<std::vector<Vec3>> const rooms{ Rect(0.f, 0.f, 50.f, 55.f), Plaza(), Rect(0.f, 0.f, 6.f, 60.f),
            { { 0.f, 0.f, 0.f }, { 40.f, 0.f, 0.f }, { 0.f, 30.f, 0.f } },
            { { 0.f, 0.f, 0.f }, { 45.f, 0.f, 0.f }, { 45.f, 12.f, 0.f }, { 13.f, 12.f, 0.f }, { 13.f, 50.f, 0.f },
                { 0.f, 50.f, 0.f } } };
        Rng rng(7);
        for (std::vector<Vec3> const& room : rooms)
        {
            std::vector<Vec3> const points = Searches::GridPoints(room, spacing);
            CHECK(!points.empty());
            CHECK(points.size() <= Searches::kMaxPoints);
            for (Vec3 const& p : points)
                CHECK(Searches::OutlineDistance(room, p) >= Searches::kGridInsetYd - 0.06f);
            float worst = 0.f;
            for (int i = 0; i < 20000; ++i)
                worst = std::max(worst, Nearest(points, RandomInside(room, rng)));
            CHECK(worst <= Searches::kDefaultFindYd - Searches::kDefaultSweptYd);
            std::printf("  cover grid: %zu points, worst floor spot %.2f yd from a point (bound %.1f)\n",
                points.size(), worst, Searches::kDefaultFindYd - Searches::kDefaultSweptYd);
        }
        std::vector<Vec3> const plaza = Searches::GridPoints(Plaza(), spacing);
        CHECK(plaza.size() >= 40 && plaza.size() <= 90);
        CHECK(Searches::GridPoints({ { 0.f, 0.f, 0.f }, { 1.f, 0.f, 0.f } }, spacing).empty());
        CHECK(Searches::GridPoints(Rect(0.f, 0.f, 50.f, 50.f), 0.5f).empty());
        CHECK(Searches::GridPoints(Rect(0.f, 0.f, 500.f, 500.f), 2.f).size() == Searches::kMaxPoints);
    }

    // ---- spec, roster, plan -----------------------------------------------------------------------------------------

    Searches::State Opened(std::vector<Vec3> const& points, std::vector<std::uint64_t> const& roster)
    {
        Searches::Spec spec;
        spec.Points(points).HideAt({ 0.f, 0.f, 0.f });
        CHECK(Searches::Normalize(spec));
        Searches::State s = Searches::Make(spec);
        s.opened = true;
        Searches::SyncRoster(s, roster);
        return s;
    }

    void TestSpecAndRoster()
    {
        Searches::Spec spec;
        CHECK(!Searches::Normalize(spec));                  // nothing to look at, nothing to find
        spec.Point({ 1.f, 1.f, 0.f });
        CHECK(!Searches::Normalize(spec));
        spec.HideUnit(55).FindYd(0.2f).SweptYd(9.f).Check(Ms(10)).AddSearcher(9).AddSearcher(3).AddSearcher(9);
        CHECK(Searches::Normalize(spec));
        CHECK(spec.findYd == Searches::kMinFindYd);
        CHECK(spec.sweptYd == spec.findYd);
        CHECK(spec.check == Searches::kMinCheck);
        CHECK((spec.searchers == std::vector<std::uint64_t>{ 3, 9 }));
        for (int i = 0; i < 12; ++i)
            spec.HideAt({ 0.f, 0.f, 0.f });
        CHECK(Searches::Normalize(spec));
        CHECK(Searches::HiddenCount(spec) == Searches::kMaxHidden);
        CHECK(spec.hiddenUnits.size() == 1);

        Searches::State s = Searches::Make(spec);
        CHECK(s.found.size() == Searches::kMaxHidden);
        CHECK(!Searches::AllFound(s));
        CHECK(Searches::SyncRoster(s, { 2, 5 }));
        CHECK(s.planDirty);
        s.planDirty = false;
        CHECK(!Searches::SyncRoster(s, { 2, 5 }));
        s.searchers[1].last = 0;
        CHECK(Searches::SyncRoster(s, { 5, 8 }));
        CHECK(s.searchers.size() == 2 && s.searchers[0].guid == 5 && s.searchers[0].last == 0);
        CHECK(s.searchers[1].guid == 8 && s.searchers[1].route.empty());
    }

    void TestPlan()
    {
        // Two searchers at either end of a row of 10 points: each takes its own half, nothing twice, nothing left.
        std::vector<Vec3> points;
        for (int i = 0; i < 10; ++i)
            points.push_back({ static_cast<float>(i) * 8.f, 0.f, 0.f });
        Searches::State s = Opened(points, { 1, 2 });
        std::vector<Vec3> const at{ { -2.f, 0.f, 0.f }, { 74.f, 0.f, 0.f } };
        Searches::Plan(s, at, Ms(0));
        std::set<std::uint16_t> seen;
        std::size_t total = 0;
        for (Searches::Searcher const& r : s.searchers)
            for (std::uint16_t p : r.route)
            {
                seen.insert(p);
                ++total;
            }
        CHECK(seen.size() == 10 && total == 10);
        CHECK(s.searchers[0].route.front() == 0);
        CHECK(s.searchers[1].route.front() == 9);
        CHECK(s.searchers[0].route.size() == 5 && s.searchers[1].route.size() == 5);
        CHECK(!s.planDirty && s.plans == 1);
        CHECK_NEAR(Searches::PlannedSeconds(s, at), (2.f + 32.f) / Searches::kPlanSpeedYdS, 1e-3);

        // Deterministic: the same input plans the same routes.
        Searches::State again = Opened(points, { 1, 2 });
        Searches::Plan(again, at, Ms(0));
        CHECK(again.searchers[0].route == s.searchers[0].route && again.searchers[1].route == s.searchers[1].route);

        // A re-plan keeps a searcher's current point first; swept points are never planned.
        s.swept[0] = 1;
        s.swept[9] = 1;
        std::int32_t const cur = Searches::CurrentOf(s, s.searchers[0]);
        CHECK(cur == 1);
        Searches::Plan(s, { { 30.f, 0.f, 0.f }, { 74.f, 0.f, 0.f } }, Ms(600));
        CHECK(s.searchers[0].route.front() == 1);
        for (Searches::Searcher const& r : s.searchers)
            for (std::uint16_t p : r.route)
                CHECK(p != 0 && p != 9);

        // A stalled searcher keeps nothing: the other takes everything when it would finish first anyway.
        s.searchers[0].stalled = true;
        Searches::Plan(s, { { 30.f, 0.f, 0.f }, { 74.f, 0.f, 0.f } }, Ms(1200));
        CHECK(s.searchers[0].route.empty());
        CHECK(s.searchers[1].route.size() == 8);

        // Nobody: no crash, no route.
        Searches::State none = Opened(points, {});
        Searches::Plan(none, {}, Ms(0));
        CHECK(none.searchers.empty());
    }

    // ---- sweep, finds, stall, goal ----------------------------------------------------------------------------------

    void TestSweepAndFind()
    {
        std::vector<Vec3> const points{ { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, { 20.f, 1.5f, 0.f },
            { 20.f, 3.f, 0.f }, { 10.f, 0.f, 20.f } };
        Searches::State s = Opened(points, { 4 });
        // A walk along y = 0 from x -1 to 21 searches the points within 2 yd of it (not the one 3 yd off, not the one
        // on another floor); `last` is the farthest along.
        CHECK(Searches::Sweep(s, 4, { -1.f, 0.f, 0.f }, { 21.f, 0.f, 0.f }) == 3);
        CHECK(s.swept[0] && s.swept[1] && s.swept[2] && !s.swept[3] && !s.swept[4]);
        CHECK(s.sweptCount == 3);
        CHECK(s.searchers[0].last == 2);
        CHECK(Searches::Sweep(s, 4, { -1.f, 0.f, 0.f }, { 21.f, 0.f, 0.f }) == 0);     // nothing twice
        CHECK(Searches::Sweep(s, 0, { 20.f, 3.f, 0.f }, { 20.f, 3.f, 0.f }) == 1);     // anyone searches (no `last`)
        CHECK(s.searchers[0].last == 2);

        // The finder: whoever's walk passes nearest, within findYd and the height band; ties: the lower guid.
        std::vector<Searches::Walker> const walkers{ { 9, { 0.f, 0.f, 0.f }, { 0.f, 10.f, 0.f } },
            { 5, { 12.f, -20.f, 0.f }, { 12.f, 20.f, 0.f } }, { 3, { 12.f, 20.f, 0.f }, { 12.f, -20.f, 0.f } },
            { 2, { 6.f, 0.f, 30.f }, { 6.f, 0.f, 30.f } } };
        CHECK(Searches::FinderOf({ 6.f, 5.f, 0.f }, walkers, 8.f, 6.f) == 3);       // 6 yd from 5 and 3, 6 from 9
        CHECK(Searches::FinderOf({ 2.f, 5.f, 0.f }, walkers, 8.f, 6.f) == 9);
        CHECK(Searches::FinderOf({ 40.f, 0.f, 0.f }, walkers, 8.f, 6.f) == 0);
        CHECK(Searches::FinderOf({ 6.f, 0.f, 30.f }, walkers, 8.f, 6.f) == 2);      // only the one on that floor
        CHECK(Searches::FinderOf({ -7.9f, 0.f, 0.f }, walkers, 8.f, 6.f) == 9);     // inclusive edge
    }

    void TestStallAndReplan()
    {
        std::vector<Vec3> points;
        for (int i = 0; i < 6; ++i)
            points.push_back({ static_cast<float>(i) * 8.f, 0.f, 0.f });
        Searches::State s = Opened(points, { 1, 2 });
        std::vector<Vec3> const at{ { -10.f, 0.f, 0.f }, { 41.f, 0.f, 0.f } };
        CHECK(Searches::Plan(s, at, Ms(0)));
        CHECK(!Searches::NeedsReplan(s, Ms(100)));
        // Searcher 2 sweeps its whole route: idle while 1 has spare points, a plan is due after kReplanEvery. Where
        // searcher 2 stands decides whether it gets any: from 41 yd 1 still finishes first (the greedy plans the
        // earliest finish), from 20 yd it takes the far ones.
        for (std::uint16_t p : s.searchers[1].route)
            s.swept[p] = 1;
        CHECK(!Searches::NeedsReplan(s, Ms(400)));
        CHECK(Searches::NeedsReplan(s, Ms(600)));
        CHECK(!Searches::Plan(s, at, Ms(600)));         // nothing better: the routes stay (no revision bump)
        CHECK(s.searchers[1].route.empty());
        std::vector<Vec3> const closer{ { -10.f, 0.f, 0.f }, { 20.f, 0.f, 0.f } };
        CHECK(Searches::Plan(s, closer, Ms(1200)));
        CHECK(!s.searchers[1].route.empty());
        CHECK(s.searchers[0].route.front() == 0);       // 1 keeps its current point

        // A searcher that never gets closer stalls after kStallAfter (the clock starts at its current point).
        Searches::Searcher& r = s.searchers[0];
        Searches::TrackStall(s, r, at[0], Ms(1000));
        CHECK(!r.stalled);
        Searches::TrackStall(s, r, { -9.5f, 0.f, 0.f }, Ms(2500));     // 0.5 yd: not progress
        CHECK(!r.stalled);
        Searches::TrackStall(s, r, at[0], Ms(4000));
        CHECK(r.stalled && s.stalls == 1);
        CHECK(Searches::NeedsReplan(s, Ms(4000)));      // stuck with points, another can take them
        Searches::TrackStall(s, r, at[0], Ms(4500));
        CHECK(s.stalls == 1);                           // counted once per stall
        // F-b (R-FW m5): planned away, a searcher who never moves stays stalled (no idle / re-plan loop).
        CHECK(Searches::Plan(s, at, Ms(4000)));
        CHECK(r.route.empty());                         // the 30 s penalty: the other takes every point
        std::uint32_t const plans = s.plans;
        for (int k = 0; k < 40; ++k)
        {
            Ms const now{ 4250 + 250 * k };
            Searches::TrackStall(s, r, { -9.6f, 0.2f, 0.f }, now);     // a human fidgeting in place
            CHECK(r.stalled);
            if (Searches::NeedsReplan(s, now))
                Searches::Plan(s, at, now);
        }
        CHECK(s.stalls == 1);
        CHECK(s.plans == plans);                        // nothing to re-plan while it stands there
        // Moving clears it.
        Searches::TrackStall(s, r, { -5.f, 0.f, 0.f }, Ms(15000));
        CHECK(!r.stalled);
    }

    void TestGoal()
    {
        std::vector<Vec3> const points{ { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, { 20.f, 0.f, 0.f } };
        Searches::State s = Opened(points, { 7 });
        s.searchers[0].route = { 0, 1, 2 };
        CHECK(Searches::GoalOf(s, 8, { 0.f, 0.f, 0.f }) == -1);           // not a searcher
        Searches::State closed = s;
        closed.opened = false;
        CHECK(Searches::GoalOf(closed, 7, { 0.f, 0.f, 0.f }) == -1);      // not open yet
        CHECK(Searches::GoalOf(s, 7, { -5.f, 0.f, 0.f }) == 0);
        CHECK(Searches::GoalOf(s, 7, { 0.5f, 0.f, 0.f }) == 1);            // standing on 0: on to 1 already
        s.swept[0] = 1;
        CHECK(Searches::GoalOf(s, 7, { 5.f, 0.f, 0.f }) == 1);
        s.swept[1] = 1;
        CHECK(Searches::GoalOf(s, 7, { 19.f, 0.f, 0.f }) == 2);            // the last one, standing on it: hold it
        s.swept[2] = 1;
        CHECK(Searches::GoalOf(s, 7, { 19.f, 0.f, 0.f }) == -1);           // never swept one itself: no hold point
        s.searchers[0].last = 2;
        CHECK(Searches::GoalOf(s, 7, { 12.f, 0.f, 0.f }) == 2);            // hold its last point
        CHECK(Searches::Describe(s).find("1 searcher(s) (0 stalled)") != std::string::npos);
    }

    // ---- the hunt, modelled -----------------------------------------------------------------------------------------
    // The registry check every 250 ms (sweep, roster, stalls, plan, finds) and bots that walk straight to their goal at
    // 7 yd/s, first moving `reactMs` after the hunt starts and pausing `turnMs` each time the goal changes (the view's
    // 200 ms rebuild plus the 150 ms solve limit). The raid starts round the fight spot; the Mark stands still; the
    // hidden spot is random, at least 25 yd from the Mark (AR2). `afk` searchers never move (humans who do not
    // search): their points must go to the others.
    struct HuntResult
    {
        bool found = false;
        float seconds = 0.f;
        std::uint32_t plans = 0;
    };

    HuntResult Hunt(std::uint64_t seed, std::size_t searchers, std::size_t afk, float reactMs, float turnMs)
    {
        Rng rng(seed);
        std::vector<Vec3> const room = Plaza();
        Searches::Spec spec;
        spec.Points(Searches::GridPoints(room, Searches::CoverSpacing()));
        Vec3 const mark = RandomInside(room, rng);
        Vec3 hidden;
        do
            hidden = RandomInside(room, rng);
        while (D(hidden, mark) < 25.f);
        spec.HideAt(hidden);
        Searches::Normalize(spec);
        Searches::State s = Searches::Make(spec);
        s.opened = true;
        Vec3 const fight{ -11530.f, -1628.f, 41.4f };
        struct Bot
        {
            std::uint64_t guid;
            Vec3 at;
            std::int32_t goal = -1;
            float moveAt = 0.f;
        };
        std::vector<Bot> bots;
        std::vector<std::uint64_t> roster;
        for (std::size_t i = 0; i < searchers; ++i)
        {
            float const a = rng.Range(0.f, Geo::kTwoPi);
            float const r = rng.Range(0.f, 8.f);
            bots.push_back({ 100 + i, { fight.x + std::cos(a) * r, fight.y + std::sin(a) * r, fight.z } });
            roster.push_back(100 + i);
        }
        Searches::SyncRoster(s, roster);
        float const dt = 0.05f;
        float nextCheck = 0.f;
        for (float t = 0.f; t <= 15.f; t += dt)
        {
            Ms const now(static_cast<std::int64_t>(std::lround(t * 1000.f)));
            // bots
            for (std::size_t i = 0; i < bots.size(); ++i)
            {
                Bot& b = bots[i];
                if (i < afk)
                    continue;
                std::int32_t const goal = Searches::GoalOf(s, b.guid, b.at);
                if (goal != b.goal)
                {
                    b.goal = goal;
                    b.moveAt = std::max(t + turnMs / 1000.f, reactMs / 1000.f);
                }
                if (goal < 0 || t < b.moveAt)
                    continue;
                Vec3 const& p = s.spec.points[goal];
                float const d = D(b.at, p);
                float const step = Searches::kPlanSpeedYdS * dt;
                float const stop = 1.f;     // the region's margin: the solver's target is about 1 yd in
                if (d <= stop)
                    continue;
                float const go = std::min(step, d - stop);
                b.at.x += (p.x - b.at.x) / d * go;
                b.at.y += (p.y - b.at.y) / d * go;
            }
            if (t + 1e-4f < nextCheck)
                continue;
            nextCheck += 0.25f;
            // the registry check
            std::vector<Searches::Walker> walkers;
            std::map<std::uint64_t, Vec3> trails;
            for (Bot const& b : bots)
            {
                auto it = s.trails.find(b.guid);
                walkers.push_back({ b.guid, it != s.trails.end() ? it->second : b.at, b.at });
                trails[b.guid] = b.at;
            }
            walkers.push_back({ 1, mark, mark });
            s.trails = trails;
            for (Searches::Walker const& w : walkers)
                Searches::Sweep(s, w.guid, w.from, w.to);
            std::vector<Vec3> at;
            for (Searches::Searcher& r : s.searchers)
            {
                at.push_back(s.trails[r.guid]);
                Searches::TrackStall(s, r, at.back(), now);
            }
            if (Searches::NeedsReplan(s, now))
                Searches::Plan(s, at, now);
            if (Searches::FinderOf(hidden, walkers, s.spec.findYd, s.spec.zToleranceYd))
                return { true, t, s.plans };
        }
        return { false, 15.f, s.plans };
    }

    void HuntSeries(char const* name, std::size_t searchers, std::size_t afk, std::uint32_t trials, float limitP95)
    {
        std::vector<float> times;
        std::uint32_t misses = 0;
        std::uint32_t plans = 0;
        for (std::uint32_t k = 0; k < trials; ++k)
        {
            HuntResult const r = Hunt(1000 + k, searchers, afk, 1000.f, 350.f);
            if (!r.found)
                ++misses;
            times.push_back(r.seconds);
            plans += r.plans;
        }
        std::sort(times.begin(), times.end());
        float const p50 = times[times.size() / 2];
        float const p95 = times[times.size() * 95 / 100];
        std::printf("  hunt %s: %u trials, %u not found in 15 s, found after p50 %.2f s, p95 %.2f s, max %.2f s, "
            "%.1f plans a hunt\n", name, trials, misses, p50, p95, times.back(),
            static_cast<double>(plans) / trials);
        CHECK(misses == 0);
        CHECK(p95 <= limitP95);
    }

    void TestHuntModel()
    {
        // 19 searchers (20 less the Mark), 9 (10 less the Mark), and 19 with 3 who never move. The hunt is 15 s;
        // the strike needs the raid back in time, so the find must come early (SPEC: "covered within a few seconds of
        // spreading out").
        HuntSeries("g20", 19, 0, 400, 9.f);
        HuntSeries("g10", 9, 0, 400, 12.f);
        HuntSeries("g20, 3 never move", 19, 3, 400, 12.f);
    }

    // ---- the screen ring --------------------------------------------------------------------------------------------

    void TestScreen()
    {
        CHECK(Screens::Capacity(4.f) == 12);                // 25.1 yd round at 2 yd
        CHECK(Screens::Capacity(0.1f) == 3);                // the minimum radius, 1 yd
        CHECK(Screens::Capacity(40.f) == Screens::kMaxSlots);

        Vec3 const mark{ 10.f, 10.f, 0.f };
        // Seven members at random bearings: 5 slots go to the 5 nearest, evenly spaced, in the order they stand.
        Rng rng(3);
        std::vector<Screens::Member> members;
        for (std::uint64_t g = 1; g <= 7; ++g)
        {
            float const a = rng.Range(0.f, Geo::kTwoPi);
            float const r = static_cast<float>(g) * 2.f;
            members.push_back({ g, { mark.x + std::cos(a) * r, mark.y + std::sin(a) * r, 0.f } });
        }
        Screens::Spec spec;
        spec.Slots(5);
        std::vector<Screens::Slot> const slots = Screens::Assign(mark, members, spec);
        CHECK(slots.size() == 5);
        std::set<std::uint64_t> holders;
        for (Screens::Slot const& sl : slots)
            holders.insert(sl.holder);
        CHECK((holders == std::set<std::uint64_t>{ 1, 2, 3, 4, 5 }));
        for (std::size_t k = 0; k < slots.size(); ++k)
        {
            float const gap = Geo::Wrap2Pi(slots[(k + 1) % 5].bearing - slots[k].bearing);
            CHECK_NEAR(gap, Geo::kTwoPi / 5.f, 1e-3);
        }
        // No crossing: the holders' own bearings round the Mark run in the slots' order.
        auto bearingOf = [&](std::uint64_t g)
        {
            for (Screens::Member const& m : members)
                if (m.guid == g)
                    return Geo::Wrap2Pi(std::atan2(m.at.y - mark.y, m.at.x - mark.x));
            return 0.f;
        };
        std::uint32_t descents = 0;
        for (std::size_t k = 0; k < slots.size(); ++k)
            if (bearingOf(slots[(k + 1) % 5].holder) < bearingOf(slots[k].holder))
                ++descents;
        CHECK(descents == 1);       // one wrap round the circle, never a crossing
        // Every holder is within a fifth of a turn of its slot (the ring turned to them).
        for (Screens::Slot const& sl : slots)
            CHECK(std::fabs(Geo::WrapPi(bearingOf(sl.holder) - sl.bearing)) <= Geo::kTwoPi / 5.f + 1e-3f);

        // 0 slots: every member up to the capacity; more members than the capacity: the nearest 12.
        Screens::Spec all;
        CHECK(Screens::Assign(mark, members, all).size() == 7);
        std::vector<Screens::Member> crowd;
        for (std::uint64_t g = 1; g <= 20; ++g)
            crowd.push_back({ g, { mark.x + static_cast<float>(g), mark.y, 0.f } });
        std::vector<Screens::Slot> const twelve = Screens::Assign(mark, crowd, all);
        CHECK(twelve.size() == 12);
        for (Screens::Slot const& sl : twelve)
            CHECK(sl.holder <= 12);
        CHECK(Screens::Assign(mark, {}, all).empty());

        // A fixed bearing: slot 0 sits there; the cyclic shift that walks least picks the holders.
        Screens::Spec fixed;
        fixed.Slots(4).Bearing(0.f);
        std::vector<Screens::Member> const four{ { 1, { mark.x + 5.f, mark.y + 0.2f, 0.f } },
            { 2, { mark.x, mark.y + 5.f, 0.f } }, { 3, { mark.x - 5.f, mark.y, 0.f } },
            { 4, { mark.x, mark.y - 5.f, 0.f } } };
        std::vector<Screens::Slot> const f = Screens::Assign(mark, four, fixed);
        CHECK(f.size() == 4 && f[0].holder == 1 && f[1].holder == 2 && f[2].holder == 3 && f[3].holder == 4);
        CHECK_NEAR(f[1].bearing, Geo::kPi / 2.f, 1e-4);

        // A member on the Mark itself gets a bearing from its guid (no NaN).
        std::vector<Screens::Slot> const on = Screens::Assign(mark, { { 9, mark } }, all);
        CHECK(on.size() == 1 && std::isfinite(on[0].bearing));

        // Coverage: the holders on their slot points (within slotYd + slack).
        Screens::State st;
        st.spec = spec;
        st.slots = slots;
        std::vector<Screens::Member> onRing;
        for (Screens::Slot const& sl : slots)
        {
            Vec3 const p = Screens::SlotPoint(mark, sl.bearing, spec.radiusYd);
            onRing.push_back({ sl.holder, { p.x + 1.f, p.y, 0.f } });
        }
        CHECK(Screens::Filled(st, mark, onRing) == 5);
        onRing[0].at.x += 5.f;
        CHECK(Screens::Filled(st, mark, onRing) == 4);
        CHECK(Screens::SlotOf(st, slots[2].holder) == 2);
        CHECK(Screens::SlotOf(st, 99) == -1);
        st.samples = 2;
        st.filledSum = 9;
        st.slotSum = 10;
        CHECK(Screens::CoveragePct(st) == 90);
        CHECK(Screens::Describe(st).find("90%") != std::string::npos);

        // F-b (R-FW M2): two Marks 3 yd apart (Arlokk at 30-40) in a stacked raid of 12 take disjoint holders.
        Vec3 const markA{ 0.f, 0.f, 0.f };
        Vec3 const markB{ 3.f, 0.f, 0.f };
        std::vector<Screens::Member> raid;
        std::vector<std::uint64_t> rosterA;
        for (std::uint64_t g = 1; g <= 12; ++g)
        {
            float const a = static_cast<float>(g) * 0.5f;
            raid.push_back({ g, { 1.5f + std::cos(a) * (1.f + 0.3f * g), std::sin(a) * (1.f + 0.3f * g), 0.f } });
            rosterA.push_back(g);
        }
        Screens::Spec five;
        five.slots = 5;
        std::vector<Screens::Slot> const ringA = Screens::Assign(markA, raid, five);
        CHECK(ringA.size() == 5);
        std::vector<std::uint64_t> heldA;
        for (Screens::Slot const& sl : ringA)
            heldA.push_back(sl.holder);
        std::vector<Screens::Member> membersB = raid;
        std::vector<std::uint64_t> rosterB = rosterA;
        // Without the drop the rings overlap (the bug); with it they are disjoint and B still fills its 5.
        std::vector<Screens::Slot> const shared = Screens::Assign(markB, raid, five);
        std::size_t overlap = 0;
        for (Screens::Slot const& sl : shared)
            overlap += std::count(heldA.begin(), heldA.end(), sl.holder);
        CHECK(overlap > 0);
        Screens::DropHeld(rosterB, membersB, heldA);
        CHECK(rosterB.size() == 7 && membersB.size() == 7);
        CHECK(std::is_sorted(rosterB.begin(), rosterB.end()));
        std::vector<Screens::Slot> const ringB = Screens::Assign(markB, membersB, five);
        CHECK(ringB.size() == 5);
        for (Screens::Slot const& sl : ringB)
            CHECK(std::count(heldA.begin(), heldA.end(), sl.holder) == 0);
        std::vector<std::uint64_t> keep{ 1, 2 };
        std::vector<Screens::Member> keepM{ { 1, markA }, { 2, markA } };
        Screens::DropHeld(keep, keepM, {});
        CHECK(keep.size() == 2 && keepM.size() == 2);
    }

    // ---- the Mark's lane aims ---------------------------------------------------------------------------------------

    constexpr float kMargin = 0.75f;
    Ms const kNow{ 100000 };

    struct StraightOracle : Solver::PathOracle
    {
        bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
        {
            out = { from, to };
            return true;
        }
    };

    // The Mark at `bot` carrying a 6 yd wide lane from each source through it, 60 yd long, landing in 6 s; the
    // allies stand where given and count for every lane.
    Solver::Input MarkWithLanes(Vec3 const& bot, std::vector<Vec3> const& sources, std::vector<Vec3> const& allies,
        float pad)
    {
        Solver::Input in;
        in.bot = bot;
        in.now = kNow;
        for (std::size_t i = 0; i < allies.size(); ++i)
            in.allies.push_back({ 100 + i, allies[i], 0.5f });
        std::uint32_t id = 10;
        for (Vec3 const& src : sources)
        {
            Solver::Carried c;
            c.id = id++;
            c.shape = Shape::Line(60.f, 6.f);
            c.mode = Solver::Carried::Mode::AimedAtBot;
            c.source = { src.x, src.y, src.z, 0.f };
            c.marginYd = kMargin;
            c.timing = Solver::MakeInstant(kNow + Ms(6000), Ms(500));
            for (std::size_t i = 0; i < allies.size(); ++i)
                c.allies.push_back(static_cast<std::uint32_t>(i));
            in.carried.push_back(c);
        }
        Solver::Drop d;
        d.present = true;
        d.id = in.carried.front().id;
        d.landAt = in.carried.front().timing.from;
        d.enterAt = d.landAt - Ms(800);
        d.aimPadYd = pad;
        in.drop = d;
        return in;
    }

    // The smallest clearance of any ally from any lane with the Mark at p (signed distance less margin and slack).
    float WorstClearance(Solver::Input const& in, Vec3 const& p)
    {
        float worst = 1e9f;
        for (Solver::Carried const& c : in.carried)
        {
            Geo::Pose const pose = Solver::Detail::CarriedPose(c, p, 0.f);
            for (std::uint32_t idx : c.allies)
                worst = std::min(worst, Solver::SignedDistance(c.shape, pose, in.allies[idx].p) - c.marginYd
                    - in.allies[idx].slackYd);
        }
        return worst;
    }

    void TestAimOff()
    {
        CHECK(AimOff::AllyCost(3.f, 3.f) == 0.f);
        CHECK(AimOff::AllyCost(10.f, 3.f) == 0.f);
        CHECK_NEAR(AimOff::AllyCost(1.f, 3.f), AimOff::kAllyBase + 2.f * AimOff::kAllyPerYd, 1e-5);
        CHECK(AimOff::AllyCost(-1.f, 3.f) > AimOff::AllyCost(0.f, 3.f));

        // Candidates: from the source, on the bearing away from the group first.
        std::vector<Vec3> cands;
        AimOff::Candidates({ 0.f, 0.f, 0.f }, { -10.f, 0.f, 0.f }, { 3.f, 3.f, 5.f }, cands);
        CHECK(cands.size() == std::size(AimOff::kCandidateTurnsDeg) * (std::size(AimOff::kCandidateDistYd) + 1));
        CHECK_NEAR(cands[0].x, AimOff::kCandidateDistYd[0], 1e-4);
        CHECK_NEAR(cands[0].y, 0.f, 1e-4);
        CHECK(cands[0].z == 5.f);
        for (Vec3 const& q : cands)
            CHECK(std::isfinite(q.x) && std::isfinite(q.y));

        // The group stands south of the Mark; a clone hides 20 yd west. With the Mark there the lane runs west to east
        // through it, clear of the group: no cost. Standing on the group's side of the clone's line, the lane crosses
        // the group: a cost. DropScore orders the two that way.
        Vec3 const clone{ -20.f, 0.f, 0.f };
        std::vector<Vec3> group;
        for (int i = 0; i < 10; ++i)
            group.push_back({ static_cast<float>(i % 5) * 2.f - 4.f, -10.f - static_cast<float>(i / 5) * 2.f, 0.f });
        Solver::Input in = MarkWithLanes({ 0.f, 0.f, 0.f }, { clone }, group, AimOff::kDefaultPadYd);
        float const clear = Solver::Detail::DropScore(in, { 0.f, 0.f, 0.f });
        float const over = Solver::Detail::DropScore(in, { -10.f, -5.f, 0.f });     // the lane runs through (0, -10)
        CHECK(clear == 0.f);
        CHECK(over > clear + AimOff::kAllyBase);
        // With no pad the term is off.
        in.drop.aimPadYd = 0.f;
        CHECK(Solver::Detail::DropScore(in, { -10.f, -5.f, 0.f }) == 0.f);

        // Two clones on either side; the group gathered close round the Mark in the south. A role solve with AimOff
        // moves the Mark to a spot whose lanes clear every ally by the pad, and offers the turned candidates.
        std::vector<Vec3> tight;
        for (int i = 0; i < 8; ++i)
        {
            float const a = Geo::kPi * (1.1f + 0.1f * static_cast<float>(i));
            tight.push_back({ std::cos(a) * 9.f, -4.f + std::sin(a) * 4.f, 0.f });
        }
        Solver::Input two = MarkWithLanes({ 0.f, -2.f, 0.f }, { { -25.f, -6.f, 0.f }, { 25.f, -6.f, 0.f } }, tight,
            AimOff::kDefaultPadYd);
        std::vector<Vec3> offered;
        Solver::Detail::DropCandidates(two, offered);
        CHECK(!offered.empty());
        float const before = WorstClearance(two, two.bot);
        two.roleSolve = true;
        StraightOracle oracle;
        Solver::Plan const plan = Solver::Solve(two, oracle);
        float const after = WorstClearance(two, plan.target);
        std::printf("  aim off: worst lane clearance %.2f yd at the start, %.2f yd at the solve's spot (%.1f yd "
            "walked)\n", before, after, D(two.bot, plan.target));
        CHECK(plan.outcome == Solver::Outcome::Move || plan.outcome == Solver::Outcome::Safe);
        CHECK(after >= before);
        CHECK(after >= AimOff::kDefaultPadYd - 0.25f);
    }

    void TestTags()
    {
        // BM-Z2 claims no new ledger tag: the hunt's tags are Arlokk's block in ZulGurubDrillTags.h (D5 / G1).
        std::set<std::uint32_t> seen;
        for (std::uint32_t t : Drill::kZgTags)
            CHECK(seen.insert(t).second);
    }
}

int main()
{
    TestCoverGrid();
    TestSpecAndRoster();
    TestPlan();
    TestSweepAndFind();
    TestStallAndReplan();
    TestGoal();
    TestHuntModel();
    TestScreen();
    TestAimOff();
    TestTags();
    return Report("zg_bmz2_test");
}
