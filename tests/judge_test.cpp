// Standalone tests for src/MechanicJudge.h, the registry's judging rules (STAGE-M3-HANDOFF §3.3, decisions §7.7 and
// §7.8). Build: tests/run.sh.

#include "check.h"
#include "MechanicAssign.h"
#include "MechanicJudge.h"
#include "MechanicMath.h"
#include <vector>

using namespace BossMechanics;
using Judge::Ms;

namespace
{
    Kind const kAllKinds[] = { Kind::Zone, Kind::Frontal, Kind::Spread, Kind::RunOut, Kind::Stack, Kind::Soak,
        Kind::Bait, Kind::HoldStill, Kind::Spot };

    Judge::Candidate Player()
    {
        return {};
    }

    Judge::Candidate Pet()
    {
        Judge::Candidate c;
        c.player = false;
        return c;
    }

    // B9 / decision §7.8: Spread, RunOut and Bait circles hit players only; Zones and Frontals still hit pets.
    void TestPlayersOnly()
    {
        for (Kind k : { Kind::Spread, Kind::RunOut, Kind::Bait })
        {
            CHECK(Judge::PlayersOnly(k));
            CHECK(Judge::KeepResolveTarget(k, Player()));
            CHECK(!Judge::KeepResolveTarget(k, Pet()));
        }
        for (Kind k : { Kind::Zone, Kind::Frontal })
        {
            CHECK(!Judge::PlayersOnly(k));
            CHECK(Judge::KeepResolveTarget(k, Player()));
            CHECK(Judge::KeepResolveTarget(k, Pet()));
        }
    }

    // Stratholme SWEEP-2 D5: Eligibility::playersOnly makes any kind players only (a hunt's catch circle is a Zone);
    // without it a Zone still hits pets, as before.
    void TestEligibilityPlayersOnly()
    {
        for (Kind k : kAllKinds)
        {
            Judge::Candidate player = Player();
            player.playersOnly = true;
            Judge::Candidate pet = Pet();
            pet.playersOnly = true;
            CHECK(Judge::KeepResolveTarget(k, player) == Judge::KeepResolveTarget(k, Player()));
            CHECK(!Judge::KeepResolveTarget(k, pet));
        }
        CHECK(Judge::KeepResolveTarget(Kind::Zone, Pet()));
    }

    // T1 world bosses BM-W (§7 #10): Eligibility::excludeAuras. Kazzak's Brand skips Twisted Reflection, Mark of
    // Kazzak and Legion's Scar bearers (slice ids 215293, 215295, 215299): any one of them, at any stack count.
    void TestExcludedByAura()
    {
        std::vector<std::uint32_t> const brand = { 215293, 215295, 215299 };
        std::vector<std::uint32_t> asked;
        auto bearer = [&asked](std::vector<std::uint32_t> held)
        {
            return [&asked, held](std::uint32_t spell)
            {
                asked.push_back(spell);
                for (std::uint32_t h : held)
                    if (h == spell)
                        return true;
                return false;
            };
        };
        CHECK(!Judge::ExcludedByAura(brand, bearer({})));                 // nobody marked: eligible
        CHECK(!Judge::ExcludedByAura(brand, bearer({ 215297, 205009 })));  // the Brand itself or another aura: no
        CHECK(Judge::ExcludedByAura(brand, bearer({ 215293 })));            // Twisted Reflection
        CHECK(Judge::ExcludedByAura(brand, bearer({ 215295 })));            // Mark of Kazzak
        CHECK(Judge::ExcludedByAura(brand, bearer({ 215299 })));            // Legion's Scar
        CHECK(Judge::ExcludedByAura(brand, bearer({ 215295, 215299 })));
        // An empty list excludes nobody and reads no aura; a 0 in the list is skipped.
        asked.clear();
        CHECK(!Judge::ExcludedByAura({}, bearer({ 215293 })));
        CHECK(asked.empty());
        CHECK(!Judge::ExcludedByAura({ 0 }, bearer({ 0 })));
        CHECK(asked.empty());
        // It composes with the stack band: both must pass (Registry::IsEligible reads the band first).
        CHECK(Judge::StacksEligible(0, 0, 255) && Judge::ExcludedByAura(brand, bearer({ 215293 })));
    }

    // The filter's other rules hold for every kind.
    // T1 world bosses BM-W2 (HANDOFF s3.5 rule 27): whose scope set limits an owner's mechanics
    // (Registry::ResolveScope).
    void TestScopeSource()
    {
        using Judge::ScopeLink;
        using Judge::ScopeRule;
        auto is = [](Judge::ScopeSource s, ScopeRule rule, std::size_t link)
        {
            return s.rule == rule && (rule != ScopeRule::Scope || s.link == link);
        };
        ScopeLink const none{};                         // no encounter
        ScopeLink const unscoped{ true, 0 };            // an encounter with an empty scope set
        ScopeLink const raid{ true, 20 };               // the world-boss frame's threat list

        // Case 1: a world boss in the open world (non-instanceable) with a fed scope set: limited to it.
        CHECK(is(Judge::FindScopeSource(false, false, { raid }), ScopeRule::Scope, 0));
        // ... before the first feed (empty set) or with no encounter: everyone in reach, as before.
        CHECK(is(Judge::FindScopeSource(false, false, { unscoped }), ScopeRule::Everyone, 0));
        CHECK(is(Judge::FindScopeSource(false, false, { none }), ScopeRule::Everyone, 0));
        CHECK(is(Judge::FindScopeSource(false, false, {}), ScopeRule::Everyone, 0));

        // Case 2: a summoned zone owner (a stalker) reads its summoner's scope: the stalker's own encounter (empty
        // set) or none, then the boss's; an add the stalker summoned walks one link further.
        CHECK(is(Judge::FindScopeSource(false, false, { none, raid }), ScopeRule::Scope, 1));
        CHECK(is(Judge::FindScopeSource(false, false, { unscoped, raid }), ScopeRule::Scope, 1));
        CHECK(is(Judge::FindScopeSource(false, false, { none, unscoped, raid }), ScopeRule::Scope, 2));
        // The nearest scoped link wins (a stalker with its own fed scope keeps it).
        CHECK(is(Judge::FindScopeSource(false, false, { ScopeLink{ true, 3 }, raid }), ScopeRule::Scope, 0));
        // A summoner with no scope (or a summon of a plain creature): everyone in reach.
        CHECK(is(Judge::FindScopeSource(false, false, { none, unscoped }), ScopeRule::Everyone, 0));
        // R-1 FW m4: a scope set that held a player this fight and emptied (the wipe tail, the leash second, only
        // offline references) reaches nobody, never the bystanders in reach; the same through a summoned stalker.
        ScopeLink const emptied{ true, 0, true };
        CHECK(is(Judge::FindScopeSource(false, false, { emptied }), ScopeRule::Nobody, 0));
        CHECK(is(Judge::FindScopeSource(false, false, { none, emptied }), ScopeRule::Nobody, 1));
        CHECK(is(Judge::FindScopeSource(false, false, { unscoped, emptied, raid }), ScopeRule::Nobody, 1));
        // ... refilled: the scope again.
        CHECK(is(Judge::FindScopeSource(false, false, { ScopeLink{ true, 2, true } }), ScopeRule::Scope, 0));
        // At most kMaxScopeChain links are read.
        std::vector<ScopeLink> deep(Judge::kMaxScopeChain, none);
        deep.push_back(raid);
        CHECK(is(Judge::FindScopeSource(false, false, deep), ScopeRule::Everyone, 0));
        deep.erase(deep.begin());
        CHECK(is(Judge::FindScopeSource(false, false, deep), ScopeRule::Scope, Judge::kMaxScopeChain - 1));

        // Case 3: dungeon encounters (instanceable maps) are unchanged: everyone, whatever any scope set holds (the
        // sim's or a `.mech drill` scope on a stand-in boss in an instance included).
        CHECK(is(Judge::FindScopeSource(false, true, { raid }), ScopeRule::Everyone, 0));
        CHECK(is(Judge::FindScopeSource(false, true, { none, raid }), ScopeRule::Everyone, 0));
        CHECK(is(Judge::FindScopeSource(false, true, { unscoped }), ScopeRule::Everyone, 0));
        CHECK(is(Judge::FindScopeSource(false, true, { emptied }), ScopeRule::Everyone, 0));

        // The test owner and the training dummy: unchanged on every map; no encounter means nobody, an empty set
        // also nobody (the membership below holds nobody), and they never read a summoner.
        for (bool instanceable : { false, true })
        {
            CHECK(is(Judge::FindScopeSource(true, instanceable, { raid }), ScopeRule::Scope, 0));
            CHECK(is(Judge::FindScopeSource(true, instanceable, { unscoped }), ScopeRule::Scope, 0));
            CHECK(is(Judge::FindScopeSource(true, instanceable, { none }), ScopeRule::Nobody, 0));
            CHECK(is(Judge::FindScopeSource(true, instanceable, {}), ScopeRule::Nobody, 0));
            CHECK(is(Judge::FindScopeSource(true, instanceable, { none, raid }), ScopeRule::Nobody, 0));
            CHECK(is(Judge::FindScopeSource(true, instanceable, { emptied }), ScopeRule::Scope, 0));
        }

        // Membership: a scope player or anyone in the same raid as one; bystanders (a gatherer, a passer-by, a
        // random bot) are in neither; an empty set holds nobody.
        std::vector<int> const scope = { 11, 12 };
        auto raidOf = [](int player) { return player < 20 ? 1 : player < 30 ? 2 : 0; };     // 0: no group
        auto sameRaid = [&raidOf](int player)
        {
            return [&raidOf, player](int scopePlayer)
            {
                return raidOf(player) && raidOf(player) == raidOf(scopePlayer);
            };
        };
        CHECK(Judge::InScopeSet(scope, 11, sameRaid(11)));
        CHECK(Judge::InScopeSet(scope, 15, sameRaid(15)));      // a raid member not (yet) on the threat list
        CHECK(!Judge::InScopeSet(scope, 25, sameRaid(25)));     // another raid nearby
        CHECK(!Judge::InScopeSet(scope, 40, sameRaid(40)));     // an ungrouped gatherer
        CHECK(!Judge::InScopeSet(std::vector<int>{}, 11, sameRaid(11)));
    }

    void TestFilterRules()
    {
        for (Kind k : kAllKinds)
        {
            Judge::Candidate c = Player();
            c.alive = false;
            CHECK(!Judge::KeepResolveTarget(k, c));
            c = Player();
            c.playerControlled = false;         // a creature (an add, the marker)
            c.player = false;
            CHECK(!Judge::KeepResolveTarget(k, c));
            c = Player();
            c.gameMaster = true;
            CHECK(!Judge::KeepResolveTarget(k, c));
            c = Player();
            c.inside = false;
            CHECK(!Judge::KeepResolveTarget(k, c));
            c = Player();
            c.eligible = false;
            CHECK(!Judge::KeepResolveTarget(k, c));
            c = Player();
            c.tankExempted = true;
            CHECK(!Judge::KeepResolveTarget(k, c));
            c = Player();
            c.hitThisPass = true;               // a second cast of the same pass
            CHECK(!Judge::KeepResolveTarget(k, c));
        }
    }

    // B8 / decision §7.7: a shape kind anchored on a player spares that player; nothing else changes.
    void TestSelfAnchorSparing()
    {
        CHECK(Judge::SparesAnchor(Kind::Zone, true));
        CHECK(Judge::SparesAnchor(Kind::Frontal, true));
        CHECK(!Judge::SparesAnchor(Kind::Zone, false));         // a cone on the boss hits whoever stands in it
        CHECK(!Judge::SparesAnchor(Kind::Frontal, false));
        for (Kind k : { Kind::Spread, Kind::RunOut, Kind::Stack, Kind::Soak, Kind::Bait, Kind::HoldStill, Kind::Spot })
            CHECK(!Judge::SparesAnchor(k, true));
        CHECK(Judge::IsShapeKind(Kind::Zone) && Judge::IsShapeKind(Kind::Frontal));
        CHECK(!Judge::IsShapeKind(Kind::Stack) && !Judge::IsShapeKind(Kind::Soak));
    }

    // B7: the victim of the source creature, else the owner's.
    void TestTankExemptSource()
    {
        CHECK(Judge::TankExemptSource(true, true) == Judge::ExemptFrom::Anchor);
        CHECK(Judge::TankExemptSource(true, false) == Judge::ExemptFrom::Owner);    // the source despawned
        CHECK(Judge::TankExemptSource(false, true) == Judge::ExemptFrom::Owner);    // a point or a player anchor
        CHECK(Judge::TankExemptSource(false, false) == Judge::ExemptFrom::Owner);
    }

    // Soak: fewer than N fails; N or more never does (bots claim exactly N, the registry tolerates extras).
    void TestSoakCount()
    {
        CHECK(Judge::SoakShort(0, 1));
        CHECK(!Judge::SoakShort(1, 1));
        CHECK(!Judge::SoakShort(3, 1));             // extra bodies never fail
        CHECK(Judge::SoakShort(1, 2));
        CHECK(!Judge::SoakShort(2, 2));
        CHECK(!Judge::SoakShort(0, 0));             // count 0 (the fortune): nobody needed, never fails
        CHECK(!Judge::SoakShort(4, 0));
    }

    // Stratholme F-2b (R-2-A A-2): a lasting Soak judged every pass. UF4's firelight ring (count 4, one accused) is
    // short every 1 s pass for 59.5 s; TC4's thaw Soak every 250 ms while nobody touches the frozen player.
    std::uint32_t PostsOver(MissedSoakMode mode, std::vector<std::uint32_t> const& inside, std::uint32_t count)
    {
        bool wasShort = false;
        std::uint32_t posts = 0;
        for (std::uint32_t n : inside)
            posts += Judge::PostMissedSoak(mode, Judge::SoakShort(n, count), wasShort) ? 1 : 0;
        return posts;
    }

    void TestMissedSoakMode()
    {
        std::vector<std::uint32_t> const ring(60, 1);       // 60 passes, one body of four
        CHECK(PostsOver(MissedSoakMode::EveryPass, ring, 4) == 60);    // the flood the default keeps
        CHECK(PostsOver(MissedSoakMode::OnChange, ring, 4) == 1);
        CHECK(PostsOver(MissedSoakMode::Never, ring, 4) == 0);
        // Short, full, short again: OnChange posts the loss each time it happens.
        std::vector<std::uint32_t> const lost{ 0, 0, 1, 1, 0, 0, 0, 1, 0 };
        CHECK(PostsOver(MissedSoakMode::OnChange, lost, 1) == 3);
        CHECK(PostsOver(MissedSoakMode::EveryPass, lost, 1) == 6);
        // Always full: nothing in any mode.
        std::vector<std::uint32_t> const full(10, 2);
        CHECK(PostsOver(MissedSoakMode::OnChange, full, 2) == 0);
        CHECK(PostsOver(MissedSoakMode::EveryPass, full, 2) == 0);
        // A one-shot Soak (one pass) posts the same in EveryPass and OnChange.
        CHECK(PostsOver(MissedSoakMode::OnChange, { 0 }, 1) == 1);
        CHECK(PostsOver(MissedSoakMode::EveryPass, { 0 }, 1) == 1);
    }

    // B5: HoldStill tolerance per mechanic (default 0.3 yd).
    void TestHoldStillTolerance()
    {
        CHECK(!Judge::HoldStillMoved(0.3f, Rules::kHoldStillToleranceYd));
        CHECK(Judge::HoldStillMoved(0.31f, Rules::kHoldStillToleranceYd));
        CHECK(!Judge::HoldStillMoved(0.9f, 1.f));    // Alexei: "more than 1 yd"
        CHECK(!Judge::HoldStillMoved(1.f, 1.f));
        CHECK(Judge::HoldStillMoved(1.01f, 1.f));
        CHECK(Judge::HoldStillMoved(0.01f, 0.f));
    }

    // B4: Bait landing circle.
    void TestBaitRadius()
    {
        CHECK(Judge::BaitHitsPickOnly(0.f));
        CHECK_NEAR(Judge::BaitHitRadius(0.f), 0.5f, 1e-6);
        CHECK(!Judge::BaitHitsPickOnly(6.f));
        // The baiter taking the landing is the job: no ledger failure, no Weakened (user ruling 2026-11-04).
        CHECK(Judge::HitIsJob(Kind::Bait, true));
        CHECK(!Judge::HitIsJob(Kind::Bait, false));     // anyone else inside the landing circle failed
        CHECK(!Judge::HitIsJob(Kind::Zone, true));      // only a Bait has a job hit
        CHECK(!Judge::HitIsJob(Kind::Spread, false));
        CHECK(!Judge::HitIsJob(Kind::Frontal, true));
        CHECK(!Judge::HitIsJob(Kind::RunOut, true));
        CHECK_NEAR(Judge::BaitHitRadius(6.f), 6.f, 1e-6);
        CHECK_NEAR(Judge::BaitHitRadius(0.2f), 0.5f, 1e-6);
    }

    // B3: Stack Cluster(n).
    void TestCluster()
    {
        Shape const circle = Shape::Circle(6.f);
        // Three together, one far away: with n = 2 the three pass and the far one misses.
        std::vector<Geo::Vec3> const group{ { 0.f, 0.f, 0.f }, { 3.f, 0.f, 0.f }, { 0.f, 3.f, 0.f },
            { 30.f, 0.f, 0.f } };
        std::vector<std::size_t> miss = Judge::ClusterMisses(circle, group, 2);
        CHECK(miss.size() == 1 && miss[0] == 3);
        // n = 3: nobody has 3 others within 6 yd.
        CHECK(Judge::ClusterMisses(circle, group, 3).size() == 4);
        // A chain 5 yd apart: the ends see one neighbor, the middle two.
        std::vector<Geo::Vec3> const chain{ { 0.f, 0.f, 0.f }, { 5.f, 0.f, 0.f }, { 10.f, 0.f, 0.f } };
        miss = Judge::ClusterMisses(circle, chain, 2);
        CHECK(miss.size() == 2 && miss[0] == 0 && miss[1] == 2);
        CHECK(Judge::ClusterMisses(circle, chain, 1).empty());
        // The edge is inclusive; another floor is not counted.
        std::vector<Geo::Vec3> const edge{ { 0.f, 0.f, 0.f }, { 6.f, 0.f, 0.f }, { 0.f, 1.f, 20.f } };
        CHECK(Judge::ClusterCount(circle, edge[0], { edge[1], edge[2] }) == 1);
        // A lone player can never satisfy n >= 1.
        CHECK(Judge::ClusterMisses(circle, { { 0.f, 0.f, 0.f } }, 1).size() == 1);
    }

    // B2 (and M1 persistent zones): the pass clock.
    void TestPassClock()
    {
        Ms const forever{ 1'000'000'000 };
        bool detonate = false;
        std::uint32_t pass = 99;

        // Tick 1000 over 3000 from resolveAt 1000: passes at 1000, 2000, 3000; none at 4000 (= until).
        Judge::PassClock c{ Ms(1000), Ms(4000), Ms(1000), 0 };
        CHECK(!Judge::TakePass(c, Ms(999), detonate, false, forever, pass));
        CHECK(Judge::TakePass(c, Ms(1000), detonate, false, forever, pass) && pass == 0);
        CHECK(!Judge::TakePass(c, Ms(1500), detonate, true, forever, pass));
        CHECK(Judge::TakePass(c, Ms(2000), detonate, true, forever, pass) && pass == 1);
        CHECK(Judge::TakePass(c, Ms(3050), detonate, true, forever, pass) && pass == 2);
        CHECK(!Judge::PassesDone(c, Ms(3050), true));
        CHECK(!Judge::TakePass(c, Ms(4000), detonate, true, forever, pass));
        CHECK(Judge::PassesDone(c, Ms(4000), true));

        // Tick 0: one pass at resolveAt, then it lingers until `until`.
        Judge::PassClock once{ Ms(500), Ms(5500), Ms(0), 0 };
        CHECK(Judge::TakePass(once, Ms(500), detonate, false, forever, pass) && pass == 0);
        CHECK(once.nextTick == forever);
        CHECK(!Judge::TakePass(once, Ms(3000), detonate, true, forever, pass));
        CHECK(!Judge::PassesDone(once, Ms(5499), true));
        CHECK(Judge::PassesDone(once, Ms(5500), true));

        // Duration 0: still one pass.
        Judge::PassClock zero{ Ms(500), Ms(500), Ms(0), 0 };
        CHECK(Judge::TakePass(zero, Ms(500), detonate, false, forever, pass) && pass == 0);
        CHECK(Judge::PassesDone(zero, Ms(500), true));

        // Detonate before the first pass pulls it to now; after it, it is ignored.
        Judge::PassClock d{ Ms(2000), Ms(6000), Ms(1000), 0 };
        detonate = true;
        CHECK(Judge::TakePass(d, Ms(1200), detonate, false, forever, pass) && pass == 0);
        CHECK(!detonate);
        CHECK(d.nextTick == Ms(2200));
        detonate = true;
        CHECK(!Judge::TakePass(d, Ms(1300), detonate, true, forever, pass));
        CHECK(!detonate && d.nextTick == Ms(2200));
    }

    struct FakeReservation
    {
        int bot = 0;
        float x = 0.f;
        Ms until{ 0 };
        Ms since{ 0 };
        bool claim = false;
        int slot = 0;
    };

    FakeReservation Res(int bot, float x, Ms until, Ms since, bool claim = false, int slot = 0)
    {
        FakeReservation r;
        r.bot = bot;
        r.x = x;
        r.until = until;
        r.since = since;
        r.claim = claim;
        r.slot = slot;
        return r;
    }

    // B10: reservations keep `since`, report only visible changes, drop on unreserve and expiry.
    void TestReservations()
    {
        auto same = [](FakeReservation const& a, FakeReservation const& b)
        {
            return a.x == b.x && a.claim == b.claim && a.slot == b.slot;
        };
        std::vector<FakeReservation> list;
        CHECK(Judge::UpsertReservation(list, Res(1, 5.f, Ms(3000), Ms(0)), Ms(1000), same));
        CHECK(list.size() == 1 && list[0].since == Ms(1000));
        // Same spot, later expiry: no change for the others, since kept.
        CHECK(!Judge::UpsertReservation(list, Res(1, 5.f, Ms(4000), Ms(0)), Ms(1500), same));
        CHECK(list.size() == 1 && list[0].until == Ms(4000) && list[0].since == Ms(1000));
        // A new spot: a change; since still the first one.
        CHECK(Judge::UpsertReservation(list, Res(1, 7.f, Ms(4000), Ms(1400)), Ms(1600), same));
        CHECK(list.size() == 1 && list[0].x == 7.f && list[0].since == Ms(1000));
        // A second bot with its own since.
        CHECK(Judge::UpsertReservation(list, Res(2, 1.f, Ms(2000), Ms(1200)), Ms(1700), same));
        CHECK(list.size() == 2 && list[1].since == Ms(1200));
        CHECK(!Judge::PruneReservations(list, Ms(1999)));
        CHECK(Judge::PruneReservations(list, Ms(2000)) && list.size() == 1 && list[0].bot == 1);
        CHECK(Judge::EraseReservation(list, 1) && list.empty());
        CHECK(!Judge::EraseReservation(list, 1));
    }

    // STAGE-M3-R-REPORT m-4 (the review's since_claim repro): B avoids a Soak from 1,000, C claims it at 1,100, B
    // turns claimer at 3,000. B's claim dates from 3,000, so with one slot left (a human stepped inside) C, the older
    // claim, keeps it.
    void TestClaimSince()
    {
        auto same = [](FakeReservation const& a, FakeReservation const& b)
        {
            return a.x == b.x && a.claim == b.claim && a.slot == b.slot;
        };
        std::vector<FakeReservation> list;
        Judge::UpsertReservation(list, Res(20, 0.f, Ms(9000), Ms(0), false), Ms(1000), same);
        Judge::UpsertReservation(list, Res(30, 5.f, Ms(9000), Ms(0), true), Ms(1100), same);
        CHECK(Judge::UpsertReservation(list, Res(20, 5.f, Ms(9000), Ms(0), true), Ms(3000), same));
        CHECK(list[0].since == Ms(3000));
        CHECK(list[1].since == Ms(1100));
        // Re-reserving the same claim keeps its start.
        CHECK(!Judge::UpsertReservation(list, Res(20, 5.f, Ms(9500), Ms(0), true), Ms(3500), same));
        CHECK(list[0].since == Ms(3000));
        // A Cluster member (slot 1) that becomes the leader (slot 0) leads from now.
        CHECK(Judge::UpsertReservation(list, Res(20, 5.f, Ms(9500), Ms(0), true, 1), Ms(4000), same));
        CHECK(list[0].since == Ms(4000));

        std::vector<Assign::Claimant> players(3);
        players[0].guid = 10;
        players[0].insideNow = true;
        players[0].etaMs = 3500;
        players[1].guid = 20;
        players[1].bot = true;
        players[1].etaMs = 3600;
        players[1].claimedSince = Ms(3000).count();
        players[2].guid = 30;
        players[2].bot = true;
        players[2].etaMs = 3600;
        players[2].claimedSince = list[1].since.count();
        Assign::SoakRule rule;
        rule.count = 2;
        rule.deadlineMs = 8000;
        std::vector<std::uint64_t> const out = Assign::SoakClaimers(players, rule);
        CHECK(out.size() == 2 && out[0] == 10 && out[1] == 30);
    }
}

int main()
{
    TestPlayersOnly();
    TestEligibilityPlayersOnly();
    TestExcludedByAura();
    TestScopeSource();
    TestFilterRules();
    TestSelfAnchorSparing();
    TestTankExemptSource();
    TestSoakCount();
    TestMissedSoakMode();
    TestHoldStillTolerance();
    TestBaitRadius();
    TestCluster();
    TestPassClock();
    TestReservations();
    TestClaimSince();
    return Report("judge_test");
}
