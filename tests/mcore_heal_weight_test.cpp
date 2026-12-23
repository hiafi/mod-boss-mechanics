// Standalone tests for the Molten Core build's BM-MC1 heal weight by stacks (F33, src/MechanicHealWeight.h): the rank
// of Gehennas' Curse carriers, the tank's own weight, the per-map cache and the descriptor row. Build: tests/run.sh.

#include "check.h"
#include "MechanicDescriptor.h"
#include "MechanicHealWeight.h"
#include <cmath>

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

    Descriptor d;
    CHECK(d.Empty());
    d.healWeights.emplace_back(12345, 10.f);
    CHECK(!d.Empty());
    return Report("mcore_heal_weight_test");
}
