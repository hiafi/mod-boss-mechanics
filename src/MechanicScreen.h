/*
 * mod-boss-mechanics: the screen ring (Zul'Gurub BM-Z2, HANDOFF §3.2.4; Arlokk's pack AR6, gap F18).
 *
 * The raid screens a marked player while the pack walks in: the bots without a boss job stand on a loose ring of
 * Spec::radiusYd round the Mark (4 yd: "a ring 4 yd from the Mark is 25 yd around; five players cover it at 3 yd each
 * side", SPEC Arlokk tuning) and catch what sneaks in. The registry picks the holders (the listed players, else the
 * eligible candidates; the `slots` nearest the Mark when there are more) and spreads them evenly round the ring in the
 * order they already stand, the ring turned so the walk is smallest (Assign: no two holders cross). Each slot is a
 * fixed bearing round the Mark: the ring moves with the Mark and the bots track it (a region on a moving anchor). The
 * holders are picked again only when the roster changes (a holder died or left).
 *
 * Pure header: no AzerothCore includes (tests/zg_bmz2_test.cpp compiles it with the host compiler).
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_SCREEN_H
#define MOD_BOSS_MECHANICS_MECHANIC_SCREEN_H

#include "MechanicGeometry.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace BossMechanics::Screens
{
    using Ms = std::chrono::milliseconds;

    // AR6: the ring 4 yd from the Mark.
    constexpr float kDefaultRadiusYd = 4.f;
    // A holder's region round its slot (loose: a melee bot on the ring still reaches a prowler at the Mark).
    constexpr float kDefaultSlotYd = 1.5f;
    constexpr float kMinSlotYd = 0.75f;
    // Slots stand at least this far apart: the ring's capacity (4 yd: 12 slots).
    constexpr float kMinSpacingYd = 2.f;
    constexpr std::uint8_t kMaxSlots = 16;
    constexpr float kMinRadiusYd = 1.f;
    // The registry's roster and coverage check.
    constexpr Ms kDefaultCheck{ 500 };
    constexpr Ms kMinCheck{ 100 };
    // A holder within its slot's region plus this counts as on the ring (coverage only).
    constexpr float kOnSlotSlackYd = 0.5f;

    struct Spec
    {
        float radiusYd = kDefaultRadiusYd;
        float slotYd = kDefaultSlotYd;
        std::uint8_t slots = 0;                     // 0: one per holder, up to the ring's capacity
        std::vector<std::uint64_t> players;         // raw guids; empty: every eligible candidate but the Mark
        std::optional<float> bearing;               // slot 0's bearing (radians); unset: turned to the holders
        Ms check = kDefaultCheck;

        Spec& Radius(float yd) { radiusYd = yd; return *this; }
        Spec& SlotYd(float yd) { slotYd = yd; return *this; }
        Spec& Slots(std::uint8_t n) { slots = n; return *this; }
        Spec& Player(std::uint64_t raw) { players.push_back(raw); return *this; }
        Spec& Bearing(float radians) { bearing = radians; return *this; }
        Spec& Check(Ms every) { check = every; return *this; }
    };

    struct Slot
    {
        std::uint64_t holder = 0;
        float bearing = 0.f;                        // radians round the Mark (0 = +x)
    };

    struct Member
    {
        std::uint64_t guid = 0;
        Geo::Vec3 at;
    };

    struct State
    {
        Spec spec;
        std::vector<Slot> slots;
        std::vector<std::uint64_t> roster;          // the candidates the last Assign saw (sorted)
        bool opened = false;
        Ms nextCheck{ 0 };
        std::uint32_t assigns = 0;
        std::uint32_t samples = 0;                  // coverage checks
        std::uint64_t filledSum = 0;                // holders on their slot, summed over the checks
        std::uint64_t slotSum = 0;                  // slots, summed over the checks
    };

    // How many slots a ring of `radius` holds at kMinSpacingYd (at least 1, at most kMaxSlots).
    inline std::uint8_t Capacity(float radius)
    {
        float const around = Geo::kTwoPi * std::max(radius, kMinRadiusYd);
        int const n = static_cast<int>(std::floor(around / kMinSpacingYd + 1e-4f));
        return static_cast<std::uint8_t>(std::clamp(n, 1, static_cast<int>(kMaxSlots)));
    }

    inline bool Normalize(Spec& s)
    {
        s.radiusYd = std::max(s.radiusYd, kMinRadiusYd);
        s.slotYd = std::max(s.slotYd, kMinSlotYd);
        s.check = std::max(s.check, kMinCheck);
        std::sort(s.players.begin(), s.players.end());
        s.players.erase(std::unique(s.players.begin(), s.players.end()), s.players.end());
        return true;
    }

    inline Geo::Vec3 SlotPoint(Geo::Vec3 const& mark, float bearing, float radius)
    {
        return { mark.x + std::cos(bearing) * radius, mark.y + std::sin(bearing) * radius, mark.z };
    }

    // The slots for `members` round `mark`: n = spec.slots (0: every member) capped by the members and the ring's
    // capacity; the n members nearest the Mark (ties: the lower guid) hold them; slot k stands at theta0 + k * 2pi / n
    // and goes to the k-th of them by bearing round the Mark, so nobody crosses another; theta0 is the given bearing
    // (the holders then turned by the cyclic shift that walks least) or, unset, the circular mean of each holder's
    // bearing less its slot's step (the ring turned to where they stand).
    inline std::vector<Slot> Assign(Geo::Vec3 const& mark, std::vector<Member> members, Spec const& spec)
    {
        std::vector<Slot> out;
        std::uint8_t const cap = Capacity(spec.radiusYd);
        std::size_t n = spec.slots ? std::min<std::size_t>(spec.slots, cap) : cap;
        n = std::min(n, members.size());
        if (!n)
            return out;
        auto dist = [&mark](Member const& m) { return Geo::Dist2d(mark.x, mark.y, m.at.x, m.at.y); };
        std::sort(members.begin(), members.end(), [&dist](Member const& a, Member const& b)
        {
            float const da = dist(a);
            float const db = dist(b);
            return da != db ? da < db : a.guid < b.guid;
        });
        members.resize(n);
        std::vector<float> bearing(n);
        for (std::size_t i = 0; i < n; ++i)
        {
            Member const& m = members[i];
            bearing[i] = dist(m) > 1e-3f ? Geo::Wrap2Pi(std::atan2(m.at.y - mark.y, m.at.x - mark.x))
                : Geo::Wrap2Pi(static_cast<float>(m.guid % 360) * Geo::kPi / 180.f);
        }
        std::vector<std::size_t> order(n);
        for (std::size_t i = 0; i < n; ++i)
            order[i] = i;
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b)
        {
            return bearing[a] != bearing[b] ? bearing[a] < bearing[b] : members[a].guid < members[b].guid;
        });
        float const step = Geo::kTwoPi / static_cast<float>(n);
        float theta0 = 0.f;
        std::size_t shift = 0;
        if (spec.bearing)
        {
            theta0 = *spec.bearing;
            float best = 1e30f;
            for (std::size_t j = 0; j < n; ++j)
            {
                float cost = 0.f;
                for (std::size_t k = 0; k < n; ++k)
                {
                    float const d = Geo::WrapPi(bearing[order[(k + j) % n]] - (theta0 + step * static_cast<float>(k)));
                    cost += d * d;
                }
                if (cost < best - 1e-6f)
                {
                    best = cost;
                    shift = j;
                }
            }
        }
        else
        {
            float sx = 0.f;
            float sy = 0.f;
            for (std::size_t k = 0; k < n; ++k)
            {
                float const a = bearing[order[k]] - step * static_cast<float>(k);
                sx += std::cos(a);
                sy += std::sin(a);
            }
            theta0 = sx * sx + sy * sy > 1e-8f ? std::atan2(sy, sx) : bearing[order[0]];
        }
        out.resize(n);
        for (std::size_t k = 0; k < n; ++k)
        {
            out[k].holder = members[order[(k + shift) % n]].guid;
            out[k].bearing = Geo::Wrap2Pi(theta0 + step * static_cast<float>(k));
        }
        return out;
    }

    // Zul'Gurub F-b (R-FW M2): a player holds at most one ring of an owner. `held` (any order) are the holders of the
    // owner's other live Screens; they leave `roster` (sorted) and `members` before this Screen assigns, so two Marks a
    // few yards apart (Arlokk at 30-40) take disjoint holders instead of the same nearest bots twice.
    inline void DropHeld(std::vector<std::uint64_t>& roster, std::vector<Member>& members,
        std::vector<std::uint64_t> held)
    {
        if (held.empty())
            return;
        std::sort(held.begin(), held.end());
        auto isHeld = [&held](std::uint64_t g) { return std::binary_search(held.begin(), held.end(), g); };
        roster.erase(std::remove_if(roster.begin(), roster.end(), isHeld), roster.end());
        members.erase(std::remove_if(members.begin(), members.end(), [&isHeld](Member const& m)
        {
            return isHeld(m.guid);
        }), members.end());
    }

    // The slot `guid` holds (its index), or -1.
    inline std::int32_t SlotOf(State const& s, std::uint64_t guid)
    {
        for (std::size_t k = 0; k < s.slots.size(); ++k)
            if (s.slots[k].holder == guid)
                return static_cast<std::int32_t>(k);
        return -1;
    }

    // The holders standing on their slot now (within slotYd + kOnSlotSlackYd of its point round the Mark).
    inline std::uint32_t Filled(State const& s, Geo::Vec3 const& mark, std::vector<Member> const& at)
    {
        std::uint32_t n = 0;
        for (Slot const& sl : s.slots)
        {
            Geo::Vec3 const p = SlotPoint(mark, sl.bearing, s.spec.radiusYd);
            for (Member const& m : at)
                if (m.guid == sl.holder && Geo::Dist2d(p.x, p.y, m.at.x, m.at.y) <= s.spec.slotYd + kOnSlotSlackYd)
                {
                    ++n;
                    break;
                }
        }
        return n;
    }

    // The share of slot checks a holder stood on its slot, in percent (0 with no check yet).
    inline std::uint32_t CoveragePct(State const& s)
    {
        return s.slotSum ? static_cast<std::uint32_t>(s.filledSum * 100 / s.slotSum) : 0;
    }

    // `.mech list`: one line.
    inline std::string Describe(State const& s)
    {
        std::string out = "screen: ";
        out += std::to_string(s.slots.size()) + " slot(s) at " + std::to_string(static_cast<int>(std::lround(
            s.spec.radiusYd))) + " yd, ";
        out += "on the ring " + std::to_string(CoveragePct(s)) + "% of " + std::to_string(s.samples) + " check(s), ";
        out += std::to_string(s.assigns) + " assignment(s)";
        return out;
    }
}

#endif
