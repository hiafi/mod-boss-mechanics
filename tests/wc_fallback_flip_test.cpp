// Standalone tests for the Wailing Caverns CLEAR6 fix (STAGE-CLEAR6-DIAG-SKUM bug 3): fallback hysteresis. During
// Skum's Live Floor a bot with no clean escape re-solved its hot fallback on every view rebuild and flipped between
// targets more than 10 yd apart (CLEAR6's healer: 34.8, 13.2, 13.7, 33.6, 13.4 yd in 3 s). Solver::FallbackKeeps
// keeps the fallback under way while the fresh one is far from it and no better: no more time in the exact hitboxes
// on the rest of the way (one densification step of slack), no hard region broken, its end clear. Build: tests/run.sh.

#include "check.h"
#include "MechanicSolver.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace BossMechanics;
using Geo::Pose;
using Geo::Vec3;
using Solver::Hazard;
using Solver::Input;
using Solver::Outcome;
using Solver::Plan;
using Ms = std::chrono::milliseconds;

namespace
{
    Ms const kNow{ 100000 };
    constexpr float kRadius = 10.f;             // a burning quarter, as a circle round the origin

    Input Scene(Vec3 bot)
    {
        Input in;
        in.bot = bot;
        in.now = kNow;
        in.speed = 7.f;
        Hazard h;
        h.id = 1;
        h.shape = Shape::Circle(kRadius);
        h.poses = { Pose{ 0.f, 0.f, 0.f, 0.f } };
        h.marginYd = 0.75f;
        h.timing = Solver::MakeInterval(kNow - Ms(1000), kNow + Ms(6000));
        in.hazards.push_back(h);
        return in;
    }

    // Plan::exposure's measure: the exact hitboxes (no margin, no start delay) on the path from the bot.
    Ms Exposure(Input const& in, std::vector<Vec3> const& path)
    {
        Input exact = in;
        exact.params.marginMs = Ms(0);
        exact.params.startDelay = Ms(0);
        for (Hazard& h : exact.hazards)
            h.marginYd = std::max(0.f, h.driftYd);
        return Solver::Detail::WalkPath(exact, path, in.now, true, true).timeInsideHot;
    }

    Plan Fallback(Input const& in, Vec3 target)
    {
        Plan p;
        p.outcome = Outcome::Fallback;
        p.target = target;
        p.path = { in.bot, target };
        p.exposure = Exposure(in, p.path);
        return p;
    }

    void TestKeepsANoBetterFlip()
    {
        // The bot 5 yd east of the center: the east exit (12, 0) is 7 yd off, the west one (-12, 0) 17 yd.
        Input const in = Scene({ 5.f, 0.f, 0.f });
        Ms const horizonEnd = kNow + in.params.horizon;
        Plan const east = Fallback(in, { 12.f, 0.f, 0.f });
        Plan const west = Fallback(in, { -12.f, 0.f, 0.f });
        CHECK(east.exposure > Ms(0) && west.exposure > east.exposure);
        std::vector<Vec3> const eastRest = { in.bot, east.target };
        std::vector<Vec3> const westRest = { in.bot, west.target };

        // Walking east, a fresh west fallback is worse: keep east.
        CHECK(Solver::FallbackKeeps(in, east, eastRest, west, horizonEnd));
        // Walking west, a fresh east fallback is better: take it.
        CHECK(!Solver::FallbackKeeps(in, west, westRest, east, horizonEnd));
        // As good (the same exposure, another far spot): keep the one under way.
        Plan const north = Fallback(in, { 5.f, 9.f, 0.f });
        Plan same = north;
        same.exposure = east.exposure;
        CHECK(Solver::FallbackKeeps(in, east, eastRest, same, horizonEnd));
        // A NoPath answer is a fallback too.
        Plan noPath = west;
        noPath.outcome = Outcome::NoPath;
        CHECK(Solver::FallbackKeeps(in, east, eastRest, noPath, horizonEnd));
    }

    void TestCleanAnswersAndNearOnesWin()
    {
        Input const in = Scene({ 5.f, 0.f, 0.f });
        Ms const horizonEnd = kNow + in.params.horizon;
        Plan const east = Fallback(in, { 12.f, 0.f, 0.f });
        std::vector<Vec3> const rest = { in.bot, east.target };
        Plan west = Fallback(in, { -12.f, 0.f, 0.f });
        for (Outcome o : { Outcome::Safe, Outcome::Move, Outcome::GraceMove })
        {
            west.outcome = o;
            CHECK(!Solver::FallbackKeeps(in, east, rest, west, horizonEnd));
        }
        // A fresh fallback within 3 yd of the one under way is the same place: no flip to stop.
        Plan const near = Fallback(in, { 12.f, 2.5f, 0.f });
        CHECK(!Solver::FallbackKeeps(in, east, rest, near, horizonEnd));
        // The one under way must be a fallback.
        Plan move = east;
        move.outcome = Outcome::Move;
        CHECK(!Solver::FallbackKeeps(in, move, rest, Fallback(in, { -12.f, 0.f, 0.f }), horizonEnd));
    }

    void TestTheKeptOneMustStillHold()
    {
        Input const in = Scene({ 5.f, 0.f, 0.f });
        Ms const horizonEnd = kNow + in.params.horizon;
        Plan const west = Fallback(in, { -12.f, 0.f, 0.f });
        // Its end inside the burning circle: never kept.
        Plan inside = Fallback(in, { 8.f, 5.f, 0.f });
        inside.exposure = Ms(0);
        CHECK(!Solver::FallbackKeeps(in, inside, { in.bot, inside.target }, west, horizonEnd));
        // A plan that breaks a hard region: never kept.
        Plan east = Fallback(in, { 12.f, 0.f, 0.f });
        east.violated = 1;
        CHECK(!Solver::FallbackKeeps(in, east, { in.bot, east.target }, west, horizonEnd));
        // No rest left: nothing to keep.
        east.violated = 0;
        CHECK(!Solver::FallbackKeeps(in, east, {}, west, horizonEnd));
    }

    // The flip of CLEAR6's healer, replayed: each re-solve offers the other far target with about the same exposure;
    // the bot keeps the first and walks out.
    void TestNoPingPong()
    {
        Vec3 bot{ 3.f, 0.f, 0.f };
        Plan current = Fallback(Scene(bot), { 12.f, 0.f, 0.f });
        std::uint32_t flips = 0;
        for (int step = 0; step < 6; ++step)
        {
            Input const in = Scene(bot);
            Vec3 const other = std::fabs(current.target.x - 12.f) < 0.1f ? Vec3{ -12.f, 0.f, 0.f }
                : Vec3{ 12.f, 0.f, 0.f };
            Plan fresh = Fallback(in, other);
            fresh.exposure = std::max(Ms(0), Exposure(in, { in.bot, current.target }) - Ms(50));
            if (!Solver::FallbackKeeps(in, current, { in.bot, current.target }, fresh, kNow + in.params.horizon))
            {
                current = fresh;
                ++flips;
            }
            // 250 ms of walking toward the target under way
            float const dx = current.target.x - bot.x;
            bot.x += (dx > 0.f ? 1.f : -1.f) * std::min(std::fabs(dx), 7.f * 0.25f);
        }
        CHECK(flips == 0);
        CHECK(bot.x > 3.f);
    }
}

int main()
{
    TestKeepsANoBetterFlip();
    TestCleanAnswersAndNearOnesWin();
    TestTheKeptOneMustStillHold();
    TestNoPingPong();
    return Report("wc_fallback_flip_test");
}
