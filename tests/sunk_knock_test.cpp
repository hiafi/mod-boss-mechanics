// Standalone tests for the Sunken Temple BM-ST1 drill step `knock` (HANDOFF §3.4 and §3.9 row 1; FF 11 row 1, F26):
// - the grammar (Drill::ParseKnock in src/MechanicDrill.h): Gale's four gusts, Turn Back's throw by cluster count,
//   the judges and every refusal;
// - the pure halves the runner (ScheduleKnock in src/MechanicCommand.cpp) calls: the knock offsets, the point, the
//   reach, the cluster count, the throw, Unit::KnockbackFrom's speed and source, the landing and both judges;
// - a flat-floor model of Gale (the design's "a player who keeps running holds within a few yards; one who stands
//   still ends 20 yd back") and of Turn Back's five / four / alone throws.
// Build: tests/run.sh (alias `sunk`).

#include "check.h"
#include "MechanicDrill.h"
#include "MechanicGeometry.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <vector>

using namespace BossMechanics;
using Geo::Vec3;

namespace
{
    float Dist2d(Vec3 const& a, Vec3 const& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    // The engine's flight time for a knockback of vertical speed `speedZ` (MoveKnockbackFrom: 2 x speedZ / g).
    float FlightSecs(float speedZ)
    {
        return 2.f * speedZ / Drill::kKnockGravity;
    }

    void Grammar()
    {
        // Gale (S:475): four 5 yd gusts 1.5 s apart over the 6 s channel; he advances for each player > 10 yd away.
        std::optional<Drill::KnockStep> const gale = Drill::ParseKnock("knock 5 6000 n=4 gap=1500 far=10 tag=1411");
        CHECK(gale.has_value());
        if (gale)
        {
            CHECK_NEAR(gale->yd, 5.f, 1e-6);
            CHECK(gale->ms == 6000 && gale->n == 4 && gale->gapMs == 1500);
            CHECK_NEAR(gale->farYd, 10.f, 1e-6);
            CHECK(gale->tag == 1411 && !gale->alone && gale->byCount.empty());
            CHECK_NEAR(gale->radiusYd, 0.f, 1e-6);
            CHECK_NEAR(gale->speedZ, Drill::kDefaultKnockSpeedZ, 1e-6);
            CHECK((Drill::KnockOffsets(*gale) == std::vector<std::uint32_t>{ 0, 1500, 3000, 4500 }));
        }

        // Turn Back (S:474): alone 15, two 11, three 7, four 4, five 2 yd; alone is the failure.
        std::optional<Drill::KnockStep> const back = Drill::ParseKnock(
            "knock 0 3000 bycount=15:11:7:4:2 cluster=5 alone=1 tag=1412");
        CHECK(back.has_value());
        if (back)
        {
            CHECK_NEAR(back->yd, 0.f, 1e-6);
            CHECK((back->byCount == std::vector<float>{ 15.f, 11.f, 7.f, 4.f, 2.f }));
            CHECK_NEAR(back->clusterYd, 5.f, 1e-6);
            CHECK(back->alone && back->tag == 1412 && back->n == 1);
            CHECK((Drill::KnockOffsets(*back) == std::vector<std::uint32_t>{ 0 }));
        }

        // No Way Back (heroic, S:530): the throws x1.5 and x2.25 are plain decimals.
        std::optional<Drill::KnockStep> const hard = Drill::ParseKnock(
            "knock 11.25 6000 n=4 gap=1500 at=-2:0.5 r=40 speedz=9 far=10 tag=1413");
        CHECK(hard.has_value());
        if (hard)
        {
            CHECK_NEAR(hard->yd, 11.25f, 1e-5);
            CHECK_NEAR(hard->ahead, -2.f, 1e-6);
            CHECK_NEAR(hard->left, 0.5f, 1e-6);
            CHECK_NEAR(hard->radiusYd, 40.f, 1e-6);
            CHECK_NEAR(hard->speedZ, 9.f, 1e-6);
        }

        // No judge, no tag: a plain push.
        std::optional<Drill::KnockStep> const plain = Drill::ParseKnock("knock 8 1000");
        CHECK(plain && plain->tag == 0 && plain->farYd == 0.f && plain->n == 1);

        // The edges that pass: n gaps that end exactly on ms; the most knocks; a long bycount list.
        CHECK(Drill::ParseKnock("knock 5 4500 n=4 gap=1500").has_value());
        CHECK(Drill::ParseKnock("knock 5 9000 n=10 gap=1000").has_value());
        CHECK(Drill::ParseKnock("knock 0 1000 bycount=1:2:3:4:5:6:7:8:9:10").has_value());
        CHECK(Drill::ParseKnock("knock 40 120000").has_value());

        for (char const* bad : {
            "knock",                                            // no size, no ms
            "knock 5",                                          // no ms
            "knock 0 3000",                                     // no throw and no bycount
            "knock 5 3000 bycount=15:2",                        // both
            "knock 41 3000",                                    // past kMaxKnockYd
            "knock -5 3000",                                    // signed size
            "knock 5 0",                                        // no length
            "knock 5 120001",                                   // past kMaxWalkMs
            "knock 5 4499 n=4 gap=1500",                        // the last knock past the step
            "knock 5 9000 n=11 gap=500",                        // past kMaxKnocks
            "knock 5 3000 n=0",                                 // no knock
            "knock 5 3000 n=2 gap=200",                         // under kMinKnockGapMs
            "knock 5 3000 cluster=5",                           // cluster= belongs to bycount=
            "knock 5 3000 alone=1 tag=1",                       // alone= too
            "knock 0 3000 bycount=15:2 alone=1",                // a judge without its tag
            "knock 5 3000 far=10",                              // the same
            "knock 5 3000 tag=1",                               // a tag without a judge
            "knock 5 3000 far=10 tag=0",                        // tag 0
            "knock 0 3000 bycount=15:2 alone=2 tag=1",          // alone=1 only
            "knock 0 3000 bycount=15::2",                       // an empty entry
            "knock 0 3000 bycount=15:0",                        // a zero throw
            "knock 0 3000 bycount=15:41",                       // past kMaxKnockYd
            "knock 0 1000 bycount=1:2:3:4:5:6:7:8:9:10:11",     // past kMaxKnockByCount
            "knock 0 3000 bycount=15:2 cluster=0",              // no cluster
            "knock 5 3000 speedz=0.5",                          // under kMinKnockSpeedZ
            "knock 5 3000 speedz=21",                           // over kMaxKnockSpeedZ
            "knock 5 3000 r=101",                               // past kMaxKnockRadiusYd
            "knock 5 3000 at=2",                                // at= needs both halves
            "knock 5 3000 at=41:0",                             // at= out of reach
            "knock 5 3000 dmg=500",                             // no damage keys
            "knock 5 3000 pct=40",
            "knock 5 3000 n=2 n=3",                             // a key twice
            "knock 5 3000 repeat=4",                            // the plain steps' repeat=, not this step's n=
            "knockback 5 3000",                                 // not the step
        })
        {
            bool const refused = !Drill::ParseKnock(bad);
            CHECK(refused);
            if (!refused)
                std::printf("  accepted: %s\n", bad);
        }

        // Never a damage step (DamageShape), and its plan keys strip like every step's.
        CHECK(!Drill::DamageShape("knock"));
        CHECK(!Drill::DamageStep("knock 5 6000 n=4 gap=1500 far=10 tag=1"));
        CHECK(Drill::PlanKeysOk("knock 5 6000 n=4 gap=1500 after=resolve cycle=even"));
        CHECK(Drill::ParseKnock(Drill::StripPlanKeys("knock 5 6000 n=4 gap=1500 after=resolve cycle=even")));
    }

    void Pieces()
    {
        // The point: the selected unit shifted along the run's facing (ahead, left), as the dream portal.
        Drill::KnockStep k;
        k.ahead = 2.f;
        k.left = 1.f;
        Vec3 const p = Drill::KnockPoint({ 10.f, 20.f, 3.f }, 0.f, k);
        CHECK_NEAR(p.x, 12.f, 1e-5);
        CHECK_NEAR(p.y, 21.f, 1e-5);
        CHECK_NEAR(p.z, 3.f, 1e-6);
        Vec3 const q = Drill::KnockPoint({ 0.f, 0.f, 0.f }, Geo::kPi / 2.f, k);     // facing +y: ahead is +y, left -x
        CHECK_NEAR(q.x, -1.f, 1e-5);
        CHECK_NEAR(q.y, 2.f, 1e-5);

        // Reach: r=0 every member, else within r (edge in).
        CHECK(Drill::KnockReaches(0.f, 500.f));
        CHECK(Drill::KnockReaches(10.f, 10.f));
        CHECK(!Drill::KnockReaches(10.f, 10.01f));

        // The engine's sum: distance = 2 x speedXY x speedZ / g, so the speed for 5 yd at 7 is 5 g / 14.
        float const sxy = Drill::KnockSpeedXY(5.f, 7.f);
        CHECK_NEAR(sxy, 5.f * Drill::kKnockGravity / 14.f, 1e-4);
        CHECK_NEAR(2.f * sxy * 7.f / Drill::kKnockGravity, 5.f, 1e-4);
        CHECK_NEAR(Drill::KnockSpeedXY(15.f, 7.f), 3.f * sxy, 1e-4);
        CHECK(Drill::KnockSpeedXY(0.f, 7.f) == 0.f);
        CHECK(Drill::KnockSpeedXY(5.f, 0.f) == 0.f);

        // The source: the point, or 1 yd along the facing from a member on it (it flies along facing + pi).
        Vec3 const point{ 0.f, 0.f, 0.f };
        Vec3 const off{ 3.f, 4.f, 0.f };
        Vec3 const s1 = Drill::KnockSource(point, off, 1.f);
        CHECK(s1.x == point.x && s1.y == point.y);
        Vec3 const on{ 0.2f, 0.f, 0.f };
        Vec3 const s2 = Drill::KnockSource(point, on, 0.f);
        CHECK_NEAR(s2.x, 1.2f, 1e-5);
        CHECK_NEAR(s2.y, 0.f, 1e-5);
        Vec3 const land = Drill::KnockLanding(s2, on, 5.f);
        CHECK_NEAR(land.x, -4.8f, 1e-4);    // facing 0 turned round: toward -x
        Vec3 const land2 = Drill::KnockLanding(point, off, 5.f);
        CHECK_NEAR(land2.x, 6.f, 1e-4);
        CHECK_NEAR(land2.y, 8.f, 1e-4);
        CHECK_NEAR(Dist2d(Drill::KnockLanding(point, point, 5.f), point), 0.f, 1e-6);

        // The judges.
        CHECK(Drill::KnockFarFails(10.f, 10.01f));
        CHECK(!Drill::KnockFarFails(10.f, 10.f));
        CHECK(!Drill::KnockFarFails(0.f, 99.f));
        CHECK(Drill::KnockAloneFails(true, 1));
        CHECK(!Drill::KnockAloneFails(true, 2));
        CHECK(!Drill::KnockAloneFails(false, 1));
    }

    // Turn Back: the cluster counts are read on the places before anyone moves.
    void TurnBack()
    {
        std::optional<Drill::KnockStep> const k = Drill::ParseKnock(
            "knock 0 3000 bycount=15:11:7:4:2 cluster=5 alone=1 tag=1412");
        CHECK(k.has_value());
        if (!k)
            return;

        // Five on the tank's 5 yd stack, 4 yd in front of him: 2 yd each, nobody alone.
        std::vector<Vec3> five{ { 4.f, 0.f, 0.f }, { 5.f, 1.f, 0.f }, { 5.f, -1.f, 0.f }, { 6.f, 0.5f, 0.f },
            { 6.f, -0.5f, 0.f } };
        for (std::size_t i = 0; i < five.size(); ++i)
        {
            std::uint32_t const c = Drill::KnockClusterCount(five, i, k->clusterYd);
            CHECK(c == 5);
            CHECK_NEAR(Drill::KnockDistance(*k, c), 2.f, 1e-6);
            CHECK(!Drill::KnockAloneFails(k->alone, c));
        }

        // Four stacked and one ranged 20 yd out: 4 yd for the four, 15 yd and the failure for the one.
        std::vector<Vec3> four = five;
        four[4] = { 24.f, 0.f, 0.f };
        for (std::size_t i = 0; i < 4; ++i)
            CHECK(Drill::KnockClusterCount(four, i, k->clusterYd) == 4);
        std::uint32_t const lone = Drill::KnockClusterCount(four, 4, k->clusterYd);
        CHECK(lone == 1);
        CHECK_NEAR(Drill::KnockDistance(*k, lone), 15.f, 1e-6);
        CHECK(Drill::KnockAloneFails(k->alone, lone));
        Vec3 const boss{ 0.f, 0.f, 0.f };
        Vec3 const landed = Drill::KnockLanding(boss, four[4], Drill::KnockDistance(*k, lone));
        CHECK_NEAR(Dist2d(landed, boss), 39.f, 1e-4);

        // Pairs: two and two and one; a count past the list takes the last entry; an out-of-range index counts 0.
        std::vector<Vec3> pairs{ { 4.f, 0.f, 0.f }, { 5.f, 0.f, 0.f }, { 4.f, 20.f, 0.f }, { 5.f, 20.f, 0.f },
            { 30.f, -30.f, 0.f } };
        CHECK(Drill::KnockClusterCount(pairs, 0, k->clusterYd) == 2);
        CHECK_NEAR(Drill::KnockDistance(*k, 2), 11.f, 1e-6);
        CHECK_NEAR(Drill::KnockDistance(*k, 3), 7.f, 1e-6);
        CHECK_NEAR(Drill::KnockDistance(*k, 9), 2.f, 1e-6);
        CHECK_NEAR(Drill::KnockDistance(*k, 0), 15.f, 1e-6);
        CHECK(Drill::KnockClusterCount(pairs, 5, k->clusterYd) == 0);

        // The cluster edge is in (5.0 yd apart counts).
        std::vector<Vec3> edge{ { 0.f, 0.f, 0.f }, { 5.f, 0.f, 0.f } };
        CHECK(Drill::KnockClusterCount(edge, 0, 5.f) == 2);
        CHECK(Drill::KnockClusterCount(edge, 0, 4.99f) == 1);

        // Without bycount= every member takes <yd>.
        Drill::KnockStep flat;
        flat.yd = 8.f;
        CHECK_NEAR(Drill::KnockDistance(flat, 1), 8.f, 1e-6);
        CHECK_NEAR(Drill::KnockDistance(flat, 5), 8.f, 1e-6);
    }

    // Gale on flat floor: a member runs at the boss at 7 yd/s between gusts (not while flying); one stands still.
    void Gale()
    {
        std::optional<Drill::KnockStep> const k = Drill::ParseKnock("knock 5 6000 n=4 gap=1500 far=10 tag=1411");
        CHECK(k.has_value());
        if (!k)
            return;
        Vec3 const boss{ 0.f, 0.f, 0.f };
        float const flight = FlightSecs(k->speedZ);
        CHECK_NEAR(flight, 0.7257f, 1e-3);
        auto run = [&](Vec3 start, float speed)
        {
            Vec3 p = start;
            std::vector<std::uint32_t> const at = Drill::KnockOffsets(*k);
            for (std::size_t i = 0; i < at.size(); ++i)
            {
                Vec3 const point = Drill::KnockPoint(boss, 0.f, *k);
                if (!Drill::KnockReaches(k->radiusYd, Dist2d(point, p)))
                    continue;
                Vec3 const source = Drill::KnockSource(point, p, 0.f);
                p = Drill::KnockLanding(source, p, Drill::KnockDistance(*k, 1));
                // Until the next gust (or the step's end), minus the flight: run straight back in, no closer than 3 yd.
                std::uint32_t const next = i + 1 < at.size() ? at[i + 1] : k->ms;
                float const secs = static_cast<float>(next - at[i]) / 1000.f - flight;
                float const d = Dist2d(p, boss);
                float const close = std::min(std::max(0.f, d - 3.f), std::max(0.f, secs) * speed);
                if (d > 0.f)
                {
                    p.x -= p.x / d * close;
                    p.y -= p.y / d * close;
                }
            }
            return Dist2d(p, boss);
        };
        // The runner holds within a few yards (the design's "holds within a few yards").
        float const runner = run({ 4.f, 0.f, 0.f }, 7.f);
        CHECK(runner <= 5.f);
        CHECK(!Drill::KnockFarFails(k->farYd, runner));
        // Standing still from 2 yd: four gusts of 5 yd = 22 yd back (the design's "ends 20 yd back"), a far= failure.
        float const still = run({ 2.f, 0.f, 0.f }, 0.f);
        CHECK_NEAR(still, 22.f, 1e-3);
        CHECK(Drill::KnockFarFails(k->farYd, still));
        // A member on the boss's spot flies away along the run's facing turned round, then the next gusts push on.
        float const onSpot = run({ 0.f, 0.f, 0.f }, 0.f);
        CHECK_NEAR(onSpot, 20.f, 1e-3);
    }
}

int main()
{
    Grammar();
    Pieces();
    TurnBack();
    Gale();
    return Report("sunk_knock_test");
}
