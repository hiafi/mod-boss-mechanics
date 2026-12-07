// Standalone tests for the Stormwind Stockade BM-S additions (HANDOFF §3.11; FACTS-FRAMEWORK F33, F51):
// - F33, src/MechanicSpreadRange.h: a Spread's radius per player from an aura's stacks, the pair rule (§7 #22 A: the
//   larger of the two radii), the carrier's groups, and the view's inputs solved bot after bot (src/MechanicSolver.h,
//   src/MechanicViewRules.h);
// - F51, src/MechanicViewRules.h and src/MechanicDescriptor.h: the protect list a bot tank spares when it turns a
//   remembered Frontal (FrontalProtectedWeight, ScoreFrontal, RefaceWanted, RefaceOrder), the descriptor entry and
//   its drill preset.
// Build: tests/run.sh.

#include "check.h"
#include "MechanicDescriptor.h"
#include "MechanicDescriptorPresets.h"
#include "MechanicSolver.h"
#include "MechanicSpreadRange.h"
#include "MechanicViewRules.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

using namespace BossMechanics;
using Geo::Vec3;
using Solver::Input;
using Solver::Outcome;
using Solver::Plan;
using Ms = std::chrono::milliseconds;
namespace SR = BossMechanics::SpreadRange;
namespace VR = BossMechanics::ViewRules;

namespace
{
    constexpr float kMargin = 0.75f;
    constexpr float kSlackDeg = 15.f;
    Ms const kNow{ 100000 };

    // Hamhock's heroic Static (§7 #19 A): 8 yd, 1.2 yd per stack. Owner: D5 (HamhockLogic.h names its own copies).
    constexpr float kStaticBaseYd = 8.f;
    constexpr float kStaticPerStackYd = 1.2f;
    constexpr std::uint32_t kStaticAura = 216999;     // any non-zero id: the rule reads only the stacks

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

    SR::ByAura StaticRule(float maxYd = 0.f)
    {
        SR::ByAura r;
        r.auraSpell = kStaticAura;
        r.perStackYd = kStaticPerStackYd;
        r.maxYd = maxYd;
        return r;
    }

    // ---- F33 ----

    void TestRadiusFor()
    {
        SR::ByAura const rule = StaticRule();
        CHECK(rule.Active());
        CHECK_NEAR(SR::RadiusFor(kStaticBaseYd, rule, 0), 8.f, 1e-4);
        CHECK_NEAR(SR::RadiusFor(kStaticBaseYd, rule, 1), 9.2f, 1e-4);
        CHECK_NEAR(SR::RadiusFor(kStaticBaseYd, rule, 5), 14.f, 1e-4);     // five still fit 14 yd apart (§7 #19 A)
        CHECK_NEAR(SR::RadiusFor(kStaticBaseYd, rule, 6), 15.2f, 1e-4);    // ...and fail at the sixth
        // Off: the Spread's radius for everyone, whatever the stacks (backward compatible).
        SR::ByAura const off;
        CHECK(!off.Active());
        CHECK_NEAR(SR::RadiusFor(kStaticBaseYd, off, 0), 8.f, 1e-6);
        CHECK_NEAR(SR::RadiusFor(kStaticBaseYd, off, 40), 8.f, 1e-6);
        // A technical ceiling caps it; a shrinking rule stops at the floor.
        CHECK_NEAR(SR::RadiusFor(kStaticBaseYd, StaticRule(20.f), 50), 20.f, 1e-4);
        CHECK_NEAR(SR::RadiusFor(kStaticBaseYd, StaticRule(20.f), 3), 11.6f, 1e-4);
        SR::ByAura shrink = StaticRule();
        shrink.perStackYd = -2.f;
        CHECK_NEAR(SR::RadiusFor(kStaticBaseYd, shrink, 2), 4.f, 1e-4);
        CHECK_NEAR(SR::RadiusFor(kStaticBaseYd, shrink, 10), SR::kMinRadiusYd, 1e-6);
        // A non-finite step is no rule.
        SR::ByAura bad = StaticRule();
        bad.perStackYd = std::numeric_limits<float>::quiet_NaN();
        CHECK(!bad.Active());
        CHECK_NEAR(SR::RadiusFor(kStaticBaseYd, bad, 5), 8.f, 1e-6);
        // The client counter caps at 255 (rule 25): still finite and linear.
        CHECK_NEAR(SR::RadiusFor(kStaticBaseYd, rule, 255), 8.f + 1.2f * 255.f, 1e-2);
    }

    void TestPairRule()
    {
        float const a0 = SR::RadiusFor(kStaticBaseYd, StaticRule(), 0);    // 8
        float const a6 = SR::RadiusFor(kStaticBaseYd, StaticRule(), 6);    // 15.2
        // §7 #22 A: the larger of the two, both ways; never the sum.
        CHECK_NEAR(SR::PairRange(a0, a6), 15.2f, 1e-4);
        CHECK_NEAR(SR::PairRange(a6, a0), 15.2f, 1e-4);
        CHECK(SR::PairRange(a6, a6) < a6 + a6 - kStaticBaseYd - 1.f);
        // A jump: within the pair range on the plane, within the height tolerance.
        CHECK(SR::Reaches(15.f, 0.f, a0, a6, 6.f));
        CHECK(SR::Reaches(15.f, 0.f, a6, a0, 6.f));
        CHECK(!SR::Reaches(15.5f, 0.f, a0, a6, 6.f));
        CHECK(!SR::Reaches(9.f, 0.f, a0, a0, 6.f));
        CHECK(SR::Reaches(8.f, 0.f, a0, a0, 6.f));                         // the edge counts, as Geo::Contains
        CHECK(!SR::Reaches(5.f, 7.f, a0, a6, 6.f));                        // another floor
        CHECK(SR::Reaches(5.f, 7.f, a0, a6, 0.f));                         // no tolerance: any height
        // The search circle of one carrier's pass covers the widest candidate.
        CHECK_NEAR(SR::PassRadius(8.f, {}), 8.f, 1e-6);
        CHECK_NEAR(SR::PassRadius(8.f, { 9.2f, 15.2f, 8.f }), 15.2f, 1e-6);
        CHECK_NEAR(SR::PassRadius(15.2f, { 9.2f, 8.f }), 15.2f, 1e-6);
    }

    void TestGroups()
    {
        // Carrier at 9.2 (1 stack); allies at 8, 14, 9.2, 14 and 8: one circle per distinct pair range, ascending.
        std::vector<std::pair<std::uint32_t, float>> const allies{ { 0, 8.f }, { 1, 14.f }, { 2, 9.2f }, { 3, 14.f },
            { 4, 8.f } };
        std::vector<SR::PairGroup> const g = SR::GroupByPairRange(9.2f, allies);
        CHECK(g.size() == 2);
        if (g.size() == 2)
        {
            CHECK_NEAR(g[0].radiusYd, 9.2f, 1e-4);
            CHECK((g[0].allies == std::vector<std::uint32_t>{ 0, 2, 4 }));
            CHECK_NEAR(g[1].radiusYd, 14.f, 1e-4);
            CHECK((g[1].allies == std::vector<std::uint32_t>{ 1, 3 }));
        }
        // Everyone at the base: one circle, as the single-radius Spread's CarriedCircle.
        std::vector<SR::PairGroup> const one = SR::GroupByPairRange(8.f, { { 0, 8.f }, { 1, 8.f } });
        CHECK(one.size() == 1 && one.front().allies.size() == 2);
        CHECK(SR::GroupByPairRange(8.f, {}).empty());
    }

    // The view's inputs for a per-player Spread solved bot after bot (as view_rules_test's SolveSpread): each bot
    // carries one circle per pair range (GroupByPairRange) and avoids each other carrier at the pair range
    // (CarrierHazard). Radii 6, 6, 9, 9 (base 6, 1.5 per stack, stacks 0, 0, 2, 2) from a tight clump.
    std::vector<Vec3> SolvePerPlayerSpread(std::vector<float> const& radii, bool pairRule)
    {
        StraightOracle oracle;
        Solver::Timing const window = Solver::MakeInstant(kNow + Ms(3500), Ms(500));
        std::vector<Vec3> start{ { 0.f, 0.f, 0.f }, { 1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 1.f, 1.f, 0.f } };
        std::vector<Vec3> end = start;
        std::vector<bool> planned(start.size(), false);
        for (std::size_t i = 0; i < start.size(); ++i)
        {
            Input in;
            in.bot = start[i];
            in.speed = 7.f;
            in.now = kNow;
            std::vector<std::pair<std::uint32_t, float>> allies;
            for (std::size_t j = 0; j < start.size(); ++j)
            {
                if (j == i)
                    continue;
                VR::SpotInputs s;
                s.isBot = true;
                s.hasReservation = planned[j];
                s.reserved = end[j];
                s.now = start[j];
                VR::Spot const spot = VR::PlannedSpot(s, 1.f, Ms(250));
                allies.emplace_back(static_cast<std::uint32_t>(in.allies.size()), radii[j]);
                in.allies.push_back({ 100 + j, spot.p, spot.slackYd });
                // Without the pair rule: the other's circle at its own radius only (the single-radius view).
                float const r = pairRule ? SR::PairRange(radii[i], radii[j]) : radii[j];
                in.hazards.push_back(VR::CarrierHazard(9, r, 6.f, spot, kMargin, window));
            }
            if (pairRule)
                for (SR::PairGroup& g : SR::GroupByPairRange(radii[i], allies))
                    in.carried.push_back(VR::CarriedCircle(9, g.radiusYd, 6.f, kMargin, window, std::move(g.allies)));
            else
            {
                std::vector<std::uint32_t> idx;
                for (auto const& a : allies)
                    idx.push_back(a.first);
                in.carried.push_back(VR::CarriedCircle(9, radii[i], 6.f, kMargin, window, idx));
            }
            Plan const p = Solver::Solve(in, oracle);
            end[i] = p.outcome == Outcome::Safe ? start[i] : p.target;
            planned[i] = true;
        }
        return end;
    }

    // The worst pair: distance minus the pair range (negative: someone stands in a jump).
    float WorstPairGap(std::vector<Vec3> const& v, std::vector<float> const& radii)
    {
        float worst = 1e9f;
        for (std::size_t i = 0; i < v.size(); ++i)
            for (std::size_t j = i + 1; j < v.size(); ++j)
                worst = std::min(worst, Dist(v[i], v[j]) - SR::PairRange(radii[i], radii[j]));
        return worst;
    }

    void TestSolvedSpread()
    {
        SR::ByAura rule;
        rule.auraSpell = kStaticAura;
        rule.perStackYd = 1.5f;
        std::vector<float> radii;
        for (std::uint32_t stacks : { 0u, 0u, 2u, 2u })
            radii.push_back(SR::RadiusFor(6.f, rule, stacks));
        CHECK_NEAR(radii[2], 9.f, 1e-4);
        std::vector<Vec3> const paired = SolvePerPlayerSpread(radii, true);
        CHECK(WorstPairGap(paired, radii) > 0.f);                  // nobody inside any pair's range
        // Every pair keeps its own range: the two 6 yd players may stand closer than the 9 yd ones.
        CHECK(Dist(paired[2], paired[3]) > 9.f);
        CHECK(Dist(paired[0], paired[2]) > 9.f && Dist(paired[1], paired[3]) > 9.f);
        CHECK(Dist(paired[0], paired[1]) > 6.f);
    }

    // ---- CF2-BM (CLEAR2 DIAG: the tank pinned outside Hamhock's strict hall) ----

    // A strict hall (a 6 yd circle round the origin), an ally at its center and the bot's own 8 yd Spread (a player
    // kind, no hazard): every spot in the hall is within 8 yd of the ally, so nothing is clean and the Fallback ranks.
    Input HallScene(Vec3 const& bot, bool strict, bool insideFirst)
    {
        Input in;
        in.bot = bot;
        in.speed = 7.f;
        in.now = kNow;
        in.allies.push_back({ 101, { 0.f, 0.f, 0.f }, 0.f });
        in.carried.push_back(VR::CarriedCircle(9, 8.f, 6.f, kMargin,
            Solver::MakeInterval(kNow + Ms(500), kNow + Ms(30000)), { 0 }));
        Solver::Bounds b;
        Solver::BoundsArea a;
        a.center = { 0.f, 0.f, 0.f };
        a.radius = 6.f;
        b.areas.push_back(a);
        b.strict = strict;
        b.insideFirst = insideFirst;
        in.bounds.push_back(b);
        return in;
    }

    bool InHall(Vec3 const& p)
    {
        return std::hypot(p.x, p.y) <= 6.f + 1e-3f;
    }

    // Fix 2: the bot's own spot outside strict bounds (Spread clean) used to tie with a spot inside that breaks the
    // Spread (one broken rule each), and distance kept the bot outside. Strict bounds now rank it after the hall.
    void TestStrictOutsideRanksLast()
    {
        StraightOracle oracle;
        Vec3 const out{ 10.f, 0.f, 0.f };
        Plan const strict = Solver::Solve(HallScene(out, true, false), oracle);
        CHECK(strict.outcome == Outcome::Fallback);
        CHECK(InHall(strict.target));
        CHECK(strict.violated == 1);                    // the Spread only: the strict weight stays in the ranking
        // InsideFirst (MDB's Stockade halls) already ranked the hall first: unchanged.
        Plan const first = Solver::Solve(HallScene(out, true, true), oracle);
        CHECK(first.outcome == Outcome::Fallback);
        CHECK(InHall(first.target));
        // Non-strict bounds: the bot's own spot is never refused for them, so it stays (as before).
        Plan const loose = Solver::Solve(HallScene(out, false, false), oracle);
        CHECK(loose.outcome == Outcome::Safe || Dist(loose.target, out) < 0.1f);
        // Outside strict bounds, the outside candidates still rank among themselves: with no hall in reach (the
        // hall moved far away), the bot is not refused a spot outside (the ranking only orders, it never drops).
        Input far = HallScene(out, true, false);
        far.bounds[0].areas[0].center = { -200.f, 0.f, 0.f };
        Plan const away = Solver::Solve(far, oracle);
        CHECK(away.outcome == Outcome::Fallback);
    }

    // Fix 1: the Fallback's path end is checked against strict bounds the bot stands in. `endAt`: every path the
    // oracle finds ends there (a snapped or partial path past the hall's edge); `walkable` false sends the Fallback to
    // its last try (every probe off the mesh, CLEAR2's `probes 8 (off 8)`).
    struct MovedEndOracle : Solver::PathOracle
    {
        Vec3 endAt;
        bool walkable = true;
        std::uint32_t finds = 0;

        bool Find(Vec3 const& from, Vec3 const&, std::vector<Vec3>& out) override
        {
            ++finds;
            out = { from, endAt };
            return true;
        }

        bool Walkable(Vec3&) override { return walkable; }

        bool Straight(Vec3 const&, Vec3&) override { return false; }
    };

    void TestStrictPathEndKeepsBounds()
    {
        Vec3 const in{ 3.f, 0.f, 0.f };
        Vec3 const past{ 12.f, 0.f, 0.f };
        for (bool walkable : { false, true })
        {
            MovedEndOracle o;
            o.endAt = past;
            o.walkable = walkable;
            Plan const p = Solver::Solve(HallScene(in, true, false), o);
            CHECK(o.finds > 0);
            CHECK(p.outcome == Outcome::NoPath);
            CHECK(InHall(p.target));                    // stays in the hall rather than walk out of it
            CHECK(Solver::IsNoWayOut(p, in));
            // A path that ends inside the hall is taken as before.
            MovedEndOracle ok;
            ok.endAt = { -2.f, 1.f, 0.f };
            ok.walkable = walkable;
            Plan const kept = Solver::Solve(HallScene(in, true, false), ok);
            CHECK(kept.outcome == Outcome::Fallback);
            CHECK(Dist(kept.target, ok.endAt) < 0.01f);
            // Non-strict bounds: the end is not checked (unchanged), the bot walks where the path ends.
            MovedEndOracle loose;
            loose.endAt = past;
            loose.walkable = walkable;
            Plan const lp = Solver::Solve(HallScene(in, false, false), loose);
            CHECK(lp.outcome == Outcome::Fallback);
            CHECK(Dist(lp.target, past) < 0.01f);
        }
        // A bot already outside strict bounds may still walk on outside them (a hazard escape past the room).
        MovedEndOracle o;
        o.endAt = { 14.f, 0.f, 0.f };
        o.walkable = false;
        Plan const outside = Solver::Solve(HallScene({ 10.f, 0.f, 0.f }, true, false), o);
        CHECK(outside.outcome == Outcome::Fallback);
        CHECK(Dist(outside.target, o.endAt) < 0.01f);
    }

    // ---- F51 ----

    // Bazil at the origin, the Flurry a 90 degree 8 yd cone (§7 #24 A), the tank 3 yd east.
    std::vector<Shape> Flurry()
    {
        return { Shape::Cone(90.f, 8.f) };
    }

    void TestProtectedWeight()
    {
        Vec3 const boss{ 0.f, 0.f, 0.f };
        Vec3 const east{ 3.f, 0.f, 0.f };
        Vec3 const west{ -3.f, 0.f, 0.f };
        Vec3 const north{ 0.f, 3.f, 0.f };
        std::vector<VR::ProtectedUnit> const lanterns{ { { 5.f, 0.5f, 0.f }, 1.f }, { { -5.f, 0.f, 0.f }, 2.f },
            { { 30.f, 0.f, 0.f }, 4.f } };
        CHECK_NEAR(VR::FrontalProtectedWeight(Flurry(), boss, east, lanterns, kMargin, kSlackDeg), 1.f, 1e-6);
        CHECK_NEAR(VR::FrontalProtectedWeight(Flurry(), boss, west, lanterns, kMargin, kSlackDeg), 2.f, 1e-6);
        CHECK_NEAR(VR::FrontalProtectedWeight(Flurry(), boss, north, lanterns, kMargin, kSlackDeg), 0.f, 1e-6);
        // A weight that is not positive and finite counts nothing.
        std::vector<VR::ProtectedUnit> const odd{ { { 5.f, 0.f, 0.f }, 0.f }, { { 5.f, 0.f, 0.f }, -1.f },
            { { 5.f, 0.f, 0.f }, std::numeric_limits<float>::infinity() } };
        CHECK_NEAR(VR::FrontalProtectedWeight(Flurry(), boss, east, odd, kMargin, kSlackDeg), 0.f, 1e-6);
        // The score: members (hard) and weight (soft) apart.
        std::vector<Vec3> const members{ { 0.f, 5.f, 0.f } };
        VR::FrontalScore const s = VR::ScoreFrontal(Flurry(), boss, north, members, lanterns, kMargin, kSlackDeg);
        CHECK(s.members && s.weight == 0.f);
        VR::FrontalScore const e = VR::ScoreFrontal(Flurry(), boss, east, members, lanterns, kMargin, kSlackDeg);
        CHECK(!e.members && e.weight == 1.f);
        CHECK(VR::RefaceWanted(s) && VR::RefaceWanted(e));
        CHECK(!VR::RefaceWanted(VR::FrontalScore()));
        // With no protected units the score is FrontalHits alone (backward compatible).
        CHECK(VR::ScoreFrontal(Flurry(), boss, north, members, {}, kMargin, kSlackDeg).members
            == VR::FrontalHits(Flurry(), boss, north, members, kMargin, kSlackDeg));
    }

    VR::FrontalScore Sc(bool members, float weight)
    {
        VR::FrontalScore s;
        s.members = members;
        s.weight = weight;
        return s;
    }

    void TestRefaceOrder()
    {
        // No protected units (every weight 0): every member-free point, nearest first, exactly the M3 search.
        std::vector<VR::FrontalScore> const plain{ Sc(true, 0.f), Sc(false, 0.f), Sc(true, 0.f), Sc(false, 0.f),
            Sc(false, 0.f) };
        CHECK((VR::RefaceOrder(plain, Sc(true, 0.f)) == std::vector<std::size_t>{ 1, 3, 4 }));
        // Nothing held now: nothing to gain.
        CHECK(VR::RefaceOrder(plain, Sc(false, 0.f)).empty());
        // The frontal holds a member now: any member-free point, least weight first, nearest first among equals; a
        // member is never put in it to spare a lantern (index 4 holds no lantern but a member).
        std::vector<VR::FrontalScore> const mixed{ Sc(false, 2.f), Sc(false, 1.f), Sc(false, 0.f), Sc(false, 1.f),
            Sc(true, 0.f) };
        CHECK((VR::RefaceOrder(mixed, Sc(true, 3.f)) == std::vector<std::size_t>{ 2, 1, 3, 0 }));
        // Only lanterns held now (weight 2): only a point holding less (the same weight is no gain).
        CHECK((VR::RefaceOrder(mixed, Sc(false, 2.f)) == std::vector<std::size_t>{ 2, 1, 3 }));
        CHECK((VR::RefaceOrder(mixed, Sc(false, 1.f)) == std::vector<std::size_t>{ 2 }));
        CHECK(VR::RefaceOrder({ Sc(false, 1.f), Sc(true, 0.f) }, Sc(false, 1.f)).empty());
    }

    // Lights Out (ruling 39): twelve lanterns ring Bazil 6 yd out, one every 30 degrees, so every bearing of the
    // 90 degree Flurry (with the facing slack) holds some; the tank's ring points every 15 degrees 3 yd out. The
    // order's first pick holds the least weight of the member-free points, and a member's bearing is never picked.
    void TestLanternRing()
    {
        Vec3 const boss{ 0.f, 0.f, 0.f };
        std::vector<VR::ProtectedUnit> lanterns;
        for (int k = 0; k < 12; ++k)
        {
            float const a = Geo::DegToRad(30.f * k);
            lanterns.push_back({ { 6.f * std::cos(a), 6.f * std::sin(a), 0.f }, 1.f });
        }
        // Two darkened lanterns (weight 0 here: the entry's `when` dropped them) leave a gap at 90 to 120 degrees.
        // Each bearing's cone (90 degrees, +-15 slack) holds four or five lanterns; facing the gap only two lit ones.
        lanterns[3].weight = 0.f;
        lanterns[4].weight = 0.f;
        std::vector<Vec3> const members{ { 0.f, -5.f, 0.f } };          // a player standing south
        std::vector<VR::FrontalScore> scores;
        std::vector<float> bearings;
        for (int k = 0; k < 24; ++k)
        {
            float const b = Geo::DegToRad(15.f * k);
            bearings.push_back(15.f * k);
            Vec3 const tankAt{ 3.f * std::cos(b), 3.f * std::sin(b), 0.f };
            scores.push_back(VR::ScoreFrontal(Flurry(), boss, tankAt, members, lanterns, kMargin, kSlackDeg));
        }
        float least = 1e9f;
        bool anyClear = false;
        for (VR::FrontalScore const& s : scores)
        {
            if (!s.members)
                least = std::min(least, s.weight);
            anyClear = anyClear || (!s.members && s.weight == 0.f);
        }
        CHECK(!anyClear);                   // both cannot be spared: some lantern is always in it
        CHECK(least > 0.f);
        // The tank stands south now: the frontal holds the member.
        VR::FrontalScore const now = scores[18];
        CHECK(now.members);
        std::vector<std::size_t> const order = VR::RefaceOrder(scores, now);
        CHECK(!order.empty());
        if (!order.empty())
        {
            CHECK(!scores[order.front()].members);
            CHECK_NEAR(scores[order.front()].weight, least, 1e-6);
            // The gap: the pick faces the darkened lanterns' side (75 to 135 degrees), holding two lit ones.
            CHECK_NEAR(scores[order.front()].weight, 2.f, 1e-6);
            CHECK(bearings[order.front()] >= 75.f && bearings[order.front()] <= 135.f);
        }
        for (std::size_t i : order)
            CHECK(!scores[i].members);
        for (std::size_t i = 1; i < order.size(); ++i)
            CHECK(scores[order[i - 1]].weight <= scores[order[i]].weight);
    }

    void TestDescriptorEntry()
    {
        FrontalProtectEntry const byEntry(301540);
        CHECK(byEntry.entry == 301540 && byEntry.guid == 0 && byEntry.weight == kFrontalProtectWeight);
        CHECK(byEntry.when.kind == CondKind::Always);
        FrontalProtectEntry const byUnit = FrontalProtectEntry::ForUnit(0xF130000000001234ull, 3.f,
            Condition::LacksAura(216998));
        CHECK(byUnit.entry == 0 && byUnit.guid == 0xF130000000001234ull && byUnit.weight == 3.f);
        Descriptor d;
        CHECK(d.Empty());
        d.frontalProtects.push_back(byUnit);
        CHECK(!d.Empty());
        // The entry's condition is referenced, so the view reads the aura on the protected unit.
        Desc::References const refs = Desc::Referenced(d);
        CHECK(std::find(refs.auras.begin(), refs.auras.end(), 216998u) != refs.auras.end());
        // The lit-only rule on a unit: judged with the shared condition rules.
        Desc::UnitFacts lit;
        lit.guid = byUnit.guid;
        Desc::UnitFacts dark = lit;
        dark.auras.push_back(216998);
        CHECK(Desc::Holds(byUnit.when, lit, Desc::Context()));
        CHECK(!Desc::Holds(byUnit.when, dark, Desc::Context()));
        // The drill preset (G1 row 8): copies ignored and protected.
        Desc::Preset const* p = Desc::FindPreset("frontal-protect");
        CHECK(p && p->build);
        if (p && p->build)
        {
            Descriptor const pd = p->build();
            CHECK(pd.frontalProtects.size() == 1 && pd.frontalProtects.front().entry == Ids::NPC_DRILL_COPY);
            CHECK(pd.ignores.size() == 1 && pd.ignores.front().entry == Ids::NPC_DRILL_COPY);
        }
    }
}

int main()
{
    TestRadiusFor();
    TestPairRule();
    TestGroups();
    TestSolvedSpread();
    TestStrictOutsideRanksLast();
    TestStrictPathEndKeepsBounds();
    TestProtectedWeight();
    TestRefaceOrder();
    TestLanternRing();
    TestDescriptorEntry();
    return Report("stockade_bms_test");
}
