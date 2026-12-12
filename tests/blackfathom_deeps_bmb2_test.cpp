// Standalone tests for the Blackfathom Deeps BM-B2 additions (HANDOFF §3.4 F60 and the bot side of F59; §7 #12 A,
// rule 102; the user's depth probe of 2026-12-11), src/MechanicDepth.h:
// - the gate (F-1b, R-1-FW MJ-1 and MN-1): a bot is in a volume when it swims by the engine's liquid read, never by
//   Player::IsInWater (false for every playerbot); the hop links' swim refusal reads the same test;
// - the Forgotten Pool's volume: the user's four probe points are in it at their depths; the walkway, the Kelris hall,
//   the ramp top, Aku'mai's cavern and Baron's pool are not;
// - the floor snap's verdicts (floor, surface sheet or walkway, outside) and the probe box reaching floor to surface;
// - the straight swim leg (the settle from the column to the floor): its rule and each refusal;
// - the column hitbox (players swim: a floor band misses a human 4 yd up, a column does not) and the arrival spot;
// - the solver with an oracle modelled on NavOracle's depth branch: a bot high in the water under a circle finds a
//   floor spot (and only a floor spot), where the pre-BM-B2 oracle (5 yd probe, shortcut refused) finds nothing.
// Build: tests/run.sh (or g++ -std=c++20 -I src -I tests tests/blackfathom_deeps_bmb2_test.cpp).

#include "check.h"
#include "MechanicDepth.h"
#include "MechanicGeometry.h"
#include "MechanicSolver.h"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace BossMechanics;
using Geo::Pose;
using Geo::Vec3;
using Ms = std::chrono::milliseconds;

namespace
{
    Ms const kNow{ 100000 };
    constexpr float kSurface = -31.774f;    // the user's probe: the same at every point

    // The user's floor points (.gps after a dive, 2026-12-11) and their measured depths.
    struct ProbePoint
    {
        Vec3 at;
        float depth;
    };
    ProbePoint const kProbes[] = {
        { { -783.956f, -70.516f, -44.509f }, 12.7f },
        { { -803.385f, -110.300f, -37.836f }, 6.1f },
        { { -798.995f, -140.617f, -38.643f }, 6.9f },
        { { -780.884f, -159.448f, -46.824f }, 15.1f },
    };

    Depth::Volume const& Pool()
    {
        return Depth::BlackfathomDeepsForgottenPool();
    }

    void TestPoolVolume()
    {
        Depth::Volume const& v = Pool();
        CHECK(v.mapId == 48u);
        CHECK_NEAR(v.surfaceZ, kSurface, 1e-3);
        CHECK(v.floorMinZ < v.floorMaxZ && v.floorMaxZ < v.surfaceZ);
        // Every probe point is in the pool, at its measured depth, and above the floor's lowest z.
        for (ProbePoint const& p : kProbes)
        {
            CHECK(Depth::VolumeOf(48, p.at) == &v);
            CHECK_NEAR(v.surfaceZ - p.at.z, p.depth, 0.1);
            CHECK(p.at.z >= v.floorMinZ && p.at.z <= v.floorMaxZ + 3.f);
            // A swimmer anywhere between that floor and the surface is in it too.
            CHECK(Depth::VolumeOf(48, Vec3{ p.at.x, p.at.y, (p.at.z + kSurface) * 0.5f }) == &v);
        }
        // Old Serra'kis's patrol points and centroid, the Fathom Stone on the floor.
        CHECK(Depth::VolumeOf(48, Vec3{ -746.7f, -169.4f, -50.6f }) == &v);
        CHECK(Depth::VolumeOf(48, Vec3{ -768.9f, -171.3f, -48.f }) == &v);
        CHECK(Depth::VolumeOf(48, Vec3{ -782.02f, -63.59f, -45.09f }) == &v);
        // Not in it: the walkway over the stone, the ramp top, the walkway's ankle-deep north end, Kelris's hall, the
        // portal, Aku'mai's cavern, Baron's pool, another map, a point at the very surface.
        CHECK(Depth::VolumeOf(48, Vec3{ -782.0f, -63.6f, -29.6f }) == nullptr);
        CHECK(Depth::VolumeOf(48, Vec3{ -740.39f, -2.38f, -31.28f }) == nullptr);
        CHECK(Depth::VolumeOf(48, Vec3{ -760.f, -20.f, -31.3f }) == nullptr);
        CHECK(Depth::VolumeOf(48, Vec3{ -818.832f, -155.576f, -25.792f }) == nullptr);
        CHECK(Depth::VolumeOf(48, Vec3{ -818.36f, -200.65f, -25.79f }) == nullptr);
        CHECK(Depth::VolumeOf(48, Vec3{ -848.45f, -453.87f, -33.89f }) == nullptr);
        CHECK(Depth::VolumeOf(48, Vec3{ -328.73f, 43.61f, -60.f }) == nullptr);
        CHECK(Depth::VolumeOf(47, kProbes[0].at) == nullptr);
        CHECK(Depth::VolumeOf(48, Vec3{ -783.956f, -70.516f, kSurface - 0.2f }) == nullptr);
        // Deeper than the floor's lowest point by more than the slack: no (a probe through the floor).
        CHECK(Depth::VolumeOf(48, Vec3{ -783.956f, -70.516f, v.floorMinZ - 4.f }) == nullptr);
        // VolumeOver (a script's floor lookup) answers by x/y only: the hall stands over the pool's box.
        CHECK(Depth::VolumeOver(48, -818.832f, -155.576f) == &v);
        CHECK(Depth::VolumeOver(48, -848.45f, -453.87f) == nullptr);
        CHECK(Depth::VolumeOver(1, -818.832f, -155.576f) == nullptr);
    }

    void TestSnap()
    {
        Depth::Volume const& v = Pool();
        for (ProbePoint const& p : kProbes)
            CHECK(Depth::ClassifySnap(v, p.at) == Depth::Snap::Floor);
        CHECK(Depth::ClassifySnap(v, Vec3{ -783.7f, -133.6f, -31.4f }) == Depth::Snap::Surface);     // the sheet
        CHECK(Depth::ClassifySnap(v, Vec3{ -782.0f, -63.6f, -29.6f }) == Depth::Snap::Surface);      // the walkway
        CHECK(Depth::ClassifySnap(v, Vec3{ -746.7f, -10.9f, -35.2f }) == Depth::Snap::Floor);        // the ramp foot
        CHECK(Depth::ClassifySnap(v, Vec3{ -900.f, -100.f, -45.f }) == Depth::Snap::Outside);
        CHECK(Depth::RefuseSnap(v, Vec3{ -783.7f, -133.6f, -31.4f }));
        CHECK(!Depth::RefuseSnap(v, kProbes[3].at));
        // The probe box reaches from under the lowest floor to past the surface (Detour half extents).
        float const lo = v.ProbeCenterZ() - v.ProbeHalfHeightYd();
        float const hi = v.ProbeCenterZ() + v.ProbeHalfHeightYd();
        CHECK(lo <= v.floorMinZ - 1.f);
        CHECK(hi >= v.surfaceZ + 0.5f);
        // ...and its center is under every floor: the nearest polygon in it is the lowest (the floor, not the sheet).
        CHECK(v.ProbeCenterZ() < v.floorMinZ);
        // ...and stops under the hall (-25.8): a hall polygon is never in the box.
        CHECK(hi < -25.8f);
    }

    void TestSwimLeg()
    {
        Depth::Volume const& v = Pool();
        Vec3 const floorA = kProbes[0].at;                      // floor -44.509
        Vec3 const high{ floorA.x, floorA.y, -35.f };           // 9.5 yd above it
        Vec3 const spot{ floorA.x + 8.f, floorA.y, -44.3f };    // a floor spot 8 yd away
        using SV = Depth::SwimVerdict;
        CHECK(Depth::JudgeSwimLeg(v, high, floorA.z, spot, -44.3f) == SV::Ok);
        // No floor under the bot (a hole in the mesh): it is above the floor.
        CHECK(Depth::JudgeSwimLeg(v, high, Depth::kNoFloor, spot, -44.3f) == SV::Ok);
        // On the floor (2 yd above it): the navmesh decides.
        CHECK(Depth::JudgeSwimLeg(v, Vec3{ floorA.x, floorA.y, floorA.z + 2.f }, floorA.z, spot, -44.3f)
            == SV::OnFloor);
        // Just past the floor band: a swimmer.
        CHECK(Depth::JudgeSwimLeg(v, Vec3{ floorA.x, floorA.y, floorA.z + Depth::kFloorBandYd + 0.1f }, floorA.z, spot,
            -44.3f) == SV::Ok);
        // A spot in the water column (6 yd over its floor) or with no floor or at the sheet: no pick (rule 102).
        CHECK(Depth::JudgeSwimLeg(v, high, floorA.z, Vec3{ spot.x, spot.y, -38.3f }, -44.3f) == SV::NotFloor);
        CHECK(Depth::JudgeSwimLeg(v, high, floorA.z, spot, Depth::kNoFloor) == SV::NotFloor);
        CHECK(Depth::JudgeSwimLeg(v, high, floorA.z, Vec3{ spot.x, spot.y, -31.4f }, -31.4f) == SV::NotFloor);
        // From the surface, from the walkway, to outside the box: not in the volume.
        CHECK(Depth::JudgeSwimLeg(v, Vec3{ high.x, high.y, -31.5f }, floorA.z, spot, -44.3f) == SV::NotInVolume);
        CHECK(Depth::JudgeSwimLeg(v, Vec3{ -782.0f, -63.6f, -29.6f }, -43.8f, spot, -44.3f) == SV::NotInVolume);
        CHECK(Depth::JudgeSwimLeg(v, high, floorA.z, Vec3{ -900.f, -70.f, -44.f }, -44.f) == SV::NotInVolume);
        // Too long: 41 yd.
        CHECK(Depth::JudgeSwimLeg(v, high, floorA.z, Vec3{ high.x + 40.f, high.y, -44.f }, -44.f) == SV::TooLong);
        CHECK(Depth::JudgeSwimLeg(v, high, floorA.z, Vec3{ high.x + 30.f, high.y, -44.f }, -44.f) == SV::Ok);
    }

    void TestColumnAndArrival()
    {
        Depth::Volume const& v = Pool();
        for (ProbePoint const& p : kProbes)
        {
            Depth::ColumnBand const col = Depth::Column(v, p.at.z);
            Shape s = Shape::Circle(5.f);
            s.zTolerance = col.zTolerance;
            Pose const at{ p.at.x, p.at.y, col.z, 0.f };
            // A bot on the floor, a human at mid-depth, a human just under the surface: all inside.
            CHECK(Geo::Contains(s, at, Vec3{ p.at.x + 1.f, p.at.y, p.at.z }));
            CHECK(Geo::Contains(s, at, Vec3{ p.at.x + 1.f, p.at.y, (p.at.z + kSurface) * 0.5f }));
            CHECK(Geo::Contains(s, at, Vec3{ p.at.x + 1.f, p.at.y, kSurface - 0.3f }));
            // The hall above (-25.8) never is.
            CHECK(!Geo::Contains(s, at, Vec3{ p.at.x + 1.f, p.at.y, -25.8f }));
            // The premise the probe changed: a floor band of +-3 (ZTolerance(3) from the floor) misses a human
            // swimming 4 yd up wherever the pool is deeper than that.
            Shape band = Shape::Circle(5.f);
            band.zTolerance = 3.f;
            CHECK(!Geo::Contains(band, Pose{ p.at.x, p.at.y, p.at.z, 0.f }, Vec3{ p.at.x, p.at.y, p.at.z + 4.f }));
            // The arrival spot: 1.5 yd over the floor, in the volume.
            Vec3 const arrive = Depth::ArrivalSpot(v, p.at.x, p.at.y, p.at.z);
            CHECK_NEAR(arrive.z, p.at.z + Depth::kArrivalLiftYd, 1e-4);
            CHECK(v.Holds(arrive));
        }
        // A unit anchor (the boss 3 yd over a 15.1 yd deep floor): the tolerance reaches the surface.
        float const floorZ = kProbes[3].at.z;
        float const boss = floorZ + 3.f;
        float const tol = Depth::ColumnTolerance(v, boss, floorZ);
        CHECK(boss + tol >= kSurface);
        CHECK(boss - tol <= floorZ);
        // A floor 2 yd under the surface (never in the pool, but the rule holds): the arrival stays under the sheet.
        Vec3 const shallow = Depth::ArrivalSpot(v, -760.f, -20.f, kSurface - 2.f);
        CHECK(shallow.z <= kSurface - Depth::kSheetMarginYd + 1e-4f);
    }

    // ---- the solver with an oracle modelled on NavOracle's depth branch (MechanicBotView.cpp) ----

    // The pool floor in the test: a gentle slope, about 12.5 to 14.5 yd under the surface round the bot.
    float FloorAt(float x, float /*y*/)
    {
        return -44.5f - 0.05f * (x + 783.956f);
    }

    // `depth` false: the oracle before BM-B2 (a 5 yd probe round the candidate's height, a path from more than
    // kFloorBandYd above the floor refused as PathGenerator's shortcut). true: the depth branch (the floor snap,
    // the swim leg when Depth::JudgeSwimLeg says Ok; every ray clear).
    struct PoolOracle : Solver::PathOracle
    {
        bool depth = false;
        uint32_t swims = 0;

        bool Walkable(Vec3& p) override
        {
            float const floorZ = FloorAt(p.x, p.y);
            if (!depth)
            {
                if (std::fabs(p.z - floorZ) > 5.f)
                    return false;
                p.z = floorZ;
                return true;
            }
            Vec3 const snapped{ p.x, p.y, floorZ };
            if (Depth::RefuseSnap(Pool(), snapped))
                return false;
            p = snapped;
            return true;
        }

        bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
        {
            float const fromFloor = FloorAt(from.x, from.y);
            if (!Depth::AboveFloor(from, fromFloor))
            {
                out = { from, to };     // on the floor: the navmesh walks it
                return true;
            }
            if (depth && Depth::JudgeSwimLeg(Pool(), from, fromFloor, to, FloorAt(to.x, to.y))
                == Depth::SwimVerdict::Ok)
            {
                ++swims;
                out = { from, to };
                return true;
            }
            return false;               // PATHFIND_NOT_USING_PATH / FARFROMPOLY_START: refused
        }

        bool Straight(Vec3 const& from, Vec3& to) override
        {
            std::vector<Vec3> path;
            return Walkable(to) && Find(from, to, path);
        }
    };

    Solver::Input PoolScene(Vec3 const& bot)
    {
        Depth::Volume const& v = Pool();
        Solver::Input in;
        in.bot = bot;
        in.now = kNow;
        in.speed = 7.f;
        // A 6 yd circle on the bot's spot, resolving in 2 s: a column hitbox (Depth::Column), floor to surface.
        float const floorZ = FloorAt(bot.x, bot.y);
        Depth::ColumnBand const col = Depth::Column(v, floorZ);
        Solver::Hazard h;
        h.id = 1;
        h.shape = Shape::Circle(6.f);
        h.shape.zTolerance = col.zTolerance;
        h.poses = { Pose{ bot.x, bot.y, col.z, 0.f } };
        h.marginYd = 0.75f;
        h.timing = Solver::MakeInterval(kNow + Ms(2000), kNow + Ms(8000));
        h.lethal = false;
        in.hazards.push_back(h);
        return in;
    }

    void TestSettleSolve()
    {
        Vec3 const high{ -783.956f, -70.516f, -35.f };     // 9.5 yd over the floor, in the column
        CHECK(Depth::VolumeOf(48, high) != nullptr);
        // Before BM-B2: no candidate survives the probe and no path leaves the column: no clean move.
        {
            PoolOracle legacy;
            Solver::Plan const plan = Solver::Solve(PoolScene(high), legacy);
            CHECK(plan.outcome != Solver::Outcome::Move);
            std::printf("legacy oracle at depth: outcome %d\n", static_cast<int>(plan.outcome));
        }
        // With the depth branch: a clean move to a floor spot outside the circle, by a straight swim leg.
        {
            PoolOracle oracle;
            oracle.depth = true;
            Solver::Plan const plan = Solver::Solve(PoolScene(high), oracle);
            CHECK(plan.outcome == Solver::Outcome::Move);
            CHECK(oracle.swims > 0u);
            CHECK_NEAR(plan.target.z, FloorAt(plan.target.x, plan.target.y), 0.05);
            CHECK(Geo::Dist2d(plan.target.x, plan.target.y, high.x, high.y) > 6.f);
            CHECK(Pool().Holds(plan.target));
            std::printf("depth oracle: (%.1f, %.1f, %.1f), floor %.1f, outcome %d, swims %u\n", plan.target.x,
                plan.target.y, plan.target.z, FloorAt(plan.target.x, plan.target.y), static_cast<int>(plan.outcome),
                oracle.swims);
        }
        // A bot already on the floor: the same move with plain floor paths (no swim leg).
        {
            Vec3 const onFloor{ high.x, high.y, FloorAt(high.x, high.y) + 1.f };
            PoolOracle oracle;
            oracle.depth = true;
            Solver::Plan const plan = Solver::Solve(PoolScene(onFloor), oracle);
            CHECK(plan.outcome == Solver::Outcome::Move);
            CHECK(oracle.swims == 0u);
            CHECK_NEAR(plan.target.z, FloorAt(plan.target.x, plan.target.y), 0.05);
        }
    }
}

namespace
{
    // F-1b (R-1-FW MJ-1, MN-1): the gate into the depth rules and the hop links' swim refusal. Player::IsInWater
    // (the client's swim flag) is false for every playerbot, so the old gate never opened; the engine's liquid read
    // (status, surface level) is what the server knows of a bot's water: the user's `.gps` at the four floor points
    // printed status 8 (under water) with the surface at -31.773966, and in Aku'mai's ankle-deep pools status 4 or 1.
    void TestSwimGate()
    {
        Depth::Volume const& v = Pool();
        constexpr float kHeight = 2.03f;    // a human player's collision height (about 2)
        constexpr float kLevel = -31.773966f;
        CHECK(Depth::kLiquidInWater == 0x4u && Depth::kLiquidUnderWater == 0x8u);
        for (ProbePoint const& p : kProbes)
        {
            // The user's read: status 8 at the floor. The bot swims, and the gate opens on the pool.
            CHECK(Depth::Swims(Depth::kLiquidUnderWater, kLevel, p.at.z, kHeight));
            CHECK(Depth::SwimVolumeOf(48, p.at, Depth::Swims(Depth::kLiquidUnderWater, kLevel, p.at.z, kHeight))
                == &v);
            // What the old gate saw for a bot (IsInWater false): no volume, so no depth rule ever ran.
            CHECK(Depth::SwimVolumeOf(48, p.at, false) == nullptr);
            // No water read (status 0) at the same spot: no volume.
            CHECK(!Depth::Swims(0u, kLevel, p.at.z, kHeight));
            // Higher in the column (in water, not under): still swimming.
            Vec3 const mid{ p.at.x, p.at.y, kLevel - 1.8f };
            CHECK(Depth::Swims(Depth::kLiquidInWater, kLevel, mid.z, kHeight));
            CHECK(Depth::SwimVolumeOf(48, mid, true) == &v);
        }
        // Aku'mai's pools (GPS (d)): ankle deep, status 4 in the water and 1 at the edge: wading, not swimming (and
        // outside the volume's box anyway).
        CHECK(!Depth::Swims(Depth::kLiquidInWater, -33.641468f, -33.890f, kHeight));
        CHECK(!Depth::Swims(1u, -33.641468f, -34.103f, kHeight));
        CHECK(Depth::SwimVolumeOf(48, Vec3{ -825.877f, -459.379f, -33.890f }, true) == nullptr);
        // The swim line: the surface 75% of the collision height over the feet (the core's mirror of the client).
        CHECK(!Depth::Swims(Depth::kLiquidInWater, 0.f, -1.5f, 2.f));
        CHECK(Depth::Swims(Depth::kLiquidInWater, 0.f, -1.6f, 2.f));
        // The walkway over the Fathom Stone (above the surface): no swim, no volume.
        CHECK(!Depth::Swims(1u, kLevel, -29.6f, kHeight));
        CHECK(Depth::SwimVolumeOf(48, Vec3{ -782.0f, -63.6f, -29.6f }, true) == nullptr);
        // MN-1, Baron's pool (water -58.1, the rocks' tops -54.4 and up, MechanicLinks.h): a bot on a rock does not
        // swim, so it keeps its links; a bot in the water beside the rocks swims (LinksFor refuses it every link,
        // StepLinkHop drops a pending one), and Baron's pool is no depth volume.
        CHECK(!Depth::Swims(1u, -58.1f, -54.4f, kHeight));
        CHECK(!Depth::Swims(1u, -58.1f, -52.6f, kHeight));
        CHECK(Depth::Swims(Depth::kLiquidUnderWater, -58.1f, -61.f, kHeight));
        CHECK(Depth::Swims(Depth::kLiquidInWater, -58.1f, -59.7f, kHeight));
        CHECK(Depth::SwimVolumeOf(48, Vec3{ -328.73f, 43.61f, -61.f }, true) == nullptr);
    }
}

int main()
{
    TestSwimGate();
    TestPoolVolume();
    TestSnap();
    TestSwimLeg();
    TestColumnAndArrival();
    TestSettleSolve();
    return Report("blackfathom_deeps_bmb2_test");
}
