// Standalone tests for the Maraudon BM-MA1 additions (HANDOFF §3.4; FF §5.2, §5.4, §5.5):
// - F66 LaneBuilder::Pattern's pure rules (PatternLanes, PatternClosedFromOpen in src/MechanicMath.h) and a solve on
//   the lane set it makes (Landslide's five 13.4 yd lanes, open 1+4 / 2+4 / 2+5 of the design, the heroic second axis);
// - F39 the claim window (ViewRules::ClaimWindowOpenAt / ClaimWindowEnd in src/MechanicViewRules.h, Solver::
//   LiftForClaim / UnliftClaims in src/MechanicSolver.h) and a step-by-step model of one claimer through Vyletongue's
//   Barrage (B12: keeps out, steps in for the last 1.5 s, steps out after), the view's pass order included;
// - F87 PreferUnit is view glue only (the live position becomes a plain Solver::DropCircle): checked here as a drop on
//   a moving point (the solver prefers the spot wherever it now is).
// Build: tests/run.sh (alias `mara`).

#include "check.h"
#include "MechanicDropSpot.h"
#include "MechanicMath.h"
#include "MechanicSolver.h"
#include "MechanicViewRules.h"
#include <algorithm>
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
    Ms const kNow{ 200000 };

    struct StraightOracle : Solver::PathOracle
    {
        bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
        {
            out = { from, to };
            return true;
        }
    };

    Input MakeInput(Vec3 bot, Ms now = kNow)
    {
        Input in;
        in.bot = bot;
        in.now = now;
        in.speed = 7.f;
        return in;
    }

    bool InsideCircle(Vec3 const& c, float r, Vec3 const& p)
    {
        return std::hypot(p.x - c.x, p.y - c.y) < r;
    }

    // ----------------------------------------------------------------------------------------------------------
    // F66: PatternLanes
    // ----------------------------------------------------------------------------------------------------------

    void TestPatternLanes()
    {
        // Landslide: five 13.4 yd lanes over a 67 yd span, open 1+4 of the design (0-based 0 and 3).
        std::vector<std::uint32_t> const closed = PatternClosedFromOpen(5, { 0, 3 });
        CHECK((closed == std::vector<std::uint32_t>{ 1, 2, 4 }));
        CHECK((PatternClosedFromOpen(5, { 1, 3 }) == std::vector<std::uint32_t>{ 0, 2, 4 }));
        CHECK((PatternClosedFromOpen(5, { 1, 4 }) == std::vector<std::uint32_t>{ 0, 2, 3 }));
        CHECK(PatternClosedFromOpen(3, { 0, 1, 2 }).empty());
        CHECK(PatternClosedFromOpen(3, {}).size() == 3);

        PatternReport rep;
        std::vector<TiledLane> const lanes = PatternLanes(67.f, Axis::X, 5, 13.4f, 0.f, closed, &rep);
        CHECK(lanes.size() == 5);
        CHECK(rep.clipped == 0 && rep.dropped == 0 && rep.badIndices == 0);
        for (std::uint32_t i = 0; i < lanes.size(); ++i)
        {
            CHECK(lanes[i].index == i);
            CHECK(lanes[i].rect.axis == Axis::X);
            CHECK_NEAR(lanes[i].rect.offset, 13.4f * static_cast<float>(i), 1e-4);
            CHECK_NEAR(lanes[i].rect.width, 13.4f, 1e-4);
            CHECK(lanes[i].closed == (i == 1 || i == 2 || i == 4));
        }
        // Tiles never overlap (each lane draws whole).
        for (std::size_t i = 1; i < lanes.size(); ++i)
            CHECK(lanes[i].rect.offset >= lanes[i - 1].rect.offset + lanes[i - 1].rect.width - 1e-4f);

        // A wider frame: the strip past the last lane is no lane (the heroic sixth row dropped by count).
        std::vector<TiledLane> const wide = PatternLanes(70.f, Axis::Y, 5, 13.f, 0.f, { 0 }, &rep);
        CHECK(wide.size() == 5 && rep.clipped == 0 && rep.dropped == 0);
        CHECK_NEAR(wide.back().rect.offset + wide.back().rect.width, 65.f, 1e-4);
        CHECK(wide.front().rect.axis == Axis::Y);

        // Clipped and dropped lanes, bad indices; a start offset.
        std::vector<TiledLane> const clip = PatternLanes(30.f, Axis::X, 4, 10.f, 5.f, { 2, 3, 7 }, &rep);
        CHECK(rep.badIndices == 1);
        CHECK(rep.clipped == 1);        // lane 2: [25, 35] -> [25, 30]
        CHECK(rep.dropped == 1);        // lane 3: [35, 45] outside
        CHECK(clip.size() == 3);
        CHECK_NEAR(clip[0].rect.offset, 5.f, 1e-4);
        CHECK_NEAR(clip[2].rect.offset, 25.f, 1e-4);
        CHECK_NEAR(clip[2].rect.width, 5.f, 1e-4);
        CHECK(clip[2].closed && !clip[0].closed && !clip[1].closed);
        // A negative start clips the low edge.
        std::vector<TiledLane> const low = PatternLanes(30.f, Axis::X, 2, 10.f, -4.f, {}, &rep);
        CHECK(low.size() == 2 && rep.clipped == 1);
        CHECK_NEAR(low[0].rect.offset, 0.f, 1e-4);
        CHECK_NEAR(low[0].rect.width, 6.f, 1e-4);
        // A sliver under kPatternMinLaneYd is dropped.
        PatternLanes(30.f, Axis::X, 4, 9.9f, 0.f, {}, &rep);
        CHECK(rep.dropped == 1 && rep.clipped == 0);
        // Degenerate input makes nothing.
        CHECK(PatternLanes(30.f, Axis::X, 3, 0.f, 0.f, {}).empty());
        CHECK(PatternLanes(0.f, Axis::X, 3, 5.f, 0.f, {}).empty());
    }

    // ----------------------------------------------------------------------------------------------------------
    // F66: the solver on a pattern lane set (what LaneBuilder::Pattern registers: closed lanes as Line hazards and
    // rects, open lanes as freeLanes)
    // ----------------------------------------------------------------------------------------------------------

    struct LaneSetModel
    {
        Frame frame;
        Solver::LaneFrame lf;
        std::vector<Hazard> hazards;
    };

    void AddPattern(LaneSetModel& m, Axis axis, std::uint32_t count, float width,
        std::vector<std::uint32_t> const& closed, Ms resolveAt, std::uint32_t& nextId)
    {
        float const span = FrameSpanAcross(m.frame, axis);
        for (TiledLane const& lane : PatternLanes(span, axis, count, width, 0.f, closed))
        {
            if (!lane.closed)
            {
                m.lf.freeLanes.push_back(lane.rect);
                continue;
            }
            LanePlacement const place = PlaceLane(m.frame, lane.rect);
            Hazard h;
            h.id = nextId++;
            h.shape = Shape::Line(place.length, place.width);
            h.poses = { place.pose };
            h.marginYd = 0.75f;
            h.timing = Solver::MakeInstant(resolveAt, Ms(500));
            m.hazards.push_back(h);
            m.lf.rects.push_back(lane.rect);
        }
    }

    // The open lane (by index) a point stands in across `axis`, or -1.
    int OpenLaneOf(LaneSetModel const& m, Axis axis, Vec3 const& p)
    {
        float const c = std::cos(m.frame.angle);
        float const s = std::sin(m.frame.angle);
        float const dx = p.x - m.frame.x;
        float const dy = p.y - m.frame.y;
        float const fx = c * dx + s * dy;
        float const fy = -s * dx + c * dy;
        float const across = axis == Axis::X ? fy : fx;
        for (std::size_t i = 0; i < m.lf.freeLanes.size(); ++i)
        {
            LaneRect const& r = m.lf.freeLanes[i];
            if (r.axis == axis && across > r.offset && across < r.offset + r.width)
                return static_cast<int>(i);
        }
        return -1;
    }

    bool InFrame(Frame const& f, Vec3 const& p)
    {
        float const c = std::cos(f.angle);
        float const s = std::sin(f.angle);
        float const fx = c * (p.x - f.x) + s * (p.y - f.y);
        float const fy = -s * (p.x - f.x) + c * (p.y - f.y);
        return fx >= 0.f && fx <= f.sizeX && fy >= 0.f && fy <= f.sizeY;
    }

    void TestPatternSolve()
    {
        StraightOracle oracle;
        // The frame: 46 yd along X (north to south in the model), 67 yd across (five lanes), a rotated room.
        Frame const frame{ 300.f, -163.8f, 0.f, 0.35f, 46.f, 67.f };
        std::vector<std::vector<std::uint32_t>> const opens = { { 0, 3 }, { 1, 3 }, { 1, 4 } };
        for (std::vector<std::uint32_t> const& open : opens)
            for (std::uint32_t standIn = 0; standIn < 5; ++standIn)
            {
                LaneSetModel m;
                m.frame = frame;
                m.lf.frame = frame;
                std::uint32_t id = 1;
                AddPattern(m, Axis::X, 5, 13.4f, PatternClosedFromOpen(5, open), kNow + Ms(3000), id);
                CHECK(m.hazards.size() == 3 && m.lf.freeLanes.size() == 2);
                Pose const bot = FramePoint(frame, 23.f, 13.4f * static_cast<float>(standIn) + 6.7f, 0.f);
                Input in = MakeInput({ bot.x, bot.y, 0.f });
                in.hazards = m.hazards;
                in.lanes = { m.lf };
                Plan const plan = Solver::Solve(in, oracle);
                bool const standsOpen = std::find(open.begin(), open.end(), standIn) != open.end();
                if (standsOpen)
                    CHECK(plan.outcome == Outcome::Safe);
                else
                {
                    CHECK(plan.outcome == Outcome::Move);
                    // An open lane, or (no walls in this model) off the frame's own edge next to the last lane.
                    CHECK(OpenLaneOf(m, Axis::X, plan.target) >= 0 || !InFrame(frame, plan.target));
                }
                CHECK(Solver::PointSafe(in, plan.target, plan.arriveAt, kNow + Ms(4000)));
            }

        // Heroic From Every Wall: a second axis on the same set; the safe floor is the open-by-open cells.
        LaneSetModel m;
        m.frame = Frame{ 300.f, -163.8f, 0.f, 0.f, 65.f, 67.f };
        m.lf.frame = m.frame;
        std::uint32_t id = 1;
        AddPattern(m, Axis::X, 5, 13.4f, PatternClosedFromOpen(5, { 1, 4 }), kNow + Ms(3000), id);
        AddPattern(m, Axis::Y, 5, 13.f, PatternClosedFromOpen(5, { 0, 2 }), kNow + Ms(3000), id);
        CHECK(m.hazards.size() == 6 && m.lf.freeLanes.size() == 4);
        Pose const bot = FramePoint(m.frame, 13.f * 3.5f, 13.4f * 2.5f, 0.f);      // a closed-by-closed cell
        Input in = MakeInput({ bot.x, bot.y, 0.f });
        in.hazards = m.hazards;
        in.lanes = { m.lf };
        Plan const plan = Solver::Solve(in, oracle);
        CHECK(plan.outcome == Outcome::Move);
        CHECK(OpenLaneOf(m, Axis::X, plan.target) >= 0);
        CHECK(OpenLaneOf(m, Axis::Y, plan.target) >= 0);
        CHECK(Solver::PointSafe(in, plan.target, plan.arriveAt, kNow + Ms(4000)));
    }

    // ----------------------------------------------------------------------------------------------------------
    // F39: the claim window rules
    // ----------------------------------------------------------------------------------------------------------

    void TestClaimWindowRules()
    {
        Ms const resolve = kNow + Ms(4000);
        // 7 yd/s, 7 yd: 1,000 ms walk + 150 ms start: open 2,650 ms before the resolve ... 1,500 + 1,150.
        CHECK(ViewRules::ClaimWindowOpenAt(resolve, Ms(1500), 7.f, 7.f, Ms(150), kNow) == resolve - Ms(2650));
        // Already in (no way): open at enter time less the start delay.
        CHECK(ViewRules::ClaimWindowOpenAt(resolve, Ms(1500), 0.f, 7.f, Ms(150), kNow) == resolve - Ms(1650));
        // Never before the registration.
        CHECK(ViewRules::ClaimWindowOpenAt(resolve, Ms(1500), 70.f, 7.f, Ms(150), kNow) == kNow);
        // The end: stay < 0 = the plain window; a stay longer than it is clipped; a lasting soak keeps its end.
        Ms const plainTo = resolve + Ms(500);
        CHECK(ViewRules::ClaimWindowEnd(resolve, plainTo, Ms(-1), false) == plainTo);
        CHECK(ViewRules::ClaimWindowEnd(resolve, plainTo, Ms(250), false) == resolve + Ms(250));
        CHECK(ViewRules::ClaimWindowEnd(resolve, plainTo, Ms(0), false) == resolve);
        CHECK(ViewRules::ClaimWindowEnd(resolve, plainTo, Ms(900), false) == plainTo);
        CHECK(ViewRules::ClaimWindowEnd(resolve, kNow + Ms(30000), Ms(250), true) == kNow + Ms(30000));
    }

    // ----------------------------------------------------------------------------------------------------------
    // F39: LiftForClaim / UnliftClaims
    // ----------------------------------------------------------------------------------------------------------

    Hazard Cloud(std::uint32_t id, Vec3 c, Solver::Timing const& t)
    {
        Hazard h;
        h.id = id;
        h.shape = Shape::Circle(6.f);
        h.poses = { Pose{ c.x, c.y, c.z, 0.f } };
        h.marginYd = 0.75f;
        h.timing = t;
        return h;
    }

    void TestLift()
    {
        Vec3 const c{ 0.f, 0.f, 0.f };
        Input in = MakeInput({ 20.f, 0.f, 0.f });
        Ms const margin = in.params.marginMs;
        Solver::Timing const life = Solver::MakeInterval(kNow - Ms(5000), kNow + Ms(30000));
        in.hazards.push_back(Cloud(10, c, life));                          // lifted
        in.hazards.push_back(Cloud(11, { 30.f, 0.f, 0.f }, life));          // another cloud: kept
        Hazard proj = Cloud(12, c, Solver::MakeInstant(kNow, Ms(500)));
        proj.timing.type = Solver::TimingType::Projectile;
        in.hazards.push_back(proj);                                         // a projectile: never lifted
        Hazard keep = Cloud(10, c, life);
        keep.synthetic = true;
        in.hazards.push_back(keep);                                         // a synthetic copy: never lifted
        Ms const from = kNow + Ms(2000);
        std::vector<Solver::ClaimLift> const lifts = { { { 10, 12 }, from } };
        std::vector<Hazard> const before = in.hazards;

        Solver::LiftForClaim(in, lifts);
        CHECK(in.hazards.size() == 4);
        CHECK(in.hazards[0].unlifted.has_value());
        CHECK(in.hazards[0].timing.to == from - margin - Ms(1));
        CHECK(!in.hazards[1].unlifted && in.hazards[1].timing.to == life.to);
        CHECK(!in.hazards[2].unlifted);
        CHECK(!in.hazards[3].unlifted && in.hazards[3].timing.to == life.to);
        in.hazards.pop_back();
        // Inside cloud 10: hot before `from`, clean from it on (windows widened by margin).
        CHECK(!Solver::PointSafe(in, c, from - Ms(10), from - Ms(10)));
        in.hazards[2].timing = Solver::MakeInstant(kNow - Ms(10000), Ms(0));
        CHECK(Solver::PointSafe(in, c, from, kNow + Ms(40000)));
        CHECK(!Solver::PointSafe(in, { 30.f, 0.f, 0.f }, from, from));      // cloud 11 untouched

        // Idempotent through the pass order (unlift, drop synthetic, lift again).
        in.hazards[2] = before[2];
        Solver::UnliftClaims(in);
        CHECK(in.hazards.size() == 3);
        for (std::size_t i = 0; i < 3; ++i)
            CHECK(in.hazards[i].timing.from == before[i].timing.from && in.hazards[i].timing.to == before[i].timing.to
                && !in.hazards[i].unlifted);
        Solver::LiftForClaim(in, lifts);
        Solver::LiftForClaim(in, lifts);                                    // a second lift is a no-op
        CHECK(in.hazards[0].timing.to == from - margin - Ms(1));
        Solver::UnliftClaims(in);
        CHECK(in.hazards[0].timing.to == life.to && !in.hazards[0].unlifted);

        // A zone over before the window is left alone; one starting after the opening is emptied (it comes back
        // whole once the view stops passing the lift).
        Input in2 = MakeInput({ 20.f, 0.f, 0.f });
        in2.hazards.push_back(Cloud(20, c, Solver::MakeInterval(kNow - Ms(5000), from - Ms(1000))));
        in2.hazards.push_back(Cloud(22, c, Solver::MakeInterval(from + Ms(500), from + Ms(9000))));
        in2.hazards.push_back(Cloud(23, c, Solver::MakeInstant(from + Ms(500), Ms(500))));
        Solver::LiftForClaim(in2, { { { 20, 22, 23 }, from } });
        CHECK(!in2.hazards[0].unlifted);
        CHECK(in2.hazards[1].unlifted && in2.hazards[1].timing.from == Ms(0) && in2.hazards[1].timing.to == Ms(0));
        CHECK(in2.hazards[2].unlifted && in2.hazards[2].timing.to == Ms(0));
        Solver::UnliftClaims(in2);
        CHECK(in2.hazards[1].timing.from == from + Ms(500) && in2.hazards[2].timing.from == from + Ms(500));
        // An empty lift list or no matching id changes nothing.
        Input in3 = MakeInput({ 20.f, 0.f, 0.f });
        in3.hazards.push_back(Cloud(30, c, life));
        Solver::LiftForClaim(in3, {});
        Solver::LiftForClaim(in3, { { { 31 }, from } });
        CHECK(in3.hazards.size() == 1 && !in3.hazards[0].unlifted && in3.hazards[0].timing.to == life.to);
    }

    // ----------------------------------------------------------------------------------------------------------
    // F39 sequence (B12): one claimer through a Barrage, step by step, the view's pieces in its order
    // ----------------------------------------------------------------------------------------------------------

    struct ClaimStep
    {
        Plan plan;
        Input in;
    };

    // What the view gives the claimer at `now` (MechanicBotView.cpp ClaimWindowed): the cloud (a base hazard, lifted
    // once the window is open), before the window a keep-out of the soak's own circle, from it the claim region.
    ClaimStep StepAt(Ms now, Vec3 bot, Vec3 c, Ms resolve, Ms lead, Ms stay, Ms life)
    {
        ClaimStep s;
        s.in = MakeInput(bot, now);
        Input& in = s.in;
        in.hazards.push_back(Cloud(1, c, Solver::MakeInterval(kNow - Ms(5000), life)));
        Shape const shape = Shape::Circle(6.f);
        Pose const pose{ c.x, c.y, c.z, 0.f };
        float const margin = ViewRules::RegionMarginYd(shape, 0.75f);
        Ms const to = ViewRules::ClaimWindowEnd(resolve, resolve + Ms(500), stay, false);
        if (now <= to)
        {
            float const sd = Solver::SignedDistance(shape, pose, bot);
            float const way = std::isfinite(sd) ? std::max(0.f, sd) : 0.f;
            Ms const openAt = ViewRules::ClaimWindowOpenAt(resolve, lead, way, in.speed, in.params.startDelay,
                kNow);
            if (now < openAt)
            {
                Hazard keep = Cloud(2, c, Solver::MakeInterval(now, openAt));
                keep.synthetic = true;
                in.hazards.push_back(keep);
            }
            else
            {
                Region r;
                r.id = 2;
                r.shape = shape;
                r.poses = { pose };
                r.marginYd = margin;
                r.from = resolve;
                r.to = to;
                in.regions.push_back(r);
                Solver::LiftForClaim(in, { { { 1 }, openAt } });
            }
        }
        StraightOracle oracle;
        s.plan = Solver::Solve(in, oracle);
        return s;
    }

    void TestClaimSequence()
    {
        Vec3 const c{ 0.f, 0.f, 0.f };
        Ms const resolve = kNow + Ms(4000);
        Ms const lead{ 1500 };
        Ms const stay{ 250 };
        Ms const life = kNow + Ms(30000);
        Vec3 bot{ 15.f, 0.f, 0.f };      // the bot's spot at the cast, outside the cloud
        Ms enteredAt{ -1 };
        Ms leftAt{ -1 };
        bool wasInside = false;
        // 100 ms steps; the bot walks its plan at 7 yd/s after the start delay (a crude brain).
        for (Ms now = kNow; now <= resolve + Ms(2500); now += Ms(100))
        {
            ClaimStep const s = StepAt(now, bot, c, resolve, lead, stay, life);
            Plan const& p = s.plan;
            CHECK(p.outcome != Outcome::Fallback && p.outcome != Outcome::NoPath);
            if (p.outcome == Outcome::Move)
            {
                float const step = 7.f * 0.1f;
                float const dx = p.target.x - bot.x;
                float const dy = p.target.y - bot.y;
                float const d = std::hypot(dx, dy);
                if (d <= step)
                    bot = p.target;
                else
                    bot = { bot.x + dx / d * step, bot.y + dy / d * step, bot.z };
            }
            bool const inside = InsideCircle(c, 6.f, bot);
            if (inside && !wasInside && enteredAt < Ms(0))
                enteredAt = now;
            if (!inside && wasInside && leftAt < Ms(0))
                leftAt = now;
            wasInside = inside;
            if (now == resolve)
                CHECK(inside);                      // in at the resolve
            if (now < resolve - lead - Ms(400))
                CHECK(!inside);                     // never in early
        }
        CHECK(enteredAt >= resolve - lead - Ms(300));
        CHECK(enteredAt <= resolve - lead + Ms(300));
        CHECK(leftAt > resolve);
        // Inside for about lead + stay + the walk out: under Ambush's 2 s with these numbers... plus the step slop.
        CHECK(leftAt - enteredAt <= Ms(2600));
        std::printf("  claim sequence: in at resolve %+lld ms, out at resolve %+lld ms\n",
            static_cast<long long>((enteredAt - resolve).count()), static_cast<long long>((leftAt - resolve).count()));

        // Without the window (the plain claim) the same bot is in from the cast on: the window is what holds it out.
        Input plain = MakeInput({ 15.f, 0.f, 0.f });
        plain.hazards.push_back(Cloud(1, c, Solver::MakeInterval(kNow - Ms(5000), life)));
        Region r;
        r.id = 2;
        r.shape = Shape::Circle(6.f);
        r.poses = { Pose{ 0.f, 0.f, 0.f, 0.f } };
        r.marginYd = 0.75f;
        r.from = resolve;
        r.to = resolve + Ms(500);
        plain.regions.push_back(r);
        StraightOracle oracle;
        Plan const p = Solver::Solve(plain, oracle);
        CHECK(p.violated > 0 || p.outcome == Outcome::Fallback);    // the cloud makes the plain claim unsafe (flag 6)
    }

    // ----------------------------------------------------------------------------------------------------------
    // F87: a preferred drop spot on a moving unit (the view re-reads its position into a plain DropCircle)
    // ----------------------------------------------------------------------------------------------------------

    void TestPreferMoving()
    {
        StraightOracle oracle;
        for (Vec3 const ally : { Vec3{ 12.f, 4.f, 0.f }, Vec3{ -6.f, 10.f, 0.f }, Vec3{ 3.f, -12.f, 0.f } })
        {
            Input in = MakeInput({ 0.f, 0.f, 0.f });
            Solver::Carried carried;
            carried.id = 5;
            carried.shape = Shape::Circle(6.f);
            carried.timing = Solver::MakeInstant(kNow + Ms(4000), Ms(500));
            carried.marginYd = 0.5f;
            in.carried.push_back(carried);
            in.drop.present = true;
            in.drop.id = 5;
            in.drop.landAt = kNow + Ms(4000);
            in.drop.enterAt = in.drop.landAt - Ms(800);
            in.drop.roomCenter = { 0.f, 0.f, 0.f };
            in.drop.roomRadius = 30.f;
            in.drop.prefer.push_back({ ally, 3.f, false });     // PreferUnit at the ally's live position
            in.roleSolve = true;
            Plan const plan = Solver::Solve(in, oracle);
            CHECK(plan.outcome == Outcome::Move);
            CHECK(DropSpot::InsidePrefer(in.drop, plan.target));
        }
    }
}

int main()
{
    TestPatternLanes();
    TestPatternSolve();
    TestClaimWindowRules();
    TestLift();
    TestClaimSequence();
    TestPreferMoving();
    return Report("mara_bmma1_test");
}
