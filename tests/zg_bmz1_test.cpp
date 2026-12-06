// Standalone tests for the Zul'Gurub raid additions (BM-Z1, HANDOFF §3.2.4): the Quiet kind's rules
// (src/MechanicQuiet.h: the Shriek and the Gaze), ZoneSet (src/MechanicZoneSet.h: circles, windows, the bot query,
// the ring budget, a 390-circle set), the three-way kill together (src/MechanicTogether.h and
// Desc::PickTarget's KillTogetherWith), the pledge (Desc::KeepBuffCancels), the event taunt swap
// (TauntSwap::EventPending, PickTaunter's Why::Event) and the pass triggers (Condition::BelowPct, Pass::Throwable,
// the new trigger kinds). The tier pins are tests/ref_health_test.cpp (TestMapTiers). Build: tests/run.sh.

#include "check.h"
#include "MechanicDescriptor.h"
#include "MechanicJudge.h"
#include "MechanicPass.h"
#include "MechanicQuiet.h"
#include "MechanicTauntSwap.h"
#include "MechanicTogether.h"
#include "MechanicZoneSet.h"
#include "ZulGurubDrillTags.h"
#include <chrono>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

using namespace BossMechanics;
using Ms = std::chrono::milliseconds;

namespace
{
    constexpr Ms kMargin{ 300 };    // BossMechanics.Bots.SafetyMarginMs

    // ---- Quiet ---------------------------------------------------------------------------------------------------

    Quiet::Action Cast(Ms busy, bool known = true)
    {
        Quiet::Action a;
        a.kind = Quiet::ActionKind::Cast;
        a.busy = busy;
        a.busyKnown = known;
        return a;
    }

    Quiet::Action Of(Quiet::ActionKind kind)
    {
        Quiet::Action a;
        a.kind = kind;
        return a;
    }

    // Jeklik's Deafening Shriek (JK2): a 2.5 s cast that silences whoever is casting when it lands. Registered at the
    // cast start: Quiet(me, {}, 0, 2500): the window is the landing instant.
    void TestQuietShriek()
    {
        Quiet::Window w;
        w.mechanicId = 7;
        w.from = Ms(12500);
        w.to = Ms(12500);
        std::vector<Quiet::Window> const ws{ w };
        Ms const t0(10000);     // the Shriek's cast starts

        // A 2.5 s Frostbolt started with the Shriek ends with it: refused. A 1.5 s heal ends 1 s before: allowed (it
        // ends before from - margin). 2.2 s ends 0.3 s before: the margin refuses it.
        CHECK(Quiet::Judge(ws, t0, kMargin, Cast(Ms(2500))) == Quiet::Verdict::BlockCast);
        CHECK(Quiet::Judge(ws, t0, kMargin, Cast(Ms(1500))) == Quiet::Verdict::Allow);
        CHECK(Quiet::Judge(ws, t0, kMargin, Cast(Ms(2200))) == Quiet::Verdict::Allow);
        CHECK(Quiet::Judge(ws, t0, kMargin, Cast(Ms(2201))) == Quiet::Verdict::BlockCast);
        // Instants, swings and moves are never refused by a plain window (the Shriek punishes cast-time builds only).
        CHECK(Quiet::Judge(ws, t0, kMargin, Cast(Ms(0))) == Quiet::Verdict::Allow);
        CHECK(Quiet::Judge(ws, Ms(12500), kMargin, Cast(Ms(0))) == Quiet::Verdict::Allow);
        CHECK(Quiet::Judge(ws, t0, kMargin, Of(Quiet::ActionKind::Attack)) == Quiet::Verdict::Allow);
        CHECK(Quiet::Judge(ws, t0, kMargin, Of(Quiet::ActionKind::Move)) == Quiet::Verdict::Allow);
        // A channel (busy = its duration) that would run over the landing: refused. An item with a cast time too.
        CHECK(Quiet::Judge(ws, t0, kMargin, Cast(Ms(5000))) == Quiet::Verdict::BlockCast);
        Quiet::Action item = Of(Quiet::ActionKind::Item);
        item.busy = Ms(3000);
        CHECK(Quiet::Judge(ws, t0, kMargin, item) == Quiet::Verdict::BlockCast);
        // An unknown spell (no id the lock can read) is let through a plain window.
        CHECK(Quiet::Judge(ws, t0, kMargin, Cast(Ms(0), false)) == Quiet::Verdict::Allow);
        // Inside the window's margin any cast-time spell is refused; once it is over (to + margin) casting is free.
        CHECK(Quiet::Judge(ws, Ms(12700), kMargin, Cast(Ms(1000))) == Quiet::Verdict::BlockCast);
        CHECK(Quiet::Judge(ws, Ms(12801), kMargin, Cast(Ms(2500))) == Quiet::Verdict::Allow);

        // The cast break: a cast in progress ending after from - margin breaks; one ending before goes on.
        CHECK(Quiet::BreakCast(ws, Ms(11000), Ms(1500), kMargin));      // ends 12500
        CHECK(Quiet::BreakCast(ws, Ms(11000), Ms(1201), kMargin));      // ends 12201
        CHECK(!Quiet::BreakCast(ws, Ms(11000), Ms(1200), kMargin));     // ends 12200 = from - margin
        CHECK(!Quiet::BreakCast(ws, Ms(13000), Ms(2000), kMargin));     // the window is over
        CHECK(!Quiet::StopSwing(ws, Ms(12500), kMargin));
        // The server's judge: casting at the landing is acting; a swing is not (no NoAttack).
        Quiet::Spec plain;
        CHECK(Quiet::Acted(plain, true, false));
        CHECK(!Quiet::Acted(plain, false, true));
    }

    // Mandokir's Threatening Gaze (MK5): 2 s cast, 1 s grace, then 6 s; the watched do nothing but move.
    void TestQuietGaze()
    {
        Quiet::Window w;
        w.mechanicId = 9;
        w.from = Ms(23000);
        w.to = Ms(29000);
        w.spec.noAttack = true;
        w.spec.allowMove = true;
        std::vector<Quiet::Window> const ws{ w };
        // Before the window (and its margin) only casts that would run into it are refused.
        CHECK(Quiet::Judge(ws, Ms(20000), kMargin, Cast(Ms(0))) == Quiet::Verdict::Allow);
        CHECK(Quiet::Judge(ws, Ms(20000), kMargin, Of(Quiet::ActionKind::Attack)) == Quiet::Verdict::Allow);
        CHECK(Quiet::Judge(ws, Ms(20000), kMargin, Cast(Ms(2500))) == Quiet::Verdict::Allow);   // ends 22500
        CHECK(Quiet::Judge(ws, Ms(20000), kMargin, Cast(Ms(3000))) == Quiet::Verdict::BlockCast);
        // Inside: every spell (instants, heals), item, attack, taunt or kick; moving is allowed (AllowMove).
        for (Ms now : { Ms(22700), Ms(23000), Ms(26000), Ms(29000), Ms(29300) })
        {
            CHECK(Quiet::Judge(ws, now, kMargin, Cast(Ms(0))) == Quiet::Verdict::BlockCast);
            CHECK(Quiet::Judge(ws, now, kMargin, Cast(Ms(0), false)) == Quiet::Verdict::BlockCast);
            CHECK(Quiet::Judge(ws, now, kMargin, Of(Quiet::ActionKind::Item)) == Quiet::Verdict::BlockCast);
            CHECK(Quiet::Judge(ws, now, kMargin, Of(Quiet::ActionKind::Attack)) == Quiet::Verdict::BlockAttack);
            CHECK(Quiet::Judge(ws, now, kMargin, Of(Quiet::ActionKind::Move)) == Quiet::Verdict::Allow);
            CHECK(Quiet::Judge(ws, now, kMargin, Of(Quiet::ActionKind::Ours)) == Quiet::Verdict::Allow);
            CHECK(Quiet::Judge(ws, now, kMargin, Of(Quiet::ActionKind::Other)) == Quiet::Verdict::Allow);
            CHECK(Quiet::StopSwing(ws, now, kMargin));
            CHECK(Quiet::BreakCast(ws, now, Ms(100), kMargin));
        }
        // After: free again.
        CHECK(Quiet::Judge(ws, Ms(29301), kMargin, Of(Quiet::ActionKind::Attack)) == Quiet::Verdict::Allow);
        CHECK(!Quiet::StopSwing(ws, Ms(29301), kMargin));
        // Without AllowMove, stock movement is refused too (the brain's own always goes).
        Quiet::Window still = w;
        still.spec.allowMove = false;
        CHECK(Quiet::Judge({ still }, Ms(25000), kMargin, Of(Quiet::ActionKind::Move)) == Quiet::Verdict::BlockMove);
        CHECK(Quiet::Judge({ still }, Ms(25000), kMargin, Of(Quiet::ActionKind::Ours)) == Quiet::Verdict::Allow);
        // The server's judge under NoAttack: a swing or a shot is acting.
        CHECK(Quiet::Acted(w.spec, false, true));
        CHECK(!Quiet::Acted(w.spec, false, false));
        // Two windows: the Gaze on a bot that a Shriek also binds; the stricter verdict wins.
        Quiet::Window shriek;
        shriek.from = Ms(40000);
        shriek.to = Ms(40000);
        CHECK(Quiet::Judge({ w, shriek }, Ms(38000), kMargin, Cast(Ms(2500))) == Quiet::Verdict::BlockCast);
        CHECK(Quiet::Judge({ w, shriek }, Ms(30000), kMargin, Cast(Ms(2500))) == Quiet::Verdict::Allow);
        // Quiet is not a shape kind and casts no resolve spell.
        CHECK(!Judge::IsShapeKind(Kind::Quiet));
        CHECK(!Judge::PlayersOnly(Kind::Quiet));
    }

    // ---- ZoneSet -------------------------------------------------------------------------------------------------

    void TestZoneSetCircles()
    {
        ZoneSets::State s;
        Ms const now(1000);
        std::uint32_t const a = ZoneSets::Add(s, 0.f, 0.f, 10.f, 6.f, now, Ms(3000), Ms(48000));  // 2 s marker, 45 s
        std::uint32_t const b = ZoneSets::Add(s, 20.f, 0.f, 10.f, 6.f, now, now, ZoneSets::kForever);
        CHECK(a == 1 && b == 2 && s.added == 2);
        CHECK(ZoneSets::Add(s, 0.f, 0.f, 0.f, 0.4f, now, now, now) == 0);       // below kMinRadiusYd
        CHECK(ZoneSets::Add(s, 0.f, 0.f, 0.f, 0.f / 0.f, now, now, now) == 0);  // not finite
        // Live: b now, a only from its landing.
        CHECK(!ZoneSets::ContainsLive(s, 1.f, 1.f, 10.f, now));
        CHECK(ZoneSets::ContainsLive(s, 1.f, 1.f, 10.f, Ms(3000)));
        CHECK(ZoneSets::ContainsLive(s, 20.f, 5.9f, 10.f, now));
        CHECK(!ZoneSets::ContainsLive(s, 20.f, 6.1f, 10.f, now));
        CHECK(!ZoneSets::ContainsLive(s, 20.f, 0.f, 16.5f, now));      // another floor (zTolerance 6)
        // The hot windows at a point: a's [3000, 48000] (pending counts), none outside.
        std::vector<ZoneSets::Window> ws = ZoneSets::WindowsAt(s, 1.f, 1.f, 10.f, now);
        CHECK(ws.size() == 1 && ws[0].from == Ms(3000) && ws[0].to == Ms(48000));
        CHECK(ZoneSets::WindowsAt(s, 10.f, 10.f, 10.f, now).empty());
        // The bound of the live circles: centre between them, reaching both rims.
        ZoneSets::Bound const bound = ZoneSets::LiveBound(s, Ms(3000));
        CHECK(bound.any && std::fabs(bound.x - 10.f) < 0.01f && std::fabs(bound.radius - 16.f) < 0.01f);
        CHECK(!ZoneSets::LiveBound(ZoneSets::State(), now).any);
        // a burns out at 48000: pruned with its ring.
        s.circles[0].ring = 77;
        std::vector<std::uint64_t> rings;
        CHECK(ZoneSets::Prune(s, Ms(47999), rings) == 0 && rings.empty());
        CHECK(ZoneSets::Prune(s, Ms(48000), rings) == 1 && rings.size() == 1 && rings[0] == 77);
        CHECK(s.circles.size() == 1 && s.removed == 1 && ZoneSets::LiveCount(s, Ms(48000)) == 1);
    }

    void TestZoneSetBotQuery()
    {
        // Jeklik's hard mode at 40: 390 lasting 6 yd patches over the bowl (a 140 x 140 yd grid here).
        ZoneSets::State s;
        for (std::uint32_t i = 0; i < 390; ++i)
        {
            float const x = static_cast<float>(i % 20) * 7.f;
            float const y = static_cast<float>(i / 20) * 7.f;
            CHECK(ZoneSets::Add(s, x, y, 0.f, 6.f, Ms(0), Ms(0), ZoneSets::kForever) == i + 1);
        }
        CHECK(s.circles.size() == 390);
        // A bot at (70, 70) reaching 25 yd sees only the nearest 24 (the default cap), nearest edge first.
        std::vector<std::size_t> const near = ZoneSets::Nearest(s, 70.f, 70.f, 25.f, 24, Ms(10));
        CHECK(near.size() == 24);
        float last = -100.f;
        bool sorted = true;
        for (std::size_t i : near)
        {
            ZoneSets::Circle const& c = s.circles[i];
            float const edge = std::hypot(c.x - 70.f, c.y - 70.f) - c.radius;
            sorted = sorted && edge >= last - 1e-4f;
            last = edge;
            CHECK(edge <= 25.f);
        }
        CHECK(sorted);
        CHECK(s.circles[near[0]].x == 70.f && s.circles[near[0]].y == 70.f);
        // Cap 0: none; far from every circle: none.
        CHECK(ZoneSets::Nearest(s, 70.f, 70.f, 25.f, 0, Ms(10)).empty());
        CHECK(ZoneSets::Nearest(s, 500.f, 500.f, 25.f, 24, Ms(10)).empty());
        // The hazards: one Interval circle each, the set's id, the margin, forever.
        std::vector<Solver::Hazard> hz;
        CHECK(ZoneSets::Hazards(s, 42, 70.f, 70.f, 25.f, 24, 0.75f, Ms(10), hz) == 24);
        CHECK(hz.size() == 24);
        for (Solver::Hazard const& h : hz)
        {
            CHECK(h.id == 42 && h.shape.type == ShapeType::Circle && h.shape.radius == 6.f && h.marginYd == 0.75f);
            CHECK(h.timing.from == Ms(0) && h.timing.to == Solver::kForever && h.poses.size() == 1);
        }
        // One registry mechanic for all 390 (the 256 per map cap counts the set once).
        CHECK(s.added == 390);
    }

    void TestZoneSetBudget()
    {
        using ZoneSets::RingRef;
        // Under the budget: nothing goes.
        std::vector<RingRef> drawn;
        for (std::uint32_t i = 1; i <= 150; ++i)
            drawn.push_back({ 5, i, Ms(i * 1000) });
        CHECK(ZoneSets::RingsToDrop(drawn, 200, 50).empty());
        // One over: the oldest goes (added first; ties by mechanic then circle id).
        std::vector<RingRef> drop = ZoneSets::RingsToDrop(drawn, 200, 51);
        CHECK(drop.size() == 1 && drop[0].circleId == 1);
        drawn.push_back({ 3, 999, Ms(1000) });      // another set's ring added at the same time as circle 1
        drop = ZoneSets::RingsToDrop(drawn, 150, 1);
        CHECK(drop.size() == 2 && drop[0].mechanicId == 3 && drop[1].circleId == 1);
        // More new rings than the whole budget: every drawn ring goes (the caller draws the budget's newest).
        drop = ZoneSets::RingsToDrop(drawn, 10, 30);
        CHECK(drop.size() == drawn.size());
        // Budget 0: nothing is ever drawn.
        CHECK(ZoneSets::RingsToDrop(drawn, 0, 1).size() == drawn.size());
        // Jeklik's hard mode at 40 with the default budget (200): 390 patches, the newest 200 keep a ring.
        std::vector<RingRef> live;
        std::size_t dropped = 0;
        for (std::uint32_t i = 1; i <= 390; ++i)
        {
            std::vector<RingRef> const out = ZoneSets::RingsToDrop(live, 200, 1);
            for (RingRef const& r : out)
            {
                live.erase(std::remove_if(live.begin(), live.end(), [&r](RingRef const& x)
                {
                    return x.circleId == r.circleId;
                }), live.end());
                ++dropped;
            }
            live.push_back({ 1, i, Ms(i * 500) });
        }
        CHECK(live.size() == 200 && dropped == 190);
        CHECK(live.front().circleId == 191 && live.back().circleId == 390);

        // Per-map budgets (Zul'Gurub GAP-1): "map:budget" pairs; the default gives 309 its 300 rings.
        std::vector<ZoneSets::MapBudget> maps;
        std::string err;
        CHECK(ZoneSets::ParseBudgetMaps(ZoneSets::kDefaultBudgetMaps, maps, err));
        CHECK(maps.size() == 1 && maps[0].mapId == 309 && maps[0].budget == 300);
        CHECK(ZoneSets::BudgetFor(maps, 309, 200) == 300);
        CHECK(ZoneSets::BudgetFor(maps, 533, 200) == 200);
        CHECK(ZoneSets::ParseBudgetMaps("", maps, err) && maps.empty());
        CHECK(ZoneSets::ParseBudgetMaps("  309:300, 409:0  309:250 ", maps, err));
        CHECK(maps.size() == 2 && ZoneSets::BudgetFor(maps, 309, 200) == 250);
        CHECK(ZoneSets::BudgetFor(maps, 409, 200) == 0);
        CHECK(!ZoneSets::ParseBudgetMaps("309", maps, err) && maps.empty() && !err.empty());
        CHECK(!ZoneSets::ParseBudgetMaps("309:x", maps, err));
        CHECK(!ZoneSets::ParseBudgetMaps(":300", maps, err));
        CHECK(!ZoneSets::ParseBudgetMaps("309:2001", maps, err));
        CHECK(ZoneSets::ParseBudgetMaps("309:2000", maps, err) && ZoneSets::BudgetFor(maps, 309, 0) == 2000);
        // Jeklik's peak on 309: 150 fire and 130 heroic wake circles all keep a ring under 300.
        std::vector<RingRef> zg;
        for (std::uint32_t i = 1; i <= 280; ++i)
            zg.push_back({ 1, i, Ms(i) });
        CHECK(ZoneSets::RingsToDrop(zg, 300, 1).empty());
    }

    // ---- the three-way kill together ----------------------------------------------------------------------------

    void TestTogetherFloor()
    {
        using Together::Member;
        constexpr std::uint64_t kThekal = 1;
        constexpr std::uint64_t kLorkhan = 2;
        constexpr std::uint64_t kZath = 3;
        // Floor 10%: Thekal at 9% waits while the others are above it.
        std::vector<Member> g{ { kThekal, true, 9.f }, { kLorkhan, true, 30.f }, { kZath, true, 18.f } };
        CHECK(Together::FloorHeld(g, kThekal, 10.f, 3));
        CHECK(!Together::FloorHeld(g, kLorkhan, 10.f, 3));      // above the floor: attacked
        // All at the floor: released together.
        g = { { kThekal, true, 9.f }, { kLorkhan, true, 10.f }, { kZath, true, 7.f } };
        CHECK(!Together::FloorHeld(g, kThekal, 10.f, 3) && !Together::FloorHeld(g, kZath, 10.f, 3));
        // One died (an overshoot): burst the rest.
        g = { { kThekal, true, 9.f }, { kLorkhan, false, 0.f }, { kZath, true, 40.f } };
        CHECK(!Together::FloorHeld(g, kThekal, 10.f, 3));
        // One missing (despawned): release.
        g = { { kThekal, true, 9.f }, { kZath, true, 40.f } };
        CHECK(!Together::FloorHeld(g, kThekal, 10.f, 3));
        // No floor: never held.
        g = { { kThekal, true, 1.f }, { kLorkhan, true, 90.f }, { kZath, true, 90.f } };
        CHECK(!Together::FloorHeld(g, kThekal, 0.f, 3));
        // Others.
        std::vector<std::uint64_t> const others = Together::Others({ kThekal, kLorkhan, kZath, kLorkhan }, kLorkhan);
        CHECK(others.size() == 2 && others[0] == kThekal && others[1] == kZath);
    }

    Desc::UnitFacts Facts(Desc::Key guid, std::uint32_t entry, float pct, bool alive = true)
    {
        Desc::UnitFacts f;
        f.guid = guid;
        f.entry = entry;
        f.healthPct = pct;
        f.alive = alive;
        return f;
    }

    void TestTogetherLeveling()
    {
        // Thekal (boss, the owner), Lor'Khan and Zath by entry, each leveled within 10% against the other two.
        constexpr std::uint32_t kThekalEntry = 14509;
        constexpr std::uint32_t kLorkhanEntry = 11347;
        constexpr std::uint32_t kZathEntry = 11348;
        Descriptor d;
        d.targets.push_back(TargetEntry(kThekalEntry, 1).KillTogetherWith({ kLorkhanEntry, kZathEntry }, {}, 10.f));
        d.targets.push_back(TargetEntry(kLorkhanEntry, 1).KillTogetherWith({ kThekalEntry, kZathEntry }, {}, 10.f));
        d.targets.push_back(TargetEntry(kZathEntry, 1).KillTogetherWith({ kThekalEntry, kLorkhanEntry }, {}, 10.f));
        CHECK(d.targets[0].Together() && !TargetEntry(1, 1).Together());
        Desc::BotFacts dps;
        Desc::UnitFacts const thekal = Facts(1, kThekalEntry, 60.f);
        Desc::UnitFacts const lorkhan = Facts(2, kLorkhanEntry, 75.f);
        Desc::UnitFacts const zath = Facts(3, kZathEntry, 48.f);
        std::vector<Desc::TargetCandidate> c{ { &thekal }, { &lorkhan }, { &zath } };
        // The healthiest goes first (together entries pick the one with more left).
        std::optional<Desc::TargetPick> p = Desc::PickTarget(d, c, 1, dps, 0, {});
        CHECK(p && p->candidate == 1);
        // Zath (48) is 27 below Lor'Khan: dropped even when it is the current target.
        p = Desc::PickTarget(d, c, 1, dps, 3, {});
        CHECK(p && p->candidate == 1);
        // A cycle's three Sons: one entry, listed by guid; a candidate is never its own partner.
        constexpr std::uint32_t kSon = 11357;
        Descriptor sons;
        sons.targets.push_back(TargetEntry::ForUnit(101, 2).KillTogetherWith({}, { 102, 103 }, 10.f));
        sons.targets.push_back(TargetEntry::ForUnit(102, 2).KillTogetherWith({}, { 101, 103 }, 10.f));
        sons.targets.push_back(TargetEntry::ForUnit(103, 2).KillTogetherWith({}, { 101, 102 }, 10.f));
        Desc::UnitFacts const s1 = Facts(101, kSon, 50.f);
        Desc::UnitFacts const s2 = Facts(102, kSon, 55.f);
        Desc::UnitFacts const s3 = Facts(103, kSon, 30.f);
        Desc::UnitFacts const old = Facts(104, kSon, 90.f);    // an older wave's Son: not a partner
        std::vector<Desc::TargetCandidate> sc{ { &s1 }, { &s2 }, { &s3 }, { &old } };
        p = Desc::PickTarget(sons, sc, 9, dps, 103, {});
        CHECK(p && p->candidate == 1);      // s3 dropped (25 below s2); s2 the healthiest partner of the cycle
        // With s3 within 10: the current target (s3) is kept.
        Desc::UnitFacts const s3b = Facts(103, kSon, 46.f);
        std::vector<Desc::TargetCandidate> sc2{ { &s1 }, { &s2 }, { &s3b } };
        p = Desc::PickTarget(sons, sc2, 9, dps, 103, {});
        CHECK(p && p->candidate == 2);
        // The old pair form is unchanged: a partner entry, the candidate not its own partner.
        Descriptor pair;
        pair.targets.push_back(TargetEntry(500, 1).KillTogether(501, 10.f));
        pair.targets.push_back(TargetEntry(501, 1).KillTogether(500, 10.f));
        Desc::UnitFacts const x = Facts(1, 500, 40.f);
        Desc::UnitFacts const y = Facts(2, 501, 70.f);
        std::vector<Desc::TargetCandidate> pc{ { &x }, { &y } };
        p = Desc::PickTarget(pair, pc, 9, dps, 1, {});
        CHECK(p && p->candidate == 1);
    }

    // ---- the pledge ----------------------------------------------------------------------------------------------

    void TestPledge()
    {
        constexpr std::uint32_t kFavor = 216200;
        constexpr std::uint32_t kFrenzy = 216201;
        KeepBuffEntry e = KeepBuffEntry(kFavor).CancelAtOwnerStacks(kFrenzy, 3);
        CHECK(Desc::NeverHolds(e.cancelWhen));
        CHECK(!Desc::KeepBuffCancels(e, 0, 5, false));         // no buff, nothing to cancel
        CHECK(!Desc::KeepBuffCancels(e, 1, 2, false));         // Blood Frenzy 2: keep it
        CHECK(Desc::KeepBuffCancels(e, 1, 3, false));          // 3: cancel
        CHECK(Desc::KeepBuffCancels(e, 1, 7, false));
        KeepBuffEntry self = KeepBuffEntry(kFavor).CancelAtStacks(4);
        CHECK(!Desc::KeepBuffCancels(self, 3, 0, false) && Desc::KeepBuffCancels(self, 4, 0, false));
        KeepBuffEntry when = KeepBuffEntry(kFavor).CancelWhen(Condition::BelowPct(40.f));
        CHECK(!Desc::NeverHolds(when.cancelWhen));
        CHECK(Desc::KeepBuffCancels(when, 1, 0, true) && !Desc::KeepBuffCancels(when, 1, 0, false));
        CHECK(!Desc::KeepBuffCancels(KeepBuffEntry(0).CancelAtStacks(1), 9, 9, true));
        // The descriptor reads the buff and the condition (References), and is not empty with one.
        Descriptor d;
        CHECK(d.Empty());
        d.keepBuffs.push_back(when);
        CHECK(!d.Empty());
        Desc::References const r = Desc::Referenced(d);
        CHECK(Desc::Contains(r.auras, kFavor));
        // BelowPct reads the unit's own health.
        Desc::UnitFacts low = Facts(1, 0, 39.f);
        Desc::UnitFacts high = Facts(1, 0, 40.f);
        CHECK(Desc::Holds(Condition::BelowPct(40.f), low, {}) && !Desc::Holds(Condition::BelowPct(40.f), high, {}));
    }

    // ---- the event taunt swap ------------------------------------------------------------------------------------

    void TestEventSwap()
    {
        using namespace TauntSwap;
        constexpr Key kMarli = 900;
        constexpr Key kTankA = 11;
        constexpr Key kTankB = 12;
        std::vector<TauntSwapEvent> events{ { kMarli, kTankA, Ms(5000) } };
        CHECK(EventPending(events, kMarli, kTankA, Ms(4999)));
        CHECK(!EventPending(events, kMarli, kTankA, Ms(5000)));     // run out
        CHECK(!EventPending(events, kMarli, kTankB, Ms(1000)));     // already on the other tank: spent
        CHECK(!EventPending(events, 901, kTankA, Ms(1000)));
        CHECK(!EventPending(events, kMarli, 0, Ms(1000)));
        PruneEvents(events, Ms(5000));
        CHECK(events.empty());

        // F-b (R-FW m3): a re-describe carries the unexpired events over, once each.
        std::vector<TauntSwapEvent> const before{ { kMarli, kTankA, Ms(5000) }, { 901, kTankB, Ms(2000) } };
        std::vector<TauntSwapEvent> fresh;
        CarryEvents(fresh, before, Ms(2500));
        CHECK(fresh.size() == 1 && fresh[0].boss == kMarli && fresh[0].victim == kTankA);
        CarryEvents(fresh, before, Ms(2500));
        CHECK(fresh.size() == 1);                                   // no duplicate
        std::vector<TauntSwapEvent> none;
        CarryEvents(none, before, Ms(5000));
        CHECK(none.empty());                                        // all run out

        // Mar'li's Corrosive Poison: the entry swaps on events only (swapAtStacks 0); A holds her with 1 stack.
        auto tank = [](Key guid, std::vector<std::uint8_t> stacks)
        {
            TankFacts t;
            t.guid = guid;
            t.ready = true;
            t.stacks = std::move(stacks);
            return t;
        };
        std::vector<BossFacts> bosses{ { kMarli, kTankA, 0 } };
        std::vector<TankFacts> tanks{ tank(kTankA, { 1 }), tank(kTankB, { 1 }) };
        CHECK(Decide(bosses, tanks, kTankB).taunt == 0);            // no event: B keeps off her
        CHECK(Decide(bosses, tanks, kTankB).HeldOff(kMarli));
        bosses[0].eventSwap = true;                                 // the form change
        Decision const d = Decide(bosses, tanks, kTankB);
        CHECK(d.taunt == kMarli && d.why == Why::Event);            // B taunts whatever its own stacks
        CHECK(Decide(bosses, tanks, kTankA).Holds(kMarli));         // A holds until the taunt lands
        // B's taunt on cooldown: nobody (A keeps her until the event runs out).
        tanks[1].ready = false;
        CHECK(Decide(bosses, tanks, kTankB).taunt == 0);
        // A stack entry: the stack rule still names Why::Stacks when it applies, the event otherwise.
        tanks[1].ready = true;
        std::vector<BossFacts> stack{ { kMarli, kTankA, 3, true } };
        std::vector<TankFacts> t2{ tank(kTankA, { 3 }), tank(kTankB, { 0 }) };
        CHECK(Decide(stack, t2, kTankB).why == Why::Stacks);
        t2[1].stacks = { 2 };
        CHECK(Decide(stack, t2, kTankB).why == Why::Event);
        // Three tanks: the one holding no swap boss goes first, then the lower guid (as the stack rule).
        std::vector<TankFacts> three{ tank(kTankA, { 0 }), tank(kTankB, { 0 }), tank(13, { 0 }) };
        bosses[0].eventSwap = true;
        CHECK(Decide(bosses, three, kTankB).taunt == kMarli);
        CHECK(Decide(bosses, three, 13).taunt == 0);
        // A descriptor with events is not empty.
        Descriptor desc;
        desc.tauntSwapEvents.push_back({ kMarli, kTankA, Ms(5000) });
        CHECK(!desc.Empty());
    }

    // ---- the pass triggers (the Jin'do carrier) -------------------------------------------------------------------

    void TestPassTriggers()
    {
        constexpr std::uint32_t kDelusions = 216120;
        constexpr std::uint32_t kHex = 216121;
        PassEntry e = PassEntry::WithItem(kDelusions, 216122, 30.f)
            .Prefer(Condition::HasAura(kHex))
            .When(PassTrigger::CatcherWhen(Condition::HasAura(kHex)).Urgent())
            .When(PassTrigger::HolderWhen(Condition::BelowPct(50.f)))
            .When(PassTrigger::HeldFor(Ms(10000)));
        CHECK(e.triggers[0].kind == PassTrigger::Kind::CatcherWhen && e.triggers[0].urgent);
        CHECK(e.triggers[1].kind == PassTrigger::Kind::HolderWhen);
        CHECK(Pass::WhyOf(PassTrigger::Kind::HolderWhen) == Pass::Why::Holder);
        CHECK(Pass::WhyOf(PassTrigger::Kind::CatcherWhen) == Pass::Why::Catcher);
        CHECK(std::string(Pass::WhyName(Pass::Why::Catcher)) == "catcher");
        // The descriptor references both triggers' auras (the view gathers them).
        Descriptor d;
        d.passes.push_back(e);
        Desc::References const r = Desc::Referenced(d);
        CHECK(Desc::Contains(r.auras, kHex) && Desc::Contains(r.auras, kDelusions));
        // ThrowDue: the hexed tank in reach fires through a minimum hold (urgent); the burn fires otherwise.
        e.MinHold(Ms(2000));
        Pass::Due due = Pass::ThrowDue(e, { true, false, false }, Ms(500), Ms(2000), false);
        CHECK(due.due && due.why == Pass::Why::Catcher && due.urgent);
        due = Pass::ThrowDue(e, { false, true, false }, Ms(500), Ms(2000), false);
        CHECK(!due.due && due.heldBack);
        due = Pass::ThrowDue(e, { false, true, false }, Ms(2500), Ms(2000), false);
        CHECK(due.due && due.why == Pass::Why::Holder);
        // Throwable: eligible, not excluded, in range (30 - margin) and sight.
        Pass::Candidate c;
        c.guid = 5;
        c.holderYd = 20.f;
        CHECK(Pass::Throwable(e, c));
        c.holderYd = 30.f;
        CHECK(!Pass::Throwable(e, c));
        c.holderYd = 20.f;
        c.inSight = false;
        CHECK(!Pass::Throwable(e, c));
        c.inSight = true;
        c.eligible = false;
        CHECK(!Pass::Throwable(e, c));
    }

    // ---- the drill tags -------------------------------------------------------------------------------------------

    void TestDrillTags()
    {
        using namespace Drill;
        std::set<std::uint32_t> seen;
        for (std::uint32_t t : kZgTags)
        {
            CHECK(t >= kZgFirstTag && t <= kZgLastTag);
            CHECK(seen.insert(t).second);
        }
        CHECK(seen.size() == kZgTags.size());
        // The block is above the world bosses' (1-89).
        CHECK(kZgFirstTag > 89);
    }
}

int main()
{
    TestQuietShriek();
    TestQuietGaze();
    TestZoneSetCircles();
    TestZoneSetBotQuery();
    TestZoneSetBudget();
    TestTogetherFloor();
    TestTogetherLeveling();
    TestPledge();
    TestEventSwap();
    TestPassTriggers();
    TestDrillTags();
    return Report("zg_bmz1_test");
}
