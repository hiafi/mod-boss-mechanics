// Standalone tests for the Wailing Caverns BM-W1 additions (HANDOFF §3.11, §7 #10 A; FACTS-FRAMEWORK F18, F25, F27):
// - F18, src/MechanicJudge.h: MechanicRef::PhaseMask's rules (PhaseMaskFits, MarkerPhase, InPhase), unset = as before;
// - F25, src/MechanicViewRules.h and src/MechanicDescriptor.h: frontalAims, the frontalProtects scorer with the sign
//   turned (FrontalAimWeight, ScoreFrontal's aim, RefaceWanted with an aim total, RefaceOrder's aim tier), never a
//   member in the cone, and the BM-S order unchanged with no aims;
// - F27, src/MechanicDropSpot.h: DropSpotRule::LongestRay's pure parts (PickLongestRay, LongestRayStandYd) and the
//   `.mech test drop=ray` flag.
// Build: tests/run.sh.

#include "check.h"
#include "MechanicDescriptor.h"
#include "MechanicDropSpot.h"
#include "MechanicJudge.h"
#include "MechanicSolver.h"
#include "MechanicViewRules.h"
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using namespace BossMechanics;
using Geo::Vec3;
namespace VR = BossMechanics::ViewRules;

namespace
{
    constexpr float kMargin = 0.75f;
    constexpr float kSlackDeg = 15.f;

    // ---- F18: the marker phase ----

    void TestPhaseMask()
    {
        // Set in the registering statement, non-zero only.
        CHECK(Judge::PhaseMaskFits(false, 2));
        CHECK(Judge::PhaseMaskFits(false, 3));
        CHECK(!Judge::PhaseMaskFits(false, 0));
        CHECK(!Judge::PhaseMaskFits(true, 2));      // after the commit the markers are out
        // Markers: the mechanic's mask when set, else the owner's, else the normal phase.
        CHECK(Judge::MarkerPhase(0, true, 1) == 1);
        CHECK(Judge::MarkerPhase(0, true, 2) == 2);     // unset: the owner's phase, as before
        CHECK(Judge::MarkerPhase(0, false, 2) == 1);
        CHECK(Judge::MarkerPhase(3, true, 1) == 3);     // both worlds from a phase-1 owner (rule 78)
        CHECK(Judge::MarkerPhase(2, true, 1) == 2);     // a dream-only shape from a waking owner
        CHECK(Judge::MarkerPhase(2, false, 1) == 2);
        // Eligibility: unset filters nothing; set, the unit must share a phase.
        for (std::uint32_t unit : { 1u, 2u, 3u, 0x40000000u })
            CHECK(Judge::InPhase(0, unit));
        CHECK(Judge::InPhase(1, 1) && !Judge::InPhase(1, 2));      // awake only
        CHECK(Judge::InPhase(2, 2) && !Judge::InPhase(2, 1));      // dream only
        CHECK(Judge::InPhase(3, 1) && Judge::InPhase(3, 2));       // both worlds
        CHECK(!Judge::InPhase(3, 0x40000000u));                    // a hidden-phase unit stays out
    }

    // ---- F25: frontalAims ----

    // Verdan at the origin, the Slam a 90 degree cone of 10 yd (10 + stacks; heroic, §3.5 D8).
    std::vector<Shape> Slam(float radius = 10.f)
    {
        return { Shape::Cone(90.f, radius) };
    }

    Vec3 At(float bearingDeg, float yd)
    {
        float const b = Geo::DegToRad(bearingDeg);
        return { yd * std::cos(b), yd * std::sin(b), 0.f };
    }

    void TestAimWeight()
    {
        Vec3 const boss{ 0.f, 0.f, 0.f };
        Vec3 const east = At(0.f, 3.f);
        std::vector<VR::ProtectedUnit> const vines{ { At(0.f, 6.f), 1.f }, { At(10.f, 8.f), 2.f },
            { At(180.f, 6.f), 4.f }, { At(0.f, 30.f), 8.f } };
        // East: the 0 and 10 degree vines (the far one is past the reach), each once.
        CHECK_NEAR(VR::FrontalAimWeight(Slam(), boss, east, vines, kSlackDeg), 3.f, 1e-6);
        CHECK_NEAR(VR::FrontalAimWeight(Slam(), boss, At(180.f, 3.f), vines, kSlackDeg), 4.f, 1e-6);
        CHECK_NEAR(VR::FrontalAimWeight(Slam(), boss, At(90.f, 3.f), vines, kSlackDeg), 0.f, 1e-6);
        // The sign turned: a vine near the cone's edge is a protect (it might be hit, with the margin and the slack)
        // but not an aim (it is not surely hit at +-slack). 40 degrees off the facing: inside at 0, outside at +15.
        std::vector<VR::ProtectedUnit> const edge{ { At(40.f, 6.f), 1.f } };
        CHECK_NEAR(VR::FrontalProtectedWeight(Slam(), boss, east, edge, kMargin, kSlackDeg), 1.f, 1e-6);
        CHECK_NEAR(VR::FrontalAimWeight(Slam(), boss, east, edge, kSlackDeg), 0.f, 1e-6);
        // No margin either: just past the radius is no aim.
        std::vector<VR::ProtectedUnit> const past{ { At(0.f, 10.3f), 1.f } };
        CHECK_NEAR(VR::FrontalAimWeight(Slam(), boss, east, past, kSlackDeg), 0.f, 1e-6);
        CHECK_NEAR(VR::FrontalAimWeight(Slam(12.f), boss, east, past, kSlackDeg), 1.f, 1e-6);  // a grown Slam
        // Weights that are not positive and finite count nothing.
        std::vector<VR::ProtectedUnit> const odd{ { At(0.f, 6.f), 0.f }, { At(0.f, 6.f), -1.f },
            { At(0.f, 6.f), std::numeric_limits<float>::infinity() } };
        CHECK_NEAR(VR::FrontalAimWeight(Slam(), boss, east, odd, kSlackDeg), 0.f, 1e-6);
        // Two remembered shapes holding one vine count it once.
        std::vector<Shape> const both{ Shape::Cone(90.f, 10.f), Shape::Cone(60.f, 12.f) };
        CHECK_NEAR(VR::FrontalAimWeight(both, boss, east, { { At(0.f, 6.f), 1.f } }, kSlackDeg), 1.f, 1e-6);
    }

    void TestAimScore()
    {
        Vec3 const boss{ 0.f, 0.f, 0.f };
        std::vector<VR::ProtectedUnit> const vines{ { At(0.f, 6.f), 1.f }, { At(10.f, 8.f), 1.f } };
        std::vector<Vec3> const members{ At(180.f, 5.f) };
        VR::FrontalScore const e = VR::ScoreFrontal(Slam(), boss, At(0.f, 3.f), members, {}, kMargin, kSlackDeg,
            vines);
        CHECK(!e.members && e.weight == 0.f && e.aim == 2.f);
        VR::FrontalScore const w = VR::ScoreFrontal(Slam(), boss, At(180.f, 3.f), members, {}, kMargin, kSlackDeg,
            vines);
        CHECK(w.members && w.aim == 0.f);
        // No aims passed: aim 0, the rest as BM-S scored it.
        VR::FrontalScore const plain = VR::ScoreFrontal(Slam(), boss, At(0.f, 3.f), members, {}, kMargin, kSlackDeg);
        CHECK(plain.aim == 0.f && plain.members == e.members && plain.weight == e.weight);
        // Wanted: a member in it, or aimed weight in reach the frontal does not hold yet.
        CHECK(VR::RefaceWanted(w, 2.f));
        CHECK(!VR::RefaceWanted(e, 2.f));               // everything aimed already
        VR::FrontalScore north = VR::ScoreFrontal(Slam(), boss, At(90.f, 3.f), {}, {}, kMargin, kSlackDeg, vines);
        CHECK(!VR::RefaceWanted(north) && VR::RefaceWanted(north, 2.f));
        CHECK(!VR::RefaceWanted(north, 0.f));           // no aims: the BM-S rule
    }

    VR::FrontalScore Sc(bool members, float weight, float aim = 0.f)
    {
        VR::FrontalScore s;
        s.members = members;
        s.weight = weight;
        s.aim = aim;
        return s;
    }

    void TestAimOrder()
    {
        // No aims: the BM-S checks unchanged (stockade_bms_test TestRefaceOrder).
        std::vector<VR::FrontalScore> const mixed{ Sc(false, 2.f), Sc(false, 1.f), Sc(false, 0.f), Sc(false, 1.f),
            Sc(true, 0.f) };
        CHECK((VR::RefaceOrder(mixed, Sc(true, 3.f)) == std::vector<std::size_t>{ 2, 1, 3, 0 }));
        CHECK((VR::RefaceOrder(mixed, Sc(false, 2.f)) == std::vector<std::size_t>{ 2, 1, 3 }));
        CHECK((VR::RefaceOrder(mixed, Sc(false, 1.f)) == std::vector<std::size_t>{ 2 }));
        // Aims: most aim first, nearest first among equals; a member's point never, however much it aims.
        std::vector<VR::FrontalScore> const aims{ Sc(false, 0.f, 1.f), Sc(false, 0.f, 3.f), Sc(true, 0.f, 5.f),
            Sc(false, 0.f, 3.f), Sc(false, 0.f, 0.f) };
        CHECK((VR::RefaceOrder(aims, Sc(false, 0.f, 0.f)) == std::vector<std::size_t>{ 1, 3, 0 }));
        CHECK((VR::RefaceOrder(aims, Sc(false, 0.f, 1.f)) == std::vector<std::size_t>{ 1, 3 }));
        CHECK(VR::RefaceOrder(aims, Sc(false, 0.f, 3.f)).empty());     // no strict gain: stand
        // A member in it now: every member-free point, most aim first.
        CHECK((VR::RefaceOrder(aims, Sc(true, 0.f, 4.f)) == std::vector<std::size_t>{ 1, 3, 0, 4 }));
        // Protects rank first: less protected weight beats more aim; more protected weight is never an aim gain.
        std::vector<VR::FrontalScore> const both{ Sc(false, 1.f, 4.f), Sc(false, 0.f, 1.f), Sc(false, 2.f, 9.f) };
        CHECK((VR::RefaceOrder(both, Sc(false, 1.f, 0.f)) == std::vector<std::size_t>{ 1, 0 }));
        CHECK((VR::RefaceOrder(both, Sc(true, 0.f, 0.f)) == std::vector<std::size_t>{ 1, 0, 2 }));
    }

    // Verdan's heroic: three vines rooted north-east of him and one south-west, a healer standing north-west; the
    // tank's ring points every 15 degrees 3 yd out. The first pick aims at the most vines and never holds the healer.
    void TestVineRing()
    {
        Vec3 const boss{ 0.f, 0.f, 0.f };
        std::vector<VR::ProtectedUnit> const vines{ { At(35.f, 6.f), 1.f }, { At(45.f, 7.f), 1.f },
            { At(55.f, 6.f), 1.f }, { At(200.f, 5.f), 1.f } };
        std::vector<Vec3> const members{ At(130.f, 8.f) };
        std::vector<VR::FrontalScore> scores;
        for (int k = 0; k < 24; ++k)
            scores.push_back(VR::ScoreFrontal(Slam(), boss, At(15.f * k, 3.f), members, {}, kMargin, kSlackDeg,
                vines));
        VR::FrontalScore const now = scores[14];        // the tank at 210 degrees: one vine (200 degrees)
        CHECK(!now.members && now.aim == 1.f);
        std::vector<std::size_t> const order = VR::RefaceOrder(scores, now);
        CHECK(!order.empty());
        if (!order.empty())
        {
            CHECK(scores[order.front()].aim == 3.f);    // all three north-east vines
            CHECK(order.front() >= 2 && order.front() <= 4);    // 30 to 60 degrees
        }
        for (std::size_t i : order)
            CHECK(!scores[i].members && scores[i].aim > now.aim);
        // A member standing among the vines: the aim gives way (that point holds the member).
        std::vector<Vec3> const inVines{ At(45.f, 5.f) };
        std::vector<VR::FrontalScore> blocked;
        for (int k = 0; k < 24; ++k)
            blocked.push_back(VR::ScoreFrontal(Slam(), boss, At(15.f * k, 3.f), inVines, {}, kMargin, kSlackDeg,
                vines));
        for (std::size_t i : VR::RefaceOrder(blocked, blocked[14]))
            CHECK(!blocked[i].members);
        CHECK(blocked[3].members);
    }

    void TestAimDescriptor()
    {
        Descriptor d;
        CHECK(d.Empty());
        d.frontalAims.emplace_back(5779u);
        CHECK(!d.Empty());
        CHECK(d.frontalAims.front().entry == 5779u && d.frontalAims.front().weight == kFrontalProtectWeight);
        FrontalAimEntry const one = FrontalAimEntry::ForUnit(0xF130001234000001ull, 2.f);
        CHECK(one.guid == 0xF130001234000001ull && one.entry == 0 && one.weight == 2.f);
        CHECK(d.frontalProtects.empty());               // aims and protects are separate lists
    }

    // ---- F27: LongestRay ----

    void TestLongestRay()
    {
        float const step = Geo::DegToRad(15.f);
        // NAVMESH's Kresh spawn: one 40 yd lane at 330 degrees (index 22), the rest short.
        std::vector<float> rays(DropSpot::kLongestRayBearings, 8.f);
        rays[22] = 40.f;
        rays[5] = 29.f;
        CHECK(DropSpot::PickLongestRay(rays, 0.f, step, 0.f) == 22);
        CHECK(DropSpot::PickLongestRay(rays, 0.f, step, Geo::DegToRad(75.f)) == 22);    // length first
        // Ties within 0.5 yd go to the bearing nearest the carrier's.
        rays[5] = 39.7f;
        CHECK(DropSpot::PickLongestRay(rays, 0.f, step, Geo::DegToRad(80.f)) == 5);
        CHECK(DropSpot::PickLongestRay(rays, 0.f, step, Geo::DegToRad(300.f)) == 22);
        CHECK(DropSpot::PickLongestRay(rays, 0.f, step, Geo::DegToRad(-30.f)) == 22);   // wraps
        rays[5] = 39.4f;
        CHECK(DropSpot::PickLongestRay(rays, 0.f, step, Geo::DegToRad(80.f)) == 22);    // past the tie band
        // Exact ties: the lower index among equal turns.
        std::vector<float> const flat(4, 10.f);
        CHECK(DropSpot::PickLongestRay(flat, 0.f, Geo::DegToRad(90.f), Geo::DegToRad(45.f)) == 0);
        // Nothing free, or nothing at all.
        CHECK(DropSpot::PickLongestRay(std::vector<float>(24, 0.f), 0.f, step, 0.f) == -1);
        CHECK(DropSpot::PickLongestRay({}, 0.f, step, 0.f) == -1);
        std::vector<float> withNan(3, std::numeric_limits<float>::quiet_NaN());
        withNan[1] = 5.f;
        CHECK(DropSpot::PickLongestRay(withNan, 0.f, step, 0.f) == 1);
        // The stand: as far as the ray goes less the wall pad, standYd, MaxRange; never below 0.
        CHECK_NEAR(DropSpot::LongestRayStandYd(40.f, 0.f, 0.f), 38.f, 1e-6);
        CHECK_NEAR(DropSpot::LongestRayStandYd(40.f, 25.f, 0.f), 25.f, 1e-6);
        CHECK_NEAR(DropSpot::LongestRayStandYd(20.f, 25.f, 0.f), 18.f, 1e-6);
        CHECK_NEAR(DropSpot::LongestRayStandYd(40.f, 0.f, 30.f), 30.f, 1e-6);
        CHECK_NEAR(DropSpot::LongestRayStandYd(1.f, 0.f, 0.f), 0.f, 1e-6);
        // `.mech test drop=ray`.
        std::optional<DropSpot::Flags> const f = DropSpot::ParseFlags("ray,far");
        CHECK(f && f->ray && f->far && !f->edge);
        std::optional<DropSpot::Flags> const g = DropSpot::ParseFlags("edge");
        CHECK(g && !g->ray);
    }
}

int main()
{
    TestPhaseMask();
    TestAimWeight();
    TestAimScore();
    TestAimOrder();
    TestVineRing();
    TestAimDescriptor();
    TestLongestRay();
    return Report("wc_bmw1_test");
}
