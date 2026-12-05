// Standalone tests for the Zul'Gurub pool ledger of BM-Z3 (HANDOFF §3.2.4, §7 #22 A; Hakkar HK1-HK4, HK10-HK12,
// HK18): src/MechanicPools.h (pools and their state, drinks and phases, assignments, the judge, one bot's plan, kill
// spots on clean floor first, lane aims and the pools they boil), plus a model of the Soak at 20 and 40 on Hakkar's
// deck [navmesh estimate] wave by wave.
// Build: tests/run.sh.

#include "check.h"
#include "MechanicPools.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace BossMechanics;
using Geo::Vec3;
using Ms = std::chrono::milliseconds;

namespace
{
    constexpr float kZ = 54.1f;
    // Hakkar's spawn and the deck (NAVMESH-REPORT 10 [navmesh estimate]): the box x -11830.8 to -11745.2 by y -1700.2
    // to -1604.2 with four edge notches and the 307 sq yd interior block as boxes of about the reported areas.
    Vec3 const kHakkar{ -11787.4f, -1649.3f, kZ };
    Vec3 const kStairEast{ -11762.f, -1688.f, 50.3f };
    Vec3 const kStairWest{ -11810.f, -1692.f, 50.1f };

    std::vector<Vec3> Box(float x0, float x1, float y0, float y1)
    {
        return { { x0, y0, kZ }, { x1, y0, kZ }, { x1, y1, kZ }, { x0, y1, kZ } };
    }

    Pools::Deck HakkarDeck()
    {
        Pools::Deck d;
        d.Outline(Box(-11830.8f, -11745.2f, -1700.2f, -1604.2f));
        d.Hole(Box(-11830.8f, -11818.8f, -1700.2f, -1658.2f));     // SE notch (504)
        d.Hole(Box(-11801.f, -11781.f, -1700.2f, -1680.2f));       // the 400 notch
        d.Hole(Box(-11830.8f, -11820.8f, -1620.2f, -1604.2f));     // the 157 notch
        d.Hole(Box(-11751.2f, -11745.2f, -1642.2f, -1604.2f));     // the 231 strip on the north edge
        d.Hole(Box(-11798.4f, -11780.9f, -1630.5f, -1613.f));      // the interior block (306)
        return d;
    }

    struct Rng
    {
        std::uint64_t s;
        explicit Rng(std::uint64_t seed) : s(seed * 2862933555777941757ull + 3037000493ull) { }
        float Next()
        {
            s = s * 6364136223846793005ull + 1442695040888963407ull;
            return static_cast<float>((s >> 33) & 0xFFFFFF) / static_cast<float>(0x1000000);
        }
        float Range(float a, float b) { return a + (b - a) * Next(); }
    };

    Pools::Seen P(std::uint64_t guid, float x, float y, bool holder = false, bool corrupt = false, bool eligible = true)
    {
        Pools::Seen s;
        s.guid = guid;
        s.x = x;
        s.y = y;
        s.z = kZ;
        s.holder = holder;
        s.corrupt = corrupt;
        s.eligible = eligible;
        return s;
    }

    Pools::State Ledger(Pools::Spec spec = {})
    {
        Pools::State s;
        Pools::Normalize(spec);
        s.spec = std::move(spec);
        return s;
    }

    std::uint32_t AddAt(Pools::State& s, float x, float y, float r = 8.f, Ms now = Ms(0))
    {
        return Pools::Add(s, x, y, kZ, r, now, now);
    }

    void TestPools()
    {
        Pools::State s = Ledger();
        CHECK(AddAt(s, 0.f, 0.f, 0.5f) == 0);                                   // below kMinRadiusYd
        CHECK(Pools::Add(s, NAN, 0.f, kZ, 8.f, Ms(0), Ms(0)) == 0);
        std::uint32_t const a = AddAt(s, 0.f, 0.f);
        std::uint32_t const b = AddAt(s, 10.f, 0.f);
        std::uint32_t const c = Pools::Add(s, 30.f, 0.f, kZ, 4.f, Ms(0), Ms(2000), 77);    // a spider's, lands at 2 s
        CHECK(a == 1 && b == 2 && c == 3);
        CHECK(s.pools.size() == 3 && s.added == 3);
        CHECK(Pools::Find(s, c)->source == 77);
        CHECK(AddAt(s, 0.f, 0.f, 30.f) != 0);           // radius capped at maxRadius
        CHECK_NEAR(s.pools.back().radius, Pools::kDefaultMaxRadiusYd, 1e-4);
        Pools::Remove(s, s.pools.back().id);

        // Capacity: 8 yd holds 13 at 10 sq yd, 1.5 yd in; 4 yd holds 1.
        CHECK(Pools::Capacity(*Pools::Find(s, a), 10.f) == 13);
        CHECK(Pools::Capacity(*Pools::Find(s, c), 10.f) == 1);

        // PoolAt: the overlap of a and b is in both; a spoiled one first; a pool not landed yet holds nothing.
        CHECK(Pools::PoolAt(s, 5.f, 0.f, kZ, Ms(0))->id == a);
        CHECK(Pools::Spoil(s, b, 42, Ms(100)));
        CHECK(!Pools::Spoil(s, b, 43, Ms(200)));        // for good, once
        CHECK(Pools::Find(s, b)->spoiledBy == 42 && s.spoiled == 1);
        CHECK(Pools::PoolAt(s, 5.f, 0.f, kZ, Ms(0))->id == b);
        CHECK(Pools::PoolAt(s, 30.f, 0.f, kZ, Ms(1000)) == nullptr);
        CHECK(Pools::PoolAt(s, 30.f, 0.f, kZ, Ms(2000))->id == c);
        CHECK(Pools::PoolAt(s, 0.f, 0.f, kZ + 7.f, Ms(0)) == nullptr);      // another floor
        CHECK(Pools::GoodCount(s, Ms(5000)) == 2);

        // Grow: 2 yd a time, capped at 16.
        float r = 0.f;
        for (int i = 0; i < 6; ++i)
            r = Pools::Grow(s, a, 2.f);
        CHECK_NEAR(r, 16.f, 1e-4);
        CHECK(Pools::Find(s, a)->grown == 4);
        CHECK(Pools::Grow(s, 999, 2.f) == 0.f);

        // Remove drops assignments to it.
        s.assigned[5] = a;
        std::uint64_t marker = 1;
        CHECK(Pools::Remove(s, a, &marker));
        CHECK(marker == 0 && s.assigned.empty() && !Pools::Find(s, a));

        // The pool cap.
        Pools::State full = Ledger();
        for (std::size_t i = 0; i < Pools::kMaxPools; ++i)
            CHECK(AddAt(full, static_cast<float>(i), 0.f) != 0);
        CHECK(AddAt(full, 0.f, 50.f) == 0);
    }

    void TestDrinks()
    {
        Pools::State s = Ledger();
        CHECK(Pools::Current(s, Ms(0)) == nullptr);
        CHECK(Pools::PhaseOf(nullptr, Ms(0)) == Pools::Phase::Free);
        std::uint32_t const second = Pools::AddDrink(s, Ms(120000), Pools::DrinkSpec());
        std::uint32_t const first = Pools::AddDrink(s, Ms(60000), Pools::DrinkSpec().OutBy(Ms(1500)));
        CHECK(s.drinks.front().id == first && s.drinks.back().id == second);    // kept by time
        Pools::Drink const& d = s.drinks.front();
        CHECK(d.SoakFrom() == Ms(52000) && d.Close() == Ms(58500) && d.End() == Ms(68000));
        auto phase = [&](Ms t) { return Pools::PhaseOf(Pools::Current(s, t), t); };
        CHECK(phase(Ms(51999)) == Pools::Phase::Free);
        CHECK(phase(Ms(52000)) == Pools::Phase::Soak);
        CHECK(phase(Ms(58499)) == Pools::Phase::Soak);
        CHECK(phase(Ms(58500)) == Pools::Phase::Drink);
        CHECK(phase(Ms(67999)) == Pools::Phase::Drink);
        CHECK(phase(Ms(68000)) == Pools::Phase::Free);
        CHECK(Pools::Current(s, Ms(68000))->id == second);
        CHECK(phase(Ms(112000)) == Pools::Phase::Soak);
        // The key changes with each phase and drink.
        std::set<std::uint32_t> keys;
        for (Ms t : { Ms(0), Ms(52000), Ms(58500), Ms(70000), Ms(112000), Ms(120000) })
            keys.insert(Pools::PhaseKey(s, t));
        CHECK(keys.size() == 6);
        // outBy never past the lead; the tenth drink never ends.
        Pools::State t = Ledger();
        Pools::AddDrink(t, Ms(600000), Pools::DrinkSpec().OutBy(Ms(20000)).Duration(Pools::kForever));
        CHECK(t.drinks.front().Close() == t.drinks.front().SoakFrom());
        CHECK(t.drinks.front().End() == Pools::kForever);
        CHECK(Pools::PhaseOf(Pools::Current(t, Ms(5000000)), Ms(5000000)) == Pools::Phase::Drink);
    }

    void TestAssign()
    {
        // Four pools in a row 20 yd apart; players by each.
        Pools::State s = Ledger();
        std::uint32_t p[4];
        for (int i = 0; i < 4; ++i)
            p[i] = AddAt(s, 20.f * static_cast<float>(i), 0.f);
        Vec3 const focus{ 0.f, 0.f, kZ };
        std::vector<Pools::Seen> v;
        for (std::uint64_t g = 1; g <= 8; ++g)
            v.push_back(P(g, 20.f * static_cast<float>((g - 1) % 4), 12.f));
        // Closed: nobody but holders.
        CHECK(!Pools::Assign(s, v, focus, false, Ms(0)));
        CHECK(s.assigned.empty());
        // Open: each to the pool by it.
        CHECK(Pools::Assign(s, v, focus, true, Ms(0)));
        for (std::uint64_t g = 1; g <= 8; ++g)
            CHECK(Pools::AssignedTo(s, g) == p[(g - 1) % 4]);
        // Stable: the same answer is no change; a player moving off keeps its pool while it still holds.
        CHECK(!Pools::Assign(s, v, focus, true, Ms(0)));
        v[0].x = 60.f;
        CHECK(!Pools::Assign(s, v, focus, true, Ms(0)));
        CHECK(Pools::AssignedTo(s, 1) == p[0]);
        // Spoiling a pool moves its players to the nearest other.
        Pools::Spoil(s, p[1], 99, Ms(0));
        CHECK(Pools::AssignedTo(s, 2) == 0);
        CHECK(Pools::Assign(s, v, focus, true, Ms(0)));
        CHECK(Pools::AssignedTo(s, 2) == p[0] || Pools::AssignedTo(s, 2) == p[2]);

        // Capacity: 30 players by one 8 yd pool (13) and one far pool: 13 near, the rest spill to the far one.
        Pools::State c = Ledger();
        std::uint32_t const near = AddAt(c, 0.f, 0.f);
        std::uint32_t const far = AddAt(c, 50.f, 0.f);
        std::vector<Pools::Seen> crowd;
        for (std::uint64_t g = 1; g <= 30; ++g)
            crowd.push_back(P(g, -10.f, static_cast<float>(g) * 0.1f));
        Pools::Assign(c, crowd, focus, true, Ms(0));
        std::size_t onNear = 0, onFar = 0;
        for (auto const& [g, pool] : c.assigned)
            (pool == near ? onNear : onFar) += 1;
        CHECK(onNear == 13 + 4 && onFar == 13);      // both full: the last four take the nearest anyway
        CHECK(Pools::Capacity(*Pools::Find(c, far), 10.f) == 13);
        CHECK(c.assigned.size() == 30);

        // Normal HK4: the corrupted take the poisoned pool farthest from the boss; nobody else does.
        Pools::State k = Ledger();
        std::uint32_t const k0 = AddAt(k, 0.f, 0.f);
        std::uint32_t const k1 = AddAt(k, 15.f, 0.f);
        std::uint32_t const k2 = AddAt(k, 40.f, 0.f);
        std::vector<Pools::Seen> raid{ P(1, 1.f, 9.f), P(2, 39.f, 9.f), P(3, 1.f, -9.f, false, true),
            P(4, 16.f, 9.f, false, true) };
        Pools::Assign(k, raid, Vec3{ -5.f, 0.f, kZ }, true, Ms(0));
        CHECK(k.corruptPools == std::set<std::uint32_t>{ k2 });
        CHECK(Pools::AssignedTo(k, 3) == k2 && Pools::AssignedTo(k, 4) == k2);
        CHECK(Pools::AssignedTo(k, 2) == k1);       // the far pool is the corrupted's: the next nearest
        CHECK(Pools::AssignedTo(k, 1) == k0);
        // The script's flag wins over the far pool.
        Pools::Find(k, k0)->forCorrupted = true;
        Pools::Assign(k, raid, Vec3{ -5.f, 0.f, kZ }, true, Ms(0));
        CHECK(k.corruptPools == std::set<std::uint32_t>{ k0 });
        CHECK(Pools::AssignedTo(k, 3) == k0 && Pools::AssignedTo(k, 4) == k0 && Pools::AssignedTo(k, 1) == k1);
        // One poisoned pool only: everyone shares it.
        Pools::State one = Ledger();
        std::uint32_t const only = AddAt(one, 0.f, 0.f);
        Pools::Assign(one, raid, focus, true, Ms(0));
        for (std::uint64_t g = 1; g <= 4; ++g)
            CHECK(Pools::AssignedTo(one, g) == only);
        // Heroic: carriers stay out (never assigned); holders are assigned while the window is closed.
        Pools::State h = Ledger(Pools::Spec().CorruptAura(1, true).HolderAura(2));
        std::uint32_t const h0 = AddAt(h, 0.f, 0.f);
        AddAt(h, 30.f, 0.f);
        std::vector<Pools::Seen> hr{ P(1, 2.f, 9.f, false, true), P(2, 2.f, 9.f, true), P(3, 2.f, 9.f),
            P(4, 2.f, 9.f, false, false, false) };
        Pools::Assign(h, hr, focus, false, Ms(0));
        CHECK(h.assigned.size() == 1 && Pools::AssignedTo(h, 2) == h0);
        Pools::Assign(h, hr, focus, true, Ms(0));
        CHECK(h.assigned.size() == 2 && Pools::AssignedTo(h, 1) == 0 && Pools::AssignedTo(h, 3) == h0);
        CHECK(Pools::AssignedTo(h, 4) == 0);        // not eligible: keeps out
        // A poisoned pool whose middle a spoiled one covers is no soak.
        Pools::State b = Ledger();
        std::uint32_t const under = AddAt(b, 0.f, 0.f);
        std::uint32_t const black = AddAt(b, 3.f, 0.f);
        std::uint32_t const free = AddAt(b, 40.f, 0.f);
        Pools::Spoil(b, black, 1, Ms(0));
        Pools::Assign(b, { P(1, -9.f, 0.f) }, focus, true, Ms(0));
        CHECK(Pools::AssignedTo(b, 1) == free && Pools::AssignedTo(b, 1) != under);
        // No poisoned pool at all: nobody is assigned.
        Pools::State none = Ledger();
        Pools::Spoil(none, AddAt(none, 0.f, 0.f), 1, Ms(0));
        Pools::Assign(none, { P(1, 0.f, 9.f) }, focus, true, Ms(0));
        CHECK(none.assigned.empty());
        // A pool not landed yet is not assigned.
        Pools::State late = Ledger();
        Pools::Add(late, 0.f, 0.f, kZ, 8.f, Ms(0), Ms(3000));
        Pools::Assign(late, { P(1, 0.f, 9.f) }, focus, true, Ms(1000));
        CHECK(late.assigned.empty());
    }

    void TestJudge()
    {
        Pools::State s = Ledger(Pools::Spec().HolderAura(5).CorruptAura(6, true).Grace(Ms(1500)));
        std::uint32_t const a = AddAt(s, 0.f, 0.f);
        std::uint32_t const b = AddAt(s, 40.f, 0.f);
        Pools::AddDrink(s, Ms(60000), Pools::DrinkSpec().Grow(2.f));
        // Players: 1 soaks in time, 2 never soaks, 3 lingers, 4 the holder, 5 a carrier (heroic), 6 not eligible.
        auto at = [](std::uint64_t g, float x, float y, bool holder = false, bool corrupt = false, bool elig = true)
        {
            return P(g, x, y, holder, corrupt, elig);
        };
        std::vector<Pools::Seen> out{ at(1, 0.f, 20.f), at(2, 0.f, 20.f), at(3, 0.f, 20.f), at(4, 0.f, 0.f, true),
            at(5, 40.f, 20.f, false, true), at(6, 0.f, 20.f, false, false, false) };
        // Free phase: the holder in its pool is fine; nobody else is in one.
        Pools::JudgeOut j = Pools::Judge(s, out, Ms(10000));
        CHECK(j.hits.empty() && !j.closed);
        CHECK(Pools::Find(s, a)->occupants == std::vector<std::uint64_t>{ 4 });
        // 2 steps in 2 s early (past the grace): a Hit, once while it stays.
        std::vector<Pools::Seen> early = out;
        early[1] = at(2, 1.f, 1.f);
        j = Pools::Judge(s, early, Ms(50000));
        CHECK(j.hits == std::vector<std::uint64_t>{ 2 });
        j = Pools::Judge(s, early, Ms(50250));
        CHECK(j.hits.empty());
        // ...and out; 1 s before the window (in the grace) 1 steps in: no Hit.
        std::vector<Pools::Seen> win = out;
        win[0] = at(1, 1.f, 1.f);
        j = Pools::Judge(s, win, Ms(51000));
        CHECK(j.hits.empty());
        // The window: 1 and 3 in; the carrier walks into pool b: spoils it, a Hit; the ineligible one in a: a Hit.
        win[2] = at(3, 2.f, -1.f);
        win[4] = at(5, 40.f, 2.f, false, true);
        win[5] = at(6, -2.f, 1.f, false, false, false);
        j = Pools::Judge(s, win, Ms(55000));
        CHECK(j.spoils.size() == 1 && j.spoils[0].first == b && j.spoils[0].second == 5);
        CHECK(Pools::Find(s, b)->state == Pools::PoolState::Spoiled);
        std::set<std::uint64_t> hit(j.hits.begin(), j.hits.end());
        CHECK(hit == std::set<std::uint64_t>({ 5, 6 }));
        // The close at 60 s (outBy 0): 1, 3 and the holder soaked; 2 missed; the carrier and 6 are not expected.
        j = Pools::Judge(s, win, Ms(60000));
        CHECK(j.closed && j.expected == 4);
        CHECK(std::set<std::uint64_t>(j.soaked.begin(), j.soaked.end()) == std::set<std::uint64_t>({ 1, 3, 4 }));
        CHECK(j.missed == std::vector<std::uint64_t>{ 2 });
        CHECK(j.insideAtClose == 3);
        CHECK(s.last.soaked == 3 && s.last.missed == 1 && s.judged == 1 && s.missedTotal == 1);
        // HK12: pool a has players in it during the drink: it grows once (8 -> 10), not twice.
        CHECK(j.grown == std::vector<std::uint32_t>{ a });
        CHECK_NEAR(Pools::Find(s, a)->radius, 10.f, 1e-4);
        j = Pools::Judge(s, win, Ms(60500));
        CHECK(!j.closed && j.grown.empty());
        CHECK_NEAR(Pools::Find(s, a)->radius, 10.f, 1e-4);
        // Past the grace: 1 and 3 still in (a Hit each), the holder too (it steps out for the drink).
        j = Pools::Judge(s, win, Ms(61600));
        hit = std::set<std::uint64_t>(j.hits.begin(), j.hits.end());
        CHECK(hit == std::set<std::uint64_t>({ 1, 3, 4 }));
        // 3 leaves and comes back: a new entry, a new Hit.
        std::vector<Pools::Seen> back = win;
        back[2] = at(3, 0.f, 20.f);
        Pools::Judge(s, back, Ms(62000));
        back[2] = at(3, 0.f, 0.f);
        j = Pools::Judge(s, back, Ms(62500));
        CHECK(j.hits == std::vector<std::uint64_t>{ 3 });
        // The holder back in within the grace before the drink's end: no Hit; the drink is pruned after it.
        std::vector<Pools::Seen> after = out;
        Pools::Judge(s, after, Ms(66000));
        j = Pools::Judge(s, after, Ms(66700));
        CHECK(j.hits.empty());
        Pools::Judge(s, after, Ms(70000));
        CHECK(s.drinks.empty());
        // The spoiled pool b: anyone in it is a Hit, any time (here the eligible 1, in the next Free phase).
        std::vector<Pools::Seen> black = out;
        black[0] = at(1, 40.f, 1.f);
        j = Pools::Judge(s, black, Ms(80000));
        CHECK(j.hits == std::vector<std::uint64_t>{ 1 });

        // Normal (the carrier soaks, does not spoil): no spoil, soaked.
        Pools::State n = Ledger(Pools::Spec().CorruptAura(6, false));
        std::uint32_t const na = AddAt(n, 0.f, 0.f);
        Pools::AddDrink(n, Ms(10000), Pools::DrinkSpec());
        j = Pools::Judge(n, { at(5, 1.f, 0.f, false, true) }, Ms(5000));
        CHECK(j.spoils.empty() && j.hits.empty() && Pools::Find(n, na)->state == Pools::PoolState::Poisoned);
        j = Pools::Judge(n, { at(5, 30.f, 0.f, false, true) }, Ms(10000));
        CHECK(j.closed && j.missed.empty() && j.soaked == std::vector<std::uint64_t>{ 5 });
        // Holders stay (Hethiss bound): a holder in its pool through the drink is no Hit.
        Pools::State hs = Ledger(Pools::Spec().HolderAura(5));
        AddAt(hs, 0.f, 0.f);
        Pools::AddDrink(hs, Ms(10000), Pools::DrinkSpec().HoldersStay());
        for (Ms t : { Ms(1000), Ms(9000), Ms(10000), Ms(14000), Ms(19000) })
            CHECK(Pools::Judge(hs, { at(4, 0.f, 0.f, true) }, t).hits.empty());
    }

    void TestPlan()
    {
        Pools::State s = Ledger(Pools::Spec().HolderAura(5).CorruptAura(6, true));
        std::uint32_t const a = AddAt(s, 0.f, 0.f);
        std::uint32_t const b = AddAt(s, 30.f, 0.f);
        std::uint32_t const c = AddAt(s, 60.f, 0.f);
        Pools::Spoil(s, c, 9, Ms(0));
        Pools::AddDrink(s, Ms(60000), Pools::DrinkSpec());
        std::vector<Pools::Seen> v{ P(1, 0.f, 12.f), P(2, 0.f, 12.f, true), P(3, 30.f, 12.f, false, true),
            P(4, 30.f, 12.f, false, false, false) };
        auto plan = [&](Pools::Seen const& who, Ms t) { return Pools::PlanFor(s, who, t, 100.f); };
        auto hazardIds = [&](Pools::BotPlan const& p)
        {
            std::set<std::uint32_t> ids;
            for (Pools::BotHazard const& h : p.hazards)
                ids.insert(s.pools[h.pool].id);
            return ids;
        };
        // Free phase: a soaker has every pool as a hazard, no region; the holder its own pool as a region to the close.
        Pools::Assign(s, v, Vec3{}, false, Ms(10000));
        Pools::BotPlan p = plan(v[0], Ms(10000));
        CHECK(p.region < 0 && hazardIds(p) == std::set<std::uint32_t>({ a, b, c }));
        p = plan(v[1], Ms(10000));
        CHECK(p.role == Pools::BotRole::Holder && p.region == Pools::Index(s, a) && p.regionTo == Ms(60000));
        CHECK(hazardIds(p) == std::set<std::uint32_t>({ b, c }));
        // The window: the soaker's own pool is its region to the close; poisoned pools are free; the black one is not.
        Pools::Assign(s, v, Vec3{}, true, Ms(53000));
        p = plan(v[0], Ms(53000));
        CHECK(p.role == Pools::BotRole::Soaker && p.region == Pools::Index(s, a));
        CHECK(p.regionFrom == Ms(53000) && p.regionTo == Ms(60000));
        CHECK(hazardIds(p) == std::set<std::uint32_t>({ c }));
        // The heroic carrier and the ineligible one keep out of every pool, the window or not.
        for (Pools::Seen const& who : { v[2], v[3] })
        {
            p = plan(who, Ms(53000));
            CHECK(p.region < 0 && hazardIds(p) == std::set<std::uint32_t>({ a, b, c }));
        }
        // The drink: everyone out, the holder too.
        for (Pools::Seen const& who : { v[0], v[1] })
        {
            p = plan(who, Ms(61000));
            CHECK(p.region < 0 && hazardIds(p) == std::set<std::uint32_t>({ a, b, c }));
        }
        // Each hazard is live from its pool's landing, forever.
        p = plan(v[0], Ms(70000));
        for (Pools::BotHazard const& h : p.hazards)
            CHECK(h.from == s.pools[h.pool].from && h.to == Pools::kForever);
        // Holders stay for a drink: the holder's region runs on.
        Pools::State hs = Ledger(Pools::Spec().HolderAura(5));
        AddAt(hs, 0.f, 0.f);
        Pools::AddDrink(hs, Ms(10000), Pools::DrinkSpec().HoldersStay());
        Pools::Assign(hs, { v[1] }, Vec3{}, false, Ms(0));
        p = Pools::PlanFor(hs, v[1], Ms(12000), 100.f);
        CHECK(p.region == 0 && p.regionTo == Pools::kForever);
        // Reach and cap: of 40 pools in a row only those whose edge is in reach, nearest first, at most `cap`.
        Pools::State row = Ledger();
        for (int i = 0; i < 40; ++i)
            AddAt(row, 20.f * static_cast<float>(i), 0.f);
        p = Pools::PlanFor(row, P(1, 0.f, 0.f), Ms(0), 50.f);
        CHECK(p.hazards.size() == 3);       // edges at -8, 12, 32 (52 is out of reach)
        p = Pools::PlanFor(row, P(1, 0.f, 0.f), Ms(0), 10000.f, 5);
        CHECK(p.hazards.size() == 5 && p.hazards.front().pool == 0 && p.hazards.back().pool == 4);
        p = Pools::PlanFor(row, P(1, 0.f, 0.f), Ms(0), 10000.f);
        CHECK(p.hazards.size() == Pools::kDefaultBotPools);
    }

    void TestDeck()
    {
        Pools::Deck const d = HakkarDeck();
        float const area = Pools::DeckArea(d);
        std::printf("  deck: %.0f sq yd (navmesh 6,690)\n", area);
        CHECK(area > 6400.f && area < 6900.f);
        CHECK(Pools::OnDeck(d, kHakkar.x, kHakkar.y));
        CHECK(Pools::OnDeck(d, kStairEast.x, kStairEast.y + 1.f) && Pools::OnDeck(d, kStairWest.x, kStairWest.y));
        CHECK(!Pools::OnDeck(d, -11789.6f, -1621.7f));      // the interior block
        CHECK(!Pools::OnDeck(d, -11700.f, -1650.f));
        float const free = Pools::EdgeDistance(d, kHakkar.x, kHakkar.y);   // the mesh: a free disc of r 13.0
        CHECK(free > 10.f && free < 25.f);
        Pools::Deck none;
        CHECK(Pools::OnDeck(none, 1e6f, 1e6f) && std::isinf(Pools::EdgeDistance(none, 0.f, 0.f)));
        // Clean share: 1 bare; an 8 yd pool in the open costs 201 sq yd.
        Pools::State s = Ledger();
        CHECK_NEAR(Pools::CleanShare(s, d), 1.f, 1e-6);
        AddAt(s, kHakkar.x + 15.f, kHakkar.y);
        CHECK_NEAR((1.f - Pools::CleanShare(s, d)) * area, 201.f, 25.f);
    }

    // Floor: each spot's pool area off clean floor, in sq yd.
    float PoolArea(float r) { return Geo::kPi * r * r; }

    // F-b (R-FW m6): the plain grid scan KillSpots ran before (BMZ da43fe6), kept here to pin the cached, pruned one to
    // the same spots.
    std::vector<Pools::KillSpot> KillSpotsReference(Pools::State const& s, Pools::Deck const& deck, Vec3 const& focus,
        Pools::KillSpotRule const& rule)
    {
        std::vector<Pools::KillSpot> out;
        float const apart = rule.apartYd > 0.f ? rule.apartYd : rule.poolRadiusYd + rule.sonMarginYd;
        Pools::Box b;
        if (deck.Empty())
            b = { focus.x - rule.farYd - rule.poolRadiusYd, focus.x + rule.farYd + rule.poolRadiusYd,
                focus.y - rule.farYd - rule.poolRadiusYd, focus.y + rule.farYd + rule.poolRadiusYd };
        else
            b = Pools::DeckBox(deck);
        float const step = std::max(rule.stepYd, 0.5f);
        std::vector<Pools::Virtual> chosen;
        for (std::size_t k = 0; k < rule.count; ++k)
        {
            Pools::KillSpot best;
            bool found = false;
            for (int pass = 0; pass < 2 && !found; ++pass)
            {
                float const margin = pass == 0 ? rule.sonMarginYd : 0.f;
                for (float x = b.minX + step * 0.5f; x < b.maxX; x += step)
                    for (float y = b.minY + step * 0.5f; y < b.maxY; y += step)
                    {
                        if (!Pools::OnDeck(deck, x, y) || Pools::EdgeDistance(deck, x, y) < rule.edgeInsetYd)
                            continue;
                        bool ok = true;
                        for (Pools::Pool const& p : s.pools)
                            if (Geo::Dist2d(x, y, p.x, p.y) < p.radius + margin)
                            {
                                ok = false;
                                break;
                            }
                        for (std::size_t i = 0; ok && i < chosen.size(); ++i)
                            ok = Geo::Dist2d(x, y, chosen[i].x, chosen[i].y) >= apart;
                        for (std::size_t i = 0; ok && i < rule.avoid.size(); ++i)
                            ok = Geo::Dist2d(x, y, rule.avoid[i].x, rule.avoid[i].y) >= rule.avoidYd;
                        if (!ok)
                            continue;
                        Pools::KillSpot c;
                        c.at = { x, y, focus.z };
                        Pools::CircleWaste(s, deck, x, y, rule.poolRadiusYd, chosen, c.overlap, c.overhang);
                        float const df = Geo::Dist2d(x, y, focus.x, focus.y);
                        float const band = df < rule.nearYd ? rule.nearYd - df : (df > rule.farYd ? df - rule.farYd
                            : 0.f);
                        c.cost = c.overlap * rule.overlapWeight + c.overhang * rule.overhangWeight
                            + band * rule.bandWeightPerYd + df * 1e-4f;
                        c.clean = c.overlap <= 0.f && c.overhang <= 0.f;
                        c.relaxed = pass == 1;
                        if (!found || c.cost < best.cost)
                        {
                            best = c;
                            found = true;
                        }
                    }
            }
            if (!found)
                break;
            out.push_back(best);
            chosen.push_back({ best.at.x, best.at.y, rule.poolRadiusYd });
        }
        return out;
    }

    bool SameSpots(std::vector<Pools::KillSpot> const& a, std::vector<Pools::KillSpot> const& b)
    {
        if (a.size() != b.size())
            return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (a[i].at.x != b[i].at.x || a[i].at.y != b[i].at.y || a[i].cost != b[i].cost
                || a[i].overlap != b[i].overlap || a[i].overhang != b[i].overhang || a[i].relaxed != b[i].relaxed)
                return false;
        return true;
    }

    // F-b (R-FW m6): the same spots as the plain scan, wave after wave (normal, heroic, a wide band, a full deck) and
    // on random ledgers; and the time a wave takes (the plain scan took 30-65 ms at -O2 on the real deck).
    void TestKillSpotsSame()
    {
        Pools::Deck const deck = HakkarDeck();
        using clk = std::chrono::steady_clock;
        double fastMs = 0.0, refMs = 0.0;
        std::size_t calls = 0, same = 0;
        auto compare = [&](Pools::State const& st, Pools::Deck const& d, Vec3 const& focus,
            Pools::KillSpotRule const& rule)
        {
            auto const t0 = clk::now();
            std::vector<Pools::KillSpot> const fast = Pools::KillSpots(st, d, focus, rule, Ms(0));
            auto const t1 = clk::now();
            std::vector<Pools::KillSpot> const ref = KillSpotsReference(st, d, focus, rule);
            auto const t2 = clk::now();
            fastMs += std::chrono::duration<double, std::milli>(t1 - t0).count();
            refMs += std::chrono::duration<double, std::milli>(t2 - t1).count();
            ++calls;
            if (SameSpots(fast, ref))
                ++same;
            return fast;
        };
        for (std::size_t sons : { std::size_t(2), std::size_t(3) })
        {
            Pools::KillSpotRule rule;
            rule.Count(sons).Avoid(kStairEast).Avoid(kStairWest);
            Pools::State w = Ledger();
            for (int wave = 1; wave <= 12; ++wave)
                for (Pools::KillSpot const& k : compare(w, deck, kHakkar, rule))
                    AddAt(w, k.at.x, k.at.y);
        }
        std::uint32_t seed = 12345;
        auto rnd = [&seed](float lo, float hi)
        {
            seed = seed * 1664525u + 1013904223u;
            return lo + (hi - lo) * static_cast<float>(seed >> 8) / static_cast<float>(1u << 24);
        };
        for (int trial = 0; trial < 20; ++trial)
        {
            Pools::State st = Ledger();
            int const n = static_cast<int>(rnd(0.f, 30.f));
            for (int i = 0; i < n; ++i)
                AddAt(st, rnd(-11830.f, -11745.f), rnd(-1700.f, -1604.f));
            Pools::KillSpotRule rule;
            rule.Count(trial % 2 ? 3 : 2).Band(rnd(5.f, 15.f), rnd(20.f, 40.f));
            if (trial % 3 == 0)
                rule.Avoid(kStairEast);
            Vec3 const focus{ rnd(-11820.f, -11755.f), rnd(-1690.f, -1615.f), kZ };
            compare(st, deck, focus, rule);
            compare(st, Pools::Deck(), focus, rule);
        }
        Pools::State full = Ledger();
        for (float x = -11826.f; x < -11746.f; x += 10.f)
            for (float y = -1696.f; y < -1606.f; y += 10.f)
                AddAt(full, x, y);
        compare(full, deck, kHakkar, Pools::KillSpotRule().Count(2));
        CHECK(same == calls);
        std::printf("  kill spots vs the plain scan: %zu of %zu calls the same; %.2f ms a call (plain %.2f ms)\n", same,
            calls, fastMs / static_cast<double>(calls), refMs / static_cast<double>(calls));
    }

    void TestKillSpots()
    {
        Pools::Deck const deck = HakkarDeck();
        Pools::State s = Ledger();
        Pools::KillSpotRule rule;
        rule.Count(3).Avoid(kStairEast).Avoid(kStairWest);
        // A bare deck: three clean spots in the band, apart, off the stairs.
        std::vector<Pools::KillSpot> spots = Pools::KillSpots(s, deck, kHakkar, rule, Ms(0));
        CHECK(spots.size() == 3);
        for (std::size_t i = 0; i < spots.size(); ++i)
        {
            Pools::KillSpot const& k = spots[i];
            float const df = Geo::Dist2d(k.at.x, k.at.y, kHakkar.x, kHakkar.y);
            CHECK(k.clean && !k.relaxed);
            CHECK(df >= rule.nearYd - 0.01f && df <= rule.farYd + 0.01f);
            CHECK(Pools::EdgeDistance(deck, k.at.x, k.at.y) >= rule.edgeInsetYd);
            CHECK(Geo::Dist2d(k.at.x, k.at.y, kStairEast.x, kStairEast.y) >= rule.avoidYd);
            for (std::size_t j = 0; j < i; ++j)
                CHECK(Geo::Dist2d(k.at.x, k.at.y, spots[j].at.x, spots[j].at.y) >= 10.f - 0.01f);
        }

        // Wave after wave (2 Sons normal, 3 heroic): pools land on the spots; every spot keeps the Son's margin off
        // the pools; clean spots come first, then overhang, then overlap.
        for (std::size_t sons : { std::size_t(2), std::size_t(3) })
        {
            Pools::State w = Ledger();
            rule.Count(sons);
            int firstNotClean = -1;
            std::size_t cleanPools = 0;
            std::size_t shortWaves = 0;
            float wasted = 0.f;
            for (int wave = 1; wave <= 10; ++wave)
            {
                std::vector<Pools::KillSpot> ks = Pools::KillSpots(w, deck, kHakkar, rule, Ms(0));
                if (wave <= 6)
                    CHECK(ks.size() == sons);
                if (ks.size() < sons)
                    ++shortWaves;
                for (Pools::KillSpot const& k : ks)
                {
                    for (Pools::Pool const& p : w.pools)
                        CHECK(Geo::Dist2d(k.at.x, k.at.y, p.x, p.y) >= p.radius + (k.relaxed ? 0.f : 2.f) - 0.01f);
                    if (k.clean)
                        ++cleanPools;
                    else if (firstNotClean < 0)
                        firstNotClean = static_cast<int>(w.pools.size()) + 1;
                    wasted += (k.overlap + k.overhang) * PoolArea(8.f);
                }
                for (Pools::KillSpot const& k : ks)
                    AddAt(w, k.at.x, k.at.y);
            }
            float const clean = Pools::CleanShare(w, deck);
            std::printf("  kill spots, %zu Sons a wave, 10 waves: %zu of %zu pools on clean floor (first not clean: "
                "pool %d), %.0f sq yd of pool off clean floor, %.0f%% of the deck clean after, %zu short wave(s)\n",
                sons, cleanPools, w.pools.size(), firstNotClean, wasted, clean * 100.f, shortWaves);
            CHECK(cleanPools >= 6);         // whole pools on clean floor first (the deck holds 15 [navmesh])
        }

        // The deck nearly full: spots come relaxed (no margin) or none; never inside a pool.
        Pools::State full = Ledger();
        for (float x = -11826.f; x < -11746.f; x += 10.f)
            for (float y = -1696.f; y < -1606.f; y += 10.f)
                AddAt(full, x, y);
        spots = Pools::KillSpots(full, deck, kHakkar, Pools::KillSpotRule().Count(2), Ms(0));
        for (Pools::KillSpot const& k : spots)
        {
            CHECK(k.relaxed);
            CHECK(Pools::PoolAt(full, k.at.x, k.at.y, kZ, Ms(0)) == nullptr);
        }
        std::printf("  kill spots on a full deck (%zu pools): %zu found, relaxed\n", full.pools.size(), spots.size());

        // No deck: a square round the focus.
        Pools::State bare = Ledger();
        spots = Pools::KillSpots(bare, Pools::Deck(), Vec3{ 0.f, 0.f, 0.f }, Pools::KillSpotRule().Count(2), Ms(0));
        CHECK(spots.size() == 2 && spots[0].clean);

        // The ledger's verdict on a kill: on the spot (radius + 2 yd slack), in a pool.
        Pools::State v = Ledger();
        AddAt(v, 0.f, 0.f);
        Pools::KillSpotEntry k;
        k.spot = { 20.f, 0.f, kZ };
        k.radiusYd = 4.f;
        k.last = { 25.5f, 0.f, kZ };
        CHECK(Pools::JudgeKill(v, k, Ms(0)).onSpot && !Pools::JudgeKill(v, k, Ms(0)).inPool);
        k.last = { 26.5f, 0.f, kZ };
        CHECK(!Pools::JudgeKill(v, k, Ms(0)).onSpot);
        k.last = { 7.f, 0.f, kZ };
        CHECK(Pools::JudgeKill(v, k, Ms(0)).inPool);
    }

    void TestLanes()
    {
        Pools::State s = Ledger();
        std::uint32_t const a = AddAt(s, 20.f, 0.f);
        std::uint32_t const b = AddAt(s, 20.f, 11.f);       // edge 3 yd from a lane 8 wide along +x: touched
        std::uint32_t const c = AddAt(s, 20.f, 13.f);       // edge 5 yd from it: not
        std::uint32_t const d = AddAt(s, -20.f, 0.f);       // behind the origin
        (void)c;
        Vec3 const o{ 0.f, 0.f, kZ };
        std::vector<std::uint32_t> crossed = Pools::Crossed(s, o, 0.f, 60.f, 8.f, Ms(0));
        CHECK((crossed == std::vector<std::uint32_t>{ a, b }));
        CHECK((Pools::Crossed(s, o, Geo::kPi, 60.f, 8.f, Ms(0)) == std::vector<std::uint32_t>{ d }));
        CHECK(Pools::Crossed(s, o, 0.f, 13.f, 8.f, Ms(0)) == std::vector<std::uint32_t>{ a });   // past a's edge
        CHECK(Pools::Crossed(s, o, 0.f, 11.f, 8.f, Ms(0)).empty());                           // short of it
        CHECK(Pools::FumesStacks(s, crossed) == 2);
        Pools::Spoil(s, b, 1, Ms(0));
        CHECK(Pools::FumesStacks(s, crossed) == 1 + 3);

        Pools::Deck const deck = HakkarDeck();
        // A clean deck: the lanes boil nothing, cross at 30 degrees or more, and their aims stand clean on the deck.
        Pools::State w = Ledger();
        for (Vec3 const& p : { Vec3{ kHakkar.x + 15.f, kHakkar.y, kZ }, Vec3{ kHakkar.x - 15.f, kHakkar.y + 15.f, kZ },
            Vec3{ kHakkar.x, kHakkar.y - 20.f, kZ } })
            AddAt(w, p.x, p.y);
        std::vector<Pools::LaneAim> lanes = Pools::AimLanes(w, deck, kHakkar, Pools::LaneAimRule(), Ms(0));
        CHECK(lanes.size() == 2);
        for (Pools::LaneAim const& l : lanes)
        {
            CHECK(l.stacks == 0 && l.pools.empty());
            CHECK(l.aimClean && Pools::OnDeck(deck, l.aim.x, l.aim.y));
            CHECK(Pools::PoolAt(w, l.aim.x, l.aim.y, kZ, Ms(0)) == nullptr);
        }
        float const sep = std::fabs(Geo::WrapPi(lanes[0].bearing - lanes[1].bearing));
        CHECK(sep >= Geo::DegToRad(30.f) - 1e-3f && sep <= Geo::kPi - Geo::DegToRad(30.f) + 1e-3f);
        // Avoid points: a lane never runs through the raid when it can help it.
        Pools::LaneAimRule avoid;
        for (int i = 0; i < 72; i += 2)
        {
            float const ang = Geo::DegToRad(5.f * static_cast<float>(i));
            avoid.Avoid({ kHakkar.x + std::cos(ang) * 10.f, kHakkar.y + std::sin(ang) * 10.f, kZ });
        }
        lanes = Pools::AimLanes(w, deck, kHakkar, avoid, Ms(0));
        CHECK(lanes.size() == 2);
        std::printf("  lanes through a ring of 36 at 10 yd: %u and %u in the lanes\n", lanes[0].allies,
            lanes[1].allies);

        // A covered deck (pools on a 14 yd grid, every fourth black): boil mode; the budget and keepGood hold; the
        // lanes take black pools when they pay.
        Pools::State full = Ledger();
        int k = 0;
        for (float x = -11824.f; x < -11750.f; x += 14.f)
            for (float y = -1694.f; y < -1610.f; y += 14.f)
            {
                if (!Pools::OnDeck(deck, x, y))
                    continue;
                std::uint32_t const id = AddAt(full, x, y);
                if (k++ % 4 == 0)
                    Pools::Spoil(full, id, 1, Ms(0));
            }
        float const clean = Pools::CleanShare(full, deck);
        Pools::LaneAimRule boil;
        boil.MaxStacks(12).KeepGood(3);
        lanes = Pools::AimLanes(full, deck, kHakkar, boil, Ms(0));
        std::uint32_t stacks = 0;
        std::set<std::uint32_t> boiled;
        std::size_t blackBoiled = 0;
        for (Pools::LaneAim const& l : lanes)
        {
            stacks += l.stacks;
            for (std::uint32_t id : l.pools)
            {
                CHECK(boiled.insert(id).second);        // a pool is counted by one lane only
                if (!Pools::Good(*Pools::Find(full, id)))
                    ++blackBoiled;
            }
        }
        std::printf("  boil: %zu pools on %.0f%% clean floor; %zu lanes boil %zu pools (%zu black) for %u stacks, "
            "%.0f + %.0f sq yd back\n", full.pools.size(), clean * 100.f, lanes.size(), boiled.size(), blackBoiled,
            stacks, lanes.size() > 0 ? lanes[0].reclaimedSqYd : 0.f, lanes.size() > 1 ? lanes[1].reclaimedSqYd : 0.f);
        CHECK(clean < boil.boilBelowClean);
        CHECK(lanes.size() == 2);
        CHECK(stacks <= boil.maxStacks);
        CHECK(!boiled.empty());
        CHECK(Pools::GoodCount(full, Ms(0)) - (boiled.size() - blackBoiled) >= boil.keepGood);
        // A budget below what any two lanes cost still aims them, each at the cheapest bearing there is.
        std::uint32_t cheapest = 1000;
        for (int deg = 0; deg < 360; deg += 5)
            cheapest = std::min(cheapest, Pools::FumesStacks(full, Pools::Crossed(full, kHakkar,
                Geo::WrapPi(Geo::DegToRad(static_cast<float>(deg))), 60.f, 8.f, Ms(0))));
        lanes = Pools::AimLanes(full, deck, kHakkar, Pools::LaneAimRule().MaxStacks(0), Ms(0));
        CHECK(lanes.size() == 2);
        std::printf("  a 60 yd lane from him crosses at least %u stack(s) of pools there; budget 0: %u + %u\n",
            cheapest, lanes[0].stacks, lanes.size() > 1 ? lanes[1].stacks : 0u);
        CHECK(!lanes.empty() && lanes[0].stacks == cheapest);
        // Reclaimed: two overlapping pools give back their union once.
        Pools::State two = Ledger();
        std::uint32_t const t0 = AddAt(two, 0.f, 0.f);
        std::uint32_t const t1 = AddAt(two, 8.f, 0.f);
        float const both = Pools::Reclaimed(two, Pools::Deck(), { t0, t1 });
        float const one = Pools::Reclaimed(two, Pools::Deck(), { t0 });
        CHECK(both > one && both < 2.f * PoolArea(8.f));
        CHECK(one < PoolArea(8.f) * 0.8f);      // a third of t0 stays under t1
    }

    // The Soak at raid size on Hakkar's deck [navmesh estimate]: the raid spread round him (tanks on him, melee within
    // 5 yd, the rest 15-30 yd out on the deck), the Sons' pools at the ledger's kill spots wave after wave; the
    // assignment; each player's walk to its pool's edge plus 1.5 yd in at 7 yd/s against the 8 s window.
    void TestSoakModel()
    {
        Pools::Deck const deck = HakkarDeck();
        for (std::size_t raid : { std::size_t(20), std::size_t(40) })
            for (std::size_t sons : { std::size_t(2), std::size_t(3) })
            {
                Pools::State s = Ledger();
                Pools::KillSpotRule rule;
                rule.Count(sons).Avoid(kStairEast).Avoid(kStairWest);
                Rng rng(raid * 10 + sons);
                float worst = 0.f;
                float worstP95 = 0.f;
                std::size_t worstLoad = 0;
                for (int wave = 1; wave <= 10; ++wave)
                {
                    for (Pools::KillSpot const& k : Pools::KillSpots(s, deck, kHakkar, rule, Ms(0)))
                        AddAt(s, k.at.x, k.at.y);
                    std::vector<Pools::Seen> v;
                    for (std::size_t i = 0; i < raid; ++i)
                    {
                        float x = 0.f, y = 0.f;
                        for (int tries = 0; tries < 200; ++tries)
                        {
                            float const r = i < 2 ? rng.Range(0.f, 3.f) : (i < raid / 4 ? rng.Range(2.f, 5.f)
                                : rng.Range(15.f, 30.f));
                            float const ang = rng.Range(0.f, Geo::kTwoPi);
                            x = kHakkar.x + std::cos(ang) * r;
                            y = kHakkar.y + std::sin(ang) * r;
                            if (Pools::OnDeck(deck, x, y))
                                break;
                        }
                        v.push_back(P(i + 1, x, y));
                    }
                    s.assigned.clear();
                    Pools::Assign(s, v, kHakkar, true, Ms(0));
                    CHECK(s.assigned.size() == raid);
                    std::vector<float> secs;
                    std::map<std::uint32_t, std::size_t> load;
                    for (Pools::Seen const& p : v)
                    {
                        Pools::Pool const* pool = Pools::Find(s, Pools::AssignedTo(s, p.guid));
                        float const walk = std::max(0.f, Geo::Dist2d(p.x, p.y, pool->x, pool->y) - pool->radius
                            + Pools::kCapacityInsetYd);
                        secs.push_back(walk / 7.f);
                        ++load[pool->id];
                    }
                    std::sort(secs.begin(), secs.end());
                    worst = std::max(worst, secs.back());
                    worstP95 = std::max(worstP95, secs[secs.size() * 95 / 100]);
                    for (auto const& [id, n] : load)
                        worstLoad = std::max(worstLoad, n);
                }
                std::printf("  soak model, %zu players, %zu Sons a wave, waves 1-10: walk to the pool p95 %.1f s, max "
                    "%.1f s (window 8 s); the fullest pool holds %zu; %zu pools, %.0f%% of the deck clean at the "
                    "end\n", raid, sons, worstP95, worst, worstLoad, s.pools.size(),
                    Pools::CleanShare(s, deck) * 100.f);
                CHECK(worst < 7.f);         // in before the window closes, with a second to spare
            }
    }

    void TestDescribe()
    {
        Pools::State s = Ledger();
        AddAt(s, 0.f, 0.f);
        Pools::AddDrink(s, Ms(60000), Pools::DrinkSpec());
        std::string const d = Pools::Describe(s, Ms(53000));
        CHECK(d.find("1 poisoned") != std::string::npos && d.find("phase soak") != std::string::npos);
    }
}

int main()
{
    TestPools();
    TestDrinks();
    TestAssign();
    TestJudge();
    TestPlan();
    TestDeck();
    TestKillSpots();
    TestKillSpotsSame();
    TestLanes();
    TestSoakModel();
    TestDescribe();
    return Report("zg_bmz3_test");
}
