// Standalone tests for the Blackfathom Deeps BM-B1 additions (HANDOFF §3.4; FACTS-FRAMEWORK F17, F25, F33, F47, F63,
// F70):
// - F17, src/MechanicLinks.h: Baron's rock table (the user's captures), the route search through links, the run-up,
//   the slowed refusal, the jump's speeds, the water probe refusal and the oracle path through links (HopLegs);
// - F47, src/MechanicBotCondition.h and src/MechanicDescriptor.h: a condition judged on the bot (its role, its own
//   stacks) on holds, targets and ignores (ForBotsAt), and the references the view gathers for it;
// - F70, src/MechanicAssign.h: a barred bot never claims a Soak (ClaimAt, NoClaimDuring), and the claim order of an
//   exclusive group by rank (ClaimRank);
// - F33, src/MechanicGeometry.h: a live line's length; F63, src/MechanicMath.h: the spared front arc (a rear wide
//   cone);
// - F25, src/MechanicSolver.h: a bot in a strict ring band orbits ahead of a turning lethal line whose next sector is
//   a Zone, never crossing the line or leaving the band;
// - BFD CLEAR2 (2026-12-13) bug 1, src/MechanicViewRules.h: an ExactFacing turning line is not fanned, and the bot
//   standing in it gets a way out; bug 3, src/MechanicDropSpot.h ExitInBounds: a bot outside a strict band on a
//   lethal line takes a NoPath exit outside it.
// Build: tests/run.sh.

#include "check.h"
#include "MechanicAssign.h"
#include "MechanicBotCondition.h"
#include "MechanicDescriptor.h"
#include "MechanicDropSpot.h"
#include "MechanicGeometry.h"
#include "MechanicLinks.h"
#include "MechanicMath.h"
#include "MechanicSolver.h"
#include "MechanicViewRules.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

using namespace BossMechanics;
using Geo::Pose;
using Geo::Vec3;
using Ms = std::chrono::milliseconds;

namespace
{
    constexpr float kPi = 3.14159265358979f;
    Ms const kNow{ 100000 };

    // ---- F17: hop links ----

    float Bearing(Vec3 const& a, Vec3 const& b)
    {
        return std::atan2(b.y - a.y, b.x - a.x);
    }

    float AngleGap(float a, float b)
    {
        float d = std::fmod(a - b, 2.f * kPi);
        if (d > kPi)
            d -= 2.f * kPi;
        if (d < -kPi)
            d += 2.f * kPi;
        return std::fabs(d);
    }

    void TestRockTable()
    {
        CHECK(Links::ForMap(1) == nullptr);
        Links::LinkMap const* map = Links::ForMap(Links::kMapBlackfathomDeeps);
        CHECK(map != nullptr);
        if (!map)
            return;
        CHECK(map->islands.size() == 3);
        CHECK(map->links.size() == 4);
        for (Links::HopLink const& l : map->links)
        {
            // Each take-off and its run-up's start stand on the from rock, each landing on the to rock.
            CHECK(Links::IslandOf(*map, l.takeoff) == l.from);
            CHECK(Links::IslandOf(*map, l.Approach()) == l.from);
            CHECK(Links::IslandOf(*map, l.landing) == l.to);
            // The captured heading points at the landing (within 2 degrees), the gaps are 6 to 7 yd.
            CHECK(AngleGap(l.facing, Bearing(l.takeoff, l.landing)) < 2.f * kPi / 180.f);
            CHECK(l.JumpYd() > 5.9f && l.JumpYd() < 7.f);
            CHECK_NEAR(Geo::Dist2d(l.takeoff.x, l.takeoff.y, l.Approach().x, l.Approach().y), Links::kRunUpYd, 1e-3);
            CHECK_NEAR(l.minRunRate, Links::kMinRunRate, 1e-6);
            CHECK(map->Link(l.id) == &l);
        }
        CHECK(map->Link(999) == nullptr);
        // The ridge and the big island never touch (9.4 yd: no link either way).
        for (Links::HopLink const& l : map->links)
            CHECK(!((l.from == Links::kBfdRidge && l.to == Links::kBfdBigIsland)
                || (l.from == Links::kBfdBigIsland && l.to == Links::kBfdRidge)));
        // The water between them is on no island.
        CHECK(Links::IslandOf(*map, { -330.f, 40.f, -58.1f }) == Links::kNoIsland);
        CHECK(Links::IslandOf(*map, { -337.f, 42.f, -58.1f }) == Links::kNoIsland);     // under the ridge: water
    }

    void TestRoute()
    {
        Links::LinkMap const& map = Links::BlackfathomDeepsRocks();
        using V = std::vector<std::uint32_t>;
        CHECK(Links::Route(map, Links::kBfdRidge, Links::kBfdSmallIsland) == V{ Links::kBfdRidgeToSmall });
        CHECK(Links::Route(map, Links::kBfdSmallIsland, Links::kBfdRidge) == V{ Links::kBfdSmallToRidge });
        // Ridge to big island: through the small one, two hops, and back the other way.
        CHECK((Links::Route(map, Links::kBfdRidge, Links::kBfdBigIsland)
            == V{ Links::kBfdRidgeToSmall, Links::kBfdSmallToBig }));
        CHECK((Links::Route(map, Links::kBfdBigIsland, Links::kBfdRidge)
            == V{ Links::kBfdBigToSmall, Links::kBfdSmallToRidge }));
        CHECK(Links::Route(map, Links::kBfdRidge, Links::kBfdRidge).empty());
        CHECK(Links::Route(map, Links::kNoIsland, Links::kBfdRidge).empty());
        CHECK(Links::Route(map, Links::kBfdRidge, Links::kNoIsland).empty());
        // A one-way table: no way back means no route.
        Links::LinkMap oneWay = map;
        oneWay.links.erase(std::remove_if(oneWay.links.begin(), oneWay.links.end(),
            [](Links::HopLink const& l) { return l.to == Links::kBfdRidge; }), oneWay.links.end());
        CHECK(Links::Route(oneWay, Links::kBfdBigIsland, Links::kBfdRidge).empty());
    }

    void TestRunUpAndSpeed()
    {
        Links::LinkMap const& map = Links::BlackfathomDeepsRocks();
        Links::HopLink const& l = *map.Link(Links::kBfdRidgeToSmall);
        float const c = std::cos(l.facing);
        float const s = std::sin(l.facing);
        Vec3 const a = l.Approach();
        CHECK(Links::OnRunUp(l, a, 1.5f));
        CHECK(Links::OnRunUp(l, l.takeoff, 1.5f));
        CHECK(Links::OnRunUp(l, { l.takeoff.x + c * 0.9f, l.takeoff.y + s * 0.9f, l.takeoff.z }, 1.5f));
        CHECK(!Links::OnRunUp(l, { l.takeoff.x + c * 1.5f, l.takeoff.y + s * 1.5f, l.takeoff.z }, 1.5f));
        CHECK(!Links::OnRunUp(l, { a.x - c * 2.f, a.y - s * 2.f, a.z }, 1.5f));         // behind the approach
        CHECK(!Links::OnRunUp(l, { a.x - s * 2.f, a.y + c * 2.f, a.z }, 1.5f));         // beside the run-up

        // Full run speed only: any slow refuses (Baron's Frostbolt), so does a broken rate.
        CHECK(Links::SpeedOk(l, 1.f));
        CHECK(Links::SpeedOk(l, 1.3f));
        CHECK(Links::SpeedOk(l, 0.95f));
        CHECK(!Links::SpeedOk(l, 0.94f));
        CHECK(!Links::SpeedOk(l, 0.5f));
        CHECK(!Links::SpeedOk(l, std::numeric_limits<float>::quiet_NaN()));

        // The jump at run speed; a fast bot keeps its speed, the vertical speed gives the apex.
        Links::JumpSpeeds const run = Links::SpeedsFor(l, l.takeoff, 7.f);
        CHECK_NEAR(run.xy, 7.f, 1e-4);
        CHECK_NEAR(run.z * run.z / (2.f * Links::kGravity), Links::kApexYd, 1e-3);
        CHECK_NEAR(static_cast<float>(run.flightMs), l.JumpYd() / 7.f * 1000.f, 1.f);
        CHECK_NEAR(Links::SpeedsFor(l, l.takeoff, 9.1f).xy, 9.1f, 1e-4);
        CHECK_NEAR(Links::SpeedsFor(l, l.takeoff, 2.f).xy, 7.f * Links::kMinRunRate, 1e-4);
        CHECK_NEAR(Links::SpeedsFor(l, l.takeoff, std::numeric_limits<float>::quiet_NaN()).xy,
            7.f * Links::kMinRunRate, 1e-4);
    }

    void TestWaterProbes()
    {
        Links::LinkMap const& map = Links::BlackfathomDeepsRocks();
        Vec3 const water{ -330.f, 40.f, -58.1f };
        // On a rock: a probe snapped to the water is refused; on no rock (swimming), never.
        CHECK(Links::RefuseProbe(map, Links::kBfdRidge, water));
        CHECK(!Links::RefuseProbe(map, Links::kNoIsland, water));
        // A rock top, and water outside the pool's box, are not refused.
        CHECK(!Links::RefuseProbe(map, Links::kBfdRidge, { -340.f, 38.f, -53.1f }));
        CHECK(!Links::RefuseProbe(map, Links::kBfdRidge, { -400.f, 40.f, -58.1f }));
    }

    // The oracle's path through links, with a straight walk on each rock.
    void TestPathThrough()
    {
        Links::LinkMap const& map = Links::BlackfathomDeepsRocks();
        auto walk = [](Vec3 const& a, Vec3 const& b, std::vector<Vec3>& out)
        {
            out = { a, b };
            return true;
        };
        Vec3 const from{ -345.f, 38.f, -53.f };    // on the ridge
        Vec3 const to{ -310.f, 50.f, -53.f };      // on the big island
        std::vector<std::uint32_t> const route = Links::Route(map, Links::IslandOf(map, from),
            Links::IslandOf(map, to));
        std::vector<Vec3> path;
        CHECK(Links::PathThrough(map, route, from, to, walk, path));
        CHECK(!path.empty() && Links::SamePoint(path.front(), from) && Links::SamePoint(path.back(), to));
        std::vector<Links::HopLeg> const legs = Links::HopLegs(map, path);
        CHECK(legs.size() == 2);
        if (legs.size() == 2)
        {
            CHECK(legs[0].link == Links::kBfdRidgeToSmall);
            CHECK(legs[1].link == Links::kBfdSmallToBig);
            CHECK(legs[0].index < legs[1].index);
            // Each jump comes after its run-up: the point before the take-off is the approach.
            for (Links::HopLeg const& leg : legs)
            {
                CHECK(leg.index >= 1);
                if (leg.index >= 1)
                    CHECK(Links::SamePoint(path[leg.index - 1], map.Link(leg.link)->Approach()));
            }
        }
        // A failed walk fails the path; an empty route is no path.
        auto blocked = [](Vec3 const&, Vec3 const&, std::vector<Vec3>&) { return false; };
        CHECK(!Links::PathThrough(map, route, from, to, blocked, path));
        CHECK(!Links::PathThrough(map, {}, from, to, walk, path));
        // A path with no take-off-then-landing pair has no jump (a walk that only passes a take-off).
        CHECK(Links::HopLegs(map, { from, map.Link(Links::kBfdRidgeToSmall)->takeoff, from }).empty());
    }

    // ---- F47: the bot-side condition ----

    constexpr std::uint32_t kStatic = 216101;
    constexpr std::uint32_t kCorrosion = 216102;
    constexpr std::uint32_t kSeep = 216103;
    constexpr std::uint32_t kLorgus = 4832;
    constexpr std::uint32_t kTotem = 216104;

    void TestBotCondition()
    {
        auto stacks = [](std::uint32_t corrosion, std::uint32_t seep)
        {
            return [corrosion, seep](std::uint32_t aura) { return aura == kCorrosion ? corrosion : aura == kSeep ? seep
                : 0u; };
        };
        BotCondition const none;
        CHECK(!none.Set());
        CHECK(BotConditionHolds(none, false, false, stacks(0, 0)));
        // Aku'mai heroic: 4 for DPS and healers, 5 for the tank, or 3 Seep for anyone.
        BotCondition const wash = BotCondition::Stacks(kCorrosion, 4).Tank(5).Or(kSeep, 3);
        CHECK(wash.terms.size() == 2);
        CHECK(!BotConditionHolds(wash, false, false, stacks(3, 0)));
        CHECK(BotConditionHolds(wash, false, false, stacks(4, 0)));
        CHECK(BotConditionHolds(wash, false, true, stacks(4, 0)));
        CHECK(!BotConditionHolds(wash, true, false, stacks(4, 0)));
        CHECK(BotConditionHolds(wash, true, false, stacks(5, 0)));
        CHECK(BotConditionHolds(wash, true, false, stacks(0, 3)));      // the Seep term holds for the tank too
        CHECK(!BotConditionHolds(wash, true, false, stacks(0, 2)));
        // A tank that also heals reads as a tank.
        CHECK(!BotConditionHolds(wash, true, true, stacks(4, 0)));
        // 0: never for that role.
        BotCondition const notTank = BotCondition::Stacks(kCorrosion, 2).Tank(0);
        CHECK(!BotConditionHolds(notTank, true, false, stacks(50, 0)));
        CHECK(BotConditionHolds(notTank, false, false, stacks(2, 0)));
        BotCondition const dpsOnly = BotCondition::Stacks(kCorrosion, 1).Healer(0).Tank(0).Dps(3);
        CHECK(!BotConditionHolds(dpsOnly, false, true, stacks(9, 0)));
        CHECK(!BotConditionHolds(dpsOnly, false, false, stacks(2, 0)));
        CHECK(BotConditionHolds(dpsOnly, false, false, stacks(3, 0)));
        // Role setters before any term do nothing; the auras are listed once.
        BotCondition stray;
        stray.Tank(3).Healer(3).Dps(3);
        CHECK(!stray.Set());
        std::vector<std::uint32_t> auras{ kSeep };
        wash.AurasInto(auras);
        CHECK((auras == std::vector<std::uint32_t>{ kSeep, kCorrosion }));
    }

    Desc::Context BotCtx(bool tank, bool healer, std::uint32_t staticStacks)
    {
        Desc::Context ctx;
        ctx.botKnown = true;
        ctx.botTank = tank;
        ctx.botHealer = healer;
        ctx.botStacks = { { kStatic, staticStacks } };
        return ctx;
    }

    void TestDescriptorEntries()
    {
        // Lorgus (row 7): at 2 Static a DPS or healer bot holds its damage on him and hits the totem; never the tank.
        BotCondition const twoStatic = BotCondition::Stacks(kStatic, 2).Tank(0);
        Descriptor d;
        d.holds.push_back(HoldEntry::Damage(kLorgus, 0, kSchoolMaskAll).ForBotsAt(twoStatic));
        d.holds.push_back(HoldEntry::Interrupts(kLorgus, 0).ForBotsAt(twoStatic));
        d.targets.push_back(TargetEntry(kTotem, 2).ForBotsAt(twoStatic));
        Desc::UnitFacts lorgus;
        lorgus.guid = 1;
        lorgus.entry = kLorgus;
        Desc::UnitFacts totem;
        totem.guid = 2;
        totem.entry = kTotem;
        Desc::BotFacts dps;
        Desc::BotFacts tank;
        tank.tank = true;

        // No bot asks (a server read): a bot-conditioned entry never applies.
        CHECK(Desc::HeldDamageMask(d, lorgus, Desc::Context()) == 0);
        CHECK(!Desc::KicksHeld(d, lorgus, Desc::Context()));
        CHECK(!Desc::MatchTarget(d, totem, dps, Desc::Context()));
        CHECK(Desc::HeldDamageMask(d, lorgus, BotCtx(false, false, 1)) == 0);
        CHECK(Desc::HeldDamageMask(d, lorgus, BotCtx(false, false, 2)) == kSchoolMaskAll);
        CHECK(Desc::HeldDamageMask(d, lorgus, BotCtx(false, true, 3)) == kSchoolMaskAll);
        CHECK(Desc::HeldDamageMask(d, lorgus, BotCtx(true, false, 9)) == 0);        // the tank keeps threat
        CHECK(Desc::KicksHeld(d, lorgus, BotCtx(false, false, 2)));
        CHECK(!Desc::KicksHeld(d, lorgus, BotCtx(true, false, 2)));
        CHECK(!Desc::MatchTarget(d, totem, dps, BotCtx(false, false, 1)));
        CHECK(Desc::MatchTarget(d, totem, dps, BotCtx(false, false, 2)).has_value());
        CHECK(!Desc::MatchTarget(d, totem, tank, BotCtx(true, false, 2)));         // Who::Dps anyway
        // The pick: the totem outranks Lorgus for a bot at 2 Static, Lorgus otherwise.
        std::vector<Desc::TargetCandidate> cands(2);
        cands[0].facts = &lorgus;
        cands[1].facts = &totem;
        auto pick = [&](Desc::Context const& ctx)
        {
            std::optional<Desc::TargetPick> const p = Desc::PickTarget(d, cands, lorgus.guid, dps, 0, ctx);
            return p ? cands[p->candidate].facts->guid : 0;
        };
        CHECK(pick(BotCtx(false, false, 1)) == lorgus.guid);
        CHECK(pick(BotCtx(false, false, 2)) == totem.guid);

        // An Attacks hold and an ignore entry follow the same rule (Desc::IsIgnored).
        Descriptor a;
        a.holds.push_back(HoldEntry::Attacks(kLorgus, 0).ForBotsAt(twoStatic));
        a.ignores.push_back(IgnoreEntry(kTotem).ForBotsAt(BotCondition::Stacks(kStatic, 5)));
        CHECK(!Desc::IsIgnored(a, lorgus, BotCtx(false, false, 1), &dps));
        CHECK(Desc::IsIgnored(a, lorgus, BotCtx(false, false, 2), &dps));
        CHECK(!Desc::IsIgnored(a, lorgus, Desc::Context(), &dps));
        CHECK(!Desc::IsIgnored(a, totem, BotCtx(false, false, 4), &dps));
        CHECK(Desc::IsIgnored(a, totem, BotCtx(true, false, 5), &tank));

        // An entry without a bot condition is unchanged, bot or no bot.
        Descriptor plain;
        plain.holds.push_back(HoldEntry::Damage(kLorgus, 0));
        CHECK(Desc::HeldDamageMask(plain, lorgus, Desc::Context()) == kSchoolMaskMagic);
        CHECK(Desc::HeldDamageMask(plain, lorgus, BotCtx(true, false, 0)) == kSchoolMaskMagic);

        // The view gathers the bot's role and stacks only when an entry asks (References::botRules, botAuras).
        Desc::References const r = Desc::Referenced(d);
        CHECK(r.botRules);
        CHECK((r.botAuras == std::vector<std::uint32_t>{ kStatic }));
        CHECK(!Desc::Contains(r.auras, kStatic));       // never read on the held unit
        Desc::References const rp = Desc::Referenced(plain);
        CHECK(!rp.botRules && rp.botAuras.empty());
        Desc::References const ra = Desc::Referenced(a);
        CHECK(ra.botRules && ra.botAuras.size() == 1);
    }

    // ---- F70: Soak claims ----

    Assign::Claimant Bot(std::uint64_t guid, std::int64_t eta, bool barred = false, bool inside = false)
    {
        Assign::Claimant c;
        c.guid = guid;
        c.bot = true;
        c.etaMs = eta;
        c.barred = barred;
        c.insideNow = inside;
        return c;
    }

    void TestSoakClaims()
    {
        Assign::SoakRule rule;
        rule.count = 2;
        rule.deadlineMs = 10000;
        // A barred bot never claims, even the nearest, even inside; the others fill the count.
        std::vector<Assign::Claimant> players{ Bot(1, 100, true), Bot(2, 500), Bot(3, 900), Bot(4, 50, true, true) };
        std::vector<std::uint64_t> const got = Assign::SoakClaimers(players, rule);
        CHECK((got == std::vector<std::uint64_t>{ 2, 3 }));
        // Several washers: a count of 3 takes every unbarred bot that can come.
        rule.count = 3;
        players.push_back(Bot(5, 700));
        CHECK((Assign::SoakClaimers(players, rule) == std::vector<std::uint64_t>{ 2, 5, 3 }));
        // A human inside still counts as a body (barred only binds bots).
        Assign::Claimant human = Bot(9, 0, true, true);
        human.bot = false;
        players.push_back(human);
        std::vector<std::uint64_t> const withHuman = Assign::SoakClaimers(players, rule);
        CHECK(!withHuman.empty() && withHuman.front() == 9);
        // Count 0 (a closed pool, ClaimRank <= 0 in the view): nobody.
        rule.count = 0;
        CHECK(Assign::SoakClaimers(players, rule).empty());

        // An exclusive group: claimed best rank first, then the earlier resolve, then the lower id; default ranks (1)
        // keep the old order.
        std::vector<Assign::RankedSoak> const ranks{ { 1, 500, 10 }, { 3, 900, 11 }, { 0, 100, 12 }, { 3, 800, 13 },
            { 3, 800, 9 } };
        CHECK((Assign::ClaimOrder(ranks) == std::vector<std::size_t>{ 4, 3, 1, 0, 2 }));
        std::vector<Assign::RankedSoak> const flat{ { 1, 900, 5 }, { 1, 100, 7 }, { 1, 100, 6 } };
        CHECK((Assign::ClaimOrder(flat) == std::vector<std::size_t>{ 2, 1, 0 }));
        // The best pool gets the one bot in a group of two pools (ExclusiveSoakClaimers in ClaimOrder's order).
        Assign::SoakRule one;
        one.count = 1;
        one.deadlineMs = 10000;
        std::vector<Assign::SoakInput> group{ { { Bot(1, 300) }, one }, { { Bot(1, 300) }, one } };
        std::vector<std::vector<std::uint64_t>> const lists = Assign::ExclusiveSoakClaimers(group);
        CHECK(lists[0].size() == 1 && lists[1].empty());
    }

    // ---- F33 and F63: shapes ----

    void TestShapes()
    {
        CHECK_NEAR(Geo::LiveLineLength(12.5f), 12.5f, 1e-6);
        CHECK_NEAR(Geo::LiveLineLength(0.f), Geo::kMinLiveLineYd, 1e-6);
        CHECK_NEAR(Geo::LiveLineLength(std::numeric_limits<float>::quiet_NaN()), Geo::kMinLiveLineYd, 1e-6);
        // A live line judged at the new gap: a point 15 yd out is inside once the anchors are 20 yd apart.
        Shape line = Shape::Line(10.f, 3.f);
        Pose const from{ 0.f, 0.f, 0.f, 0.f };
        CHECK(!Geo::Contains(line, from, { 15.f, 0.f, 0.f }));
        line.length = Geo::LiveLineLength(20.f);
        CHECK(Geo::Contains(line, from, { 15.f, 0.f, 0.f }));

        // Thrash spares the front arc: a rear cone of 360 - arc on the unit.
        CHECK_NEAR(Rules::SparedFrontArcDeg(45.f), 45.f, 1e-6);
        CHECK_NEAR(Rules::SparedFrontArcDeg(10.f), 30.f, 1e-6);
        CHECK_NEAR(Rules::SparedFrontArcDeg(90.f), 60.f, 1e-6);
        CHECK_NEAR(Rules::SparedFrontArcDeg(std::numeric_limits<float>::infinity()), 60.f, 1e-6);
        for (float arc : { 30.f, 45.f, 60.f })
        {
            Shape thrash = Shape::Cone(360.f - arc, 8.f);
            thrash.facingOffsetDeg = 180.f;
            Pose const boss{ 0.f, 0.f, 0.f, 0.5f };    // facing 0.5 rad
            auto at = [&boss](float deg, float r)
            {
                float const o = boss.o + deg * kPi / 180.f;
                return Vec3{ std::cos(o) * r, std::sin(o) * r, 0.f };
            };
            CHECK(!Geo::Contains(thrash, boss, at(0.f, 3.f)));                  // the tank in front
            CHECK(!Geo::Contains(thrash, boss, at(arc * 0.5f - 2.f, 5.f)));     // inside the spared arc
            CHECK(Geo::Contains(thrash, boss, at(arc * 0.5f + 2.f, 5.f)));      // just outside it
            CHECK(Geo::Contains(thrash, boss, at(90.f, 5.f)));
            CHECK(Geo::Contains(thrash, boss, at(180.f, 7.5f)));
            CHECK(!Geo::Contains(thrash, boss, at(180.f, 8.5f)));               // past the radius
            // The marker: a wide cone (kWideConeAngles), never a clamped full disc.
            CHECK(360.f - arc >= Ids::kWideConeAngles.front() - 1e-3f);
            CHECK(360.f - arc <= Ids::kWideConeAngles.back() + 1e-3f);
        }
    }

    // ---- F25: the orbit in a strict ring band ahead of a turning lethal line ----

    struct StraightOracle : Solver::PathOracle
    {
        bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
        {
            out = { from, to };
            return true;
        }
    };

    constexpr float kInnerYd = 5.f;
    constexpr float kOuterYd = 17.8f;
    constexpr float kJetLenYd = 30.f;
    constexpr float kJetWidthYd = 4.f;
    constexpr float kTurnDegPerS = 22.5f;
    constexpr float kLeadS = 1.5f;      // the swept sector is registered 1.5 s ahead (rule 103)

    Solver::Hazard MakeHazard(std::uint32_t id, Shape const& shape, Pose const& pose, Solver::Timing const& timing,
        bool lethal)
    {
        Solver::Hazard h;
        h.id = id;
        h.shape = shape;
        h.poses = { pose };
        h.marginYd = 0.75f;
        h.timing = timing;
        h.lethal = lethal;
        return h;
    }

    // The band as SpotBounds::Donut(c, 5, 17.8).Strict() reaches the solver: a circle area and a keep-out circle.
    Solver::Bounds Band()
    {
        Solver::Bounds b;
        Solver::BoundsArea a;
        a.center = { 0.f, 0.f, 0.f };
        a.radius = kOuterYd;
        b.areas.push_back(a);
        b.keepOut.push_back({ { 0.f, 0.f, 0.f }, kInnerYd, false });
        b.strict = true;
        return b;
    }

    // The jet at `jetDeg` (lethal, live) and the sector it sweeps over the next kLeadS (a Zone, hot now).
    Solver::Input Scene(Vec3 const& bot, float jetDeg, Ms now)
    {
        Solver::Input in;
        in.bot = bot;
        in.now = now;
        in.speed = 7.f;
        float const jet = jetDeg * kPi / 180.f;
        float const sweep = kTurnDegPerS * kLeadS;
        in.hazards.push_back(MakeHazard(1, Shape::Line(kJetLenYd, kJetWidthYd), Pose{ 0.f, 0.f, 0.f, jet },
            Solver::MakeInterval(now - Ms(1000), now + Ms(20000)), true));
        in.hazards.push_back(MakeHazard(2, Shape::Cone(sweep, kJetLenYd),
            Pose{ 0.f, 0.f, 0.f, jet + sweep * 0.5f * kPi / 180.f },
            Solver::MakeInterval(now, now + Ms(static_cast<int>(kLeadS * 1000.f))), false));
        in.bounds.push_back(Band());
        return in;
    }

    float BearingDeg(Vec3 const& p)
    {
        return std::atan2(p.y, p.x) * 180.f / kPi;
    }

    // Signed angle from the jet to p, (-180, 180]: positive is ahead of the sweep (counterclockwise).
    float AheadDeg(Vec3 const& p, float jetDeg)
    {
        float d = std::fmod(BearingDeg(p) - jetDeg, 360.f);
        if (d > 180.f)
            d -= 360.f;
        if (d <= -180.f)
            d += 360.f;
        return d;
    }

    bool InBand(Vec3 const& p)
    {
        float const r = std::hypot(p.x, p.y);
        return r >= kInnerYd - 1e-3f && r <= kOuterYd + 1e-3f;
    }

    void TestOrbit()
    {
        StraightOracle oracle;
        // One step: inside the swept sector, the bot steps ahead of it, in the band, never across the jet.
        {
            Vec3 const bot{ std::cos(0.35f) * 11.f, std::sin(0.35f) * 11.f, 0.f };     // 20 degrees ahead
            Solver::Plan const plan = Solver::Solve(Scene(bot, 0.f, kNow), oracle);
            CHECK(plan.outcome == Solver::Outcome::Move);
            CHECK(InBand(plan.target));
            CHECK(AheadDeg(plan.target, 0.f) > kTurnDegPerS * kLeadS);
            std::printf("orbit step: (%.1f, %.1f) r %.1f at %.0f deg, outcome %d\n", plan.target.x, plan.target.y,
                std::hypot(plan.target.x, plan.target.y), BearingDeg(plan.target), static_cast<int>(plan.outcome));
        }
        // Outside the band (strict): the bot walks in.
        {
            Vec3 const bot{ std::cos(1.5f) * 22.f, std::sin(1.5f) * 22.f, 0.f };
            Solver::Plan const plan = Solver::Solve(Scene(bot, 0.f, kNow), oracle);
            CHECK(plan.outcome != Solver::Outcome::Safe);
            CHECK(InBand(plan.target));
        }
        // The orbit: a full turn of the jet in 1 s steps (22.5 degrees each); the bot solves every step and walks to
        // its target. It stays in the band and ahead of the jet, and never crosses it.
        Vec3 bot{ std::cos(0.6f) * 11.f, std::sin(0.6f) * 11.f, 0.f };
        int moves = 0;
        bool crossed = false;
        bool left = false;
        for (int step = 0; step < 16; ++step)
        {
            float const jet = kTurnDegPerS * static_cast<float>(step);
            Ms const now = kNow + Ms(1000 * step);
            Solver::Plan const plan = Solver::Solve(Scene(bot, jet, now), oracle);
            Vec3 const next = plan.outcome == Solver::Outcome::Safe ? bot : plan.target;
            if (plan.outcome != Solver::Outcome::Safe)
                ++moves;
            // Crossing: the walk goes from ahead of the jet to behind it (the jet's own bearing passed over).
            float const was = AheadDeg(bot, jet);
            float const now2 = AheadDeg(next, jet);
            if (was > 0.f && now2 < 0.f && was - now2 < 180.f)
                crossed = true;
            if (!InBand(next))
                left = true;
            bot = next;
            // A second later the jet has turned 22.5 degrees: the bot is still ahead of it.
            CHECK(AheadDeg(bot, jet + kTurnDegPerS) > 0.f);
        }
        CHECK(!crossed);
        CHECK(!left);
        CHECK(moves >= 8);      // it keeps moving with the jet (a full turn passes every spot)
        std::printf("orbit: %d moves in 16 steps\n", moves);
    }

    // ---- BFD CLEAR2 (2026-12-13) bug 1: a turning line fanned to +-15 degrees cannot be left ----

    // The live jet (45 by 4 yd, lethal, hot now) at 66 degrees from the spout center, as the view hands it to the
    // solver: fanned (poses 66, 51, 81) or ExactFacing (66 alone). The tank in Spout 1: 7.3 yd along it, 0.24 off its
    // center line, inside the strict 5 to 17.8 yd band.
    Solver::Input JetScene(bool fanned)
    {
        float const jet = 66.f * kPi / 180.f;
        float const slack = 15.f * kPi / 180.f;
        Solver::Input in;
        float const c = std::cos(jet);
        float const sn = std::sin(jet);
        in.bot = { c * 7.3f - sn * 0.24f, sn * 7.3f + c * 0.24f, 0.f };
        in.now = kNow;
        in.speed = 7.f;
        Solver::Hazard h = MakeHazard(1, Shape::Line(45.f, kJetWidthYd), Pose{ 0.f, 0.f, 0.f, jet },
            Solver::MakeInterval(kNow - Ms(1000), kNow + Ms(16000)), true);
        if (fanned)
        {
            h.poses.push_back(Pose{ 0.f, 0.f, 0.f, jet - slack });
            h.poses.push_back(Pose{ 0.f, 0.f, 0.f, jet + slack });
        }
        in.hazards.push_back(h);
        in.bounds.push_back(Band());
        return in;
    }

    void TestTurningLineExit()
    {
        // The view's predicate: a followFacing line on a unit is fanned unless ExactFacing.
        float const slack = 15.f * kPi / 180.f;
        Shape const line = Shape::Line(45.f, kJetWidthYd);
        CHECK(ViewRules::FansFacing(true, true, false, false, slack, line));
        CHECK(!ViewRules::FansFacing(true, true, false, true, slack, line));        // ExactFacing: one pose
        CHECK(!ViewRules::FansFacing(false, true, false, false, slack, line));      // a point anchor never turns
        CHECK(!ViewRules::FansFacing(true, true, true, false, slack, line));        // Line(from, to)
        CHECK(!ViewRules::FansFacing(true, true, false, false, 0.f, line));         // FacingSlackDeg 0
        CHECK(ViewRules::FansFacing(true, true, false, false, slack, Shape::Cone(90.f, 10.f)));
        CHECK(!ViewRules::FansFacing(true, true, false, false, slack, Shape::Circle(5.f)));

        StraightOracle oracle;
        Solver::Input const fannedIn = JetScene(true);
        // Today (fanned): every way out reads deeper in a side pose, so no path and no exit; the bot holds.
        {
            Solver::Plan const plan = Solver::Solve(fannedIn, oracle);
            CHECK(plan.outcome == Solver::Outcome::NoPath);
            CHECK(Solver::IsNoWayOut(plan, fannedIn.bot));
            std::printf("turning line, fanned: outcome %d, target (%.1f, %.1f)\n", static_cast<int>(plan.outcome),
                plan.target.x, plan.target.y);
        }
        // ExactFacing (one pose): a move out of the line, in the band, reached within 0.6 s.
        {
            Solver::Input const in = JetScene(false);
            Solver::Plan const plan = Solver::Solve(in, oracle);
            CHECK(plan.outcome == Solver::Outcome::Move);
            CHECK(InBand(plan.target));
            CHECK(Solver::SignedDistance(in.hazards[0].shape, in.hazards[0].poses[0], plan.target) > 0.f);
            float const yd = Solver::Detail::Dist3(in.bot, plan.target);
            CHECK(yd / in.speed <= 0.6f);
            std::printf("turning line, exact: outcome %d, %.1f yd to (%.1f, %.1f) r %.1f\n",
                static_cast<int>(plan.outcome), yd, plan.target.x, plan.target.y,
                std::hypot(plan.target.x, plan.target.y));
        }
    }

    // ---- BFD CLEAR2 (2026-12-13) bug 3: outside the strict band, on a lethal line, a NoPath exit is taken ----

    // No path the oracle finds (the Fallback has none to take), so the NoPath exits decide.
    struct NoFindOracle : Solver::PathOracle
    {
        bool Find(Vec3 const& /*from*/, Vec3 const& /*to*/, std::vector<Vec3>& /*out*/) override { return false; }
    };

    // The hunter in Spout 2: 22.6 yd out (past the 17.8 yd band) on the lit jet, one pose (ExactFacing), with the pet
    // margin. Every exit off the line's side is outside the band too: refused, the bot held still in the line.
    void TestOutsideBandExit()
    {
        NoFindOracle oracle;
        Solver::Input in;
        in.bot = { 22.6f, 0.24f, 0.f };
        in.now = kNow;
        in.speed = 7.f;
        in.hazards.push_back(MakeHazard(1, Shape::Line(45.f, kJetWidthYd), Pose{ 0.f, 0.f, 0.f, 0.f },
            Solver::MakeInterval(kNow - Ms(1000), kNow + Ms(16000)), true));
        in.hazards[0].marginYd = 3.f;       // a hunter: the lethal margin keeps the pet out (LethalPetExtraYd)
        in.bounds.push_back(Band());
        CHECK(!DropSpot::InBounds(in.bounds, in.bot));
        Solver::Plan const plan = Solver::Solve(in, oracle);
        CHECK(plan.outcome == Solver::Outcome::NoPath);
        CHECK(!Solver::IsNoWayOut(plan, in.bot));                   // it walks out, it does not hold in the line
        CHECK(Solver::SignedDistance(in.hazards[0].shape, in.hazards[0].poses[0], plan.target) > 0.f);
        CHECK(std::fabs(plan.target.x - in.bot.x) < 1.f);           // lateral: straight off the line's side
        std::printf("outside band: outcome %d, exit (%.1f, %.1f)\n", static_cast<int>(plan.outcome), plan.target.x,
            plan.target.y);

        // Inside the band on the same line, the out-of-band exits stay refused (the in-band ones are taken).
        {
            Solver::Input inner = in;
            inner.bot = { 11.f, 0.24f, 0.f };
            Solver::Plan const p = Solver::Solve(inner, oracle);
            CHECK(p.outcome == Solver::Outcome::NoPath);
            CHECK(InBand(p.target));
        }

        // The exit rule itself: a strict set the bot stands outside no longer refuses an exit outside it; one it
        // stands inside still does, and so does a non-strict set.
        Vec3 const outside{ 22.6f, 3.5f, 0.f };
        Vec3 const inside{ 11.f, 0.f, 0.f };
        CHECK(DropSpot::ExitInBounds(in.bounds, in.bot, outside));
        CHECK(!DropSpot::ExitInBounds(in.bounds, inside, outside));
        CHECK(DropSpot::ExitInBounds(in.bounds, inside, Vec3{ 11.f, 3.f, 0.f }));
        std::vector<Solver::Bounds> loose = in.bounds;
        loose[0].strict = false;
        CHECK(!DropSpot::ExitInBounds(loose, in.bot, outside));
    }
}

int main()
{
    TestRockTable();
    TestRoute();
    TestRunUpAndSpeed();
    TestWaterProbes();
    TestPathThrough();
    TestBotCondition();
    TestDescriptorEntries();
    TestSoakClaims();
    TestShapes();
    TestOrbit();
    TestTurningLineExit();
    TestOutsideBandExit();
    return Report("blackfathom_deeps_bmb1_test");
}
