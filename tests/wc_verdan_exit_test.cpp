// Standalone tests for the Wailing Caverns CLEAR3 fix (STAGE-CLEAR3-DIAG-VERDAN): side exits for a circle escape.
// Heroic Verdan's Earthshaker is a 19 yd circle on the tank 5 yd off its center. Detail::Exits gave a circle one
// radial exit; past a wall (off the walkable floor) the re-solve dropped it as unreachable, every spot left was inside
// the circle, and the Fallback's distance tie-break held the tank on its own spot (0.0 yd) for the windup. With side
// exits at +-20 and +-40 degrees, one is on the floor and the tank keeps running. Build: tests/run.sh.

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
    constexpr float kReachYd = 19.f;            // Earthshaker at 11 stacks: 8 + 1 per stack
    constexpr float kMargin = 0.75f;            // BossMechanics.Bots.SafetyMarginYd
    constexpr float kDriftYd = 3.4f;            // Verdan still walking after the reface (run 3)
    constexpr float kWallX = 20.f;              // the floor ends 20 yd out along the bot's bearing
    constexpr float kTankYd = 5.f;
    Ms const kNow{ 100000 };
    Ms const kWindup{ 2500 };                   // Tune::kEarthshakerWindupMs

    // The floor ends at x = kWallX (the bot's bearing from the center is +x); straight paths on the floor.
    struct WallOracle : Solver::PathOracle
    {
        bool open = false;                      // no wall: the premise's open floor

        bool OnFloor(Vec3 const& p) const { return open || p.x <= kWallX; }

        bool Walkable(Vec3& p) override { return OnFloor(p); }

        bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
        {
            if (!OnFloor(from) || !OnFloor(to))
                return false;
            out = { from, to };
            return true;
        }
    };

    float FromCenter(Vec3 const& p)
    {
        return std::hypot(p.x, p.y);
    }

    float Dist(Vec3 const& a, Vec3 const& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    // Earthshaker cast at `cast`, centered on Verdan at the origin; the tank at `bot`, solving at `now`.
    Input Scene(Vec3 const& bot, Ms now, Ms cast)
    {
        Input in;
        in.bot = bot;
        in.now = now;
        in.speed = 7.f;
        Hazard h;
        h.id = 1;
        h.shape = Shape::Circle(kReachYd);
        h.poses = { Pose{ 0.f, 0.f, 0.f, 0.f } };
        h.marginYd = kMargin + kDriftYd;
        h.driftYd = kDriftYd;
        h.timing = Solver::MakeInstant(cast + kWindup, Ms(500));
        in.hazards.push_back(h);
        return in;
    }

    // The radial exit (the only one before the fix) is off the floor; the solve and a re-solve 250 ms later, from where
    // the first plan has the tank by then, both run for a spot past the reach, never the tank's own spot.
    void TestWallOnBearing()
    {
        WallOracle oracle;
        Vec3 const start{ kTankYd, 0.f, 0.f };
        Input const first = Scene(start, kNow, kNow);
        Plan const a = Solver::Solve(first, oracle);
        std::printf("solve 1: outcome %d to (%.1f, %.1f), %.1f yd from the center, %.1f yd from the tank\n",
            int(a.outcome), a.target.x, a.target.y, FromCenter(a.target), Dist(a.target, start));
        CHECK(a.outcome != Outcome::Safe);
        CHECK(FromCenter(a.target) > kReachYd);
        CHECK(oracle.OnFloor(a.target));

        // 250 ms on (less the start delay), the tank a little way along the first plan.
        Vec3 moved = start;
        float const step = first.speed * 0.1f;
        if (float const len = Dist(a.target, start); len > step)
            moved = { start.x + (a.target.x - start.x) * step / len, start.y + (a.target.y - start.y) * step / len,
                0.f };
        for (Vec3 const& at : { start, moved })
        {
            Input const again = Scene(at, kNow + Ms(250), kNow);
            Plan const b = Solver::Solve(again, oracle);
            std::printf("re-solve from (%.1f, %.1f): outcome %d to (%.1f, %.1f), %.1f yd from the center, %.1f yd "
                "from the tank\n", at.x, at.y, int(b.outcome), b.target.x, b.target.y, FromCenter(b.target),
                Dist(b.target, at));
            CHECK(b.outcome != Outcome::Safe);
            CHECK(FromCenter(b.target) > kReachYd);
            CHECK(Dist(b.target, at) > 1.f);
            CHECK(oracle.OnFloor(b.target));
        }
    }

    // Open floor: the radial exit still wins (the nearest way out), side exits or not.
    void TestOpenFloorRadial()
    {
        WallOracle oracle;
        oracle.open = true;
        Vec3 const start{ kTankYd, 0.f, 0.f };
        for (Ms now : { kNow, kNow + Ms(250) })
        {
            Plan const p = Solver::Solve(Scene(start, now, kNow), oracle);
            std::printf("open floor at +%lld ms: outcome %d to (%.1f, %.1f)\n", static_cast<long long>((now - kNow)
                .count()), int(p.outcome), p.target.x, p.target.y);
            CHECK(FromCenter(p.target) > kReachYd);
            CHECK(std::fabs(std::atan2(p.target.y, p.target.x)) < 0.05f);
        }

        // Exits alone: the radial first, then the side pairs, all at one radius, nearest first by bearing.
        std::vector<Vec3> exits;
        Input const in = Scene(start, kNow, kNow);
        Solver::Detail::Exits(in.hazards[0], in.hazards[0].poses[0], start, exits, true);
        CHECK(exits.size() == 5);
        if (exits.size() == 5)
        {
            CHECK(std::fabs(exits[0].y) < 0.01f);
            for (Vec3 const& e : exits)
                CHECK_NEAR(FromCenter(e), kReachYd + kMargin + kDriftYd + Solver::Detail::kExitPushYd, 0.01);
            for (std::size_t i = 1; i < exits.size(); ++i)
                CHECK(Dist(exits[i - 1], start) <= Dist(exits[i], start) + 0.01f);
        }

        // A bot on the center keeps its 8 bearings (no side exits there).
        exits.clear();
        Solver::Detail::Exits(in.hazards[0], in.hazards[0].poses[0], Vec3{ 0.f, 0.f, 0.f }, exits, true);
        CHECK(exits.size() == 8);
    }
}

int main()
{
    TestWallOnBearing();
    TestOpenFloorRadial();
    return Report("wc_verdan_exit_test");
}
