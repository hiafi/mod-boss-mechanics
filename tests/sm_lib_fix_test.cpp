// Standalone tests for the Scarlet Monastery heroic Library fixes (scarlet-monastery-build STAGE-HEROIC-1 DIAG, BM
// fixes 3, 4 and 5):
// - fix 3: the walk into sight of an unseen focus pick while held (src/MechanicTargetRules.h SightWalkFor,
//   SightRouteWanted, Focus::seen; the brain's SightGoal / StepSightRoute in tests/brain_model.h);
// - fix 4: a claimed kick whose cast keeps running gives the claim back (src/MechanicKickRules.h CheckKick);
// - fix 5: a real kick keeps for a listed cast due before it is back, cover or not (src/MechanicKickRules.h
//   ListedDue).
// Each part also shows that a fight without the situation behaves as before.
// Build: tests/run.sh.

#include "check.h"
#include "brain_model.h"
#include "MechanicKickRules.h"
#include "MechanicTargetRules.h"
#include <algorithm>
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

    // ---- fix 3 -----------------------------------------------------------------------------------------------------

    void TestSightWalkFor()
    {
        using TargetRules::SightWalk;
        using TargetRules::SightWalkFor;
        // Idle and Watch: the focus action's own walk, as before.
        CHECK(SightWalkFor(false, false, false) == SightWalk::Raw);
        // Hold: the brain walks it.
        CHECK(SightWalkFor(false, true, false) == SightWalk::Brain);
        // Escape (or Watch with a deferred escape) and Freeze: no walk.
        CHECK(SightWalkFor(true, false, false) == SightWalk::None);
        CHECK(SightWalkFor(false, false, true) == SightWalk::None);
    }

    void TestSightRouteWanted()
    {
        using TargetRules::SightRouteWanted;
        std::int64_t const now = 50000;
        CHECK(SightRouteWanted(true, now - 100, now, false, false, false));
        CHECK(SightRouteWanted(true, now - TargetRules::kSightAskFreshMs, now, false, false, false));
        // Stale, never asked, or asked in the future.
        CHECK(!SightRouteWanted(true, now - TargetRules::kSightAskFreshMs - 1, now, false, false, false));
        CHECK(!SightRouteWanted(true, 0, now, false, false, false));
        CHECK(!SightRouteWanted(true, now + 1, now, false, false, false));
        // Not held; a task hold; a release; a move cost.
        CHECK(!SightRouteWanted(false, now - 100, now, false, false, false));
        CHECK(!SightRouteWanted(true, now - 100, now, true, false, false));
        CHECK(!SightRouteWanted(true, now - 100, now, false, true, false));
        CHECK(!SightRouteWanted(true, now - 100, now, false, false, true));
    }

    Desc::UnitFacts Facts(Desc::Key guid, std::uint32_t entry)
    {
        Desc::UnitFacts u;
        u.guid = guid;
        u.entry = entry;
        u.healthPct = 100.f;
        u.alive = true;
        return u;
    }

    std::vector<Desc::TargetCandidate> Candidates(std::vector<Desc::UnitFacts> const& facts)
    {
        std::vector<Desc::TargetCandidate> c;
        for (Desc::UnitFacts const& f : facts)
            c.push_back({ &f, Desc::HeldRank::None });
        return c;
    }

    // Focus::seen: the best pick in sight beside an unseen one; untouched otherwise.
    void TestFocusSeen()
    {
        constexpr Desc::Key kOwner = 1;
        constexpr std::uint32_t kBoss = 300913;
        constexpr std::uint32_t kBook = 300914;
        constexpr std::uint32_t kAdd = 300915;
        Descriptor d;
        d.targets.push_back(TargetEntry(kBook, 3));
        d.targets.push_back(TargetEntry(kAdd, 2));
        std::vector<Desc::UnitFacts> f{ Facts(kOwner, kBoss), Facts(10, kBook), Facts(20, kAdd) };
        std::vector<Desc::Key> hidden;
        auto sees = [&hidden](Desc::Key k) { return std::find(hidden.begin(), hidden.end(), k) == hidden.end(); };
        auto yd = [](Desc::Key) { return 10.f; };
        Desc::BotFacts dps;
        dps.melee = true;
        auto pick = [&]()
        {
            return TargetRules::DecideFocusInSight(d, Candidates(f), kOwner, dps, kOwner, {}, 3, sees, yd);
        };
        // All in sight: the book, no fallback (as before).
        TargetRules::Focus r = pick();
        CHECK(r.target == 10 && !r.unseen && r.seen == 0);
        // The book behind a table: still the focus, unseen; the add in sight is the fallback.
        hidden = { 10 };
        r = pick();
        CHECK(r.target == 10 && r.unseen && r.seen == 20);
        // No add: the boss in sight is the fallback.
        f[2].alive = false;
        r = pick();
        CHECK(r.target == 10 && r.unseen && r.seen == kOwner);
        // Nothing in sight: no fallback.
        hidden = { 10, kOwner };
        r = pick();
        CHECK(r.target == 10 && r.unseen && r.seen == 0);
    }

    Solver::Hazard Pool(std::uint32_t id, Shape const& shape, float x, float y)
    {
        Solver::Hazard h;
        h.id = id;
        h.shape = shape;
        h.poses = { Pose{ x, y, 0.f, 0.f } };
        h.marginYd = 0.75f;
        h.timing = Solver::MakeInterval(kNow - Ms(1000), kNow + Ms(60000));
        return h;
    }

    // A melee bot held at (-20, 0) (a long hold, as after an escape from a stomp ring), its book out of sight; the
    // sight point (0, 0) lies past a fire at (-10, 0) on the straight way. Live, the focus action's raw MoveTo was
    // stopped by the hold every time ("lock leak in hold: move"); the model's old build stands (sightRoute false).
    struct HeldScene
    {
        BrainModel::World w;
        Vec3 goal{ 0.f, 0.f, 0.f };
        bool taskHold = false;
        std::uint32_t hits = 0;

        explicit HeldScene(bool sightRoute, Vec3 sightPoint = { 0.f, 0.f, 0.f }, Vec3 fire = { -10.f, 0.f, 0.f })
            : goal(sightPoint)
        {
            w.cfg.sightRoute = sightRoute;
            BrainModel::Bot b;
            b.pos = { -20.f, 0.f, 0.f };
            b.mode = BrainModel::Mode::Hold;
            b.plan.target = b.pos;
            b.plan.path = { b.pos };
            b.plan.arriveAt = kNow;
            b.plan.holdUntil = kNow + Ms(60000);
            w.bots.push_back(b);
            w.isTank = [](std::size_t) { return false; };
            w.isHealer = [](std::size_t) { return false; };
            w.AddHazard(Pool(1, Shape::Circle(4.f), fire.x, fire.y));
            // The raw walk (Watch: the focus action's own MoveTo): straight at the sight point, the brain's Watch
            // judging it as stock motion.
            w.follow = [this](std::size_t i, Vec3& to)
            {
                if (std::hypot(w.bots[i].pos.x - goal.x, w.bots[i].pos.y - goal.y) <= 0.6f)
                    return false;
                to = goal;
                return true;
            };
            // The focus pick stays out of sight until the bot stands on the sight point.
            w.sightAsk = [this](std::size_t i, Vec3& to)
            {
                if (std::hypot(w.bots[i].pos.x - goal.x, w.bots[i].pos.y - goal.y) <= 0.6f)
                    return false;
                to = goal;
                return true;
            };
            w.kinds = [this](std::size_t, Solver::Input&, Ms now, std::vector<BrainModel::Task>& tasks)
            {
                if (taskHold)
                    tasks.push_back({ 7, now + Ms(5000), true });
            };
        }

        float Run(Ms length)
        {
            for (Ms now = kNow; now < kNow + length; now += w.cfg.step)
                w.Step(now);
            hits = static_cast<std::uint32_t>(w.bots[0].hitBy.size());
            return std::hypot(w.bots[0].pos.x - goal.x, w.bots[0].pos.y - goal.y);
        }
    };

    void TestBrainModelSight()
    {
        HeldScene on(true);
        float const onYd = on.Run(Ms(8000));
        HeldScene off(false);
        float const offYd = off.Run(Ms(8000));
        std::printf("brain model sight walk: %.1f yd from the sight point (%u sight routes, %u hits), old build %.1f "
            "yd (%u sight routes)\n", onYd, on.w.Total().sightRoutes, on.hits, offYd, off.w.Total().sightRoutes);
        CHECK(onYd <= 1.f && on.w.Total().sightRoutes >= 1 && on.hits == 0);
        CHECK(offYd > 19.f && off.w.Total().sightRoutes == 0);

        // Under a task hold: no walk, the asks are refused.
        HeldScene task(true);
        task.taskHold = true;
        float const taskYd = task.Run(Ms(4000));
        CHECK(taskYd > 19.f && task.w.Total().sightRoutes == 0 && task.w.Total().sightRoutesRefused > 0);

        // A sight point inside the fire: refused, the bot stays held (it attacks Focus::seen live).
        HeldScene unsafe(true, { -10.f, 1.f, 0.f });
        unsafe.Run(Ms(4000));
        CHECK(unsafe.w.Total().sightRoutes == 0 && unsafe.w.Total().sightRoutesRefused > 0);
        CHECK(std::hypot(unsafe.w.bots[0].pos.x + 20.f, unsafe.w.bots[0].pos.y) < 0.01f);

        // Not held (Watch) with a clean way in (the fire off the line): the raw walk, as before; the brain takes no
        // ask (no sight routes, none refused) and the walk is the old build's to the step.
        Vec3 const offLine{ -10.f, 12.f, 0.f };
        HeldScene watch(true, { 0.f, 0.f, 0.f }, offLine);
        watch.w.bots[0].mode = BrainModel::Mode::Watch;
        watch.w.bots[0].plan = Solver::Plan();
        HeldScene watchOld(false, { 0.f, 0.f, 0.f }, offLine);
        watchOld.w.bots[0].mode = BrainModel::Mode::Watch;
        watchOld.w.bots[0].plan = Solver::Plan();
        float const watchYd = watch.Run(Ms(8000));
        float const watchOldYd = watchOld.Run(Ms(8000));
        std::printf("brain model sight walk in Watch, clean way: %.2f yd, old build %.2f yd\n", watchYd, watchOldYd);
        CHECK(watch.w.Total().sightRoutes == 0 && watch.w.Total().sightRoutesRefused == 0);
        CHECK(std::fabs(watchYd - watchOldYd) < 1e-4f && watchYd <= 0.6f);
        CHECK(std::hypot(watch.w.bots[0].pos.x - watchOld.w.bots[0].pos.x,
            watch.w.bots[0].pos.y - watchOld.w.bots[0].pos.y) < 1e-4f);
        // Watch with the fire on the line: the brain stops the raw walk at the fire and holds (as before); held, the
        // ask now routes it round. Both reach the point; the new build without a hit.
        HeldScene watchFire(true);
        watchFire.w.bots[0].mode = BrainModel::Mode::Watch;
        watchFire.w.bots[0].plan = Solver::Plan();
        float const watchFireYd = watchFire.Run(Ms(8000));
        std::printf("brain model sight walk in Watch, fire on the line: %.2f yd (%u sight routes, %u hits)\n",
            watchFireYd, watchFire.w.Total().sightRoutes, watchFire.hits);
        CHECK(watchFireYd <= 1.f && watchFire.hits == 0);

        // No unseen pick at all: nothing asks, and the held bot behaves exactly as the old build.
        HeldScene quiet(true);
        quiet.w.sightAsk = nullptr;
        HeldScene quietOld(false);
        quietOld.w.sightAsk = nullptr;
        float const quietYd = quiet.Run(Ms(6000));
        float const quietOldYd = quietOld.Run(Ms(6000));
        CHECK(std::fabs(quietYd - quietOldYd) < 1e-4f && quiet.w.Total().sightRoutes == 0);
    }

    // ---- fix 4 -----------------------------------------------------------------------------------------------------

    void TestCheckKick()
    {
        using Kick::CheckKick;
        using Kick::KickCheck;
        Kick::PendingKick none;
        CHECK(CheckKick(none, true, kNow) == KickCheck::None);
        Desc::CastKey const key{ 900, 212611, kNow };
        Kick::PendingKick p{ key, Kick::KickSettleAt(kNow, 3.f, 0.f) };
        CHECK(p.settleAt == kNow + Kick::kKickSettle);
        // Stopped: the cast is gone, whenever it is seen.
        CHECK(CheckKick(p, false, kNow + Ms(100)) == KickCheck::Stopped);
        CHECK(CheckKick(p, false, kNow + Ms(5000)) == KickCheck::Stopped);
        // Still running before the kick settled: wait; after: release.
        CHECK(CheckKick(p, true, kNow + Ms(399)) == KickCheck::Wait);
        CHECK(CheckKick(p, true, kNow + Ms(400)) == KickCheck::Release);
        // A spell with a speed waits for its travel too (10 yd at 20 yd/s: 500 ms).
        CHECK(Kick::KickSettleAt(kNow, 10.f, 20.f) == kNow + Kick::kKickSettle + Ms(500));
    }

    // Troll Wars (F+21): Open the Index (priority 3, 3 s). Klethul (key 1) kicks at the start and claims it; the kick
    // is dodged. Silrynn (key 2, Skull Bash ready, in range) is the backup. Each 100 ms tick: a bot sees the cast as a
    // candidate unless another bot holds its claim (OrderInterrupts leaves claimed casts out).
    struct TrollWars
    {
        Desc::ClaimBook claims;
        Desc::CastKey key{ 900, 212611, kNow };
        Ms end = kNow + Ms(3000);
        std::vector<Kick::KickerFacts> kickers = { { 1, kNow, Ms(10000) }, { 2, kNow, Ms(16000) } };
        Kick::PendingKick pending;
        Desc::Key backupKickAt = 0;     // ms since the start, 0 = never
        bool interrupted = false;

        // `dodged`: Klethul's kick does not stop it; `release`: fix 4 on.
        void Run(bool dodged, bool release)
        {
            for (Ms now = kNow; now < end && !interrupted; now += Ms(100))
            {
                // Fix 4 on Klethul's side (his Refresh, before the plan).
                if (release && pending.key.caster)
                {
                    Kick::KickCheck const c = Kick::CheckKick(pending, true, now);
                    if (c == Kick::KickCheck::Release)
                    {
                        claims.Release(key, 1);
                        pending = Kick::PendingKick();
                    }
                }
                for (std::size_t self : { 0u, 1u })
                {
                    Desc::Key const holder = claims.Holder(key, now);
                    if (holder && holder != kickers[self].bot)
                        continue;   // claimed by the other: not a candidate
                    std::vector<Kick::CandidateFacts> c(1);
                    c[0].priority = 3;
                    c[0].start = key.start;
                    c[0].inRange = { true, true };
                    Kick::Assignment const a = Kick::Assign(c, kickers, self, {}, now, Ms(600));
                    if (!a.cast || !claims.Take(key, kickers[self].bot, end + Ms(1000), now))
                        continue;
                    kickers[self].readyAt = now + kickers[self].cooldown;
                    if (self == 0)
                    {
                        pending = { key, Kick::KickSettleAt(now, 3.f, 0.f) };
                        interrupted = !dodged;
                    }
                    else
                    {
                        backupKickAt = static_cast<Desc::Key>((now - kNow).count());
                        interrupted = true;
                    }
                    break;
                }
            }
        }
    };

    void TestKickRelease()
    {
        // The diag's case: dodged, released at +400 ms, Silrynn kicks it with 2.5 s left.
        TrollWars on;
        on.Run(true, true);
        std::printf("kick release: backup kick at +%llu ms, interrupted %d\n",
            static_cast<unsigned long long>(on.backupKickAt), on.interrupted ? 1 : 0);
        CHECK(on.interrupted && on.backupKickAt > 0 && on.backupKickAt <= 600);
        // The old build: the claim stands to the cast's end; nobody backs it up and the book opens on page 2.
        TrollWars off;
        off.Run(true, false);
        CHECK(!off.interrupted && off.backupKickAt == 0);
        // A kick that lands: the cast stops, the claim stays, nothing else changes (same with fix 4 off).
        TrollWars landed;
        landed.Run(false, true);
        TrollWars landedOld;
        landedOld.Run(false, false);
        CHECK(landed.interrupted && landed.backupKickAt == 0);
        CHECK(landedOld.interrupted && landedOld.backupKickAt == 0);
        CHECK(landed.claims.Holder(landed.key, kNow + Ms(500)) == 1);
        CHECK(Kick::CheckKick(landed.pending, false, kNow + Ms(500)) == Kick::KickCheck::Stopped);
        // A released cast that then completes counts as missed (no claim), as it was.
        CHECK(Kick::Missed(off.end, off.end, false, Ms(150)));
    }

    // ---- fix 5 -----------------------------------------------------------------------------------------------------

    void TestListedDue()
    {
        Ms const now = kNow;
        Ms const skullBash{ 16000 };
        // F+50: Open the Index (priority 3) due in 1 s; another kicker (Bromwuhdin's Silence) ready and in reach.
        std::vector<Desc::DueCast> due = { { 3, now + Ms(1000), 900 } };
        std::vector<Desc::CoverKick> others = { { 7, now } };
        std::vector<Desc::DueReach> reach = { { 900, { 7 } } };
        // Old rule (and still the stoppers' rule): covered, so the trash kick went.
        CHECK(!Desc::HoldKickCovered(0, now, skullBash, due, others, reach));
        CHECK(!Kick::ListedDue(false, now, skullBash, due, others, reach));
        // Fix 5: a real kick keeps for it.
        CHECK(Kick::ListedDue(true, now, skullBash, due, others, reach));
        Kick::TargetCast t;
        t.casting = true;
        t.listedDue = Kick::ListedDue(true, now, skullBash, due, others, reach);
        CHECK(Kick::JudgeStockKick(t, true) == Kick::StockVerdict::Hold);
        CHECK(Kick::Classify(t, false) == Kick::Outcome::Wasted);
        // A Rebuke (priority 1, a reward) due counts too (priority > 0).
        std::vector<Desc::DueCast> rebuke = { { 1, now + Ms(3000), 900 } };
        CHECK(Kick::ListedDue(true, now, skullBash, rebuke, others, reach));
        // An unclaimed listed cast in progress (due now) too.
        std::vector<Desc::DueCast> live = { { 3, now, 900 } };
        CHECK(Kick::ListedDue(true, now, skullBash, live, others, reach));

        // Unchanged: nothing due (a fight without a listed cadence, or before the first cast is noted).
        CHECK(!Kick::ListedDue(true, now, skullBash, {}, others, reach));
        t.listedDue = Kick::ListedDue(true, now, skullBash, {}, others, reach);
        CHECK(Kick::JudgeStockKick(t, true) == Kick::StockVerdict::Allow);
        CHECK(Kick::Classify(t, false) == Kick::Outcome::Unlisted);
        // Unchanged: the listed cast is due after the kick is back.
        std::vector<Desc::DueCast> later = { { 3, now + skullBash, 900 } };
        CHECK(!Kick::ListedDue(true, now, skullBash, later, others, reach));
        // Unchanged: with no cover at all the old rule held too.
        CHECK(Desc::HoldKickCovered(0, now, skullBash, due, {}, {}) == Kick::ListedDue(true, now, skullBash, due, {},
            {}));
        // Unchanged: a listed cast is `boss kick`'s (Listed), whatever is due.
        Kick::TargetCast listed;
        listed.casting = true;
        listed.listed = true;
        CHECK(Kick::JudgeStockKick(listed, true) == Kick::StockVerdict::Listed);
    }
}

int main()
{
    TestSightWalkFor();
    TestSightRouteWanted();
    TestFocusSeen();
    TestBrainModelSight();
    TestCheckKick();
    TestKickRelease();
    TestListedDue();
    return Report("sm_lib_fix_test");
}
