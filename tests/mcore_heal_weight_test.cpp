// Standalone tests for the Molten Core build's BM-MC1 heal weight by stacks (F33, src/MechanicHealWeight.h): the rank
// of Gehennas' Curse carriers, the tank's own weight, the per-map cache and the descriptor row. Build: tests/run.sh.

#include "check.h"
#include "MechanicDescriptor.h"
#include "MechanicHealWeight.h"
#include <cmath>
#include <cstdint>
#include <vector>

using namespace BossMechanics;

int main()
{
    HealWeightEntry const curse(12345, 10.f);
    auto rank = [&curse](float pct, std::uint32_t stacks, bool tank = false)
    {
        return HealWeight::RankPct(pct, HealWeight::Lost(curse, stacks, tank));
    };
    CHECK(rank(40.f, 0) == 40.f);
    CHECK_NEAR(rank(40.f, 5), 70.f, 1e-3);
    CHECK_NEAR(rank(40.f, 10), 100.f, 1e-3);
    CHECK_NEAR(rank(40.f, 14), 100.f, 1e-3);        // never above 100
    CHECK(rank(100.f, 5) == 100.f);
    CHECK(rank(40.f, 5, true) == 40.f);             // the tank keeps its rank
    // Order: a clean player at 60% goes before a carrier at 40% with 5 stacks, after one with 1.
    CHECK(rank(60.f, 0) < rank(40.f, 5));
    CHECK(rank(60.f, 0) > rank(40.f, 1));
    // Never below the health percent, and rising with the stacks.
    for (float pct : { 0.f, 10.f, 55.f, 99.f })
        for (std::uint32_t s = 0; s < 12; ++s)
        {
            CHECK(rank(pct, s) >= pct && rank(pct, s) <= 100.f);
            CHECK(rank(pct, s + 1) >= rank(pct, s));
        }
    CHECK(HealWeight::Lost(HealWeightEntry(0, 10.f), 5, false) == 0.f);
    CHECK(HealWeight::Lost(HealWeightEntry(1, -10.f), 5, false) == 0.f);
    CHECK(HealWeight::Lost(HealWeightEntry(1, std::nanf("")), 5, false) == 0.f);
    CHECK_NEAR(HealWeight::Lost(HealWeightEntry(1, 10.f, 0.5f), 10, false), 0.5f, 1e-4);
    CHECK_NEAR(HealWeight::Lost(HealWeightEntry(1, 10.f, 1.f, 0.5f), 10, true), 0.5f, 1e-4);

    // Who is a tank (R-1-2 M-2, RF-1-3 m-6): the role, whoever the owner is on, and a tank spec a unit of the encounter
    // is on. `spec`: Player::HasTankSpec().
    {
        std::uint64_t const bossTank = 11;
        std::uint64_t const offTank = 12;
        std::uint64_t const mage = 13;
        std::uint64_t const rogue = 14;
        HealWeight::Victims const on{ bossTank, { offTank, rogue, offTank, 0 } };       // three adds, one on nobody
        bool const spec = true;
        CHECK(HealWeight::Tanks(false, spec, on, bossTank));
        CHECK(HealWeight::Tanks(false, !spec, on, bossTank));           // the owner's victim, whatever his spec
        CHECK(HealWeight::Tanks(false, spec, on, offTank));             // holds an add, not the boss
        CHECK(!HealWeight::Tanks(false, !spec, on, rogue));             // an add runs after him: no tank
        CHECK(!HealWeight::Tanks(false, !spec, on, mage));
        CHECK(!HealWeight::Tanks(false, spec, on, mage));               // a tank spec that holds nothing
        CHECK(HealWeight::Tanks(true, !spec, {}, mage));                // the role alone (the owner is on nobody)
        CHECK(!HealWeight::Tanks(false, spec, {}, offTank));
        CHECK(!HealWeight::Tanks(false, spec, { 0, { 0 } }, 0));
        CHECK(rank(40.f, 5, HealWeight::Tanks(false, spec, on, offTank)) == 40.f);      // else 70: behind a mage at 60
        CHECK(rank(40.f, 10, HealWeight::Tanks(false, spec, on, offTank)) == 40.f);     // else 100: never picked
        CHECK_NEAR(rank(40.f, 5, HealWeight::Tanks(false, !spec, on, rogue)), 70.f, 1e-3);
        CHECK_NEAR(rank(40.f, 10, HealWeight::Tanks(false, !spec, on, rogue)), 100.f, 1e-3);    // a heal does nothing
        CHECK(rank(40.f, 10, HealWeight::Tanks(false, !spec, on, bossTank)) == 40.f);
    }

    HealWeight::Cache<int> cache;
    CHECK(cache.Read(7, 40.f, 1000) == 40.f);       // nothing published: the health percent
    cache.Publish(1, {}, 1000);
    CHECK(cache.Size() == 0);
    cache.Publish(1, { { 7, 0.5f }, { 8, 0.f } }, 1000);
    cache.Publish(2, { { 9, 1.f } }, 1000);
    CHECK(cache.Size() == 2);
    CHECK_NEAR(cache.Read(7, 40.f, 1500), 70.f, 1e-3);
    CHECK(cache.Read(8, 40.f, 1500) == 40.f);
    CHECK_NEAR(cache.Read(9, 40.f, 1500), 100.f, 1e-3);
    CHECK(cache.Read(7, 40.f, 1000 + cache.kStaleMs + 1) == 40.f);      // a map that stopped
    cache.Publish(1, {}, 1100);                                         // the curse is gone
    CHECK(cache.Read(7, 40.f, 1200) == 40.f && cache.Size() == 1);

    // Two encounters of one map weigh the same carrier: the larger loss, whatever their order (R-1-2 n-3).
    {
        HealWeight::Cache<int> twice;
        twice.Publish(1, { { 7, 0.5f }, { 7, 0.2f }, { 8, 0.2f }, { 8, 0.5f } }, 1000);
        CHECK_NEAR(twice.Read(7, 40.f, 1000), 70.f, 1e-3);
        CHECK_NEAR(twice.Read(8, 40.f, 1000), 70.f, 1e-3);
        twice.Publish(1, { { 7, 0.1f } }, 1500);                        // the next publish starts afresh
        CHECK_NEAR(twice.Read(7, 40.f, 1500), 46.f, 1e-3);
        twice.Publish(2, { { 7, 0.05f } }, 1600);                       // on another map now: that map's figure
        CHECK_NEAR(twice.Read(7, 40.f, 1600), 43.f, 1e-3);
    }
    // No fight publishes weights (every built dungeon): the rank is the health percent itself, bit for bit, however
    // many maps report nothing, and also for a unit nobody weighs beside a map that does.
    {
        HealWeight::Cache<int> quiet;
        for (int map = 1; map <= 5; ++map)
            quiet.Publish(map, {}, 1000 + map);
        CHECK(quiet.Size() == 0);
        for (int i = 0; i <= 1000; ++i)
            CHECK(quiet.Read(static_cast<std::uint64_t>(i), 0.1f * static_cast<float>(i), 1010)
                == 0.1f * static_cast<float>(i));
        quiet.Publish(9, { { 5000, 1.f } }, 1020);
        for (int i = 0; i <= 1000; ++i)
            CHECK(quiet.Read(static_cast<std::uint64_t>(i), 0.1f * static_cast<float>(i), 1020)
                == 0.1f * static_cast<float>(i));
    }

    Descriptor d;
    CHECK(d.Empty() && d.healWeights.empty());
    d.healWeights.emplace_back(12345, 10.f);
    CHECK(!d.Empty());
    return Report("mcore_heal_weight_test");
}
