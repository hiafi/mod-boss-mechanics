// Standalone tests for the Gnomeregan heroic Thermaplugg fix A (gnomeregan-build STAGE-HEROIC-12 DIAG, R13 review): a
// Stack that must be met (Solver::Region::mustMeet, MechanicRef::MustMeet) outranks hazard exposure in the solver's
// Fallback (src/MechanicSolver.h Solve, step 4). The scene is r12's second Big One: the 8 yd stack disc on the room's
// center under an Incendiary fire patch 4.8 yd off it and armed mine triggers (500 ms grace), the bots 11-26 yd out.
// R13: a plate claimer (B1) and a RunOut carrier (S2) solve as without the flag; the walk in never sets a mine off
// (S1), checked on a re-solved walk with the mines' own grace (S3).
// Build: tests/run.sh.

#include "check.h"
#include "MechanicRoute.h"
#include "MechanicSolver.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace BossMechanics;
using Geo::Pose;
using Geo::Vec3;
using Solver::Ally;
using Solver::Carried;
using Solver::Hazard;
using Solver::Input;
using Solver::Outcome;
using Solver::Plan;
using Solver::Region;
using Ms = std::chrono::milliseconds;

namespace
{
    constexpr float kMargin = 0.75f;            // BossMechanics.Bots.SafetyMarginYd
    constexpr float kStackYd = 8.f;             // Tune::kBigOneYd
    constexpr float kFireYd = 8.f;              // Tune::kFirePatchYd
    constexpr float kMineTriggerYd = 3.f;       // Tune::kMineTriggerYd
    constexpr std::int64_t kMineGraceMs = 500;  // Tune::kMineGraceMs
    constexpr std::int64_t kBlastInMs = 7000;   // the Big One's walk still to go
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

    bool SamePoint(Vec3 const& a, Vec3 const& b)
    {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    }

    Hazard Fire(float x, float y)
    {
        Hazard h;
        h.id = 1;
        h.shape = Shape::Circle(kFireYd);
        h.poses = { Pose{ x, y, 0.f, 0.f } };
        h.marginYd = kMargin;
        h.timing = Solver::MakeInterval(kNow - Ms(1000), kNow + Ms(20000));
        h.crossable = true;
        return h;
    }

    // An armed mine (the view's MineArmed: crossing allowed under its grace).
    Hazard Mine(std::uint32_t id, float x, float y)
    {
        Hazard h;
        h.id = id;
        h.shape = Shape::Circle(kMineTriggerYd);
        h.poses = { Pose{ x, y, 0.f, 0.f } };
        h.marginYd = kMargin;
        h.timing = Solver::MakeMineArmed(kNow - Ms(5000), kNow + Ms(60000), Ms(kMineGraceMs));
        return h;
    }

    std::array<Vec3, 4> const kMines{ { { -3.4f, 0.f, 0.f }, { -2.7f, 4.7f, 0.f }, { -7.f, 0.f, 0.f },
        { -3.f, -5.2f, 0.f } } };

    // r12 at 116-123 s, the room's center at the origin: the fire patch laid at 115.3 s 4.8 yd off the center (20 s),
    // and the mine triggers inside and round the disc (r12 had three within 7 yd: 3.4, 5.4 and 7.0; a fourth at 6 yd
    // closes the strip the fire leaves, so nothing in the disc is clean at the margins).
    Input Scene(Vec3 bot, bool mustMeet)
    {
        Input in;
        in.bot = bot;
        in.now = kNow;
        in.speed = 7.f;
        in.hazards.push_back(Fire(4.8f, 0.f));
        std::uint32_t id = 10;
        for (Vec3 const& m : kMines)
            in.hazards.push_back(Mine(id++, m.x, m.y));
        Region r;
        r.id = 472;
        r.shape = Shape::Circle(kStackYd);
        r.poses = { Pose{ 0.f, 0.f, 0.f, 0.f } };
        r.marginYd = kMargin;
        r.from = kNow + Ms(kBlastInMs);
        r.to = r.from;
        r.mustMeet = mustMeet;
        in.regions.push_back(r);
        return in;
    }

    bool InDisc(Input const& in, Vec3 const& p)
    {
        return Solver::SignedDistance(in.regions[0].shape, in.regions[0].poses[0], p) <= -in.regions[0].marginYd;
    }

    bool InAnyMine(Vec3 const& p)
    {
        return std::any_of(kMines.begin(), kMines.end(), [&p](Vec3 const& m) { return Dist(m, p) <= kMineTriggerYd; });
    }

    // The scene's premise: no spot in the disc clears every hazard by its margin (a 0.1 yd grid).
    void TestPremise()
    {
        Input const in = Scene({ 5.f, -21.6f, 0.f }, false);
        std::uint32_t inDisc = 0;
        std::uint32_t clean = 0;
        for (int i = -80; i <= 80; ++i)
            for (int j = -80; j <= 80; ++j)
            {
                Vec3 const p{ i * 0.1f, j * 0.1f, 0.f };
                if (!InDisc(in, p))
                    continue;
                ++inDisc;
                bool ok = true;
                for (Hazard const& h : in.hazards)
                    ok = ok && Solver::SignedDistance(h.shape, h.poses[0], p) > h.marginYd;
                clean += ok ? 1 : 0;
            }
        CHECK(inDisc > 1000);
        CHECK(clean == 0);
    }

    // The five r12 bots at the blast (Haron, Klitko, Nadelania, Ushun, Silrynn), 11-26 yd from the center.
    std::array<Vec3, 5> const kBots{ { { 5.05f, -21.6f, 0.f }, { 20.75f, 14.f, 0.f }, { 3.75f, -25.2f, 0.f },
        { -7.35f, -8.2f, 0.f }, { -9.15f, -9.6f, 0.f } } };

    // Without the flag the Fallback of c3eaa09 holds a hazard-free spot outside the disc; with it the bot's first plan
    // ends inside the disc, off every mine trigger.
    void TestBigOneScene()
    {
        for (Vec3 const& bot : kBots)
        {
            StraightOracle oracle;
            Input const off = Scene(bot, false);
            Plan const old = Solver::Solve(off, oracle);
            CHECK(old.outcome == Outcome::Fallback);
            CHECK(!InDisc(off, old.target));
            CHECK(old.violated >= 1);

            Input const on = Scene(bot, true);
            Plan const met = Solver::Solve(on, oracle);
            CHECK(met.outcome == Outcome::Fallback);
            CHECK(InDisc(on, met.target));
            CHECK(!InAnyMine(met.target));
            CHECK(Dist(met.target, bot) > 3.f);
            CHECK(met.violated == 0);

            // The region route (MechanicBotBrain RunRegionRoute) finds no clean goal in this disc (r12: "none" for
            // Klitko and Nadelania); with the flag the Fallback itself is the move into it.
            Solver::RouteParams rp;
            CHECK(Solver::RegionRoute(on, oracle, rp).outcome != Outcome::Move);
        }
    }

    struct WalkResult
    {
        Vec3 end;
        std::int64_t worstDwellMs = 0;      // the longest continuous stay in one trigger (50 ms steps)
        float nearestExtraYd = 1e9f;        // the closest it came to the first extra mine's center
    };

    // A bot walks its plan from `start`, re-solved every 250 ms as a hot Fallback is on every view rebuild, until the
    // blast, in the r12 scene plus `extra` armed mines.
    WalkResult Walk(Vec3 start, std::vector<Vec3> const& extra, bool mustMeet)
    {
        std::vector<Vec3> mines(kMines.begin(), kMines.end());
        mines.insert(mines.end(), extra.begin(), extra.end());
        WalkResult res;
        Vec3 bot = start;
        std::vector<std::int64_t> dwell(mines.size(), 0);
        for (std::int64_t t = 0; t < kBlastInMs; t += 250)
        {
            StraightOracle oracle;
            Input in = Scene(bot, mustMeet);
            std::uint32_t id = 30;
            for (Vec3 const& m : extra)
                in.hazards.push_back(Mine(id++, m.x, m.y));
            in.now = kNow + Ms(t);
            Plan const plan = Solver::Solve(in, oracle);
            std::vector<Vec3> const& path = plan.path;
            std::size_t leg = 1;
            for (std::int64_t sub = 0; sub < 250; sub += 50)
            {
                float step = in.speed * 0.05f;
                while (step > 0.f && leg < path.size())
                {
                    float const left = Dist(bot, path[leg]);
                    if (left <= step)
                    {
                        bot = path[leg++];
                        step -= left;
                        continue;
                    }
                    bot.x += (path[leg].x - bot.x) * step / left;
                    bot.y += (path[leg].y - bot.y) * step / left;
                    step = 0.f;
                }
                for (std::size_t m = 0; m < mines.size(); ++m)
                {
                    dwell[m] = Dist(mines[m], bot) <= kMineTriggerYd ? dwell[m] + 50 : 0;
                    res.worstDwellMs = std::max(res.worstDwellMs, dwell[m]);
                }
                if (!extra.empty())
                    res.nearestExtraYd = std::min(res.nearestExtraYd, Dist(extra.front(), bot));
            }
        }
        res.end = bot;
        return res;
    }

    // R13 S1 and S3: each r12 bot's re-solved walk: no mine trigger ever holds it its grace (500 ms), and it is in
    // the disc at the blast.
    void TestWalkInSetsNoMineOff()
    {
        for (Vec3 const& start : kBots)
        {
            WalkResult const w = Walk(start, {}, true);
            CHECK(w.worstDwellMs < kMineGraceMs);
            CHECK(InDisc(Scene(w.end, true), w.end));
            std::printf("walk from (%.1f, %.1f): at the blast (%.1f, %.1f), %.1f yd from the center, longest mine "
                "dwell %lld ms\n", start.x, start.y, w.end.x, w.end.y, Dist(w.end, {}),
                static_cast<long long>(w.worstDwellMs));
        }
    }

    // RF13 S1-b: a bot 0.6-1 yd inside an armed trigger that lies between it and the disc steps out first (the start
    // trigger is exempt while the walk leaves it) instead of crossing the mine to the disc: it never goes deeper, and
    // never stays its grace. Every straight way in from behind this mine crosses it, so it then waits outside (user
    // ruling: a bot whose every way in would set a mine off waits). Flag off it steps out too.
    void TestStartInMineStepsOut()
    {
        for (float const depth : { 0.6f, 0.8f, 1.f })
        {
            Vec3 const mine{ 1.f, -13.f, 0.f };
            Vec3 const start{ 1.f, -13.f - (kMineTriggerYd - depth), 0.f };
            CHECK(Dist(start, mine) < kMineTriggerYd);
            WalkResult const on = Walk(start, { mine }, true);
            WalkResult const off = Walk(start, { mine }, false);
            CHECK(on.worstDwellMs < kMineGraceMs);
            CHECK(off.worstDwellMs < kMineGraceMs);
            CHECK(on.nearestExtraYd >= Dist(start, mine) - 0.05f);
            CHECK(on.end.y < mine.y - kMineTriggerYd);   // out behind the mine, not across it
            std::printf("start %.1f yd inside a trigger: flag on longest dwell %lld ms, at the blast %.1f yd from the "
                "center; flag off %lld ms\n", depth, static_cast<long long>(on.worstDwellMs), Dist(on.end, {}),
                static_cast<long long>(off.worstDwellMs));
        }
    }

    // R13 B1: a plate claimer while a Big One walks has the plate's claim region and the Stack, both hard and live. It
    // solves exactly as without the flag (c3eaa09: to the plate), with and without fire in the disc, until GN2 D drops
    // its claim; then the Stack is its only region and MustMeet applies.
    void TestPlateClaimerKeepsPlate()
    {
        struct Case
        {
            Vec3 bot;
            Vec3 bomb;
            bool fire;
        };
        Vec3 const plate{ -15.f, 20.f, 0.f };
        // The R13 probe's scenes where c3eaa09 takes the plate: 6 yd from it, and 3 yd from it with fire in the disc.
        std::array<Case, 2> const cases{ { { { -10.f, 16.f, 0.f }, { 0.f, -20.f, 0.f }, false },
            { { -13.f, 17.5f, 0.f }, { 0.f, -10.f, 0.f }, true } } };
        for (Case const& c : cases)
        {
            Plan plans[2];
            Input ins[2];
            for (int flag = 0; flag < 2; ++flag)
            {
                Input in;
                in.bot = c.bot;
                in.now = kNow;
                in.speed = 7.f;
                if (c.fire)
                    in.hazards.push_back(Fire(c.bomb.x + 4.f, c.bomb.y));
                Region stack;
                stack.id = 472;
                stack.shape = Shape::Circle(kStackYd);
                stack.poses = { Pose{ c.bomb.x, c.bomb.y, 0.f, 1.5708f }, Pose{ c.bomb.x, c.bomb.y + 1.5f, 0.f,
                    1.5708f } };
                stack.marginYd = kMargin;
                stack.from = kNow + Ms(kBlastInMs);
                stack.to = stack.from;
                stack.mustMeet = flag == 1;
                in.regions.push_back(stack);
                Region claim;
                claim.id = 71;
                claim.shape = Shape::Circle(3.f);
                claim.poses = { Pose{ plate.x, plate.y, 0.f, 0.f } };
                claim.marginYd = kMargin;
                claim.from = kNow;
                claim.to = kNow + Ms(60000);
                in.regions.push_back(claim);
                StraightOracle oracle;
                plans[flag] = Solver::Solve(in, oracle);
                ins[flag] = in;
            }
            CHECK(plans[0].outcome == plans[1].outcome);
            CHECK(SamePoint(plans[0].target, plans[1].target));
            CHECK(plans[0].path.size() == plans[1].path.size());
            CHECK(Dist(plans[1].target, plate) < 3.f);
            // GN2 D drops the claim 5 s before the blast: the Stack alone, and the flagged bot heads for the disc.
            Input alone = ins[1];
            alone.regions.pop_back();
            StraightOracle oracle;
            Plan const p = Solver::Solve(alone, oracle);
            CHECK(Dist(p.target, c.bomb) < kStackYd);
        }
    }

    // R13 S2: a bot carrying a live RunOut (a Sticky, a bomb mark) is not subject to MustMeet: it solves exactly as
    // without the flag, even with its only ally off-center, where a spot in the disc would clear the ally (the old
    // reading sent it in). Once its shape's window is over, it goes in.
    void TestCarrierKeepsAway()
    {
        Vec3 const bot{ 5.05f, -21.6f, 0.f };
        Plan plans[2];
        for (int flag = 0; flag < 2; ++flag)
        {
            StraightOracle oracle;
            Input in = Scene(bot, flag == 1);
            Ally a;
            a.guid = 2;
            a.p = { -5.f, 0.f, 0.f };   // west of the disc: its east half is 8.5 yd and more from it
            in.allies.push_back(a);
            Carried c;
            c.id = 20;
            c.shape = Shape::Circle(8.f);
            c.marginYd = 0.5f;
            c.timing = Solver::MakeInterval(kNow - Ms(2000), kNow + Ms(kBlastInMs + 1000));
            c.allies = { 0 };
            in.carried.push_back(c);
            // The premise: a spot in the disc clears the ally (the old reading's way in).
            CHECK(InDisc(in, { 5.f, -4.f, 0.f }) && Dist({ 5.f, -4.f, 0.f }, a.p) > 8.5f);
            plans[flag] = Solver::Solve(in, oracle);
            CHECK(!InDisc(in, plans[flag].target));
        }
        CHECK(plans[0].outcome == plans[1].outcome && SamePoint(plans[0].target, plans[1].target));

        StraightOracle oracle;
        Input over = Scene(bot, true);
        Carried c;
        c.id = 20;
        c.shape = Shape::Circle(8.f);
        c.marginYd = 0.5f;
        c.timing = Solver::MakeInterval(kNow - Ms(6000), kNow - Ms(1000));
        over.carried.push_back(c);
        CHECK(InDisc(over, Solver::Solve(over, oracle).target));
    }

    // A bot already in the disc, standing in the fire patch's edge: without the flag it leaves the disc for a
    // hazard-free spot; with it, it stays in the disc and steps off the fire's real hitbox.
    void TestInsideStaysInside()
    {
        Vec3 const bot{ 0.5f, -6.f, 0.f };
        StraightOracle oracle;
        Input const off = Scene(bot, false);
        Input const on = Scene(bot, true);
        CHECK(InDisc(on, bot) && Solver::SignedDistance(on.hazards[0].shape, on.hazards[0].poses[0], bot) < 0.f);
        Plan const a = Solver::Solve(off, oracle);
        Plan const b = Solver::Solve(on, oracle);
        CHECK(a.outcome == Outcome::Fallback && !InDisc(off, a.target));
        CHECK(b.outcome == Outcome::Fallback && InDisc(on, b.target) && !InAnyMine(b.target));
        CHECK(Solver::SignedDistance(on.hazards[0].shape, on.hazards[0].poses[0], b.target) > 0.f);
    }

    // A clean spot in the disc is a Move (no Fallback), with or without the flag. The flag's extra candidates (the
    // disc's grid and edge) may pick another clean spot in it.
    void TestCleanSpotUnchanged()
    {
        Vec3 const bot{ 5.05f, -21.6f, 0.f };
        StraightOracle oracle;
        Input off = Scene(bot, false);
        Input on = Scene(bot, true);
        off.hazards.resize(1);      // the fire patch only: the disc's west side is clean
        on.hazards.resize(1);
        Plan const a = Solver::Solve(off, oracle);
        Plan const b = Solver::Solve(on, oracle);
        CHECK(a.outcome == Outcome::Move && b.outcome == Outcome::Move);
        CHECK(InDisc(off, a.target) && InDisc(on, b.target));
        CHECK(Solver::SignedDistance(on.hazards[0].shape, on.hazards[0].poses[0], b.target) > kMargin);
    }
}

int main()
{
    TestPremise();
    TestBigOneScene();
    TestWalkInSetsNoMineOff();
    TestStartInMineStepsOut();
    TestPlateClaimerKeepsPlate();
    TestCarrierKeepsAway();
    TestInsideStaysInside();
    TestCleanSpotUnchanged();
    return Report("gnomer_must_meet_test");
}
