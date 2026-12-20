// Standalone tests for the Sunken Temple F-1b fixes to shared BM rules:
// - R-1 ruling #9 B, src/MechanicJudge.h AddBackFactionSwapped: a player the Avatar's Cause Insanity (a
//   SPELL_AURA_MOD_FACTION aura) made friendly to the resolve caster is added back to the enemy area search's list,
//   so the swap is no immunity to the registry's hits; never a pet, a dead player, another phase or a duplicate;
// - D5 F75, src/MechanicViewRules.h BlockingMembers: a member the descriptor aims a remembered frontal at (the
//   Avatar's carriers, FrontalAimEntry::ForUnit) never blocks the tank's re-facing, so the aim can turn the cone onto
//   the carriers; every other member still blocks, and with no aimed members the member list is unchanged;
// - CLEAR1-DIAG-SEAL shape 2b, src/MechanicSolver.h ParkUnmet: a Park the bot's spot does not meet counts as one
//   broken player kind, so a tank with no full path to a parking spot (Atal'alarion's seal 45 yd off) steps toward it
//   instead of a 0.0 yd Fallback, and RegionRoute (src/MechanicRoute.h) routes round a pool to it; a met Park, a near
//   one and no Park read as before;
// - R-ST2 B (CLEAR1), src/MechanicDescriptor.h Descriptor::keepControls and Desc::KeepsControl: the control auras the
//   bots never break (the Shade of Eranikus's Deep Slumber); a listed aura is kept, any other and 0 are not, and the
//   list alone makes a descriptor non-empty;
// - CLEAR2 (STAGE-CLEAR2-DIAG-AVATAR), src/MechanicViewRules.h CarrierTaskHolds, SeesOtherCarrier, CarriedAllies
//   (MechanicRef::Contagion): a Contagion carrier's task never holds the bot's spot (BotTask::holds, skipped by the
//   brain's TaskHoldUntil), and its carriers are neither each other's allies nor hazards (judged by Solver::TargetOk,
//   as Watch does); without it the carrier holds and keeps every eligible player, carriers too, out of its circle.
// Build: tests/run.sh (alias `sunk`).

#include "check.h"
#include "MechanicDescriptor.h"
#include "MechanicGeometry.h"
#include "MechanicJudge.h"
#include "MechanicRoute.h"
#include "MechanicSolver.h"
#include "MechanicViewRules.h"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace BossMechanics;
using Geo::Vec3;
using Ms = std::chrono::milliseconds;
namespace VR = BossMechanics::ViewRules;

namespace
{
    constexpr float kMargin = 0.75f;
    constexpr float kSlackDeg = 15.f;

    // ---- ruling #9 B: the faction-swapped player ----

    void TestAddBack()
    {
        // The insane player: a player, alive, wearing the faction aura, friendly to the caster, in its phase, not
        // listed by the enemy search: added back.
        CHECK(Judge::AddBackFactionSwapped(true, true, true, true, true, false));
        // Already listed (the aura left him hostile, as faction 14 would): never twice.
        CHECK(!Judge::AddBackFactionSwapped(true, true, true, true, true, true));
        // A plain friendly player (no faction aura): the search's own rule stands.
        CHECK(!Judge::AddBackFactionSwapped(true, true, false, true, true, false));
        // Hostile but not listed (out of reach, unseen): not the faction's doing, left out.
        CHECK(!Judge::AddBackFactionSwapped(true, true, true, false, true, false));
        // Dead, another phase (the dream), or not a player.
        CHECK(!Judge::AddBackFactionSwapped(true, false, true, true, true, false));
        CHECK(!Judge::AddBackFactionSwapped(true, true, true, true, false, false));
        CHECK(!Judge::AddBackFactionSwapped(false, true, true, true, true, false));

        // Once added, the filter judges him like anyone else (Judge::KeepResolveTarget): inside an eligible shape he
        // is hit; outside, or the tank exempted, he is not.
        Judge::Candidate c;
        c.alive = true;
        c.playerControlled = true;      // GetCharmerOrOwnerPlayerOrPlayerItself: a player, insane or not
        c.player = true;
        c.inside = true;
        c.eligible = true;
        CHECK(Judge::KeepResolveTarget(Kind::Zone, c));
        CHECK(Judge::KeepResolveTarget(Kind::RunOut, c));      // RegistryHit's carrier pass (Nova, the drink)
        CHECK(Judge::KeepResolveTarget(Kind::Frontal, c));
        c.inside = false;
        CHECK(!Judge::KeepResolveTarget(Kind::Zone, c));
        c.inside = true;
        c.tankExempted = true;
        CHECK(!Judge::KeepResolveTarget(Kind::Frontal, c));
    }

    // ---- D5 F75: an aimed member never blocks ----

    // The Avatar at the origin; Drain Blood a 90 degree cone of 20 yd on his facing (D5's kConeDeg, kConeLengthYd).
    std::vector<Shape> Drain()
    {
        return { Shape::Cone(90.f, 20.f) };
    }

    Vec3 At(float bearingDeg, float yd)
    {
        float const b = Geo::DegToRad(bearingDeg);
        return { yd * std::cos(b), yd * std::sin(b), 0.f };
    }

    void TestBlockingMembers()
    {
        std::uint64_t const carrier = 0x10;
        std::uint64_t const healer = 0x20;
        std::uint64_t const dps = 0x30;
        std::vector<VR::MemberSpot> const members{ { carrier, At(0.f, 8.f) }, { healer, At(180.f, 15.f) },
            { dps, At(200.f, 4.f) } };

        // No aimed members: every spot, in order (the M3 and BM-S behavior unchanged).
        std::vector<Vec3> const all = VR::BlockingMembers(members, {});
        CHECK(all.size() == 3u);
        for (std::size_t i = 0; i < all.size() && i < members.size(); ++i)
            CHECK(all[i].x == members[i].p.x && all[i].y == members[i].p.y);
        // The carrier aimed: he no longer blocks; the others do. An aimed guid not in the group changes nothing.
        std::vector<Vec3> const blocking = VR::BlockingMembers(members, { carrier, 0x99 });
        CHECK(blocking.size() == 2u);
        for (Vec3 const& p : blocking)
            CHECK(!(p.x == members[0].p.x && p.y == members[0].p.y));

        // The tank stands east of him (he faces east): the cone holds the carrier.
        Vec3 const boss{ 0.f, 0.f, 0.f };
        Vec3 const tankEast = At(0.f, 3.f);
        std::vector<VR::ProtectedUnit> const aims{ { members[0].p, 1.f } };
        // Before F75 (every member blocks): the carrier in the cone is a member hit, and the east point is refused.
        VR::FrontalScore const before = VR::ScoreFrontal(Drain(), boss, tankEast, all, {}, kMargin, kSlackDeg, aims);
        CHECK(before.members && before.aim == 1.f);
        // After: no member hit, the aim counted, nothing more to want.
        VR::FrontalScore const after = VR::ScoreFrontal(Drain(), boss, tankEast, blocking, {}, kMargin, kSlackDeg,
            aims);
        CHECK(!after.members && after.aim == 1.f);
        CHECK(!VR::RefaceWanted(after, 1.f));
        // Facing north the carrier is outside: the tank wants to turn, and the east point ranks as a gain.
        Vec3 const tankNorth = At(90.f, 3.f);
        VR::FrontalScore const north = VR::ScoreFrontal(Drain(), boss, tankNorth, blocking, {}, kMargin, kSlackDeg,
            aims);
        CHECK(!north.members && north.aim == 0.f && VR::RefaceWanted(north, 1.f));
        std::vector<VR::FrontalScore> const candidates{ after, before };
        std::vector<std::size_t> const order = VR::RefaceOrder(candidates, north);
        CHECK(!order.empty() && order.front() == 0u);
        for (std::size_t i : order)
            CHECK(i != 1u);     // a point whose cone holds a non-aimed member is never taken
        // A non-aimed member in the cone still blocks: the healer east of him.
        std::vector<VR::MemberSpot> const crowded{ { carrier, At(0.f, 8.f) }, { healer, At(5.f, 12.f) } };
        VR::FrontalScore const held = VR::ScoreFrontal(Drain(), boss, tankEast,
            VR::BlockingMembers(crowded, { carrier }), {}, kMargin, kSlackDeg, aims);
        CHECK(held.members);
    }

    // RF-1B n2: the add-back walks the map's players only on a dungeon or raid map (an open-world map's list is the
    // continent's), and the aura test comes before the list search.
    void TestAddBackScope()
    {
        std::ifstream in(std::filesystem::path(__FILE__).parent_path().parent_path() / "src" / "MechanicResolve.cpp");
        std::stringstream text;
        text << in.rdbuf();
        std::string const src = text.str();
        std::size_t const fn = src.find("void AddFactionSwapped(std::list<WorldObject*>& targets)");
        CHECK(fn != std::string::npos);
        std::size_t const gate = src.find("|| !caster->GetMap()->IsDungeon())", fn);
        std::size_t const walk = src.find("caster->GetMap()->GetPlayers()", fn);
        std::size_t const aura = src.find("!player->HasAuraType(SPELL_AURA_MOD_FACTION)", fn);
        std::size_t const listed = src.find("std::find(targets.begin(), targets.end(), player)", fn);
        CHECK(gate != std::string::npos && walk != std::string::npos && gate < walk);
        CHECK(aura != std::string::npos && listed != std::string::npos && aura < listed);
    }

    // ---- CLEAR1-DIAG-SEAL shape 2b: an unmet Park with no full path still closes on its seal ----

    Ms const kNow{ 100000 };

    // The pit's floor near the ramp foot: every path longer than kReachYd comes back short (NavOracle's end check
    // refuses it, `end > 3 yd`), shorter ones are straight.
    struct ShortPathOracle : Solver::PathOracle
    {
        static constexpr float kReachYd = 15.f;

        bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
        {
            if (std::hypot(to.x - from.x, to.y - from.y) > kReachYd)
                return false;
            out = { from, to };
            return true;
        }
    };

    // The tank at the origin with the boss beside him (in melee), the seal's 6 yd Park circle `sealYd` east.
    Solver::Input SealPark(float sealYd)
    {
        Solver::Input in;
        in.bot = { 0.f, 0.f, 0.f };
        in.now = kNow;
        in.speed = 7.f;
        Solver::Park& pk = in.park;
        pk.present = true;
        pk.inside = true;
        pk.boss = { -2.f, 0.f, 0.f };
        pk.stopYd = 3.f;
        pk.triggerYd = 5.f;
        pk.depthYd = 1.f;
        pk.zone.id = 11;
        pk.zone.shape = Shape::Circle(6.f);
        pk.zone.poses = { Geo::Pose{ sealYd, 0.f, 0.f, 0.f } };
        pk.zone.marginYd = kMargin;
        pk.zone.from = kNow;
        pk.zone.to = kNow + Ms(6000);
        return in;
    }

    void TestUnmetParkCloses()
    {
        // 45 yd off: no Park spot has a full path, so no Move; the Fallback steps toward the seal, never 0.0 yd.
        Solver::Input const far = SealPark(45.f);
        CHECK(Solver::Detail::ParkUnmet(far));
        CHECK(Solver::Detail::Violations(far, far.bot, kNow) == 1);
        ShortPathOracle oracle;
        Solver::Plan const plan = Solver::Solve(far, oracle);
        CHECK(plan.outcome == Solver::Outcome::Fallback);
        float const moved = std::hypot(plan.target.x - far.bot.x, plan.target.y - far.bot.y);
        float const before = 45.f;
        float const after = std::hypot(plan.target.x - 45.f, plan.target.y);
        CHECK(moved > 5.f);
        CHECK(after < before - 5.f);
        // The plan breaks the Park, so the brain asks for its region route (MechanicBotBrain: plan.violated > 0).
        CHECK(plan.violated == 1);

        // The region route is asked for an unmet Park too (no hard region needed): with a lasting pool across the
        // straight way (an open floor, every path full), the route goes round it to a parking spot.
        struct StraightOracle : Solver::PathOracle
        {
            bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
            {
                out = { from, to };
                return true;
            }
        } open;
        Solver::Input pooled = SealPark(40.f);
        Solver::Hazard pool;
        pool.id = 30;
        pool.shape = Shape::Circle(6.f);
        pool.poses = { Geo::Pose{ 20.f, 0.f, 0.f, 0.f } };
        pool.marginYd = kMargin;
        pool.timing = Solver::MakeInterval(kNow - Ms(1000), kNow + Ms(60000));
        pooled.hazards.push_back(pool);
        Solver::RouteStats rs;
        Solver::Plan const route = Solver::RegionRoute(pooled, open, Solver::RouteParams(), &rs);
        CHECK(rs.found && route.outcome == Solver::Outcome::Move && !route.waypoints.empty());
        CHECK(Solver::TargetOk(pooled, route.target, route.arriveAt, route.arriveAt + pooled.params.horizon));
        // Without the Park nothing is unmet: no route.
        pooled.park = Solver::Park();
        Solver::RouteStats bare;
        Solver::RegionRoute(pooled, open, Solver::RouteParams(), &bare);
        CHECK(!bare.found);

        // 5 yd off: a parking spot on the seal's far side has a full path: a clean Move, as before.
        Solver::Input const near = SealPark(5.f);
        Solver::Plan const step = Solver::Solve(near, oracle);
        CHECK(step.outcome == Solver::Outcome::Move);
        CHECK(step.violated == 0);

        // A met Park (the boss already stops in the seal): nothing counts, the bot stays.
        Solver::Input met = SealPark(45.f);
        met.bot = { 53.f, 0.f, 0.f };
        met.park.boss = { 48.f, 0.f, 0.f };
        CHECK(!Solver::Detail::ParkUnmet(met));
        CHECK(Solver::Detail::Violations(met, { 20.f, 0.f, 0.f }, kNow) == 0);
        CHECK(Solver::Solve(met, oracle).outcome == Solver::Outcome::Safe);

        // No Park: Violations is unchanged (no player kind at all).
        Solver::Input none = SealPark(45.f);
        none.park = Solver::Park();
        CHECK(!Solver::Detail::ParkUnmet(none));
        CHECK(Solver::Detail::Violations(none, none.bot, kNow) == 0);
    }

    // ---- R-ST2 B: the controls bots never break ----

    void TestKeepControls()
    {
        constexpr std::uint32_t kDeepSlumber = 224061;
        Descriptor d;
        CHECK(d.Empty());
        CHECK(!Desc::KeepsControl(d, kDeepSlumber));
        d.keepControls.push_back(kDeepSlumber);
        CHECK(!d.Empty());
        CHECK(Desc::KeepsControl(d, kDeepSlumber));
        // Any other control (a plain stun, the Restless debuff that follows) and 0 are breakable as before.
        CHECK(!Desc::KeepsControl(d, 224062));
        CHECK(!Desc::KeepsControl(d, 0));
        // A 0 in the list keeps nothing.
        Descriptor zero;
        zero.keepControls.push_back(0);
        CHECK(!Desc::KeepsControl(zero, 0));
    }

    // ---- CLEAR2: the Contagion opt-in (the Avatar of Hakkar's Corrupted Blood) ----

    // The carrier task's hold: a plain carrier holds to its window's end, a Contagion carrier never (the Avatar
    // re-registers the Spread every 2 s, so a held carrier never left its spot).
    void TestContagionNoHold()
    {
        CHECK(VR::CarrierTaskHolds(false));
        CHECK(!VR::CarrierTaskHolds(true));
    }

    // The carriers' sides. Me (guid 1) and another carrier (guid 2) 3 yd apart, a clean player (guid 3) 30 yd off;
    // the Spread is 8 yd.
    Solver::Input ContagionScene(bool contagion, bool meCarrier)
    {
        std::vector<std::uint64_t> const eligible{ 1, 2, 3 };
        std::vector<std::uint64_t> const carriers = meCarrier ? std::vector<std::uint64_t>{ 1, 2 }
            : std::vector<std::uint64_t>{ 2 };
        Solver::Input in;
        in.bot = { 0.f, 0.f, 0.f };
        in.speed = 7.f;
        in.now = Ms(10000);
        in.allies.push_back({ 2, { 3.f, 0.f, 0.f }, 0.f });
        in.allies.push_back({ 3, { 30.f, 0.f, 0.f }, 0.f });
        Solver::Timing const window = Solver::MakeInterval(in.now, in.now + Ms(2500));
        if (meCarrier)
        {
            std::vector<std::uint32_t> idx;
            for (std::uint64_t g : VR::CarriedAllies(eligible, carriers, std::uint64_t(1), contagion))
                for (std::uint32_t i = 0; i < in.allies.size(); ++i)
                    if (in.allies[i].guid == g)
                        idx.push_back(i);
            in.carried.push_back(VR::CarriedCircle(9, 8.f, 6.f, kMargin, window, idx));
        }
        if (VR::SeesOtherCarrier(meCarrier, contagion))
        {
            VR::Spot spot;
            spot.p = { 3.f, 0.f, 0.f };
            spot.source = VR::SpotSource::Reservation;
            in.hazards.push_back(VR::CarrierHazard(9, 8.f, 6.f, spot, kMargin, window));
        }
        return in;
    }

    void TestContagionCarriers()
    {
        // The allies: me never; the other carrier only without the opt-in; the clean player always. Order kept.
        std::vector<std::uint64_t> const eligible{ 5, 1, 2, 3 };
        std::vector<std::uint64_t> const carriers{ 1, 2 };
        std::uint64_t const me = 1;
        CHECK((VR::CarriedAllies(eligible, carriers, me, false) == std::vector<std::uint64_t>{ 5, 2, 3 }));
        CHECK((VR::CarriedAllies(eligible, carriers, me, true) == std::vector<std::uint64_t>{ 5, 3 }));
        CHECK(VR::CarriedAllies(std::vector<std::uint64_t>{ 1 }, carriers, me, false).empty());

        // Only a Contagion carrier skips another carrier's circle; a clean player sees it either way.
        CHECK(VR::SeesOtherCarrier(true, false));
        CHECK(!VR::SeesOtherCarrier(true, true));
        CHECK(VR::SeesOtherCarrier(false, false));
        CHECK(VR::SeesOtherCarrier(false, true));

        Ms const horizon{ 20000 };
        Vec3 const here{ 0.f, 0.f, 0.f };
        // Without the opt-in a carrier 3 yd from another breaks both sides; with it the spot is clean.
        Solver::Input plain = ContagionScene(false, true);
        CHECK(!Solver::TargetOk(plain, here, plain.now, horizon));
        Solver::Input shared = ContagionScene(true, true);
        CHECK(shared.hazards.empty());
        CHECK(Solver::TargetOk(shared, here, shared.now, horizon));
        // The clean player still keeps out of a Contagion carrier's circle...
        Solver::Input clean = ContagionScene(true, false);
        CHECK(!Solver::TargetOk(clean, here, clean.now, horizon));
        // ...and a Contagion carrier still keeps its circle off the clean player.
        Solver::Input near = ContagionScene(true, true);
        near.allies[1].p = { 5.f, 0.f, 0.f };
        CHECK(!Solver::TargetOk(near, here, near.now, horizon));
    }
}

int main()
{
    TestAddBack();
    TestBlockingMembers();
    TestAddBackScope();
    TestUnmetParkCloses();
    TestKeepControls();
    TestContagionNoHold();
    TestContagionCarriers();
    return Report("sunk_bm_fix_test");
}
