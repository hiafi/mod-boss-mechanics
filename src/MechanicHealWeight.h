/*
 * mod-boss-mechanics: heal weight by stacks (Molten Core build BM-MC1, F33; Gehennas' Curse: "10% less healing per
 * stack, up to 10"). A heal on a carrier restores less for every stack, so the bots' healers spend it on someone it
 * still helps: the carrier ranks as if healthier the more of the heal is lost.
 *
 *     d.healWeights.emplace_back(SPELL_GEHENNAS_CURSE, 10.f);       // 10% of a heal lost per stack
 *
 * The rank (RankPct): the health percent, raised toward 100 by the share of the missing health a heal cannot give back
 * (stacks x lossPct, at most all of it) times the entry's weight. At 40% health: 5 stacks rank as 70%, 10 stacks as
 * 100% (never picked: the heal does nothing). Only who is healed first changes: the picked player's own health decides
 * the spell as before, and somebody alone in need is still healed at any stack count under the full loss. A tank keeps
 * its own rank by default (tankWeight 0): it is taking the hits, and a weak heal on it beats none. A tank here (Tanks)
 * is whoever the role provider names, whoever the owner is on, and a player with a tank spec whom a unit of the
 * encounter is on: the off tank who holds an add. A damage dealer an add runs after ranks by its stacks. The units are
 * the tracked ones (Mechanic::TrackUnit): an add its boss never tracked protects nobody.
 *
 * The playerbots fork ranks through ai::health::SetHealRankHook (HealthUtils.h; PartyMemberToHeal). It may ask about a
 * unit on another map, so, like the heal read hook (MechanicHealReadCache.h), it reads only a cache each map fills from
 * its own update thread. A map with no healWeights entry publishes nothing: every rank is the health percent.
 *
 * Pure header: no AzerothCore includes (tests/mcore_heal_weight_test.cpp).
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_HEAL_WEIGHT_H
#define MOD_BOSS_MECHANICS_MECHANIC_HEAL_WEIGHT_H

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace BossMechanics
{
    struct HealWeightEntry
    {
        HealWeightEntry(std::uint32_t auraId_ = 0, float lossPct_ = 10.f, float weight_ = 1.f,
            float tankWeight_ = 0.f)
            : auraId(auraId_), lossPct(lossPct_), weight(weight_), tankWeight(tankWeight_)
        {
        }

        std::uint32_t auraId = 0;       // the carrier's stacks of this aura count (0: the entry does nothing)
        float lossPct = 10.f;           // percent of a heal lost per stack
        float weight = 1.f;             // 0 = off, 1 = the full loss
        float tankWeight = 0.f;         // the same for a tank (HealWeight::Tanks)
    };

    namespace HealWeight
    {
        // The share of a carrier's missing health its healers write off (0 to 1).
        inline float Lost(HealWeightEntry const& e, std::uint32_t stacks, bool tank)
        {
            float const w = tank ? e.tankWeight : e.weight;
            if (!e.auraId || !stacks || !std::isfinite(e.lossPct) || !std::isfinite(w) || e.lossPct <= 0.f || w <= 0.f)
                return 0.f;
            return std::clamp(std::min(1.f, static_cast<float>(stacks) * e.lossPct / 100.f) * w, 0.f, 1.f);
        }

        // Whom an encounter is on: raw guids, 0 for nobody.
        struct Victims
        {
            std::uint64_t owner = 0;
            std::vector<std::uint64_t> units;
        };

        // Is `player` a tank to the heal rank: by its role, as the owner's victim whatever its spec, or with a tank
        // spec as the victim of a unit of the encounter.
        inline bool Tanks(bool tankRole, bool tankSpec, Victims const& victims, std::uint64_t player)
        {
            return tankRole || (player && (player == victims.owner || (tankSpec
                && std::find(victims.units.begin(), victims.units.end(), player) != victims.units.end())));
        }

        // The percent a healer ranks a unit at: `pct` with nothing lost, never lower, never above 100.
        inline float RankPct(float pct, float lost)
        {
            return lost > 0.f && pct < 100.f ? pct + (100.f - pct) * std::min(lost, 1.f) : pct;
        }

        // What each map's units lose now, published from the map's own thread and read from any
        // (MechanicHealReadCache.h has the reasons). `Owner`: the map.
        template <class Owner>
        class Cache
        {
        public:
            static constexpr std::int64_t kStaleMs = 3000;
            using Rows = std::vector<std::pair<std::uint64_t, float>>;      // unit guid, Lost

            void Publish(Owner owner, Rows const& rows, std::int64_t nowMs)
            {
                if (rows.empty())
                {
                    std::shared_lock<std::shared_mutex> const read(_mutex);
                    if (!_owners.count(owner))
                        return;
                }
                std::unique_lock<std::shared_mutex> const write(_mutex);
                std::erase_if(_rows, [&](auto const& kv)
                {
                    return kv.second.owner == owner || nowMs - kv.second.atMs > kStaleMs;
                });
                for (auto const& [guid, lost] : rows)
                {
                    if (lost <= 0.f)
                        continue;

                    // Two encounters of the map may both weigh a carrier: the larger loss, whatever their order.
                    auto const [it, fresh] = _rows.try_emplace(guid, Row{ owner, nowMs, lost });
                    if (!fresh)
                        it->second = Row{ owner, nowMs,
                            it->second.owner == owner ? std::max(it->second.lost, lost) : lost };
                }
                _owners.clear();
                for (auto const& [guid, row] : _rows)
                    _owners.insert(row.owner);
                _any.store(!_rows.empty(), std::memory_order_relaxed);
            }

            float Read(std::uint64_t guid, float pct, std::int64_t nowMs) const
            {
                if (!_any.load(std::memory_order_relaxed))
                    return pct;
                std::shared_lock<std::shared_mutex> const read(_mutex);
                auto const it = _rows.find(guid);
                return it == _rows.end() || nowMs - it->second.atMs > kStaleMs ? pct : RankPct(pct, it->second.lost);
            }

            std::size_t Size() const
            {
                std::shared_lock<std::shared_mutex> const read(_mutex);
                return _rows.size();
            }

        private:
            struct Row
            {
                Owner owner{};
                std::int64_t atMs = 0;
                float lost = 0.f;
            };

            mutable std::shared_mutex _mutex;
            std::unordered_map<std::uint64_t, Row> _rows;
            std::unordered_set<Owner> _owners;
            std::atomic<bool> _any{ false };
        };
    }
}

#endif
