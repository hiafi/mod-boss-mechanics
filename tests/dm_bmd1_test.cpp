// Standalone tests for the Dire Maul BM-D1 additions (dire-maul-build HANDOFF §3.11; FACTS-FRAMEWORK F18, F23, F44,
// F46, F58):
// - F44, src/MechanicDescriptor.h: Condition::NearPlayerLacking (UnitFacts::nearLacking, References::lacking) and
//   Kalendris's dispel hold `Not(NearPlayerLacking(PAIN, 15))`, heroic `AllOf` with the shape phase and NearUnit;
// - F23: Condition::OwnerStacksAtLeast (Context::ownerStacks, References::ownerAuras), Lethtendris's hold on Pimgib;
// - F46: Who::Weapon / Who::Spell (BotFacts::hunter) through Fits and MatchTarget;
// - F58, src/MechanicAssign.h: the middle claim tier (Claimant::later, Ordering::roleLater), Kreeg's mugs;
// - F18, src/MechanicSolver.h: Park with `avoid` filled (MechanicRef::ParkClear): the stop inside the zone and clear of
//   every lasting hazard at once, the stay rule and the lane-side candidates.
// Build: tests/run.sh.

#include "check.h"
#include "MechanicAssign.h"
#include "MechanicDescriptor.h"
#include "MechanicSolver.h"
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
using Ms = std::chrono::milliseconds;

namespace
{
    constexpr float kMargin = 0.75f;            // BossMechanics.Bots.SafetyMarginYd
    Ms const kNow{ 100000 };

    // Stand-in ids (the boss WPs own the real ones).
    constexpr std::uint32_t kPain = 217721;         // Kalendris: Shadow Word: Pain (his copy)
    constexpr std::uint32_t kShadowPhase = 2;       // Kalendris heroic: the script's Shadowform phase
    constexpr std::uint32_t kMagister = 11487;
    constexpr std::uint32_t kShade = 301670;
    constexpr std::uint32_t kGorged = 217371;       // Lethtendris: Gorged
    constexpr std::uint32_t kPimgib = 14349;

    // ---- F44: NearPlayerLacking -----------------------------------------------------------------------------------

    void TestNearPlayerLacking()
    {
        Desc::Context const ctx;
        Desc::UnitFacts carrier;
        carrier.guid = 1;
        carrier.player = true;
        carrier.auras = { kPain };
        Condition const near = Condition::NearPlayerLacking(kPain, 15.f);
        CHECK(near.kind == CondKind::NearPlayerLacking && near.id == kPain && near.value == 15.f);
        // Nobody without Pain in range (the view left the aura out): not near.
        CHECK(!Desc::Holds(near, carrier, ctx));
        CHECK(Desc::Holds(Condition::Not(near), carrier, ctx));
        // A Pain-free player 12 yd away: near, so the dispel is held.
        carrier.nearLacking = { { kPain, 12.f } };
        CHECK(Desc::Holds(near, carrier, ctx));
        CHECK(!Desc::Holds(Condition::NearPlayerLacking(kPain, 11.f), carrier, ctx));
        CHECK(Desc::Holds(Condition::NearPlayerLacking(kPain, 12.f), carrier, ctx));
        // Another aura's entry does not count; nor does NearPlayer's own distance.
        carrier.nearLacking = { { kGorged, 3.f } };
        carrier.nearestPlayerYd = 3.f;
        CHECK(!Desc::Holds(near, carrier, ctx));

        // Kalendris normal: dispel only when no Pain-free player within 15 yd of the carrier.
        DispelEntry const normal(kPain, 1, false, Ms(0), Condition::Not(near));
        Desc::UnitFacts held = carrier;
        held.nearLacking = { { kPain, 14.f } };
        CHECK(Desc::DispelHeld(normal, held, ctx));
        Desc::UnitFacts clear = carrier;
        clear.nearLacking.clear();
        CHECK(!Desc::DispelHeld(normal, clear, ctx));

        // Heroic: also never in Shadowform, and from 75% only within 10 yd of the Magister.
        DispelEntry const heroic(kPain, 1, false, Ms(0), Condition::AllOf({ Condition::Not(near),
            Condition::Not(Condition::Phase(kShadowPhase)),
            Condition::AnyOf({ Condition::Not(Condition::OwnerBelowPct(75.f)),
                Condition::NearUnit(kMagister, 10.f) }) }));
        Desc::Context early;
        early.ownerHealthPct = 90.f;
        CHECK(!Desc::DispelHeld(heroic, clear, early));
        Desc::Context shadow = early;
        shadow.phase = kShadowPhase;
        CHECK(Desc::DispelHeld(heroic, clear, shadow));
        Desc::Context late;
        late.ownerHealthPct = 60.f;
        CHECK(Desc::DispelHeld(heroic, clear, late));       // far from him
        Desc::UnitFacts walked = clear;
        walked.near = { { kMagister, 8.f } };
        CHECK(!Desc::DispelHeld(heroic, walked, late));     // walked in
        walked.nearLacking = { { kPain, 5.f } };
        CHECK(Desc::DispelHeld(heroic, walked, late));      // a Pain-free player beside him

        // References: one entry per aura with the largest range asked, nested ones included; NearPlayer apart.
        Descriptor d;
        d.dispels.push_back(heroic);
        d.dispels.emplace_back(kPain, 1, false, Ms(0), Condition::NearPlayerLacking(kPain, 20.f));
        d.interrupts.emplace_back(0, 1, 1, Ms(0), Condition::Not(Condition::NearPlayerLacking(kGorged, 6.f)));
        Desc::References const r = Desc::Referenced(d);
        CHECK(r.lacking.size() == 2);
        for (auto const& [aura, yd] : r.lacking)
        {
            if (aura == kPain)
                CHECK(yd == 20.f);
            else
                CHECK(aura == kGorged && yd == 6.f);
        }
        CHECK(r.playerRange == 0.f);
        // The carrier's own aura is not gathered for it: the view reads other players' auras live.
        CHECK(r.auras.empty());
    }

    // ---- F23: OwnerStacksAtLeast ----------------------------------------------------------------------------------

    void TestOwnerStacksAtLeast()
    {
        Desc::UnitFacts pimgib;
        pimgib.guid = 7;
        pimgib.entry = kPimgib;
        Condition const fed = Condition::OwnerStacksAtLeast(kGorged, 4);
        CHECK(fed.kind == CondKind::OwnerStacksAtLeast && fed.id == kGorged && fed.value == 4.f);
        Desc::Context ctx;
        CHECK(!Desc::Holds(fed, pimgib, ctx));                      // not gathered: 0 stacks
        ctx.ownerStacks = { { kGorged, 3 } };
        CHECK(!Desc::Holds(fed, pimgib, ctx));
        ctx.ownerStacks = { { kGorged, 4 } };
        CHECK(Desc::Holds(fed, pimgib, ctx));
        ctx.ownerStacks = { { kPain, 9 } };
        CHECK(!Desc::Holds(fed, pimgib, ctx));                      // another aura
        CHECK(Desc::Holds(Condition::OwnerStacksAtLeast(kGorged, 0), pimgib, ctx));

        // Lethtendris: Pimgib ignored until she has 4 Gorged, then the top target.
        Descriptor d;
        d.ignores.emplace_back(kPimgib, Condition::Not(fed));
        d.targets.emplace_back(kPimgib, 2, Who::Dps, fed);
        Desc::BotFacts dps;
        Desc::Context low;
        low.ownerStacks = { { kGorged, 2 } };
        Desc::Context high;
        high.ownerStacks = { { kGorged, 5 } };
        CHECK(Desc::IsIgnored(d, pimgib, low));
        CHECK(!Desc::IsIgnored(d, pimgib, high));
        CHECK(!Desc::MatchTarget(d, pimgib, dps, low));
        CHECK(Desc::MatchTarget(d, pimgib, dps, high) == std::optional<std::size_t>(0));

        Desc::References const r = Desc::Referenced(d);
        CHECK(r.ownerAuras.size() == 1 && r.ownerAuras.front() == kGorged);
        CHECK(r.auras.empty() && r.lacking.empty());
    }

    // ---- F46: Who::Weapon / Who::Spell -----------------------------------------------------------------------------

    void TestWhoByDamageKind()
    {
        Desc::BotFacts melee;
        melee.melee = true;
        Desc::BotFacts hunter;
        hunter.hunter = true;
        Desc::BotFacts caster;
        Desc::BotFacts tank;
        tank.tank = true;
        tank.melee = true;
        Desc::BotFacts healer;
        healer.healer = true;
        CHECK(Desc::Fits(Who::Weapon, melee) && !Desc::Fits(Who::Spell, melee));
        CHECK(Desc::Fits(Who::Weapon, hunter) && !Desc::Fits(Who::Spell, hunter));
        CHECK(!Desc::Fits(Who::Weapon, caster) && Desc::Fits(Who::Spell, caster));
        CHECK(!Desc::Fits(Who::Weapon, tank) && !Desc::Fits(Who::Spell, tank));
        CHECK(!Desc::Fits(Who::Weapon, healer) && !Desc::Fits(Who::Spell, healer));
        // Ranged still files the hunter with the casters (unchanged).
        CHECK(Desc::Fits(Who::Ranged, hunter) && !Desc::Fits(Who::Melee, hunter));

        // Kalendris heroic: weapon users on the Magister, casters on the Shade.
        Descriptor d;
        d.targets.emplace_back(kMagister, 2, Who::Weapon);
        d.targets.emplace_back(kShade, 2, Who::Spell);
        Desc::UnitFacts magister;
        magister.entry = kMagister;
        Desc::UnitFacts shade;
        shade.entry = kShade;
        Desc::Context const ctx;
        CHECK(Desc::MatchTarget(d, magister, hunter, ctx) == std::optional<std::size_t>(0));
        CHECK(!Desc::MatchTarget(d, shade, hunter, ctx));
        CHECK(Desc::MatchTarget(d, shade, caster, ctx) == std::optional<std::size_t>(1));
        CHECK(!Desc::MatchTarget(d, magister, caster, ctx));
        CHECK(Desc::MatchTarget(d, magister, melee, ctx) == std::optional<std::size_t>(0));
    }

    // ---- F58: the middle claim tier ---------------------------------------------------------------------------------

    Assign::Claimant Bot(std::uint64_t guid, std::int64_t eta, std::uint32_t stacks = 0, bool later = false,
        bool last = false, bool inside = false)
    {
        Assign::Claimant c;
        c.guid = guid;
        c.bot = true;
        c.etaMs = eta;
        c.stacks = stacks;
        c.later = later;
        c.last = last;
        c.insideNow = inside;
        return c;
    }

    void TestRoleLater()
    {
        // Kreeg's mug: fewest Drunk first, DPS before the tank, the healer last. Bots 1 tank, 2 healer, 3-5 DPS.
        Assign::SoakRule rule;
        rule.count = 1;
        rule.ordered = true;
        rule.ascending = true;
        rule.deadlineMs = 5000;
        auto group = [](std::uint32_t tankDrunk, std::uint32_t healerDrunk, std::uint32_t d3, std::uint32_t d4,
            std::uint32_t d5)
        {
            return std::vector<Assign::Claimant>{ Bot(1, 100, tankDrunk, true), Bot(2, 200, healerDrunk, false, true),
                Bot(3, 900, d3), Bot(4, 800, d4), Bot(5, 700, d5) };
        };
        // The sober tank does not take it while a DPS can: the DPS with the fewest stacks does.
        std::vector<std::uint64_t> a = Assign::SoakClaimers(group(0, 0, 2, 1, 3), rule);
        CHECK(a.size() == 1 && a[0] == 4);
        // Five mugs: the three DPS by stacks, then the tank, then the healer.
        rule.count = 5;
        std::vector<std::uint64_t> b = Assign::SoakClaimers(group(0, 0, 2, 1, 3), rule);
        CHECK(b.size() == 5 && b[0] == 4 && b[1] == 3 && b[2] == 5 && b[3] == 1 && b[4] == 2);
        // Four: the healer is left out.
        rule.count = 4;
        std::vector<std::uint64_t> c = Assign::SoakClaimers(group(5, 0, 2, 1, 3), rule);
        CHECK(c.size() == 4 && c[3] == 1);
        // The DPS at the cap never claim: the tank, then the healer fill it.
        Assign::SoakRule capped = rule;
        capped.count = 2;
        capped.capStacks = 4;
        std::vector<std::uint64_t> d = Assign::SoakClaimers(group(0, 0, 4, 4, 4), capped);
        CHECK(d.size() == 2 && d[0] == 1 && d[1] == 2);
        // A late DPS does not take the slot from a tank who can make it; it does from a late tank (best effort,
        // tiers in order).
        Assign::SoakRule one = rule;
        one.count = 1;
        std::vector<std::uint64_t> e = Assign::SoakClaimers({ Bot(1, 100, 0, true), Bot(3, 9000) }, one);
        CHECK(e.size() == 1 && e[0] == 1);
        std::vector<std::uint64_t> f = Assign::SoakClaimers({ Bot(1, 9500, 0, true), Bot(2, 9000, 0, false, true),
            Bot(3, 9900) }, one);
        CHECK(f.size() == 1 && f[0] == 3);
        // Both tiers set on one player: last wins.
        std::vector<std::uint64_t> g = Assign::SoakClaimers({ Bot(1, 100, 0, true, true), Bot(6, 200, 0, true) },
            one);
        CHECK(g.size() == 1 && g[0] == 6);
        // No `later` player: the claim order is F7's (unchanged for every earlier user).
        std::vector<Assign::Claimant> plain{ Bot(1, 100, 0, false, true), Bot(3, 900, 2), Bot(4, 800, 1) };
        std::vector<std::uint64_t> h = Assign::SoakClaimers(plain, rule);
        CHECK(h.size() == 3 && h[0] == 4 && h[1] == 3 && h[2] == 1);
    }

    // ---- F18: Park and drag-out at once ----------------------------------------------------------------------------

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

    Input MakeInput(Vec3 bot)
    {
        Input in;
        in.bot = bot;
        in.now = kNow;
        in.speed = 7.f;
        return in;
    }

    Hazard Pool(std::uint32_t id, float x, float y, float r)
    {
        Hazard h;
        h.id = id;
        h.shape = Shape::Circle(r);
        h.poses = { Pose{ x, y, 0.f, 0.f } };
        h.marginYd = kMargin;
        h.timing = Solver::MakeInterval(kNow - Ms(500), kNow + Ms(60000));
        return h;
    }

    Solver::Region Zone(std::uint32_t id, Shape const& shape, Pose const& pose)
    {
        Solver::Region r;
        r.id = id;
        r.shape = shape;
        r.poses = { pose };
        r.marginYd = 0.5f;
        r.from = kNow;
        r.to = kNow + Ms(8000);
        return r;
    }

    Vec3 Stop(Solver::Park const& pk, Vec3 const& t)
    {
        float const d = Dist(t, pk.boss);
        if (d <= pk.triggerYd)
            return pk.boss;
        float const k = pk.stopYd / d;
        return { t.x + (pk.boss.x - t.x) * k, t.y + (pk.boss.y - t.y) * k, 0.f };
    }

    Input ParkInput(Vec3 bot, Vec3 boss, Solver::Region const& zone)
    {
        Input in = MakeInput(bot);
        in.park.present = true;
        in.park.inside = true;
        in.park.boss = boss;
        in.park.stopYd = 2.5f;
        in.park.triggerYd = 5.f;
        in.park.depthYd = 1.f;
        in.park.zone = zone;
        return in;
    }

    void TestParkClear()
    {
        StraightOracle oracle;
        // ParkStopOk: inside the zone and outside every avoided shape by depthYd; a plain Park reads as before.
        Solver::Park pk;
        pk.present = true;
        pk.inside = true;
        pk.depthYd = 1.f;
        pk.zone = Zone(1, Shape::Circle(10.f), Pose{ 0.f, 0.f, 0.f, 0.f });
        CHECK(Solver::Detail::ParkStopOk(pk, { 3.f, 0.f, 0.f }));
        CHECK(!Solver::Detail::ParkStopOk(pk, { 9.5f, 0.f, 0.f }));
        pk.avoid = { Pool(2, 0.f, 0.f, 4.f) };
        CHECK(!Solver::Detail::ParkStopOk(pk, { 3.f, 0.f, 0.f }));       // in the pool
        CHECK(!Solver::Detail::ParkStopOk(pk, { 4.5f, 0.f, 0.f }));      // out of it, short of the depth
        CHECK(Solver::Detail::ParkStopOk(pk, { 6.f, 0.f, 0.f }));
        CHECK(!Solver::Detail::ParkStopOk(pk, { 9.5f, 0.f, 0.f }));      // the zone still binds

        // A wide zone with a pool on its middle (a Gilnid-like strip): the plain Park may park him in the blood; with
        // the pool avoided the stop is inside the strip and clear of it.
        Solver::Region const strip = Zone(10, Shape::Line(24.f, 10.f), Pose{ 0.f, 0.f, 0.f, 0.f });
        Hazard const blood = Pool(11, 8.f, 0.f, 4.f);
        Input plain = ParkInput({ -6.f, 6.f, 0.f }, { 8.f, 9.f, 0.f }, strip);
        plain.hazards.push_back(blood);
        Plan const pp = Solver::Solve(plain, oracle);
        CHECK(pp.outcome == Outcome::Move || pp.outcome == Outcome::GraceMove);
        // Here the plain Park's stop grazes the blood (short of the depth outside it).
        CHECK(Solver::SignedDistance(blood.shape, blood.poses[0], Stop(plain.park, pp.target)) < plain.park.depthYd);
        Input clear = plain;
        clear.park.avoid = { blood };
        Plan const cp = Solver::Solve(clear, oracle);
        CHECK(cp.outcome == Outcome::Move || cp.outcome == Outcome::GraceMove);
        Vec3 const stop = Stop(clear.park, cp.target);
        CHECK(Solver::SignedDistance(strip.shape, strip.poses[0], stop) <= -clear.park.depthYd + 1e-3f);
        CHECK(Solver::SignedDistance(blood.shape, blood.poses[0], stop) >= clear.park.depthYd - 1e-3f);
        CHECK(Solver::SignedDistance(blood.shape, blood.poses[0], cp.target) > 0.f);    // the tank out of it too

        // Zevrim: a 3 yd lane from the altar through the tank, the boss on it in melee range. The tank steps out and
        // he stays (the stay rule): fine while he is clear of the blood, refused once a pool lies under him.
        Solver::Region const lane = Zone(20, Shape::Line(30.f, 3.f), Pose{ 0.f, 0.f, 0.f, 0.f });
        Input stay = ParkInput({ 12.f, 0.f, 0.f }, { 14.f, 0.f, 0.f }, lane);
        Hazard laneHit;
        laneHit.id = 20;
        laneHit.shape = lane.shape;
        laneHit.poses = lane.poses;
        laneHit.marginYd = kMargin;
        laneHit.timing = Solver::MakeInstant(kNow + Ms(2000), Ms(500));
        stay.hazards.push_back(laneHit);
        Hazard const far = Pool(21, 24.f, 8.f, 4.f);
        stay.hazards.push_back(far);
        stay.park.avoid = { far };
        Plan const sp = Solver::Solve(stay, oracle);
        CHECK(sp.outcome == Outcome::Move || sp.outcome == Outcome::GraceMove);
        CHECK(Dist(sp.target, stay.park.boss) <= stay.park.triggerYd);
        CHECK(Solver::SignedDistance(lane.shape, lane.poses[0], sp.target) > 0.f);
        Solver::Park under = stay.park;
        under.avoid = { Pool(22, 14.f, 1.f, 4.f) };
        CHECK(!Solver::Detail::ParkStopOk(under, under.boss));
        Solver::Park plainLane = under;
        plainLane.avoid.clear();
        CHECK(Solver::Detail::ParkStopOk(plainLane, plainLane.boss));

        // The lane-side candidates: only with `avoid` filled, on a Line, every 2 yd on both sides.
        std::vector<Vec3> without;
        Solver::Detail::ParkCandidates(ParkInput({ 0.f, 5.f, 0.f }, { 14.f, 0.f, 0.f }, lane), without);
        Input sides = ParkInput({ 0.f, 5.f, 0.f }, { 14.f, 0.f, 0.f }, lane);
        sides.park.avoid = { far };
        std::vector<Vec3> with;
        Solver::Detail::ParkCandidates(sides, with);
        CHECK(with.size() == without.size() + 30);
        float const side = 1.5f + lane.marginYd + Solver::Detail::kExitPushYd;
        bool found = false;
        for (Vec3 const& p : with)
            found = found || (std::fabs(p.x - 15.f) < 1e-3f && std::fabs(std::fabs(p.y) - side) < 1e-3f);
        CHECK(found);
    }
}

int main()
{
    TestNearPlayerLacking();
    TestOwnerStacksAtLeast();
    TestWhoByDamageKind();
    TestRoleLater();
    TestParkClear();
    return Report("dm_bmd1_test");
}
