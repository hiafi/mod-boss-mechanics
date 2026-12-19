// Standalone tests for bot pool crossing (user ruling 2026-12-18, options A and B): a standing ground zone whose only
// cost is the registry's damage is crossable by default (src/MechanicViewRules.h CrossableByDefault,
// MechanicRef::NoCross), and every crossing is gated on the bot's health (src/MechanicSolver.h CrossDamage,
// CrossRestDamage, CrossRestHealthOk; src/MechanicRoute.h CrossHealthFloor, CrossSpareHealth, BackPath, the Route
// gate; the drag-out clip's gate is in fallout_fix_test).
// Build: tests/run.sh.

#include "check.h"
#include "MechanicRoute.h"
#include "MechanicSolver.h"
#include "MechanicViewRules.h"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace BossMechanics;
using Geo::Pose;
using Geo::Vec3;
using Solver::Hazard;
using Solver::Input;
using Solver::Outcome;
using Solver::Plan;
using Solver::RouteParams;
using Solver::RouteStats;
using ViewRules::CrossFacts;
using Ms = std::chrono::milliseconds;

namespace
{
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

    Input MakeInput(Vec3 bot)
    {
        Input in;
        in.bot = bot;
        in.now = kNow;
        in.speed = 7.f;
        return in;
    }

    // A standing pool the view made crossable, ticking `damage` every `tick`.
    Hazard Pool(std::uint32_t id, Shape const& shape, float x, float y, std::uint32_t damage, Ms tick)
    {
        Hazard h;
        h.id = id;
        h.shape = shape;
        h.poses = { Pose{ x, y, 0.f, 0.f } };
        h.marginYd = kMargin;
        h.timing = Solver::MakeInterval(kNow - Ms(1000), kNow + Ms(60000));
        h.crossable = true;
        h.crossTickDamage = damage;
        h.crossTickMs = tick;
        return h;
    }

    float Dist(Vec3 const& a, Vec3 const& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    // A persistent zone on a point whose only cost is damage.
    CrossFacts DamageOnly()
    {
        CrossFacts f;
        f.persist = true;
        f.damage = true;
        return f;
    }

    // A: the default rule, each disqualifier, Crossable() and NoCross().
    void TestDefaultRule()
    {
        CHECK(ViewRules::CrossableByDefault(DamageOnly()));
        CHECK(!ViewRules::CrossableByDefault(CrossFacts()));       // not lasting: an instant zone

        // The structural rule: Crossable() never lifts it.
        auto structural = [](void (*set)(CrossFacts&))
        {
            CrossFacts f = DamageOnly();
            set(f);
            CHECK(!ViewRules::CrossableByDefault(f));
            f.optIn = true;
            CHECK(!ViewRules::CrossableByDefault(f));
        };
        structural([](CrossFacts& f) { f.persist = false; });
        structural([](CrossFacts& f) { f.unitAnchored = true; });
        structural([](CrossFacts& f) { f.mine = true; });
        structural([](CrossFacts& f) { f.projectile = true; });
        structural([](CrossFacts& f) { f.lethal = true; });
        structural([](CrossFacts& f) { f.front = true; });
        structural([](CrossFacts& f) { f.decoy = true; });

        // Costs the registry does not deal refuse by default; Crossable() (a reviewed opt-in) lifts them. A
        // telegraph-only zone (no registry damage: the script applies its cost) is not crossed by default.
        CrossFacts telegraph = DamageOnly();
        telegraph.damage = false;
        CHECK(!ViewRules::CrossableByDefault(telegraph));
        telegraph.optIn = true;
        CHECK(ViewRules::CrossableByDefault(telegraph));        // Tuten'kash's 0 damage strands
        CrossFacts weakened = DamageOnly();
        weakened.weakened = true;
        CHECK(!ViewRules::CrossableByDefault(weakened));
        weakened.optIn = true;
        CHECK(ViewRules::CrossableByDefault(weakened));
        CrossFacts rider = DamageOnly();
        rider.rider = true;
        CHECK(!ViewRules::CrossableByDefault(rider));
        rider.optIn = true;
        CHECK(ViewRules::CrossableByDefault(rider));
        CrossFacts both = DamageOnly();
        both.weakened = true;
        both.rider = true;
        both.optIn = true;
        CHECK(ViewRules::CrossableByDefault(both));

        // An explicit yes on a damage-only zone changes nothing.
        CrossFacts yes = DamageOnly();
        yes.optIn = true;
        CHECK(ViewRules::CrossableByDefault(yes));

        // NoCross wins over everything, Crossable() included.
        CrossFacts no = DamageOnly();
        no.noCross = true;
        CHECK(!ViewRules::CrossableByDefault(no));
        no.optIn = true;
        CHECK(!ViewRules::CrossableByDefault(no));
        no.weakened = true;
        CHECK(!ViewRules::CrossableByDefault(no));
    }

    // B: the floor in health points, and the health a crossing may spend.
    void TestFloor()
    {
        CHECK(Solver::CrossHealthFloor(1000, 50) == 500);
        CHECK(Solver::CrossHealthFloor(1001, 50) == 501);       // rounded up
        CHECK(Solver::CrossHealthFloor(1000, 0) == 1);          // never a killing tick
        CHECK(Solver::CrossHealthFloor(1000, 100) == 1000);
        CHECK(Solver::CrossHealthFloor(1000, 250) == 1000);     // clamped to 100
        CHECK(Solver::CrossHealthFloor(0, 50) == 1);
        CHECK(Solver::CrossSpareHealth(1000, 1000, 50) == 500);
        CHECK(Solver::CrossSpareHealth(400, 1000, 50) == -100);  // already under the floor
        CHECK(Solver::CrossSpareHealth(1000, 1000, 0) == 999);
        CHECK(Solver::CrossAffordable(500, 500));
        CHECK(!Solver::CrossAffordable(501, 500));
        CHECK(Solver::CrossAffordable(0, -100));                // a zone that deals nothing, even under the floor
        CHECK(!Solver::CrossAffordable(1, -100));
        CHECK(!Solver::CrossAffordable(1, 0));
    }

    std::vector<Vec3> Straight(Vec3 a, Vec3 b)
    {
        return { a, b };
    }

    // B (review B1): the path's own ticks, per zone and per stay.
    void TestCrossDamage()
    {
        Ms const sec{ 1000 };
        Vec3 const west{ -15.f, 0.f, 0.f };
        Vec3 const centre{ 0.f, 0.f, 0.f };
        Vec3 const east{ 15.f, 0.f, 0.f };

        // One ring (3 yd, about 430 ms): one stay, one tick.
        Input one = MakeInput(west);
        one.hazards.push_back(Pool(1, Shape::Donut(4.f, 7.f), 0.f, 0.f, 100, sec));
        CHECK(Solver::CrossDamage(one, Straight(west, centre), kNow, kNow) == 100);
        // Re-entry: through the ring and out the far side is two stays of the same zone, two ticks.
        CHECK(Solver::CrossDamage(one, Straight(west, east), kNow, kNow) == 200);
        // A long stay ticks again per tick inside: 10 yd of pool, about 1430 ms (1530 padded, re-review n1), 1 + 1
        // ticks.
        Input thick = MakeInput(west);
        thick.hazards.push_back(Pool(1, Shape::Donut(4.f, 14.f), 0.f, 0.f, 100, sec));
        CHECK(Solver::CrossDamage(thick, Straight(west, centre), kNow, kNow) == 200);
        // A faster tick: the same stay is 1 + 3 ticks at 500 ms (1530 / 500).
        thick.hazards[0].crossTickMs = Ms(500);
        CHECK(Solver::CrossDamage(thick, Straight(west, centre), kNow, kNow) == 400);

        // The review's three rings, each its own zone: three entries in under a second are three ticks (1020 of a
        // 1000 health bot), where one stay of the time inside priced one.
        Input rings = MakeInput(west);
        rings.hazards.push_back(Pool(1, Shape::Donut(4.f, 5.5f), 0.f, 0.f, 340, sec));
        rings.hazards.push_back(Pool(2, Shape::Donut(8.f, 9.5f), 0.f, 0.f, 340, sec));
        rings.hazards.push_back(Pool(3, Shape::Donut(12.f, 13.5f), 0.f, 0.f, 340, sec));
        CHECK(Solver::CrossTime(rings, Straight(west, centre), kNow, kNow) < Ms(1000));
        CHECK(Solver::CrossDamage(rings, Straight(west, centre), kNow, kNow) == 1020);

        // Overlapping zones both tick; circles of one id (a ZoneSet's) are one zone and tick once.
        Input overlap = MakeInput(west);
        overlap.hazards.push_back(Pool(1, Shape::Circle(3.f), 0.f, 0.f, 100, sec));
        overlap.hazards.push_back(Pool(2, Shape::Circle(3.f), 0.5f, 0.f, 150, sec));
        CHECK(Solver::CrossDamage(overlap, Straight(west, east), kNow, kNow) == 250);
        Input set = overlap;
        set.hazards[1].id = 1;
        set.hazards[1].crossTickDamage = 100;
        set.hazards[1].poses[0].x = 0.25f;          // their union is a stay of 6.25 yd, under a tick padded
        CHECK(Solver::CrossDamage(set, Straight(west, east), kNow, kNow) == 100);

        // A linger (tick 0) costs one hit a stay; a zone that deals nothing, or one not crossable, costs nothing.
        Input linger = one;
        linger.hazards[0].crossTickMs = Ms(0);
        linger.hazards[0].crossTickDamage = 50;
        CHECK(Solver::CrossDamage(linger, Straight(west, east), kNow, kNow) == 100);
        Input free = one;
        free.hazards[0].crossTickDamage = 0;
        CHECK(Solver::CrossDamage(free, Straight(west, east), kNow, kNow) == 0);
        Input wall = one;
        wall.hazards[0].crossable = false;
        CHECK(Solver::CrossDamage(wall, Straight(west, east), kNow, kNow) == 0);
        // A pool off the path costs nothing (review m6: it no longer prices the crossing of another).
        Input far = one;
        far.hazards.push_back(Pool(9, Shape::Circle(3.f), 40.f, 40.f, 5000, sec));
        CHECK(Solver::CrossDamage(far, Straight(west, centre), kNow, kNow) == 100);
        // Not hot while the walk is inside it (it lands after): nothing.
        Input late = one;
        late.hazards[0].timing = Solver::MakeInterval(kNow + Ms(30000), kNow + Ms(60000));
        CHECK(Solver::CrossDamage(late, Straight(west, centre), kNow, kNow, true) == 0);

        // Re-review n1, the chord: a straight walk through a 3.55 yd circle is 7.1 yd, about 1014 ms. The samples
        // measured it under a second (one tick); the server can hit it twice (a tick at entry and one at 1 s, or a
        // catch-up pass after a late update), so it is priced two.
        Input chord = MakeInput(west);
        chord.hazards.push_back(Pool(1, Shape::Circle(3.55f), 0.f, 0.f, 100, sec));
        CHECK(Solver::CrossDamage(chord, Straight(west, east), kNow, kNow) == 200);
        // A stay under a tick less the pad is still one tick: a 2.9 yd circle, measured 6 yd (about 860 ms, 960
        // padded).
        Input shortChord = MakeInput(west);
        shortChord.hazards.push_back(Pool(1, Shape::Circle(2.9f), 0.f, 0.f, 100, sec));
        CHECK(Solver::CrossDamage(shortChord, Straight(west, east), kNow, kNow) == 100);
        // A graze between two samples: the walk's samples sit on x = 0 and x = 0.25; the circle's 0.2 yd chord lies
        // between them (x 0.025 to 0.225) and no sample is inside the hitbox. Still one tick.
        Input graze = MakeInput(west);
        graze.hazards.push_back(Pool(1, Shape::Circle(3.f), 0.125f, std::sqrt(9.f - 0.01f), 100, sec));
        CHECK(Solver::CrossDamage(graze, Straight(west, east), kNow, kNow) == 100);
        // A miss by more than half a sample stays free.
        graze.hazards[0].poses[0].y = 3.3f;
        CHECK(Solver::CrossDamage(graze, Straight(west, east), kNow, kNow) == 0);
    }

    // Re-review n3: a re-check walked from inside a zone does not pay its entry tick again: the stay left costs
    // ceil(stay / tick) (a pass in each tick-long window of it, the phase unknown); a re-entry into the same zone
    // later on the rest is a new stay.
    void TestPaidOnEntry()
    {
        Ms const sec{ 1000 };
        // The bot stands in a ring (4 to 7 yd) with 2 yd of it left on the way out (about 290 ms): the entry tick is
        // paid, one tick for the time left. A fresh walk of the same path pays the same here (1 + 0).
        Input in = MakeInput({ -5.f, 0.f, 0.f });
        in.hazards.push_back(Pool(1, Shape::Donut(4.f, 7.f), 0.f, 0.f, 100, sec));
        std::vector<Vec3> const rest{ in.bot, { -12.f, 0.f, 0.f } };
        CHECK(Solver::CrossRestDamage(in, rest) == 100);
        // At the ring's edge, walking out: nothing left to pay, where a fresh entry pays its tick.
        Input edge = MakeInput({ -6.9f, 0.f, 0.f });
        edge.hazards = in.hazards;
        std::vector<Vec3> const edgeRest{ edge.bot, { -12.f, 0.f, 0.f } };
        CHECK(Solver::CrossRestDamage(edge, edgeRest) == 0);
        CHECK(Solver::CrossDamage(edge, edgeRest, kNow - edge.params.startDelay, kNow, true) == 100);
        // A longer stay left: 10 yd of a thick ring at a 500 ms tick, about 1430 ms: ceil = 3 ticks, where a fresh
        // entry pays 1 + floor(padded 1530 / 500) = 4.
        Input thick = MakeInput({ -4.f, 0.f, 0.f });
        thick.hazards.push_back(Pool(1, Shape::Donut(4.f, 14.f), 0.f, 0.f, 100, Ms(500)));
        std::vector<Vec3> const thickRest{ thick.bot, { -20.f, 0.f, 0.f } };
        CHECK(Solver::CrossRestDamage(thick, thickRest) == 300);
        CHECK(Solver::CrossDamage(thick, thickRest, kNow - thick.params.startDelay, kNow, true) == 400);
        // Leaving and coming back into the zone it stood in is a new stay: an entry tick again.
        Input ring = MakeInput({ -5.f, 0.f, 0.f });
        ring.hazards.push_back(Pool(1, Shape::Donut(4.f, 7.f), 0.f, 0.f, 100, sec));
        std::vector<Vec3> const through{ ring.bot, { 0.f, 0.f, 0.f }, { 12.f, 0.f, 0.f } };
        CHECK(Solver::CrossRestDamage(ring, through) == 200);
        // A linger it stands in has already hit: nothing left; one it walks into again hits.
        Input linger = ring;
        linger.hazards[0].crossTickMs = Ms(0);
        CHECK(Solver::CrossRestDamage(linger, rest) == 0);
        CHECK(Solver::CrossRestDamage(linger, through) == 100);
    }

    // B: the route keeps a crossing only when its ticks leave the bot at or above the floor; the time cap (the
    // stranded one here) is a separate gate.
    void TestRouteHealthGate()
    {
        Ms const after{ 4000 }, forget{ 3000 };
        std::uint32_t const stranded = Solver::CrossCapFor(kNow - Ms(5000), kNow - Ms(100), kNow, 2000, 5000, after,
            forget);
        CHECK(stranded == 5000);
        StraightOracle oracle;
        Vec3 const goal{ 0.f, 0.f, 0.f };
        Vec3 const bot{ -20.f, 0.f, 0.f };
        RouteParams rp;
        rp.crossLastingMs = stranded;
        rp.crossHealthGate = true;

        // The review's B1 case: three rings at 340 a tick, a full 1000 health bot, a 50% floor: refused (it was
        // accepted at 684 ms inside).
        Input rings = MakeInput(bot);
        rings.hazards.push_back(Pool(1, Shape::Donut(4.f, 5.5f), 0.f, 0.f, 340, Ms(1000)));
        rings.hazards.push_back(Pool(2, Shape::Donut(8.f, 9.5f), 0.f, 0.f, 340, Ms(1000)));
        rings.hazards.push_back(Pool(3, Shape::Donut(12.f, 13.5f), 0.f, 0.f, 340, Ms(1000)));
        rp.crossSpareHealth = Solver::CrossSpareHealth(1000, 1000, 50);
        RouteStats rs;
        CHECK(Solver::Route(rings, goal, oracle, rp, &rs).outcome != Outcome::Move);
        CHECK(rs.crossTried && !rs.found && rs.crossRefusedMs == 0 && rs.crossRefusedDamage == 1020);
        // Even at a 0% floor it would kill (1020 of 1000): refused.
        rp.crossSpareHealth = Solver::CrossSpareHealth(1000, 1000, 0);
        CHECK(Solver::Route(rings, goal, oracle, rp, &rs).outcome != Outcome::Move);
        // A tougher bot affords it.
        rp.crossSpareHealth = Solver::CrossSpareHealth(3000, 3000, 50);
        Plan const tough = Solver::Route(rings, goal, oracle, rp, &rs);
        CHECK(tough.outcome == Outcome::Move && rs.found && rs.crossDamage == 1020);
        CHECK(Dist(tough.target, goal) < 0.5f);
        // Without the gate (a test, the solver as it was) the time cap alone decides.
        RouteParams off = rp;
        off.crossHealthGate = false;
        off.crossSpareHealth = 0;
        CHECK(Solver::Route(rings, goal, oracle, off, &rs).outcome == Outcome::Move);

        // One ring: one tick, within the spare health; one tick past it: refused.
        Input one = MakeInput(bot);
        one.hazards.push_back(Pool(1, Shape::Donut(4.f, 7.f), 0.f, 0.f, 340, Ms(1000)));
        rp.crossSpareHealth = 340;
        CHECK(Solver::Route(one, goal, oracle, rp, &rs).outcome == Outcome::Move && rs.crossDamage == 340);
        rp.crossSpareHealth = 339;
        CHECK(Solver::Route(one, goal, oracle, rp, &rs).outcome != Outcome::Move);
        // Under the floor already: only a zone that deals nothing may be crossed.
        rp.crossSpareHealth = -100;
        CHECK(Solver::Route(one, goal, oracle, rp, &rs).outcome != Outcome::Move);
        Input free = one;
        free.hazards[0].crossTickDamage = 0;
        CHECK(Solver::Route(free, goal, oracle, rp, &rs).outcome == Outcome::Move && rs.crossDamage == 0);
        // m6: a deadly crossable zone off the route does not stop it.
        Input far = one;
        far.hazards.push_back(Pool(9, Shape::Circle(3.f), 40.f, 40.f, 5000, Ms(1000)));
        rp.crossSpareHealth = 500;
        CHECK(Solver::Route(far, goal, oracle, rp, &rs).outcome == Outcome::Move && rs.crossDamage == 340);
    }

    // B (review m1): a crossing under way finishes when its rest leaves the bot at or above the floor, or (below it,
    // never killing) when turning back costs more; else it re-plans.
    void TestRestHealth()
    {
        // The rule.
        CHECK(Solver::CrossRestHealthOk(0, 0, 10, 500));            // nothing left to pay
        CHECK(Solver::CrossRestHealthOk(200, 0, 800, 500));         // stays above the floor
        CHECK(Solver::CrossRestHealthOk(300, 0, 800, 500));         // exactly at it
        CHECK(!Solver::CrossRestHealthOk(400, 0, 800, 500));        // under it, turning back is free
        CHECK(Solver::CrossRestHealthOk(400, 600, 800, 500));       // under it, but turning back costs more
        CHECK(!Solver::CrossRestHealthOk(400, 400, 800, 500));      // turning back costs the same: re-plan
        CHECK(!Solver::CrossRestHealthOk(200, 400, 150, 500));      // would kill: never, whatever the way back
        CHECK(!Solver::CrossRestHealthOk(150, 400, 150, 1));        // exactly lethal

        // The way back and the rest's damage: a walk from (-15, 0) to the centre through two rings, stopped
        // between them.
        std::vector<Vec3> const path{ { -15.f, 0.f, 0.f }, { -9.f, 0.f, 0.f }, { 0.f, 0.f, 0.f } };
        Vec3 const pos{ -10.f, 0.f, 0.f };
        std::vector<Vec3> const back = Solver::BackPath(path, pos);
        CHECK(back.size() == 2 && Dist(back.front(), pos) < 1e-3f && Dist(back.back(), path.front()) < 1e-3f);
        Vec3 const pos2{ -5.f, 0.f, 0.f };
        std::vector<Vec3> const back2 = Solver::BackPath(path, pos2);
        CHECK(back2.size() == 3 && Dist(back2[1], path[1]) < 1e-3f);

        Input in = MakeInput(pos);
        in.hazards.push_back(Pool(1, Shape::Donut(11.f, 13.f), 0.f, 0.f, 300, Ms(1000)));    // behind
        in.hazards.push_back(Pool(2, Shape::Donut(4.f, 7.f), 0.f, 0.f, 200, Ms(1000)));      // ahead
        std::vector<Vec3> const rest{ pos, { 0.f, 0.f, 0.f } };
        std::uint64_t const restDamage = Solver::CrossRestDamage(in, rest);
        std::uint64_t const backDamage = Solver::CrossRestDamage(in, back);
        CHECK(restDamage == 200 && backDamage == 300);
        // At 650 health and a 500 floor the rest (200) breaks the floor, but turning back (300) costs more: on.
        CHECK(Solver::CrossRestHealthOk(restDamage, backDamage, 650, 500));
        // At 200 health the rest would kill: re-plan.
        CHECK(!Solver::CrossRestHealthOk(restDamage, backDamage, 200, 1));
    }
}

int main()
{
    TestDefaultRule();
    TestFloor();
    TestCrossDamage();
    TestPaidOnEntry();
    TestRouteHealthGate();
    TestRestHealth();
    return Report("pool_crossing_test");
}
