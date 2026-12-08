// Standalone tests for the Dire Maul build's BM-D3 additions: the clear-line rule and the farthest pick (F65,
// src/MechanicClearLine.h and the solver's ClearLineScore / FarScore / DropCandidates; Guard Slip'kik's Yank GS5) and
// the geometric bait (F56, src/MechanicHide.h FirstOnLane with the plane shadow a Geometric() Hide judges by; Guard
// Mol'dar's pillars, HANDOFF section 7 #20 A and #21 A). Build: tests/run.sh.

#include "check.h"
#include "MechanicClearLine.h"
#include "MechanicDropSpot.h"
#include "MechanicHide.h"
#include "MechanicSolver.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace BossMechanics;
using Geo::Vec3;
using Ms = std::chrono::milliseconds;

namespace
{
    constexpr float kMargin = 0.75f;            // BossMechanics.Bots.SafetyMarginYd
    Ms const kNow{ 100000 };
    Ms const kYankIn{ 16000 };                  // GS5: first at 16 s, then every 18 s

    struct Lcg
    {
        std::uint64_t state = 0x5d1f3ull;

        float Next01()
        {
            state = state * 6364136223846793005ull + 1442695040888963407ull;
            return static_cast<float>(state >> 40) / 16777216.f;
        }

        float Range(float lo, float hi)
        {
            return lo + (hi - lo) * Next01();
        }
    };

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

    Vec3 Polar(Vec3 const& c, float deg, float r)
    {
        float const a = Geo::DegToRad(deg);
        return { c.x + std::cos(a) * r, c.y + std::sin(a) * r, c.z };
    }

    // An armed Ice Trap: a 4 yd mine (GS1), standing until sprung.
    Solver::Hazard Trap(std::uint32_t id, Vec3 const& at)
    {
        Solver::Hazard h;
        h.id = id;
        h.shape = Shape::Circle(4.f);
        h.poses.push_back({ at.x, at.y, at.z, 0.f });
        h.marginYd = kMargin;
        h.timing = Solver::MakeMineArmed(kNow - Ms(1000), Solver::kForever, Ms(0));
        return h;
    }

    // A heroic tripwire (GS3): a persistent 1 yd line from trap a to trap b.
    Solver::Hazard Wire(std::uint32_t id, Vec3 const& a, Vec3 const& b)
    {
        Solver::Hazard h;
        h.id = id;
        h.shape = Shape::Line(Dist(a, b), 1.f);
        h.poses.push_back({ a.x, a.y, a.z, std::atan2(b.y - a.y, b.x - a.x) });
        h.marginYd = kMargin;
        h.timing = Solver::MakeInterval(kNow - Ms(1000), Solver::kForever);
        return h;
    }

    // The carrier at `bot` with the standing Yank line from the boss at `boss` (a 2 yd Line aimed at it, landing at
    // the next Yank; nobody else eligible, so no ally counts) and the rule.
    Solver::Input Carrier(Vec3 const& boss, Vec3 const& bot, bool clear, float lead)
    {
        Solver::Input in;
        in.bot = bot;
        in.now = kNow;
        Solver::Carried c;
        c.id = 900;
        c.shape = Shape::Line(80.f, 2.f);
        c.mode = Solver::Carried::Mode::AimedAtBot;
        c.source = { boss.x, boss.y, boss.z, 0.f };
        c.marginYd = kMargin;
        c.timing = Solver::MakeInstant(kNow + kYankIn, Ms(500));
        in.carried.push_back(c);
        Solver::Drop d;
        d.present = true;
        d.id = c.id;
        d.landAt = c.timing.from;
        d.enterAt = d.landAt - Ms(800);
        d.clearLine = clear;
        d.clearPadYd = ClearLine::kDefaultPadYd;
        d.farLeadYd = lead;
        in.drop = d;
        in.roleSolve = true;
        return in;
    }

    void TestPick()
    {
        Vec3 const boss{ 0.f, 0.f, 0.f };
        std::vector<ClearLine::Who> who{ { 5, { 10.f, 0.f, 0.f } }, { 3, { 0.f, 20.f, 0.f } },
            { 4, { -20.f, 0.f, 0.f } }, { 9, { 3.f, 3.f, 0.f } } };
        // Farthest, ties to the lower guid.
        CHECK(ClearLine::FarthestPick(boss, who) == 3);
        CHECK(ClearLine::FarthestPick(boss, {}) == 0);
        // The stick: the current carrier keeps it within stickYd; a clearly farther player takes it.
        who.push_back({ 7, { 0.f, -22.f, 0.f } });
        CHECK(ClearLine::FarthestPick(boss, who) == 7);
        CHECK(ClearLine::FarthestPick(boss, who, 3, ClearLine::kDefaultStickYd) == 3);
        who.push_back({ 8, { 0.f, -24.f, 0.f } });
        CHECK(ClearLine::FarthestPick(boss, who, 3, ClearLine::kDefaultStickYd) == 8);
        // A current carrier no longer listed (dead, gone) gives the line to the farthest.
        CHECK(ClearLine::FarthestPick(boss, who, 42, ClearLine::kDefaultStickYd) == 8);

        CHECK(ClearLine::CrossCost(0.f) == 0.f);
        CHECK(ClearLine::CrossCost(-1.f) == 0.f);
        CHECK_NEAR(ClearLine::CrossCost(1.f), ClearLine::kCrossBase + ClearLine::kCrossPerYd, 1e-4);
        CHECK_NEAR(ClearLine::CrossCost(99.f), ClearLine::kCrossBase + ClearLine::kCrossPerYd
            * ClearLine::kCrossCapYd, 1e-4);
        // Deepest: a 1 yd circle at (5, 0.4) under the segment (0,0)-(10,0) is reached.
        float const deepest = ClearLine::Deepest({ 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, [](Vec3 const& q)
        {
            return std::hypot(q.x - 5.f, q.y - 0.4f) - 1.f;
        });
        CHECK(deepest < -0.5f);

        CHECK(ClearLine::FarNeed(boss, {}, 2.f) == 0.f);
        CHECK_NEAR(ClearLine::FarNeed(boss, { { 10.f, 0.f, 0.f }, { 0.f, -25.f, 0.f } }, 2.f), 27.f, 1e-4);
        CHECK(ClearLine::FarCost(27.f, 30.f) == 0.f);
        CHECK_NEAR(ClearLine::FarCost(27.f, 25.f), 2.f * ClearLine::kFarPerYd, 1e-4);
        CHECK(ClearLine::FarCost(0.f, 1.f) == 0.f);

        std::vector<Vec3> cands;
        ClearLine::Candidates(boss, { 20.f, 0.f, 3.f }, 0.f, cands);
        CHECK(cands.size() == std::size(ClearLine::kCandidateTurnsDeg) * std::size(ClearLine::kCandidateOutYd));
        CHECK_NEAR(cands[0].x, 20.f, 1e-4);
        CHECK(cands[0].z == 3.f);
        cands.clear();
        ClearLine::Candidates(boss, { 20.f, 0.f, 0.f }, 30.f, cands);   // KeepFarthest: out to the need
        CHECK_NEAR(cands[0].x, 30.f, 1e-4);
    }

    void TestScore()
    {
        Vec3 const boss{ 0.f, 0.f, 0.f };
        Solver::Input in = Carrier(boss, { 25.f, 0.f, 0.f }, true, 0.f);
        // A trap on the line at 12 yd: crossed. One off it by 8 yd: clear.
        in.hazards.push_back(Trap(1, { 12.f, 0.5f, 0.f }));
        in.hazards.push_back(Trap(2, { 12.f, -9.f, 0.f }));
        float const crossed = Solver::Detail::ClearLineScore(in, in.bot);
        CHECK(crossed >= ClearLine::kCrossBase);
        CHECK(crossed < 2.f * ClearLine::kCrossBase);
        CHECK(Solver::Detail::DropScore(in, in.bot) >= ClearLine::kCrossBase);
        // Turned 40 degrees, the line misses both.
        CHECK(Solver::Detail::ClearLineScore(in, Polar(boss, 40.f, 25.f)) == 0.f);
        // Off, the term is gone.
        in.drop.clearLine = false;
        CHECK(Solver::Detail::DropScore(in, in.bot) == 0.f);
        in.drop.clearLine = true;

        // What counts: an instant hit no (the Charge lane), another player's shape no, a front no, a hazard gone before
        // the Yank no, one holding the boss no (no bearing clears it); a wire yes.
        Solver::Input only = Carrier(boss, { 25.f, 0.f, 0.f }, true, 0.f);
        Solver::Hazard instant = Trap(3, { 12.f, 0.f, 0.f });
        instant.timing = Solver::MakeInstant(kNow + Ms(2000), Ms(500));
        only.hazards.push_back(instant);
        Solver::Hazard synth = Trap(4, { 12.f, 0.f, 0.f });
        synth.synthetic = true;
        only.hazards.push_back(synth);
        Solver::Hazard front = Trap(5, { 12.f, 0.f, 0.f });
        front.front = true;
        only.hazards.push_back(front);
        Solver::Hazard gone = Trap(6, { 12.f, 0.f, 0.f });
        gone.timing = Solver::MakeInterval(kNow - Ms(1000), kNow + Ms(5000));
        only.hazards.push_back(gone);
        only.hazards.push_back(Trap(7, { 1.f, 0.f, 0.f }));
        CHECK(Solver::Detail::ClearLineScore(only, only.bot) == 0.f);
        // A wire across the line (heroic tripwire) between two traps well off it.
        only.hazards.push_back(Wire(8, { 15.f, 12.f, 0.f }, { 15.f, -12.f, 0.f }));
        CHECK(Solver::Detail::ClearLineScore(only, only.bot) >= ClearLine::kCrossBase);
        // An arming trap (thrown, 2 s to arm) counts: it is there at the Yank.
        Solver::Input arming = Carrier(boss, { 25.f, 0.f, 0.f }, true, 0.f);
        Solver::Hazard fresh = Trap(9, { 12.f, 0.f, 0.f });
        fresh.timing = Solver::MakeMineArming(kNow + Ms(2000), Solver::kForever, Ms(0));
        arming.hazards.push_back(fresh);
        CHECK(Solver::Detail::ClearLineScore(arming, arming.bot) >= ClearLine::kCrossBase);

        // KeepFarthest: another member at 28 yd; the carrier at 25 pays for the 5 yd short of 28 + 2.
        Solver::Input far = Carrier(boss, { 25.f, 0.f, 0.f }, false, ClearLine::kDefaultLeadYd);
        far.standing.push_back({ 0.f, 28.f, 0.f });
        far.standing.push_back({ -5.f, 5.f, 0.f });
        CHECK_NEAR(Solver::Detail::FarScore(far, far.bot), 5.f * ClearLine::kFarPerYd, 1e-3);
        CHECK(Solver::Detail::FarScore(far, { 31.f, 0.f, 0.f }) == 0.f);
        // With the rule off, no cost.
        far.drop.farLeadYd = 0.f;
        CHECK(Solver::Detail::DropScore(far, far.bot) == 0.f);
    }

    void TestSolve()
    {
        Vec3 const boss{ 0.f, 0.f, 0.f };
        StraightOracle oracle;
        // One trap on the line: the role solve walks the carrier round to a clear bearing at its distance.
        Solver::Input in = Carrier(boss, { 25.f, 0.f, 0.f }, true, 0.f);
        in.hazards.push_back(Trap(1, { 12.f, 0.f, 0.f }));
        std::vector<Vec3> offered;
        Solver::Detail::DropCandidates(in, offered);
        CHECK(offered.size() >= std::size(ClearLine::kCandidateTurnsDeg));
        Solver::Plan const plan = Solver::Solve(in, oracle);
        CHECK(plan.outcome == Solver::Outcome::Move);
        CHECK(Solver::Detail::ClearLineScore(in, plan.target) == 0.f);
        CHECK(Dist(boss, plan.target) >= 24.f);
        std::printf("  one trap: walked %.1f yd to a clear line (bearing %.0f)\n", Dist(in.bot, plan.target),
            Geo::RadToDeg(std::atan2(plan.target.y, plan.target.x)));

        // Clear already: it holds (no candidate beats its own spot).
        Solver::Input clear = Carrier(boss, { 25.f, 0.f, 0.f }, true, 0.f);
        clear.hazards.push_back(Trap(1, { 12.f, -10.f, 0.f }));
        Solver::Plan const stay = Solver::Solve(clear, oracle);
        CHECK(stay.outcome == Solver::Outcome::Safe || Dist(stay.target, clear.bot) < 1.f);

        // KeepFarthest: another member at 28 yd; the carrier ends at least that far out.
        Solver::Input far = Carrier(boss, { 25.f, 0.f, 0.f }, true, ClearLine::kDefaultLeadYd);
        far.standing.push_back({ 0.f, 28.f, 0.f });
        Solver::Plan const out = Solver::Solve(far, oracle);
        CHECK(Dist(boss, out.target) >= 28.f);
        std::printf("  keep farthest: %.1f yd from the boss (the next member at 28)\n", Dist(boss, out.target));
    }

    // A model of Slip'kik's floor: the boss at the center, the carrier 22-30 yd out on a random bearing, 3-9 traps 6-30
    // yd from the boss (none on the boss or the carrier), heroic: each new trap wired to the nearest within 25 yd.
    // Every carrier whose line is crossed solves; the line must come clear wherever a clear spot round the boss at its
    // distance exists among the rule's candidates (the solver's walk limits aside), and never get worse.
    void TestModel(bool heroic)
    {
        Lcg rng;
        StraightOracle oracle;
        Vec3 const boss{ 0.f, 0.f, 0.f };
        std::uint32_t crossed = 0;
        std::uint32_t fixable = 0;
        std::uint32_t fixed = 0;
        std::uint32_t worse = 0;
        for (int trial = 0; trial < 300; ++trial)
        {
            Vec3 const bot = Polar(boss, rng.Range(0.f, 360.f), rng.Range(22.f, 30.f));
            Solver::Input in = Carrier(boss, bot, true, 0.f);
            std::vector<Vec3> traps;
            std::uint32_t const n = 3 + static_cast<std::uint32_t>(rng.Range(0.f, 7.f));
            for (std::uint32_t t = 0; t < n; ++t)
            {
                Vec3 p = Polar(boss, rng.Range(0.f, 360.f), rng.Range(6.f, 30.f));
                if (Dist(p, bot) < 4.f + kMargin + 1.f)
                    continue;
                std::uint32_t const id = 10 + t;
                in.hazards.push_back(Trap(id, p));
                if (heroic)
                {
                    float best = 25.f;
                    Vec3 const* near = nullptr;
                    for (Vec3 const& q : traps)
                        if (Dist(p, q) <= best)
                        {
                            best = Dist(p, q);
                            near = &q;
                        }
                    if (near)
                        in.hazards.push_back(Wire(100 + id, p, *near));
                }
                traps.push_back(p);
            }
            float const before = Solver::Detail::ClearLineScore(in, bot);
            auto inHazard = [&in](Vec3 const& q)
            {
                for (Solver::Hazard const& h : in.hazards)
                    if (Solver::Detail::MinSd(h.shape, h.poses, q) < h.marginYd)
                        return true;
                return false;
            };
            // A wire drawn through the carrier: it steps off the wire first (a dodge, not this rule's business).
            if (before <= 0.f || inHazard(bot))
                continue;
            ++crossed;
            std::vector<Vec3> cands;
            Solver::Detail::DropCandidates(in, cands);
            // A clear candidate the straight walk reaches without entering a hazard (the test's oracle walks
            // straight; in game the route search also walks round the web).
            bool any = false;
            for (Vec3 const& c : cands)
            {
                if (Solver::Detail::ClearLineScore(in, c) > 0.f)
                    continue;
                bool blocked = false;
                float const len = Dist(bot, c);
                for (float u = 0.f; u <= len && !blocked; u += 0.5f)
                    blocked = inHazard({ bot.x + (c.x - bot.x) * u / len, bot.y + (c.y - bot.y) * u / len, 0.f });
                any = any || (!blocked && !inHazard(c));
            }
            Solver::Plan const plan = Solver::Solve(in, oracle);
            float const after = Solver::Detail::ClearLineScore(in, plan.target);
            if (after > before)
                ++worse;
            if (any)
            {
                ++fixable;
                if (after == 0.f)
                    ++fixed;
            }
        }
        std::printf("  %s model: %u of 300 lines crossed, %u with a clear candidate, %u cleared by the solve, %u "
            "worse\n", heroic ? "heroic (wires)" : "normal", crossed, fixable, fixed, worse);
        CHECK(crossed > 30);
        CHECK(worse == 0);
        CHECK(fixed * 100 >= fixable * 90);
    }

    // Mol'dar's pit (section 7 #20 A): six pillars on a 20 yd ring centered at (404.7, -3.2), the first at bearing 30;
    // Mol'dar near his spot (410.7, -3.2). For a marked player anywhere in the pit, the geometric bait places them
    // behind the nearest pillar's plane shadow, and his 6 yd Charge lane to that spot runs into a pillar (FirstOnLane).
    void TestBait()
    {
        Vec3 const ring{ 404.7f, -3.2f, 0.f };
        std::vector<Hide::Blocker> pillars;
        for (int i = 0; i < 6; ++i)
            pillars.push_back({ Polar(ring, 30.f + 60.f * static_cast<float>(i), 20.f), 1.5f });
        CHECK_NEAR(pillars[0].c.x, 422.0f, 0.05);
        CHECK_NEAR(pillars[0].c.y, 6.8f, 0.05);

        // The lane judge on its own.
        Vec3 const moldar{ 410.7f, -3.2f, 0.f };
        Vec3 const behind0 = Hide::SpotBehind(moldar, pillars[0], Hide::kDefaultBehindYd, 0.f);
        CHECK(Hide::FirstOnLane(moldar, behind0, pillars, 3.f) == 0);
        CHECK(Hide::FirstOnLane(moldar, moldar, pillars, 3.f) == Hide::kNoBlocker);
        // Short of the pillar: no hit; a lane passing 4 yd off its center hits only with the 3 yd half width.
        CHECK(Hide::FirstOnLane(moldar, Polar(moldar, 0.f, 5.f), pillars, 3.f) == Hide::kNoBlocker);
        Hide::Blocker const lone{ { 20.f, 4.f, 0.f }, 1.5f };
        CHECK(Hide::FirstOnLane({ 0.f, 0.f, 0.f }, { 40.f, 0.f, 0.f }, { lone }, 3.f) == 0);
        CHECK(Hide::FirstOnLane({ 0.f, 0.f, 0.f }, { 40.f, 0.f, 0.f }, { lone }, 2.f) == Hide::kNoBlocker);
        // Behind the source: no hit. Two on the lane: the nearer.
        CHECK(Hide::FirstOnLane({ 0.f, 0.f, 0.f }, { -40.f, 0.f, 0.f }, { lone }, 3.f) == Hide::kNoBlocker);
        std::vector<Hide::Blocker> two{ { { 30.f, 0.f, 0.f }, 1.5f }, { { 15.f, 1.f, 0.f }, 1.5f } };
        CHECK(Hide::FirstOnLane({ 0.f, 0.f, 0.f }, { 40.f, 0.f, 0.f }, two, 3.f) == 1);
        // A source standing in a footprint never hits that one.
        CHECK(Hide::FirstOnLane({ 15.f, 1.f, 0.f }, { 40.f, 0.f, 0.f }, two, 3.f) == 0);

        // Shadow implies lane, at any half width: random sources and points.
        Lcg rng;
        std::uint32_t shadowed = 0;
        std::uint32_t laneMisses = 0;
        for (int i = 0; i < 4000; ++i)
        {
            Vec3 const src = Polar(ring, rng.Range(0.f, 360.f), rng.Range(0.f, 14.f));
            Vec3 const p = Polar(ring, rng.Range(0.f, 360.f), rng.Range(0.f, 32.f));
            if (!Hide::InAnyShadow2d(src, pillars, p))
                continue;
            ++shadowed;
            if (Hide::FirstOnLane(src, p, pillars, 0.f) == Hide::kNoBlocker)
                ++laneMisses;
        }
        CHECK(shadowed > 100);
        CHECK(laneMisses == 0);

        // The placement: one marked player (the bait's Eligible carriers) from anywhere in the pit, Mol'dar wandering
        // up to 6 yd off his spot. The spot is Good (in a shadow), behind the pillar with the shortest walk, and the
        // lane to it hits a pillar.
        std::uint32_t placed = 0;
        std::uint32_t good = 0;
        std::uint32_t hits = 0;
        std::uint32_t nearest = 0;
        float worstWalk = 0.f;
        for (int i = 0; i < 500; ++i)
        {
            Vec3 const src = Polar(moldar, rng.Range(0.f, 360.f), rng.Range(0.f, 6.f));
            Vec3 const who = Polar(ring, rng.Range(0.f, 360.f), rng.Range(4.f, 26.f));
            std::vector<Hide::Seeker> seekers{ { 1, who } };
            Hide::Params params;
            std::vector<Hide::Placement> const out = Hide::Assign(src, pillars, seekers, params,
                Hide::PlaneBadness(src, pillars));
            CHECK(out.size() == 1);
            if (out.front().blocker == Hide::kNoBlocker)
                continue;
            ++placed;
            Hide::Placement const& pl = out.front();
            if (pl.badness == Hide::SpotBadness::Good)
                ++good;
            if (Hide::FirstOnLane(src, pl.spot, pillars, 3.f) != Hide::kNoBlocker)
                ++hits;
            float walk = Dist(who, pl.spot);
            float bestWalk = walk;
            for (Hide::Blocker const& b : pillars)
                bestWalk = std::min(bestWalk, Dist(who, Hide::SpotBehind(src, b, params.behindYd, 0.f)));
            if (walk <= bestWalk + 0.01f)
                ++nearest;
            worstWalk = std::max(worstWalk, walk);
        }
        std::printf("  bait: %u of 500 placed, %u in a shadow, %u charged into a pillar, %u behind the nearest; the "
            "longest walk %.1f yd\n", placed, good, hits, nearest, worstWalk);
        CHECK(placed == 500);
        CHECK(good == 500);
        CHECK(hits == 500);
        CHECK(nearest == 500);
    }
}

int main()
{
    TestPick();
    TestScore();
    TestSolve();
    TestModel(false);
    TestModel(true);
    TestBait();
    return Report("clear_line_test");
}
