// Standalone tests for the Razorfen Kraul BM-R1 additions (core plan .agents/plans/razorfen-kraul-build/, HANDOFF
// §3.11; FACTS-FRAMEWORK F38, F46, F47, F52):
// - F38, src/MechanicPass.h and src/MechanicDescriptor.h: PassEntry::RankByStacks (Ramtusk's heroic banner to the
//   fewest Marks): the stack key after Prefer and before the FarFrom score, in both picks, and the sticky pick;
//   unset, the ranking is as before;
// - F46, F47, src/MechanicAssign.h: the Soak's health key (Ordering::mostHealthBandPct; Agathelos's Gore: the most
//   health, heroic the fewest stacks then the most health): HealthKey's bands and SoakClaimers' order; unset, the
//   claim order is as before;
// - F52, src/MechanicQuiet.h: the strict HoldStill's rules (StrictHoldSpec, StopPets, StrictActed, CastIsNoise,
//   InWindow, NotePetHeld) and a plain Quiet unchanged (no pet stop);
// - F-1b (R-1-A M1), src/MechanicDescriptor.h: IgnoreEntry::KicksOk (Jargba's Stolen Bodies: DPS leave the body alone
//   but kick its Borrowed Mending): Desc::IsIgnored's forKicks question skips the entry, every other read keeps it; an
//   Attacks hold still keeps the kicks off.
// Build: tests/run.sh (alias razorfen_kraul).

#include "check.h"
#include "MechanicAssign.h"
#include "MechanicDescriptor.h"
#include "MechanicPass.h"
#include "MechanicQuiet.h"
#include "MechanicTargetRules.h"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using namespace BossMechanics;
using Geo::Vec3;
using Ms = std::chrono::milliseconds;

namespace
{
    constexpr std::uint32_t kMark = 9001;   // a stand-in aura id (no live spell needed: pure rules)

    Pass::Candidate Cand(Desc::Key guid, Vec3 pos, std::uint32_t stacks, bool preferred = false)
    {
        Pass::Candidate c;
        c.guid = guid;
        c.pos = pos;
        c.holderYd = 10.f;
        c.stacks = stacks;
        c.preferred = preferred;
        return c;
    }

    // ---- F38: the Pass rank by stacks ------------------------------------------------------------------------------

    void TestPassStackKey()
    {
        PassEntry off = PassEntry::MovingAura(1, 30.f);
        CHECK(off.rankAura == 0 && off.rankFewest);
        CHECK(Pass::StackKey(off, 0) == 0 && Pass::StackKey(off, 7) == 0);      // unset: everyone ties
        PassEntry fewest = PassEntry::MovingAura(1, 30.f).RankByStacks(kMark);
        CHECK(fewest.rankAura == kMark && fewest.rankFewest);
        CHECK(Pass::StackKey(fewest, 0) == 0 && Pass::StackKey(fewest, 3) == 3);
        PassEntry most = PassEntry::MovingAura(1, 30.f).RankByStacks(kMark, false);
        CHECK(!most.rankFewest && Pass::StackKey(most, 3) == -3);
        CHECK(Pass::StackKey(most, 5) < Pass::StackKey(most, 3));
    }

    void TestPassRankThrow()
    {
        // The boss at the origin (FarFrom 0): a catcher farther from it scores higher. Stacks beat the score.
        std::vector<Vec3> const boss = { { 0.f, 0.f, 0.f } };
        std::vector<Pass::Candidate> const c = {
            Cand(1, { 30.f, 0.f, 0.f }, 3),     // farthest, 3 Marks
            Cand(2, { 10.f, 0.f, 0.f }, 1),     // nearest, 1 Mark
            Cand(3, { 20.f, 0.f, 0.f }, 1),     // middle, 1 Mark
            Cand(4, { 25.f, 0.f, 0.f }, 2) };
        PassEntry const plain = PassEntry::MovingAura(1, 30.f).FarFrom(0);
        std::vector<Pass::Ranked> const before = Pass::RankThrow(plain, c, {}, boss);
        CHECK(before.size() == 4 && before[0].guid == 1 && before[1].guid == 4 && before[2].guid == 3
            && before[3].guid == 2);        // unset: by the score only, as before
        PassEntry const fewest = PassEntry::MovingAura(1, 30.f).FarFrom(0).RankByStacks(kMark);
        std::vector<Pass::Ranked> const r = Pass::RankThrow(fewest, c, {}, boss);
        CHECK(r.size() == 4 && r[0].guid == 3 && r[1].guid == 2 && r[2].guid == 4 && r[3].guid == 1);
        PassEntry const most = PassEntry::MovingAura(1, 30.f).FarFrom(0).RankByStacks(kMark, false);
        std::vector<Pass::Ranked> const m = Pass::RankThrow(most, c, {}, boss);
        CHECK(m.size() == 4 && m[0].guid == 1 && m[1].guid == 4 && m[2].guid == 3 && m[3].guid == 2);
        // Prefer still ranks first: a preferred catcher with 5 Marks beats every unpreferred one.
        std::vector<Pass::Candidate> pc = c;
        pc.push_back(Cand(5, { 5.f, 0.f, 0.f }, 5, true));
        std::vector<Pass::Ranked> const p = Pass::RankThrow(fewest, pc, {}, boss);
        CHECK(p.size() == 5 && p[0].guid == 5 && p[1].guid == 3);
        // Equal stacks and score: the lower guid.
        std::vector<Pass::Candidate> const tie = { Cand(9, { 10.f, 0.f, 0.f }, 2), Cand(7, { 0.f, 10.f, 0.f }, 2) };
        std::vector<Pass::Ranked> const t = Pass::RankThrow(fewest, tie, {}, boss);
        CHECK(t.size() == 2 && t[0].guid == 7);
    }

    void TestPassRankReadyAndStick()
    {
        std::vector<Vec3> const boss = { { 0.f, 0.f, 0.f } };
        PassEntry const fewest = PassEntry::MovingAura(1, 30.f).FarFrom(0).RankByStacks(kMark);
        // The ready ranking reads the same key: out of range costs score, never the stack tier.
        std::vector<Pass::Candidate> c = { Cand(1, { 20.f, 0.f, 0.f }, 2), Cand(2, { 12.f, 0.f, 0.f }, 0) };
        c[1].holderYd = 40.f;   // 14 yd past range - slack: a large score cost, still first by stacks
        std::vector<Pass::Ranked> const ready = Pass::RankReady(fewest, c, {}, boss);
        CHECK(ready.size() == 2 && ready[0].guid == 2);
        // Sticky: a held catcher with more Marks gives way at once, even within kStickYd of the score.
        std::vector<Pass::Ranked> const r = { { 2, false, 20.f, 1 }, { 1, false, 22.f, 2 } };
        CHECK(Pass::Pick(r, 1) == 2);
        // The same Marks: the held one keeps its place within kStickYd (as before).
        std::vector<Pass::Ranked> const same = { { 2, false, 24.f, 1 }, { 1, false, 22.f, 1 } };
        CHECK(Pass::Pick(same, 1) == 1);
        CHECK(Pass::Pick(same, 0) == 2);
        // ...and not past it.
        std::vector<Pass::Ranked> const far = { { 2, false, 30.f, 1 }, { 1, false, 22.f, 1 } };
        CHECK(Pass::Pick(far, 1) == 2);
        // Unset (stackKey 0 everywhere): the BRS sticky rule exactly.
        std::vector<Pass::Ranked> const plain = { { 1, false, 30.f }, { 2, false, 27.f }, { 3, false, 20.f } };
        CHECK(Pass::Pick(plain, 2) == 2 && Pass::Pick(plain, 3) == 1);
        // ThrowTarget: the ready catcher is thrown to unless a valid catcher has fewer Marks.
        std::vector<Pass::Ranked> const valid = { { 3, false, 10.f, 0 }, { 2, false, 25.f, 1 } };
        CHECK(Pass::ThrowTarget(valid, { 2 }) == 3);
        std::vector<Pass::Ranked> const validSame = { { 3, false, 26.f, 1 }, { 2, false, 25.f, 1 } };
        CHECK(Pass::ThrowTarget(validSame, { 2 }) == 2);
        // PickReady fills its places in stack order.
        std::vector<Pass::Ranked> const three = { { 4, false, 5.f, 0 }, { 5, false, 30.f, 1 }, { 6, false, 40.f, 2 } };
        std::vector<Desc::Key> const picks = Pass::PickReady(three, {}, 2);
        CHECK(picks.size() == 2 && picks[0] == 4 && picks[1] == 5);
    }

    // ---- F46, F47: the Soak's health key ----------------------------------------------------------------------------

    Assign::Claimant Bot(std::uint64_t guid, float health, std::int64_t eta, std::uint32_t stacks = 0)
    {
        Assign::Claimant c;
        c.guid = guid;
        c.bot = true;
        c.healthPct = health;
        c.etaMs = eta;
        c.stacks = stacks;
        return c;
    }

    void TestHealthKey()
    {
        Assign::SoakRule off;
        CHECK(Assign::HealthKey(off, 10.f) == 0 && Assign::HealthKey(off, 100.f) == 0);
        Assign::SoakRule band;
        band.mostHealthBandPct = 10;
        CHECK(Assign::HealthKey(band, 95.f) == Assign::HealthKey(band, 99.f));      // one band: the eta decides
        CHECK(Assign::HealthKey(band, 100.f) < Assign::HealthKey(band, 99.f));
        CHECK(Assign::HealthKey(band, 50.f) < Assign::HealthKey(band, 49.f));
        CHECK(Assign::HealthKey(band, 150.f) == Assign::HealthKey(band, 100.f));    // clamped
        CHECK(Assign::HealthKey(band, -5.f) == 0 && Assign::HealthKey(band, 0.f) == 0);
        CHECK(Assign::HealthKey(band, std::numeric_limits<float>::quiet_NaN()) == 0);
        Assign::SoakRule one;
        one.mostHealthBandPct = 1;
        CHECK(Assign::HealthKey(one, 99.5f) == -99 && Assign::HealthKey(one, 98.f) == -98);
    }

    void TestSoakHealthOrder()
    {
        // Normal Gore (F46): one body, the most health first; the eta only within a band.
        std::vector<Assign::Claimant> const group = { Bot(1, 60.f, 1000), Bot(2, 100.f, 3000), Bot(3, 85.f, 500) };
        Assign::SoakRule rule;
        rule.count = 1;
        rule.deadlineMs = 10000;
        std::vector<std::uint64_t> const before = Assign::SoakClaimers(group, rule);
        CHECK(before.size() == 1 && before[0] == 3);     // unset: the nearest, as before
        rule.mostHealthBandPct = 10;
        std::vector<std::uint64_t> const most = Assign::SoakClaimers(group, rule);
        CHECK(most.size() == 1 && most[0] == 2);
        rule.count = 3;
        std::vector<std::uint64_t> const all = Assign::SoakClaimers(group, rule);
        CHECK(all.size() == 3 && all[0] == 2 && all[1] == 3 && all[2] == 1);
        // Within a band the eta decides (96% nearer beats 99%).
        rule.count = 1;
        std::vector<Assign::Claimant> const close = { Bot(4, 99.f, 2000), Bot(5, 96.f, 800) };
        std::vector<std::uint64_t> const c = Assign::SoakClaimers(close, rule);
        CHECK(c.size() == 1 && c[0] == 5);
        // A bot that cannot make it is not picked over one that can (step 3 before step 4).
        std::vector<Assign::Claimant> const late = { Bot(6, 100.f, 20000), Bot(7, 40.f, 1000) };
        std::vector<std::uint64_t> const l = Assign::SoakClaimers(late, rule);
        CHECK(l.size() == 1 && l[0] == 7);

        // Heroic Gore (F47): the fewest stacks first, then the most health, then the eta.
        std::vector<Assign::Claimant> const heroic = { Bot(1, 100.f, 500, 2), Bot(2, 55.f, 500, 1),
            Bot(3, 90.f, 900, 1), Bot(4, 30.f, 100, 0) };
        Assign::SoakRule h;
        h.count = 4;
        h.ordered = true;
        h.ascending = true;
        h.deadlineMs = 10000;
        h.mostHealthBandPct = 10;
        std::vector<std::uint64_t> const hr = Assign::SoakClaimers(heroic, h);
        CHECK(hr.size() == 4 && hr[0] == 4 && hr[1] == 3 && hr[2] == 2 && hr[3] == 1);
        h.mostHealthBandPct = 0;    // unset: stacks then eta, as before
        std::vector<std::uint64_t> const hb = Assign::SoakClaimers(heroic, h);
        CHECK(hb.size() == 4 && hb[0] == 4 && hb[1] == 2 && hb[2] == 3 && hb[3] == 1);

        // Inside now (step 1, humans too): the most health among those inside.
        Assign::Claimant in1 = Bot(10, 40.f, 0);
        in1.insideNow = true;
        in1.bot = false;
        Assign::Claimant in2 = Bot(11, 90.f, 0);
        in2.insideNow = true;
        rule.mostHealthBandPct = 10;
        std::vector<std::uint64_t> const inside = Assign::SoakClaimers({ in1, in2, Bot(12, 100.f, 100) }, rule);
        CHECK(inside.size() == 1 && inside[0] == 11);
        // A sticky claim stays over a healthier newcomer (step 2 before step 3).
        Assign::Claimant held = Bot(20, 50.f, 1500);
        held.claimedSince = 1;
        std::vector<std::uint64_t> const sticky = Assign::SoakClaimers({ held, Bot(21, 100.f, 200) }, rule);
        CHECK(sticky.size() == 1 && sticky[0] == 20);
        // The role tiers still come first (F7 roleLast: the tank last, whatever its health).
        Assign::Claimant tank = Bot(30, 100.f, 100);
        tank.last = true;
        std::vector<std::uint64_t> const tiers = Assign::SoakClaimers({ tank, Bot(31, 20.f, 900) }, rule);
        CHECK(tiers.size() == 1 && tiers[0] == 31);
    }

    // ---- F52: the strict HoldStill ----------------------------------------------------------------------------------

    Quiet::Window Win(Ms from, Ms to, Quiet::Spec spec)
    {
        Quiet::Window w;
        w.mechanicId = 1;
        w.from = from;
        w.to = to;
        w.spec = spec;
        return w;
    }

    Quiet::Action Act(Quiet::ActionKind kind, Ms busy = Ms(0))
    {
        Quiet::Action a;
        a.kind = kind;
        a.busy = busy;
        return a;
    }

    void TestStrictSpec()
    {
        Quiet::Spec const s = Quiet::StrictHoldSpec();
        CHECK(s.noAttack && !s.allowMove && s.stopPets);
        Quiet::Spec const plain;
        CHECK(!plain.noAttack && !plain.allowMove && !plain.stopPets);      // a Quiet never stops pets by default

        Ms const margin(250);
        std::vector<Quiet::Window> const w = { Win(Ms(10000), Ms(12000), s) };
        using K = Quiet::ActionKind;
        using V = Quiet::Verdict;
        // Inside the window: every cast (instants too), attack and stock move refused; the brain's own allowed.
        CHECK(Quiet::Judge(w, Ms(11000), margin, Act(K::Cast)) == V::BlockCast);
        CHECK(Quiet::Judge(w, Ms(11000), margin, Act(K::Item)) == V::BlockCast);
        CHECK(Quiet::Judge(w, Ms(11000), margin, Act(K::Attack)) == V::BlockAttack);
        CHECK(Quiet::Judge(w, Ms(11000), margin, Act(K::Move)) == V::BlockMove);
        CHECK(Quiet::Judge(w, Ms(11000), margin, Act(K::Ours)) == V::Allow);
        // The margin on both sides.
        CHECK(Quiet::Judge(w, Ms(9800), margin, Act(K::Attack)) == V::BlockAttack);
        CHECK(Quiet::Judge(w, Ms(12200), margin, Act(K::Cast)) == V::BlockCast);
        CHECK(Quiet::Judge(w, Ms(12300), margin, Act(K::Cast)) == V::Allow);
        // Before it: an instant goes, a cast that would run into it does not.
        CHECK(Quiet::Judge(w, Ms(8000), margin, Act(K::Cast)) == V::Allow);
        CHECK(Quiet::Judge(w, Ms(8000), margin, Act(K::Cast, Ms(2500))) == V::BlockCast);
        CHECK(Quiet::Judge(w, Ms(8000), margin, Act(K::Attack)) == V::Allow);
        // Cast break, swing and pet stop while open.
        CHECK(Quiet::BreakCast(w, Ms(11000), Ms(500), margin));
        CHECK(Quiet::StopSwing(w, Ms(11000), margin) && Quiet::StopPets(w, Ms(11000), margin));
        CHECK(!Quiet::StopPets(w, Ms(9000), margin) && !Quiet::StopPets(w, Ms(12300), margin));
        // A plain Quiet NoAttack window (the Gaze) stops the swing but never the pets (ZG unchanged).
        Quiet::Spec gaze;
        gaze.noAttack = true;
        gaze.allowMove = true;
        std::vector<Quiet::Window> const g = { Win(Ms(10000), Ms(12000), gaze) };
        CHECK(Quiet::StopSwing(g, Ms(11000), margin) && !Quiet::StopPets(g, Ms(11000), margin));
        CHECK(!Quiet::StopPets({}, Ms(11000), margin));
    }

    void TestStrictJudge()
    {
        CHECK(!Quiet::StrictActed(false, false, false));
        CHECK(Quiet::StrictActed(true, false, false));
        CHECK(Quiet::StrictActed(false, true, false));      // a swing counts (a plain Quiet needs NoAttack for it)
        CHECK(Quiet::StrictActed(false, false, true));      // the pet attacking or casting counts
        // The plain Quiet's verdict is unchanged: a swing counts only with NoAttack.
        Quiet::Spec plain;
        CHECK(!Quiet::Acted(plain, false, true) && Quiet::Acted(plain, true, false));
        // The spell hook: only a chosen cast by a player or a unit it controls; not triggered, not a totem.
        CHECK(Quiet::CastIsNoise(false, false, true));
        CHECK(!Quiet::CastIsNoise(true, false, true));
        CHECK(!Quiet::CastIsNoise(false, true, true));
        CHECK(!Quiet::CastIsNoise(false, false, false));    // a creature of the encounter
        // The window, inclusive at both ends, no margin.
        CHECK(Quiet::InWindow(Ms(1000), Ms(3000), Ms(1000)) && Quiet::InWindow(Ms(1000), Ms(3000), Ms(3000)));
        CHECK(!Quiet::InWindow(Ms(1000), Ms(3000), Ms(999)) && !Quiet::InWindow(Ms(1000), Ms(3000), Ms(3001)));
    }

    void TestPetHolds()
    {
        std::vector<Quiet::PetHold> held;
        CHECK(Quiet::NotePetHeld(held, 77, 2));     // REACT_AGGRESSIVE before the window
        CHECK(!Quiet::NotePetHeld(held, 77, 0));    // re-held each tick: the passive state it set is not recorded
        CHECK(held.size() == 1 && held[0].react == 2);
        CHECK(Quiet::NotePetHeld(held, 78, 1));
        CHECK(held.size() == 2 && held[1].guid == 78 && held[1].react == 1);
        Quiet::BotState st;
        CHECK(st.heldPets.empty() && st.petsStopped == 0);
    }
}

namespace
{
    // ---- F-1b: IgnoreEntry::KicksOk ------------------------------------------------------------------------------

    constexpr std::uint32_t kBody = 301882;     // the Stolen Body's entry (the rule is pure: any entry works)

    Desc::UnitFacts BodyFacts(Desc::Key guid, std::uint32_t entry = kBody)
    {
        Desc::UnitFacts u;
        u.guid = guid;
        u.entry = entry;
        u.alive = true;
        return u;
    }

    Desc::BotFacts BotOf(bool tank, bool healer)
    {
        Desc::BotFacts b;
        b.tank = tank;
        b.mainTank = tank;
        b.healer = healer;
        return b;
    }

    void TestIgnoreKicksOk()
    {
        Desc::Context const ctx;
        Desc::UnitFacts const body = BodyFacts(5);
        Desc::BotFacts const dps = BotOf(false, false);
        Desc::BotFacts const tank = BotOf(true, false);
        Desc::BotFacts const healer = BotOf(false, true);

        // Unset: as before, the kick pass reads the entry like every other pass (the Jargba stall R-1-A found).
        Descriptor plain;
        plain.ignores.push_back(IgnoreEntry(kBody).For(Who::Dps));
        CHECK(!plain.ignores.front().kicksOk);
        CHECK(Desc::IsIgnored(plain, body, ctx, &dps) && Desc::IsIgnored(plain, body, ctx, &dps, true));

        // KicksOk: the DPS still ignore the body for targets, AoE counts and damage; the kick pass does not.
        Descriptor kicks;
        kicks.ignores.push_back(IgnoreEntry(kBody).For(Who::Dps).KicksOk());
        CHECK(kicks.ignores.front().kicksOk && kicks.ignores.front().who == Who::Dps);
        CHECK(Desc::IsIgnored(kicks, body, ctx, &dps));
        CHECK(!Desc::IsIgnored(kicks, body, ctx, &dps, true));
        // The tank and the healer never ignored it, either way.
        CHECK(!Desc::IsIgnored(kicks, body, ctx, &tank) && !Desc::IsIgnored(kicks, body, ctx, &tank, true));
        CHECK(!Desc::IsIgnored(kicks, body, ctx, &healer, true));
        // Another entry is not touched.
        CHECK(!Desc::IsIgnored(kicks, BodyFacts(6, 4428), ctx, &dps));
        // The target pick keeps the body out for a DPS bot (PickTarget reads the plain question).
        CHECK(TargetRules::MayBeIgnored(kicks, body.guid, kBody));

        // A second, plain entry on the same unit still holds the kicks off (any entry that is not KicksOk counts).
        Descriptor both = kicks;
        both.ignores.push_back(IgnoreEntry(kBody).For(Who::Dps));
        CHECK(Desc::IsIgnored(both, body, ctx, &dps, true));

        // An Attacks hold on the unit is a full ignore: still no kick (WP-DS), KicksOk or not.
        Descriptor held = kicks;
        held.holds.push_back(HoldEntry::Attacks(kBody, 0));
        CHECK(Desc::IsIgnored(held, body, ctx, &dps, true) && Desc::IsIgnored(held, body, ctx, &tank, true));

        // The condition still gates it: not holding, not ignored either way.
        Descriptor never;
        never.ignores.push_back(IgnoreEntry(kBody, Condition::Not(Condition::Always())).For(Who::Dps).KicksOk());
        CHECK(!Desc::IsIgnored(never, body, ctx, &dps) && !Desc::IsIgnored(never, body, ctx, &dps, true));
    }
}

int main()
{
    TestPassStackKey();
    TestPassRankThrow();
    TestPassRankReadyAndStick();
    TestHealthKey();
    TestSoakHealthOrder();
    TestStrictSpec();
    TestStrictJudge();
    TestPetHolds();
    TestIgnoreKicksOk();
    return Report("razorfen_kraul_bmr1_test");
}
