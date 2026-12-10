// Standalone tests for the Wailing Caverns CLEAR1 fix (STAGE-CLEAR1-DIAG-ANACONDRA): MustMeet on a Soak. Lady
// Anacondra's dreamer claims one seed at a time (a one-seat 2 yd Soak); a seed in a patch's dream-only rim (R1-Q2 B)
// has its whole stomp circle inside a non-lethal patch Zone, with clean floor 10 yd off. Without the flag the solver's
// Fallback holds the clean spot (the stall: `fallback ... kept 0`, every later seed lost); with MustMeet the claimer
// steps into the circle at its least exposed side. MechanicRef::MustMeet takes a Soak as well as a Stack
// (Judge::MustMeetFits). Build: tests/run.sh.

#include "check.h"
#include "MechanicJudge.h"
#include "MechanicSolver.h"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace BossMechanics;
using Geo::Pose;
using Geo::Vec3;
using Solver::Hazard;
using Solver::Input;
using Solver::Outcome;
using Solver::Plan;
using Solver::Region;
using Ms = std::chrono::milliseconds;

namespace
{
    constexpr float kMargin = 0.75f;            // BossMechanics.Bots.SafetyMarginYd
    constexpr float kSeedYd = 2.f;              // Tune::kSeedStompYd
    constexpr float kPatchYd = 8.f;             // a patch's dream radius (heroic: awake + 5)
    Ms const kNow{ 100000 };

    struct StraightOracle : Solver::PathOracle
    {
        bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
        {
            out = { from, to };
            return true;
        }
    };

    float Dist(Vec3 const& a, Vec3 const& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    // A dream patch: a lasting, non-lethal Zone ticking 20% a second.
    Hazard Patch(float x, float y, bool crossable)
    {
        Hazard h;
        h.id = 1;
        h.shape = Shape::Circle(kPatchYd);
        h.poses = { Pose{ x, y, 0.f, 0.f } };
        h.marginYd = kMargin;
        h.timing = Solver::MakeInterval(kNow - Ms(5000), kNow + Ms(20000));
        h.crossable = crossable;
        return h;
    }

    // Run 4, dream 2: Haron's claimed seed #53 3.6 yd inside patch 5's dream edge, the dreamer on clean floor 10 yd
    // off. The seed at the origin, the patch 3 yd east (its edge 5 yd past the seed's far side, 3 yd past its center).
    Input Scene(bool mustMeet, bool crossable)
    {
        Input in;
        in.bot = { -10.f, 0.f, 0.f };
        in.now = kNow;
        in.speed = 7.f;
        in.hazards.push_back(Patch(3.f, 0.f, crossable));
        Region claim;
        claim.id = 53;
        claim.shape = Shape::Circle(kSeedYd);
        claim.poses = { Pose{ 0.f, 0.f, 0.f, 0.f } };
        claim.marginYd = kMargin;
        claim.from = kNow;
        claim.to = kNow + Ms(60000);
        claim.mustMeet = mustMeet;
        in.regions.push_back(claim);
        return in;
    }

    bool InSeed(Input const& in, Vec3 const& p)
    {
        return Solver::SignedDistance(in.regions[0].shape, in.regions[0].poses[0], p) <= -in.regions[0].marginYd;
    }

    // The scene's premise: the seed's whole circle lies inside the patch by more than its margin.
    void TestPremise()
    {
        Input const in = Scene(false, false);
        for (int i = 0; i < 64; ++i)
        {
            float const a = 6.2831853f * float(i) / 64.f;
            Vec3 const rim{ kSeedYd * std::cos(a), kSeedYd * std::sin(a), 0.f };
            CHECK(Solver::SignedDistance(in.hazards[0].shape, in.hazards[0].poses[0], rim) < -kMargin);
        }
        CHECK(Solver::SignedDistance(in.hazards[0].shape, in.hazards[0].poses[0], in.bot) > kMargin);
    }

    // The API: MustMeet fits a Stack and (since CLEAR1) a Soak, never a decoy or another kind.
    void TestFits()
    {
        CHECK(Judge::MustMeetFits(Kind::Stack, false));
        CHECK(Judge::MustMeetFits(Kind::Soak, false));
        CHECK(!Judge::MustMeetFits(Kind::Soak, true));
        CHECK(!Judge::MustMeetFits(Kind::Stack, true));
        CHECK(!Judge::MustMeetFits(Kind::Zone, false));
        CHECK(!Judge::MustMeetFits(Kind::Spread, false));
        CHECK(!Judge::MustMeetFits(Kind::Bait, false));
    }

    // Without the flag the Fallback holds a clean spot outside the seed (the stall); with it the claimer's plan ends in
    // the seed's circle, on its side away from the patch's center (the least time inside), crossable or not.
    void TestSeedInRim()
    {
        for (int crossable = 0; crossable < 2; ++crossable)
        {
            StraightOracle oracle;
            Input const off = Scene(false, crossable == 1);
            Plan const old = Solver::Solve(off, oracle);
            CHECK(old.outcome == Outcome::Fallback);
            CHECK(!InSeed(off, old.target));

            Input const on = Scene(true, crossable == 1);
            Plan const met = Solver::Solve(on, oracle);
            CHECK(InSeed(on, met.target));
            CHECK(met.target.x < 0.f);
            CHECK(Dist(met.target, on.bot) > 8.f);
            std::printf("crossable %d: flag off holds (%.1f, %.1f), %.1f yd from the seed; flag on goes to (%.1f, "
                "%.1f)\n", crossable, old.target.x, old.target.y, Dist(old.target, {}), met.target.x, met.target.y);
        }
    }

    // A clean seed is taken the same with or without the flag (the flag changes nothing while a clean spot exists).
    void TestCleanSeedUnchanged()
    {
        StraightOracle oracle;
        Input off = Scene(false, false);
        Input on = Scene(true, false);
        off.hazards[0].poses[0].x = 20.f;
        on.hazards[0].poses[0].x = 20.f;
        Plan const a = Solver::Solve(off, oracle);
        Plan const b = Solver::Solve(on, oracle);
        CHECK(a.outcome == Outcome::Move && b.outcome == Outcome::Move);
        CHECK(InSeed(off, a.target) && InSeed(on, b.target));
    }
}

int main()
{
    TestPremise();
    TestFits();
    TestSeedInRim();
    TestCleanSeedUnchanged();
    return Report("wc_seed_must_meet_test");
}
