// Standalone tests for the Dire Maul BM-D2 additions (dire-maul-build HANDOFF §3.11; FACTS-FRAMEWORK F60, F61, F62b):
// - F61, src/MechanicControlRules.h: Classify (kinds, reach, crowd control left out), the class table, Busy,
//   PushesAway, the choice (RankOf, Choose), who casts (Assign, the deferral), DueFor and IsRefused;
// - F61, F62b, src/MechanicDescriptor.h: ControlEntry, HoldEntry::Controls (FreshOnly), HeldControlMask,
//   SetControlWorth and ResetControlWorth, Referenced and Empty;
// - F60, src/MechanicFlee.h: the runner's leg (open floor, a pillar, the toward set, a wall, a faster chaser, two
//   chasers, the walk kept, rest).
// Build: tests/run.sh.

#include "check.h"
#include "MechanicControlRules.h"
#include "MechanicDescriptor.h"
#include "MechanicFlee.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

using namespace BossMechanics;
using Ms = std::chrono::milliseconds;

namespace
{
    Ms const kNow{ 100000 };

    constexpr std::uint32_t kFengus = 14321;
    constexpr std::uint32_t kOgre = 11444;
    constexpr std::uint32_t kMark = 900001;         // stand-in: the chased player's mark
    constexpr std::uint32_t kOrder = 900002;        // stand-in: Kromcrush's chase order on a squad member

    Control::EffectFacts Aura(std::uint32_t aura, std::uint32_t targetA = Control::kTargetUnitEnemy,
        std::uint32_t targetB = 0, float radius = 0.f)
    {
        Control::EffectFacts e;
        e.effect = Control::kEffectApplyAura;
        e.aura = aura;
        e.targetA = targetA;
        e.targetB = targetB;
        e.radiusYd = radius;
        return e;
    }

    void TestClassify()
    {
        // Hammer of Justice: a unit stun.
        Control::SpellFacts hoj;
        hoj.effects[0] = Aura(Control::kAuraModStun);
        Control::Classified c = Control::Classify(hoj);
        CHECK(c.kinds == ControlBit(ControlKind::Stun));
        CHECK(c.reach == Control::Reach::Unit);
        CHECK(!c.damage);

        // Frost Nova: damage and a root round the caster.
        Control::SpellFacts nova;
        nova.effects[0].effect = Control::kEffectSchoolDamage;
        nova.effects[0].targetA = Control::kTargetSrcCaster;
        nova.effects[0].targetB = Control::kTargetSrcAreaEnemy;
        nova.effects[1] = Aura(Control::kAuraModRoot, Control::kTargetSrcCaster, Control::kTargetSrcAreaEnemy, 10.f);
        c = Control::Classify(nova);
        CHECK(c.kinds == ControlBit(ControlKind::Root));
        CHECK(c.reach == Control::Reach::SelfArea);
        CHECK_NEAR(c.radiusYd, 10.f, 1e-4);
        CHECK(c.damage);

        // Typhoon: a cone knockback and a daze (two kinds).
        Control::SpellFacts typhoon;
        typhoon.effects[0].effect = Control::kEffectKnockBack;
        typhoon.effects[0].targetA = Control::kTargetConeEnemy104;
        typhoon.effects[0].radiusYd = 30.f;
        typhoon.effects[1] = Aura(Control::kAuraModDecreaseSpeed, Control::kTargetConeEnemy104, 0, 30.f);
        c = Control::Classify(typhoon);
        CHECK(c.kinds == (ControlBit(ControlKind::Knockback) | ControlBit(ControlKind::Slow)));
        CHECK(c.reach == Control::Reach::Cone);

        // Taunt (attack me), a ground stun (Shadowfury).
        Control::SpellFacts taunt;
        taunt.effects[0].effect = Control::kEffectAttackMe;
        taunt.effects[0].targetA = Control::kTargetUnitEnemy;
        CHECK(Control::Classify(taunt).kinds == ControlBit(ControlKind::Taunt));
        Control::SpellFacts fury;
        fury.effects[0] = Aura(Control::kAuraModStun, Control::kTargetDestDest, Control::kTargetDestAreaEnemy, 8.f);
        c = Control::Classify(fury);
        CHECK(c.kinds == ControlBit(ControlKind::Stun));
        CHECK(c.reach == Control::Reach::Ground);

        // Crowd control is never a kind: a fear aura, a crowd mechanic on the spell or on the kind effect.
        Control::SpellFacts fear;
        fear.effects[0] = Aura(Control::kAuraModFear);
        fear.effects[1] = Aura(Control::kAuraModDecreaseSpeed);
        c = Control::Classify(fear);
        CHECK(c.kinds == 0);
        CHECK(c.crowd);
        Control::SpellFacts sap = hoj;
        sap.mechanic = 30;
        CHECK(Control::Classify(sap).kinds == 0);
        Control::SpellFacts gouge = hoj;
        gouge.effects[0].mechanic = 14;
        CHECK(Control::Classify(gouge).kinds == 0);

        // Passive, positive, channeled: none. A self effect (targetA caster) is not a control.
        for (int i = 0; i < 3; ++i)
        {
            Control::SpellFacts s = hoj;
            (i == 0 ? s.passive : i == 1 ? s.positive : s.channeled) = true;
            CHECK(Control::Classify(s).kinds == 0);
        }
        Control::SpellFacts self;
        self.effects[0] = Aura(Control::kAuraModRoot, Control::kTargetCaster);
        CHECK(Control::Classify(self).kinds == 0);
    }

    void TestTable()
    {
        std::set<std::uint32_t> ids;
        for (Control::ControlSpell const& s : Control::kTable)
        {
            CHECK(ids.insert(s.id).second);
            CHECK(!Control::Never(s.id));
        }
        CHECK(Control::TableRank(853) < Control::kUnlisted);
        CHECK(Control::TableRank(12345678) == Control::kUnlisted);
        CHECK(Control::Never(118));     // Polymorph
    }

    void TestBusyAndPush()
    {
        std::uint8_t const stunned = ControlBit(ControlKind::Stun);
        std::uint8_t const slowed = ControlBit(ControlKind::Slow);
        for (std::size_t k = 0; k < kControlKinds; ++k)
            CHECK(Control::Busy(stunned, static_cast<ControlKind>(k)));
        CHECK(Control::Busy(slowed, ControlKind::Slow));
        CHECK(!Control::Busy(slowed, ControlKind::Stun));
        CHECK(!Control::Busy(0, ControlKind::Taunt));

        // The unit at (5, 0), the protected player at (0, 0): a caster at (2, 0) pushes it away (+x), one at (8, 0)
        // pushes it onto the player, one at (5, 5) pushes it sideways (no).
        CHECK(Control::PushesAway(2.f, 0.f, 5.f, 0.f, 0.f, 0.f));
        CHECK(!Control::PushesAway(8.f, 0.f, 5.f, 0.f, 0.f, 0.f));
        CHECK(!Control::PushesAway(5.f, 5.f, 5.f, 0.f, 0.f, 0.f));
        CHECK(Control::PushesAway(4.f, 1.f, 5.f, 0.f, 5.f, 0.f));   // on the player's spot: any way is away
    }

    Control::Option Opt(std::uint32_t id, std::uint8_t kinds, std::size_t rank = Control::kUnlisted)
    {
        Control::Option o;
        o.spellId = id;
        o.kinds = kinds;
        o.tableRank = rank;
        o.readyAt = kNow;
        return o;
    }

    void TestChoose()
    {
        std::uint8_t const slow = ControlBit(ControlKind::Slow);
        std::uint8_t const stun = ControlBit(ControlKind::Stun);
        std::uint8_t const root = ControlBit(ControlKind::Root);
        std::uint8_t const knock = ControlBit(ControlKind::Knockback);

        ControlEntry e = ControlEntry::Kinds(kFengus, kAllControlBits);
        std::vector<Control::Option> opts{ Opt(1, slow), Opt(2, root), Opt(3, stun) };
        Control::Rank rank;
        // Equal worth: the entry's order (stun first).
        std::optional<std::size_t> pick = Control::Choose(opts, e, 0, kNow, Control::kMaxCastMs, &rank);
        CHECK(pick && *pick == 2);
        CHECK(rank.kind == ControlKind::Stun);
        // A spent stun: the root.
        e.Worth(ControlKind::Stun, kControlSpent);
        pick = Control::Choose(opts, e, 0, kNow, Control::kMaxCastMs);
        CHECK(pick && *pick == 1);
        // Full before half: a half root loses to a full slow.
        e.Worth(ControlKind::Root, kControlHalf);
        pick = Control::Choose(opts, e, 0, kNow, Control::kMaxCastMs);
        CHECK(pick && *pick == 0);
        // A slowed unit takes no slow: the half root.
        pick = Control::Choose(opts, e, slow, kNow, Control::kMaxCastMs);
        CHECK(pick && *pick == 1);
        // Not ready, a cast time too long, not usable: out.
        opts[0].readyAt = kNow + Ms(1);
        opts[1].castMs = Ms(1500);
        pick = Control::Choose(opts, e, 0, kNow, Ms(0));
        CHECK(!pick);
        opts[1].castMs = Ms(0);
        opts[1].usable = false;
        CHECK(!Control::Choose(opts, e, 0, kNow, Control::kMaxCastMs));

        // Waste: with knockback and slow both valued, a plain knockback beats Typhoon (knockback and daze).
        ControlEntry k = ControlEntry::Kinds(kOgre, knock | slow);
        k.order = { { ControlKind::Knockback, ControlKind::Slow, ControlKind::Stun, ControlKind::Root,
            ControlKind::Taunt } };
        std::vector<Control::Option> kb{ Opt(10, knock | slow, 0), Opt(11, knock, 5) };
        pick = Control::Choose(kb, k, 0, kNow, Control::kMaxCastMs, &rank);
        CHECK(pick && *pick == 1);
        CHECK(rank.waste == 0);
        // With the slow spent, Typhoon wastes nothing: the table rank decides.
        k.Worth(ControlKind::Slow, kControlSpent);
        pick = Control::Choose(kb, k, 0, kNow, Control::kMaxCastMs);
        CHECK(pick && *pick == 0);
        // Spends nothing valued: no rank.
        CHECK(!Control::RankOf(Opt(12, stun), k, 0));
    }

    Control::Bid BidOf(Desc::Key bot, std::uint8_t worth, ControlKind kind = ControlKind::Stun)
    {
        Control::Bid b;
        b.bot = bot;
        b.rank.worth = worth;
        b.rank.kind = kind;
        return b;
    }

    void TestAssign()
    {
        // Two units: A nearer the mark. Bots 1 and 2 both bid on both; bot 2's bid on A is better.
        std::vector<Control::UnitAsk> asks(2);
        asks[0].unit = 200;
        asks[0].danger = 9.f;
        asks[0].bids = { BidOf(1, kControlFull), BidOf(2, kControlFull) };
        asks[1].unit = 100;
        asks[1].danger = 3.f;
        asks[1].bids = { BidOf(1, kControlHalf), BidOf(2, kControlFull) };
        Control::OrderAsks(asks);
        CHECK(asks[0].unit == 100);
        // Bot 2 takes the nearer unit; bot 1 the other.
        std::optional<std::size_t> a = Control::Assign(asks, 2, Control::kDeferAfter);
        CHECK(a && asks[*a].unit == 100);
        a = Control::Assign(asks, 1, Control::kDeferAfter);
        CHECK(a && asks[*a].unit == 200);
        // A third bot with no bid: nothing.
        CHECK(!Control::Assign(asks, 3, Control::kDeferAfter));
        // One unit, the picked bot idle past the deferral: the other bidder takes it.
        std::vector<Control::UnitAsk> one(1);
        one[0].unit = 100;
        one[0].bids = { BidOf(1, kControlHalf), BidOf(2, kControlFull) };
        CHECK(!Control::Assign(one, 1, Control::kDeferAfter));
        one[0].dueFor = Control::kDeferAfter;
        CHECK(Control::Assign(one, 1, Control::kDeferAfter).has_value());
        // Equal bids: the lower guid.
        one[0].dueFor = Ms(0);
        one[0].bids = { BidOf(7, kControlFull), BidOf(4, kControlFull) };
        CHECK(Control::Assign(one, 4, Control::kDeferAfter).has_value());
        CHECK(!Control::Assign(one, 7, Control::kDeferAfter));

        // DueFor keeps the first sighting, drops units no longer due; IsRefused ages out.
        std::vector<Control::Due> due;
        std::vector<Ms> d = Control::DueFor(due, { 100, 200 }, kNow);
        CHECK(d.size() == 2 && d[0] == Ms(0));
        d = Control::DueFor(due, { 200 }, kNow + Ms(700));
        CHECK(d.size() == 1 && d[0] == Ms(700) && due.size() == 1);
        std::vector<Control::Refused> refused{ { 853, kNow + Control::kRefusedFor } };
        CHECK(Control::IsRefused(refused, 853, kNow));
        CHECK(!Control::IsRefused(refused, 853, kNow + Control::kRefusedFor));
        CHECK(refused.empty());
    }

    Desc::UnitFacts Unit(std::uint32_t entry, Desc::Key guid, std::vector<std::uint32_t> auras = {})
    {
        Desc::UnitFacts u;
        u.entry = entry;
        u.guid = guid;
        u.auras = std::move(auras);
        return u;
    }

    void TestDescriptor()
    {
        std::uint8_t const slow = ControlBit(ControlKind::Slow);
        std::uint8_t const stun = ControlBit(ControlKind::Stun);
        std::uint8_t const taunt = ControlBit(ControlKind::Taunt);
        Desc::Context const ctx;

        Descriptor d;
        CHECK(d.Empty());
        // Fengus: every kind counted; the taunt always held, the others while still fresh.
        d.controls.push_back(ControlEntry::Kinds(kFengus, kAllControlBits).Protect(kMark, 8.f));
        CHECK(!d.Empty());
        d.holds.push_back(HoldEntry::Controls(kFengus, 0, taunt));
        d.holds.push_back(HoldEntry::Controls(kFengus, 0, static_cast<std::uint8_t>(kAllControlBits & ~taunt))
            .FreshOnly());
        Desc::UnitFacts const fengus = Unit(kFengus, 1);
        CHECK(Desc::ControlOn(d.controls[0], fengus, ctx));
        CHECK(Desc::HeldControlMask(d, fengus, ctx) == kAllControlBits);
        // A slow lands twice (spent): the rotations may slow him again; the taunt stays held.
        CHECK(Desc::SetControlWorth(d, kFengus, 0, ControlKind::Slow, kControlSpent));
        CHECK(Desc::HeldControlMask(d, fengus, ctx) == (kAllControlBits & ~slow));
        CHECK(Desc::WorthBits(d.controls[0]) == (kAllControlBits & ~slow));
        // A new chase: all back to full.
        CHECK(Desc::ResetControlWorth(d, kFengus, 0));
        CHECK(Desc::HeldControlMask(d, fengus, ctx) == kAllControlBits);
        // Another unit, a dead Fengus, a player: nothing.
        CHECK(Desc::HeldControlMask(d, Unit(kOgre, 2), ctx) == 0);
        Desc::UnitFacts dead = fengus;
        dead.alive = false;
        CHECK(Desc::HeldControlMask(d, dead, ctx) == 0);
        CHECK(!Desc::ControlOn(d.controls[0], dead, ctx));
        CHECK(!Desc::SetControlWorth(d, kOgre, 0, ControlKind::Stun, kControlSpent));

        // A FreshOnly hold with no control entry naming the unit holds its whole mask.
        Descriptor h;
        h.holds.push_back(HoldEntry::Controls(kOgre, 0, stun | slow).FreshOnly());
        CHECK(Desc::HeldControlMask(h, Unit(kOgre, 5), ctx) == (stun | slow));

        // Kromcrush's squad: an entry per member entry while it carries the chase order; by guid too.
        Descriptor k;
        k.controls.push_back(ControlEntry::Kinds(kOgre, static_cast<std::uint8_t>(kAllControlBits & ~taunt))
            .WhileAura(kOrder).Protect(kMark));
        k.controls.push_back(ControlEntry::Kinds(0, stun).OnUnit(77));
        CHECK(!Desc::ControlOn(k.controls[0], Unit(kOgre, 6), ctx));
        CHECK(Desc::ControlOn(k.controls[0], Unit(kOgre, 6, { kOrder }), ctx));
        CHECK(Desc::ControlOn(k.controls[1], Unit(kOgre, 77), ctx));
        CHECK(!Desc::ControlOn(k.controls[1], Unit(kOgre, 78), ctx));
        Desc::References const refs = Desc::Referenced(k);
        CHECK(std::find(refs.auras.begin(), refs.auras.end(), kOrder) != refs.auras.end());
        CHECK(k.controls[0].worth[static_cast<std::size_t>(ControlKind::Taunt)] == kControlSpent);
        CHECK(std::string(Desc::ControlKindName(ControlKind::Knockback)) == "knockback");
    }

    // ---- flee ----

    using Flee::Vec2;

    Flee::Facts Runner(Vec2 at, std::vector<Flee::Chaser> chasers, float speed = 7.f)
    {
        Flee::Facts f;
        f.runner = at;
        f.runnerSpeed = speed;
        f.chasers = std::move(chasers);
        return f;
    }

    Flee::Chaser Chaser(float x, float y, float speed = 7.f, bool held = false)
    {
        Flee::Chaser c;
        c.pos = { x, y };
        c.speed = speed;
        c.held = held;
        return c;
    }

    float Dot(Vec2 a, Vec2 b)
    {
        return a.x * b.x + a.y * b.y;
    }

    void TestFleeOpenFloor()
    {
        Flee::Spec s;
        Flee::Facts const f = Runner({ 0.f, 0.f }, { Chaser(-5.f, 0.f) });
        Flee::Choice const c = Flee::Pick(s, f, nullptr, nullptr);
        CHECK(c.checked && !c.rest && !c.kept);
        CHECK(c.point.x > 5.f);                             // straight away from the chaser
        CHECK_NEAR(Flee::Dist(c.point, f.runner), s.legYd, 0.01);
    }

    void TestFleeWall()
    {
        // The floor ends at x = 3 (a wall): the leg turns along it.
        Flee::Spec s;
        Flee::Facts const f = Runner({ 0.f, 0.f }, { Chaser(-5.f, 0.f) });
        Flee::Inside const inside = [](Vec2 p) { return p.x < 3.f && std::fabs(p.y) < 40.f; };
        Flee::Choice const c = Flee::Pick(s, f, inside, nullptr);
        CHECK(c.checked);
        CHECK(c.point.x < 3.f);
        CHECK(std::fabs(c.point.y) > 4.f);
    }

    void TestFleePillar()
    {
        // The pillar's detour: round a circle the straight line crosses is longer than the line.
        CHECK(Flee::AroundCircle({ -10.f, 0.f }, { 10.f, 0.f }, { 0.f, 0.f }, 2.f) > 20.f);
        CHECK(Flee::AroundCircle({ -10.f, 0.f }, { 10.f, 0.f }, { 0.f, 0.f }, 2.f) < 20.f + 3.1416f * 2.f);
        CHECK_NEAR(Flee::AroundCircle({ -10.f, 5.f }, { 10.f, 5.f }, { 0.f, 0.f }, 2.f), 20.f, 1e-4);

        // A leg end behind a pillar (from the chaser) scores above the same end with no pillar; no leg end inside or
        // through a pillar is ever picked.
        Flee::Spec with;
        with.Blockers({ { 0.f, 0.f, 2.f } });
        Flee::Spec without;
        Flee::Facts const f = Runner({ 0.f, 6.f }, { Chaser(-10.f, 0.f, 9.f) });
        Vec2 const behind{ 6.f, -1.f };
        std::optional<float> const a = Flee::Score(with, f, behind, nullptr);
        std::optional<float> const b = Flee::Score(without, f, behind, nullptr);
        CHECK(a && b && *a > *b);
        CHECK(!Flee::Score(with, f, { 0.f, 1.f }, nullptr));       // inside it
        CHECK(!Flee::Score(with, f, { 0.f, -6.f }, nullptr));      // through it
        Flee::Choice const c = Flee::Pick(with, f, nullptr, nullptr);
        CHECK(!Flee::InsideBlocker(with.blockers, c.point, Flee::kBlockerClearYd));
        CHECK(Flee::SegmentDistance(f.runner, c.point, { 0.f, 0.f }) >= 2.f);
    }

    void TestFleeToward()
    {
        // The chaser to the south; the ranged to the east, far: the leg bends east.
        Flee::Spec s;
        Flee::Facts f = Runner({ 0.f, 0.f }, { Chaser(0.f, -5.f) });
        f.toward = { { 40.f, 0.f }, { 42.f, 2.f } };
        Flee::Choice const c = Flee::Pick(s, f, nullptr, nullptr);
        CHECK(c.point.x > 3.f);
        CHECK(c.point.y > -1.f);
    }

    void TestFleeFasterChaser()
    {
        // A chaser half again as fast still sends the runner away (never past it), and the gap shrinks with speed.
        Flee::Spec s;
        Flee::Facts const slow = Runner({ 0.f, 0.f }, { Chaser(-6.f, 0.f, 7.f) });
        Flee::Facts const fast = Runner({ 0.f, 0.f }, { Chaser(-6.f, 0.f, 10.5f) });
        Flee::Choice const c = Flee::Pick(s, fast, nullptr, nullptr);
        CHECK(Dot({ c.point.x, c.point.y }, { 1.f, 0.f }) > 0.f);
        std::optional<float> const a = Flee::Score(s, slow, { 10.f, 0.f }, nullptr);
        std::optional<float> const b = Flee::Score(s, fast, { 10.f, 0.f }, nullptr);
        CHECK(a && b && *a > *b);
        // A held (stunned) fast chaser counts slower.
        Flee::Facts held = fast;
        held.chasers[0].held = true;
        std::optional<float> const h = Flee::Score(s, held, { 10.f, 0.f }, nullptr);
        CHECK(h && *h > *b);
    }

    void TestFleeTwoChasers()
    {
        // Chasers east and west: the leg goes north or south, never toward either.
        Flee::Spec s;
        Flee::Facts const f = Runner({ 0.f, 0.f }, { Chaser(-6.f, 0.f), Chaser(6.f, 0.f) });
        Flee::Choice const c = Flee::Pick(s, f, nullptr, nullptr);
        CHECK(std::fabs(c.point.y) > std::fabs(c.point.x));
    }

    void TestFleeKeepAndRest()
    {
        Flee::Spec s;
        Flee::Facts f = Runner({ 0.f, 0.f }, { Chaser(-5.f, 0.f) });
        f.current = Vec2{ 9.f, 1.f };
        Flee::Choice c = Flee::Pick(s, f, nullptr, nullptr);
        CHECK(c.kept);
        CHECK_NEAR(c.point.x, 9.f, 1e-4);
        // Within advanceYd of the walk's end: a new leg.
        f.current = Vec2{ 2.f, 0.f };
        c = Flee::Pick(s, f, nullptr, nullptr);
        CHECK(!c.kept);
        // A walk back toward the chaser is not kept.
        f.current = Vec2{ -9.f, 0.f };
        c = Flee::Pick(s, f, nullptr, nullptr);
        CHECK(!c.kept);

        // Rest: every chaser held and farther than restYd.
        s.Rest(8.f);
        Flee::Facts r = Runner({ 0.f, 0.f }, { Chaser(-12.f, 0.f, 7.f, true) });
        c = Flee::Pick(s, r, nullptr, nullptr);
        CHECK(c.rest);
        r.chasers[0].held = false;
        CHECK(!Flee::Pick(s, r, nullptr, nullptr).rest);

        // Nothing passes `ok`: the best inside point, unchecked.
        Flee::Spec n;
        Flee::Facts const g = Runner({ 0.f, 0.f }, { Chaser(-5.f, 0.f) });
        int calls = 0;
        c = Flee::Pick(n, g, nullptr, [&calls](Vec2) { ++calls; return false; });
        CHECK(!c.checked);
        CHECK(calls == static_cast<int>(Flee::kMaxProbes));
        CHECK(c.point.x > 5.f);
    }
}

int main()
{
    TestClassify();
    TestTable();
    TestBusyAndPush();
    TestChoose();
    TestAssign();
    TestDescriptor();
    TestFleeOpenFloor();
    TestFleeWall();
    TestFleePillar();
    TestFleeToward();
    TestFleeFasterChaser();
    TestFleeTwoChasers();
    TestFleeKeepAndRest();
    return Report("dm_bmd2_test");
}
