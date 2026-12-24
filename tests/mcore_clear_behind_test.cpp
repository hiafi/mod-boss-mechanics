// Standalone tests for the Molten Core build's BM-MC1 clean ground rule (F17, F20):
// - src/MechanicClearBehind.h: the track of a run and a throw, the pools it meets, the costs, the cap, Pick;
// - the solver's Throw (src/MechanicSolver.h: ThrowCost, ScoreFlights, ThrowCandidates): Panic over 12 to 40 pools, the
//   fewest pools when nothing is clean, the back to a wall, lava behind the best spots, a carried throw, the check cap;
// - opt-in: with no Throw, no Fly call and a plan equal to the same solve with an unreachable one's terms left out;
// - the cost at 256 hazards, 48 pools and 40 players;
// - the drill step `flight` (src/MechanicDrill.h ParseFlight, FirstMeetYd, ChainBursts).
// Build: tests/run.sh.

#include "check.h"
#include "MechanicClearBehind.h"
#include "MechanicDrill.h"
#include "MechanicSolver.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

using namespace BossMechanics;
using Geo::Vec3;
using Ms = std::chrono::milliseconds;
namespace CB = BossMechanics::ClearBehind;

namespace
{
    constexpr float kMargin = 0.75f;
    constexpr float kPoolYd = 4.f;              // Magmadar's pool
    Ms const kNow{ 100000 };
    Ms const kWarn{ 6000 };

    struct Lcg
    {
        std::uint64_t state = 0x9b17ull;

        float Range(float lo, float hi)
        {
            state = state * 6364136223846793005ull + 1442695040888963407ull;
            return lo + (hi - lo) * static_cast<float>(state >> 40) / 16777216.f;
        }
    };

    struct Oracle : Solver::PathOracle
    {
        std::function<CB::Probe(Vec3 const&, Vec3 const&, CB::Spec const&)> fly;
        std::uint32_t flights = 0;

        bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
        {
            out = { from, to };
            return true;
        }

        CB::Probe Fly(Vec3 const& from, Vec3 const& source, CB::Spec const& spec) override
        {
            ++flights;
            return fly ? fly(from, source, spec) : Solver::PathOracle::Fly(from, source, spec);
        }
    };

    Solver::Hazard Pool(std::uint32_t id, CB::Circle const& c)
    {
        Solver::Hazard h;
        h.id = id;
        h.shape = Shape::Circle(c.r);
        h.poses.push_back({ c.c.x, c.c.y, c.c.z, 0.f });
        h.marginYd = kMargin;
        h.timing = Solver::MakeInterval(kNow - Ms(1000), Solver::kForever);
        return h;
    }

    // A bot at `bot` due `spec` from the boss at the origin, over `pools`, its spot competing.
    Solver::Input Due(Vec3 const& bot, CB::Spec const& spec, std::vector<CB::Circle> const& pools)
    {
        Solver::Input in;
        in.bot = bot;
        in.now = kNow;
        in.roleSolve = true;
        for (std::size_t i = 0; i < pools.size(); ++i)
            in.hazards.push_back(Pool(static_cast<std::uint32_t>(i + 1), pools[i]));
        Solver::Throw t;
        t.id = 900;
        t.source = { 0.f, 0.f, 0.f };
        t.landAt = kNow + kWarn;
        t.spec = spec;
        t.circles = pools;
        in.throws.push_back(t);
        return in;
    }

    std::uint32_t PoolsFrom(Solver::Input const& in, Vec3 const& from, float flown = -1.f)
    {
        Solver::Throw const& t = in.throws.front();
        return Solver::Detail::ThrowMeets(t, from, flown < 0.f ? t.spec.yards : flown).pools;
    }

    bool Clear(std::vector<CB::Circle> const& pools, Vec3 const& p)
    {
        for (CB::Circle const& c : pools)
            if (Geo::Dist2d(c.c.x, c.c.y, p.x, p.y) < c.r + kMargin)
                return false;
        return true;
    }

    void TestGeometry()
    {
        Vec3 const src{ 0.f, 0.f, 5.f };
        Vec3 const end = CB::Along(src, { 3.f, 4.f, 5.f }, 10.f);
        CHECK_NEAR(end.x, 9.f, 1e-4);
        CHECK_NEAR(end.y, 12.f, 1e-4);
        CHECK_NEAR(CB::Along(src, src, 10.f).x, 10.f, 1e-4);     // on the source: any way, never NaN

        CB::Track const run = CB::TrackOf(CB::Run(21.f), src, { 10.f, 0.f, 0.f }, 21.f);
        CHECK_NEAR(run.a.x, 10.f, 1e-4);
        CHECK_NEAR(run.b.x, 31.f, 1e-4);
        CB::Track const thrown = CB::TrackOf(CB::Throw(20.f), src, { 10.f, 0.f, 0.f }, 20.f);
        CHECK_NEAR(thrown.a.x, 28.f, 1e-4);
        CHECK_NEAR(thrown.b.x, 32.f, 1e-4);

        // A pool half way: a run crosses it, a throw flies over it; at the landing both meet it.
        std::vector<CB::Circle> const mid{ { { 20.f, 0.f, 0.f }, 4.f } };
        std::vector<CB::Circle> const land{ { { 30.f, 3.f, 0.f }, 4.f } };
        CHECK(CB::Meets(mid, run, 1.f).pools == 1);
        CHECK(CB::Meets(mid, thrown, 1.f).pools == 0);
        CHECK(CB::Meets(land, run, 1.f).pools == 1);
        CHECK(CB::Meets(land, thrown, 1.f).pools == 1);
        // The pad: 4.5 yd off a 4 yd pool counts with 1 yd, not with none.
        std::vector<CB::Circle> const side{ { { 20.f, 4.5f, 0.f }, 4.f } };
        CHECK(CB::Meets(side, run, 1.f).pools == 1);
        CHECK(CB::Meets(side, run, 0.f).pools == 0);

        // One more pool always costs more than the deepest crossing of fewer.
        CB::Met deep;
        deep.Add(4.f);
        CB::Met two;
        two.Add(0.01f);
        two.Add(0.01f);
        CHECK(CB::Cost({}) == 0.f);
        CHECK(CB::Cost(deep) < CB::Cost(two));
        CB::Met deepTwo;
        deepTwo.Add(99.f);
        deepTwo.Add(99.f);
        CB::Met three = two;
        three.Add(0.01f);
        CHECK(CB::Cost(deepTwo) < CB::Cost(three));
        CHECK(CB::GroundCost(CB::Ground::Floor) == 0.f && CB::GroundCost(CB::Ground::Lava) < CB::kPoolCost
            && CB::GroundCost(CB::Ground::None) > CB::kPoolCost);

        CHECK(CB::Fits(CB::Run(21.f)) && !CB::Fits(CB::Run(0.f)) && !CB::Fits(CB::Throw(61.f))
            && !CB::Fits(CB::Throw(std::nanf(""))));

        std::optional<CB::Spec> const parsed = CB::ParseSpec("throw:20");
        CHECK(parsed && parsed->flight == CB::Flight::Throw && parsed->yards == 20.f);
        CHECK(CB::ParseSpec("run:21.5") && CB::ParseSpec("run:21.5")->flight == CB::Flight::Run);
        for (char const* bad : { "", "run", "run:", "run:0", "run:-5", "run:99", "fly:20", "run:2x" })
            CHECK(!CB::ParseSpec(bad));

        std::vector<CB::Circle> many;
        for (int i = 0; i < 200; ++i)
            many.push_back({ { static_cast<float>(200 - i), 0.f, 0.f }, 1.f });
        CB::KeepNearest(many, {}, CB::kMaxCircles);
        CHECK(many.size() == CB::kMaxCircles);
        CHECK(std::all_of(many.begin(), many.end(), [](CB::Circle const& c) { return c.c.x <= 96.f; }));
    }

    // One pool behind the bot: it steps to a clean bearing, near its distance, before the flight.
    void TestStepsAside()
    {
        std::vector<CB::Circle> const pools{ { { 22.f, 0.f, 0.f }, kPoolYd } };
        Solver::Input const in = Due({ 8.f, 0.f, 0.f }, CB::Run(21.f), pools);
        CHECK(PoolsFrom(in, in.bot) == 1);
        Oracle oracle;
        Solver::Plan const plan = Solver::Solve(in, oracle);
        CHECK(plan.outcome == Solver::Outcome::Move);
        CHECK(PoolsFrom(in, plan.target) == 0);
        CHECK(Clear(pools, plan.target));
        CHECK(Geo::Dist2d(plan.target.x, plan.target.y, 8.f, 0.f) < 8.f);
        CHECK(plan.arriveAt < in.throws.front().landAt);
        CHECK(oracle.flights <= CB::kMaxFlightChecks);
        CHECK(plan.stats.flightChecks == oracle.flights);
        // Clean where it stands: it stays.
        Solver::Input const clean = Due({ -8.f, 0.f, 0.f }, CB::Run(21.f), pools);
        CHECK(Solver::Solve(clean, oracle).outcome == Solver::Outcome::Safe);
    }

    // The drill row: melee and ranged over 12, 24 and 40 random pools, 21 and 28 yd. The bot never ends with more pools
    // behind it than it had, is clean whenever a clean candidate exists, and never stands in a pool.
    void TestPanic()
    {
        Lcg rng;
        std::uint32_t before = 0;
        std::uint32_t after = 0;
        std::uint32_t runs = 0;
        for (int const count : { 12, 24, 40 })
            for (float const yards : { 21.f, 28.f })
                for (int k = 0; k < 40; ++k)
                {
                    std::vector<CB::Circle> pools;
                    while (static_cast<int>(pools.size()) < count)
                    {
                        float const a = rng.Range(0.f, Geo::kTwoPi);
                        float const r = rng.Range(8.f, 45.f);
                        pools.push_back({ { std::cos(a) * r, std::sin(a) * r, 0.f }, kPoolYd });
                    }
                    float const a = rng.Range(0.f, Geo::kTwoPi);
                    float const r = k % 2 ? rng.Range(4.f, 8.f) : rng.Range(18.f, 28.f);
                    Vec3 const bot{ std::cos(a) * r, std::sin(a) * r, 0.f };
                    if (!Clear(pools, bot))
                        continue;
                    ++runs;
                    Solver::Input in = Due(bot, CB::Run(yards), pools);
                    in.role.present = true;
                    in.role.anchor = {};
                    in.role.minYd = k % 2 ? 0.f : 15.f;
                    in.role.maxYd = k % 2 ? 8.f : 30.f;
                    Oracle oracle;
                    Solver::Plan const plan = Solver::Solve(in, oracle);
                    std::uint32_t const had = PoolsFrom(in, bot);
                    std::uint32_t const has = PoolsFrom(in, plan.target);
                    before += had;
                    after += has;
                    CHECK(has <= had);
                    CHECK(Clear(pools, plan.target));
                    CHECK(oracle.flights <= CB::kMaxFlightChecks);
                    float const walk = Geo::Dist2d(bot.x, bot.y, plan.target.x, plan.target.y);
                    CHECK(walk <= in.speed * 6.f + 0.1f);
                }
        std::printf("panic: %u runs, %u pools behind before, %u after\n", runs, before, after);
        CHECK(runs > 100);
        CHECK(after * 4 < before);
    }

    // A raid of 20 over 40 pools, solving in turn as the brain does (each sees where the others stand and go).
    void TestRaid()
    {
        Lcg rng;
        std::uint32_t before = 0;
        std::uint32_t after = 0;
        for (int k = 0; k < 10; ++k)
        {
            std::vector<CB::Circle> pools;
            while (pools.size() < 40)
            {
                float const a = rng.Range(0.f, Geo::kTwoPi);
                float const r = rng.Range(8.f, 45.f);
                pools.push_back({ { std::cos(a) * r, std::sin(a) * r, 0.f }, kPoolYd });
            }
            std::vector<Vec3> bots;
            while (bots.size() < 20)
            {
                bool const melee = bots.size() < 8;
                float const a = rng.Range(0.f, Geo::kTwoPi);
                float const r = melee ? rng.Range(4.f, 8.f) : rng.Range(18.f, 28.f);
                Vec3 const p{ std::cos(a) * r, std::sin(a) * r, 0.f };
                if (Clear(pools, p))
                    bots.push_back(p);
            }
            for (std::size_t i = 0; i < bots.size(); ++i)
            {
                Solver::Input in = Due(bots[i], CB::Run(21.f), pools);
                in.role.present = true;
                in.role.anchor = {};
                in.role.minYd = i < 8 ? 0.f : 15.f;
                in.role.maxYd = i < 8 ? 8.f : 30.f;
                for (std::size_t j = 0; j < bots.size(); ++j)
                    if (j != i)
                        in.standing.push_back(bots[j]);
                in.crowd = in.standing;
                Oracle oracle;
                before += PoolsFrom(in, bots[i]);
                bots[i] = Solver::Solve(in, oracle).target;
                after += PoolsFrom(in, bots[i]);
            }
        }
        std::printf("raid: 200 bots, %u pools behind before, %u after\n", before, after);
        CHECK(before > 100);
        CHECK(after * 8 < before);
    }

    // Pools all round but one thin spot: the fewest win, whatever the walk.
    void TestFewest()
    {
        std::vector<CB::Circle> pools;
        for (int deg = 0; deg < 360; deg += 10)
        {
            float const a = Geo::DegToRad(static_cast<float>(deg));
            pools.push_back({ { std::cos(a) * 18.f, std::sin(a) * 18.f, 0.f }, kPoolYd });
            if (deg < 60 || deg > 120)
                pools.push_back({ { std::cos(a) * 27.f, std::sin(a) * 27.f, 0.f }, kPoolYd });
        }
        Solver::Input const in = Due({ 8.f, 0.f, 0.f }, CB::Run(21.f), pools);
        Oracle oracle;
        Solver::Plan const plan = Solver::Solve(in, oracle);
        std::uint32_t least = 99;
        for (int deg = 0; deg < 360; ++deg)
            least = std::min(least, PoolsFrom(in, { std::cos(Geo::DegToRad(float(deg))) * 8.f,
                std::sin(Geo::DegToRad(float(deg))) * 8.f, 0.f }));
        CHECK(least > 0);
        CHECK(PoolsFrom(in, plan.target) <= least + 1);
        CHECK(PoolsFrom(in, plan.target) < PoolsFrom(in, in.bot));
    }

    // A wall 20 yd to the east with pools everywhere past 12 yd: the back to the wall is the short flight.
    void TestWall()
    {
        std::vector<CB::Circle> pools;
        for (int deg = 0; deg < 360; deg += 8)
        {
            float const a = Geo::DegToRad(static_cast<float>(deg));
            pools.push_back({ { std::cos(a) * 30.f, std::sin(a) * 30.f, 0.f }, kPoolYd });
        }
        Solver::Input const in = Due({ 14.f, 0.f, 0.f }, CB::Run(21.f), pools);
        Oracle oracle;
        oracle.fly = [](Vec3 const& from, Vec3 const& source, CB::Spec const& spec)
        {
            CB::Probe p;
            p.yards = spec.yards;
            Vec3 const end = CB::Along(source, from, spec.yards);
            if (end.x > 20.f)
            {
                p.yards = spec.yards * std::max(0.f, 20.f - from.x) / (end.x - from.x);
                p.wall = true;
            }
            p.end = CB::Along(source, from, p.yards);
            return p;
        };
        Solver::Plan const plan = Solver::Solve(in, oracle);
        CHECK(PoolsFrom(in, in.bot) > 0);                           // the whole way meets one
        CHECK(plan.outcome == Solver::Outcome::Safe);               // the wall stops it short: stay
        // The same bot on the far side walks nowhere near the wall in time, and takes the fewest.
        Solver::Input const west = Due({ -14.f, 0.f, 0.f }, CB::Run(21.f), pools);
        CHECK(PoolsFrom(west, Solver::Solve(west, oracle).target) <= PoolsFrom(west, west.bot));
    }

    // Lava on every bearing but the south: the bots nearest it turn there; the check budget holds.
    void TestLava()
    {
        auto dry = [](Vec3 const& p) { return p.y < -std::fabs(p.x) * 0.6f; };
        Oracle oracle;
        oracle.fly = [&dry](Vec3 const& from, Vec3 const& source, CB::Spec const& spec)
        {
            CB::Probe p;
            p.yards = spec.yards;
            p.end = CB::Along(source, from, spec.yards);
            p.ground = dry(p.end) ? CB::Ground::Floor : CB::Ground::Lava;
            return p;
        };
        for (float const deg : { 0.f, 20.f, 160.f, 180.f, -20.f, -160.f })
        {
            float const a = Geo::DegToRad(deg);
            Solver::Input const in = Due({ std::cos(a) * 14.f, std::sin(a) * 14.f, 0.f }, CB::Throw(20.f), {});
            oracle.flights = 0;
            Solver::Plan const plan = Solver::Solve(in, oracle);
            CHECK(dry(CB::Along({}, plan.target, 20.f)));
            CHECK(oracle.flights <= CB::kMaxFlightChecks);
        }
        // A trap where the dry landing would be is worse than lava: it never lands on the trap.
        std::vector<CB::Circle> const traps{ { { 0.f, -34.f, 0.f }, 4.f } };
        Solver::Input in = Due({ 0.f, -14.f, 0.f }, CB::Throw(20.f), traps);
        in.throws.front().landAt = kNow + kWarn;
        Solver::Plan const plan = Solver::Solve(in, oracle);
        CHECK(PoolsFrom(in, plan.target) == 0);
        CHECK(dry(CB::Along({}, plan.target, 20.f)));
    }

    // Only a bot inside the shape is thrown; a late flight is judged from where the bot gets by then.
    void TestReach()
    {
        std::vector<CB::Circle> const pools{ { { 40.f, 0.f, 0.f }, kPoolYd } };
        Solver::Input in = Due({ 20.f, 0.f, 0.f }, CB::Throw(20.f), pools);
        CHECK(Solver::Detail::ThrowCost(in, in.bot, 0.f) > 0.f);
        in.throws.front().shaped = true;
        in.throws.front().hit = Shape::Circle(25.f);
        CHECK(Solver::Detail::ThrowCost(in, in.bot, 0.f) > 0.f);
        CHECK(Solver::Detail::ThrowCost(in, { 26.f, 0.f, 0.f }, 0.f) == 0.f);
        // 1 s left: 7 yd of walking at most; a spot 14 yd off is judged from half way.
        in.throws.front().landAt = kNow + in.params.startDelay + Ms(1000);
        Vec3 const from = Solver::Detail::ThrowFrom(in, in.throws.front(), { 20.f, 14.f, 0.f }, 14.f);
        CHECK_NEAR(from.y, 7.f, 1e-3);
        // A flight already over costs nothing.
        in.throws.front().landAt = kNow - Ms(1);
        CHECK(Solver::Detail::ThrowCost(in, in.bot, 0.f) == 0.f);
    }

    bool Same(Solver::Plan const& a, Solver::Plan const& b)
    {
        return a.outcome == b.outcome && a.target.x == b.target.x && a.target.y == b.target.y && a.score == b.score
            && a.candidates == b.candidates && a.pathChecks == b.pathChecks && a.arriveAt == b.arriveAt
            && a.holdUntil == b.holdUntil && a.path.size() == b.path.size() && a.answers == b.answers
            && a.stats.kept == b.stats.kept && a.stats.probes == b.stats.probes;
    }

    // Opt-in: no Throw, no Fly call and no flight check on any solve; and a Throw that is over (or takes nobody) picks
    // the same plan as none.
    void TestOptIn()
    {
        Lcg rng;
        for (int k = 0; k < 300; ++k)
        {
            Solver::Input in;
            in.bot = { rng.Range(-10.f, 10.f), rng.Range(-10.f, 10.f), 0.f };
            in.now = kNow;
            in.roleSolve = k % 3 == 0;
            in.role.present = k % 2 == 0;
            in.role.anchor = {};
            in.role.minYd = 5.f;
            in.role.maxYd = 25.f;
            std::vector<CB::Circle> pools;
            for (int i = 0; i < 1 + k % 12; ++i)
            {
                pools.push_back({ { rng.Range(-20.f, 20.f), rng.Range(-20.f, 20.f), 0.f }, rng.Range(2.f, 8.f) });
                in.hazards.push_back(Pool(static_cast<std::uint32_t>(i + 1), pools.back()));
            }
            Oracle oracle;
            Solver::Plan const plain = Solver::Solve(in, oracle);
            CHECK(oracle.flights == 0 && plain.stats.flightChecks == 0);
            Solver::Input over = in;
            Solver::Throw t;
            t.id = 900;
            t.landAt = kNow - Ms(1);
            t.spec = CB::Run(21.f);
            t.circles = pools;
            over.throws.push_back(t);
            // Its candidates, terms and checks are all skipped; the flat "never asked" cost falls on every candidate
            // alike only when one was asked, so the pick is the same.
            Solver::Plan const same = Solver::Solve(over, oracle);
            CHECK(oracle.flights == 0);
            CHECK(same.outcome == plain.outcome);
            in.throws.clear();
            CHECK(Same(plain, Solver::Solve(in, oracle)));
        }
    }

    // The bound: 256 hazards in the view, 48 pools (and the 96 cap) behind, 40 players standing, two flights at once.
    void TestCost()
    {
        Lcg rng;
        Solver::Input in = Due({ 8.f, 0.f, 0.f }, CB::Run(28.f), {});
        for (std::uint32_t i = 0; i < 256; ++i)
            in.hazards.push_back(Pool(1000 + i, { { rng.Range(-60.f, 60.f), rng.Range(-60.f, 60.f), 0.f }, 1.f }));
        for (int i = 0; i < 40; ++i)
            in.standing.push_back({ rng.Range(-25.f, 25.f), rng.Range(-25.f, 25.f), 0.f });
        auto timed = [&in](char const* name)
        {
            double worst = 0.;
            double total = 0.;
            for (int k = 0; k < 40; ++k)
            {
                Oracle oracle;
                auto const t0 = std::chrono::steady_clock::now();
                Solver::Solve(in, oracle);
                double const us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0)
                    .count();
                worst = std::max(worst, us);
                total += us;
                CHECK(oracle.flights <= CB::kMaxFlightChecks + CB::kMaxThrows - 1);
            }
            std::printf("cost: %s: mean %.0f us, worst %.0f us\n", name, total / 40., worst);
            return total / 40.;
        };
        std::vector<Solver::Throw> const none;
        Solver::Throw t = in.throws.front();
        in.throws = none;
        double const base = timed("256 hazards, no flight");
        for (int i = 0; i < 48; ++i)
            t.circles.push_back({ { rng.Range(-45.f, 45.f), rng.Range(-45.f, 45.f), 0.f }, kPoolYd });
        in.throws = { t };
        timed("one flight, 48 pools");
        while (t.circles.size() < CB::kMaxCircles)
            t.circles.push_back({ { rng.Range(-45.f, 45.f), rng.Range(-45.f, 45.f), 0.f }, kPoolYd });
        in.throws = { t, t };
        in.throws.back().id = 901;
        double const most = timed("two flights, 96 pools each");
        CHECK(most < base + 20000.);
    }

    // Plan B: a script hands out one spot each: clean, apart, in the band.
    void TestPick()
    {
        std::vector<CB::Circle> const pools{ { { 22.f, 0.f, 0.f }, kPoolYd }, { { 0.f, 22.f, 0.f }, kPoolYd } };
        std::vector<Vec3> taken;
        CB::PickRule rule;
        rule.minYd = 4.f;
        rule.maxYd = 30.f;
        CB::Spec const spec = CB::Run(21.f);
        for (int i = 0; i < 10; ++i)
        {
            std::optional<CB::Picked> const p = CB::Pick(spec, {}, { 8.f, 0.f, 0.f }, pools, rule, taken);
            CHECK(p.has_value());
            if (!p)
                return;
            CHECK(p->pools == 0);
            for (Vec3 const& t : taken)
                CHECK(Geo::Dist2d(t.x, t.y, p->spot.x, p->spot.y) >= rule.apartYd);
            taken.push_back(p->spot);
        }
        // Nothing in the band within the walk.
        rule.minYd = 50.f;
        rule.maxYd = 55.f;
        CHECK(!CB::Pick(spec, {}, { 8.f, 0.f, 0.f }, pools, rule));
        // The ground is asked at most kMaxFlightChecks times, and lava everywhere still gives a spot.
        std::uint32_t asked = 0;
        std::optional<CB::Picked> const lava = CB::Pick(CB::Throw(20.f), {}, { 14.f, 0.f, 0.f }, {}, {}, {},
            [&asked](Vec3 const&)
            {
                ++asked;
                CB::Probe p;
                p.yards = 20.f;
                p.ground = CB::Ground::Lava;
                return p;
            });
        CHECK(lava && lava->ground == CB::Ground::Lava);
        CHECK(asked <= CB::kMaxFlightChecks);
    }

    void TestDrillStep()
    {
        std::optional<Drill::FlightStep> const f = Drill::ParseFlight("flight 21 6000 break=1 tag=1600");
        CHECK(f.has_value());
        if (f)
        {
            CHECK(f->yd == 21.f && f->ms == 6000 && f->flyMs == 3000 && f->breaks && f->tag == 1600);
            CHECK(f->mode == CB::Flight::Run && f->plan == Drill::FlightPlan::Rule && f->radiusYd == 60.f);
            CHECK(Drill::FlightSpec(*f).yards == 21.f && Drill::FlightSpec(*f).lasts == Ms(3000));
        }
        std::optional<Drill::FlightStep> const heroic = Drill::ParseFlight(
            "flight 28 6000 plan=spots chain=8 fly=4000 tag=1601");
        CHECK(heroic && heroic->plan == Drill::FlightPlan::Spots && heroic->chainYd == 8.f && heroic->flyMs == 4000);
        std::optional<Drill::FlightStep> const hand = Drill::ParseFlight("flight 20 2000 mode=throw plan=none r=25");
        CHECK(hand && hand->mode == CB::Flight::Throw && hand->radiusYd == 25.f && hand->tag == 0);
        for (char const* bad : { "flight", "flight 21", "flight 0 6000", "flight 41 6000", "flight 21 0",
            "flight 21 6000 mode=fly", "flight 21 6000 plan=a", "flight 21 6000 break=0", "flight 21 6000 chain=0",
            "flight 20 2000 mode=throw break=1", "flight 20 2000 mode=throw fly=1000", "flight 21 6000 dmg=10",
            "flight 21 6000 fly=10", "flight 21 6000 tag=0", "knock 21 6000" })
            CHECK(!Drill::ParseFlight(bad));
        CHECK(!Drill::DamageShape("flight"));

        std::vector<CB::Circle> const pools{ { { 20.f, 0.f, 0.f }, 4.f }, { { 30.f, 0.f, 0.f }, 4.f },
            { { 36.f, 0.f, 0.f }, 4.f }, { { 60.f, 0.f, 0.f }, 4.f } };
        std::optional<float> const first = Drill::FirstMeetYd(pools, {}, { 8.f, 0.f, 0.f }, 21.f);
        CHECK(first && std::fabs(*first - 8.f) < 1e-3f);
        CHECK(!Drill::FirstMeetYd(pools, {}, { 8.f, 0.f, 0.f }, 7.f));
        CHECK(!Drill::FirstMeetYd(pools, {}, { -8.f, 0.f, 0.f }, 21.f));
        CHECK(Drill::ChainBursts(pools, { 1 }, 0.f) == 1);
        CHECK(Drill::ChainBursts(pools, { 1, 1 }, 8.f) == 2);
        CHECK(Drill::ChainBursts(pools, { 1 }, 10.f) == 3);
        CHECK(Drill::ChainBursts(pools, {}, 10.f) == 0);
    }
}

int main()
{
    TestGeometry();
    TestStepsAside();
    TestPanic();
    TestRaid();
    TestFewest();
    TestWall();
    TestLava();
    TestReach();
    TestOptIn();
    TestCost();
    TestPick();
    TestDrillStep();
    return Report("mcore_clear_behind_test");
}
