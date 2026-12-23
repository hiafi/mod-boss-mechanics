/*
 * mod-boss-mechanics: clean ground behind a player (Molten Core build BM-MC1; F17 ClearBehind, F20 the landing check;
 * Magmadar's Panic, Ragnaros's Wrath and Hand).
 *
 * "Everyone flees 21 yd straight away from him: keep the floor behind you clear." A flight starts where the player
 * stands and goes straight away from a source:
 *
 *   - Run: on the ground (a fear, a scripted flight). Every pool on the way counts; a wall ends it, so a player with
 *     the back to a wall has a short flight.
 *   - Throw: through the air (a knockback). It passes over everything; only the ground round the landing counts.
 *
 * What it costs a spot (Cost): each pool or trap the flight meets, then lava at its end. The number met always decides
 * first (no walk or depth outweighs one more pool), so with no clean bearing left the fewest pools win.
 *
 * Users: MechanicRef::ClearBehind(spec) (the bots' rule, Solver::Throw), Mechanic::FlightEnd and Mechanic::DryFloorNear
 * (scripts), Pick (a script that hands out the spots itself: plan B of the HANDOFF section 7 #27).
 *
 * Bots only: nothing here moves anyone. Pure header: no AzerothCore includes (tests/mcore_clear_behind_test.cpp).
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_CLEAR_BEHIND_H
#define MOD_BOSS_MECHANICS_MECHANIC_CLEAR_BEHIND_H

#include "MechanicClearLine.h"
#include "MechanicGeometry.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace BossMechanics::ClearBehind
{
    constexpr float kDefaultPadYd = 1.f;            // a pool counts from this far outside its edge
    constexpr float kDefaultSlackYd = 2.f;          // Throw: the landing may be this much short or long
    constexpr float kMaxYards = 60.f;               // a longer flight is refused (MechanicRef::ClearBehind)
    // The cost of a pool met; the deepest one adds up to kDepthCap in all, less than one more pool.
    constexpr float kPoolCost = 60.f;
    constexpr float kDepthPerYd = 2.5f;
    constexpr float kDepthCap = 10.f;
    constexpr float kLavaCost = 50.f;               // lands in lava or slime (it burns; a pool or a trap is worse)
    constexpr float kNoFloorCost = 90.f;            // no floor there at all
    // Circles kept per flight, nearest first, and other shapes (a line of fire): the cost bound of one spot.
    constexpr std::size_t kMaxCircles = 96;
    constexpr std::size_t kMaxShapes = 16;
    constexpr std::size_t kMaxThrows = 2;           // flights one bot plans for at once, the earliest first
    // Geometry checks (walls, lava, floor) one solve may ask for, best spots first (two flights at once may run one
    // over); a spot left unchecked is taken to end in lava, so one known to be dry ranks ahead of it.
    constexpr std::uint32_t kMaxFlightChecks = 12;
    constexpr std::uint32_t kEnoughDry = 3;         // dry spots found before the search looks only for a better one
    // The search's rounds: a landing this near a bad one is left for a later round (the first strides out of a lake of
    // lava, the last takes what is left).
    constexpr float kNearBadYd[] = { 10.f, 4.f, 0.f };
    // Candidate spots: round the source at the bot's own distance and these far from it, on its bearing turned by
    // ClearLine::kCandidateTurnsDeg.
    constexpr float kCandidateRadialYd[] = { 0.f, 4.f, -4.f };
    constexpr float kMinSourceYd = 1.f;             // never nearer the source than this
    // The bot's re-check: its own flight's cost rose by more than kRiseCost, it moved kMovedYd, or kKeepMs passed.
    constexpr std::chrono::milliseconds kRecheckMs{ 750 };
    constexpr std::chrono::milliseconds kKeepMs{ 3000 };
    constexpr float kRiseCost = 1.f;
    constexpr float kMovedYd = 1.f;

    enum class Flight : std::uint8_t { Run, Throw };

    // The ground a flight ends on.
    enum class Ground : std::uint8_t { Floor, Lava, None };

    // MechanicRef::ClearBehind's rule. ClearBehind::Run(21.f) or ClearBehind::Throw(20.f), then the options.
    struct Spec
    {
        Flight flight = Flight::Run;
        float yards = 0.f;
        float padYd = kDefaultPadYd;
        float slackYd = kDefaultSlackYd;                // Throw only
        std::chrono::milliseconds lasts{ 1000 };        // the flight's time: a pool that arms or dies within it counts
        bool fromPoint = false;                         // From: straight away from `source`, not from the owner
        Geo::Vec3 source;

        Spec& Pad(float yd) { padYd = std::max(0.f, yd); return *this; }
        Spec& Slack(float yd) { slackYd = std::max(0.f, yd); return *this; }
        Spec& Lasts(std::chrono::milliseconds ms) { lasts = std::max(std::chrono::milliseconds(0), ms); return *this; }
        Spec& From(float x, float y, float z)
        {
            fromPoint = true;
            source = { x, y, z };
            return *this;
        }
    };

    inline Spec Run(float yards, std::chrono::milliseconds lasts = std::chrono::milliseconds(3000))
    {
        Spec s;
        s.flight = Flight::Run;
        s.yards = yards;
        s.lasts = lasts;
        return s;
    }

    inline Spec Throw(float yards, std::chrono::milliseconds lasts = std::chrono::milliseconds(1000))
    {
        Spec s;
        s.flight = Flight::Throw;
        s.yards = yards;
        s.lasts = lasts;
        return s;
    }

    inline bool Fits(Spec const& s)
    {
        return std::isfinite(s.yards) && s.yards > 0.f && s.yards <= kMaxYards;
    }

    // `.mech test ... behind=<run|throw>:<yd>`.
    inline std::optional<Spec> ParseSpec(std::string_view text)
    {
        std::size_t const colon = text.find(':');
        if (colon == std::string_view::npos)
            return std::nullopt;
        std::string_view const mode = text.substr(0, colon);
        std::string const digits(text.substr(colon + 1));
        if ((mode != "run" && mode != "throw") || digits.empty()
            || digits.find_first_not_of("0123456789.") != std::string::npos)
            return std::nullopt;
        float const yd = std::strtof(digits.c_str(), nullptr);
        Spec const s = mode == "run" ? Run(yd) : Throw(yd);
        return Fits(s) ? std::optional<Spec>(s) : std::nullopt;
    }

    struct Circle
    {
        Geo::Vec3 c;
        float r = 0.f;
    };

    // What the geometry says of one flight: how far it goes (a wall shortens it) and what it ends on.
    struct Probe
    {
        float yards = 0.f;
        Ground ground = Ground::Floor;
        bool wall = false;
        Geo::Vec3 end;
    };

    // The point `yards` past `from`, straight away from `source` (from on the source: along +x).
    inline Geo::Vec3 Along(Geo::Vec3 const& source, Geo::Vec3 const& from, float yards)
    {
        float const dx = from.x - source.x;
        float const dy = from.y - source.y;
        float const len = std::sqrt(dx * dx + dy * dy);
        if (len < 1e-3f)
            return { from.x + yards, from.y, from.z };
        return { from.x + dx / len * yards, from.y + dy / len * yards, from.z };
    }

    // The part of a flight of `flown` yd whose ground counts: all of it (Run), the landing +- slack (Throw).
    struct Track
    {
        Geo::Vec3 a;
        Geo::Vec3 b;
    };

    inline Track TrackOf(Spec const& s, Geo::Vec3 const& source, Geo::Vec3 const& from, float flown)
    {
        if (s.flight == Flight::Run)
            return { from, Along(source, from, flown) };
        return { Along(source, from, std::max(0.f, flown - s.slackYd)), Along(source, from, flown + s.slackYd) };
    }

    // The plane distance from q to the segment a-b.
    inline float SegmentDistance(Geo::Vec3 const& a, Geo::Vec3 const& b, Geo::Vec3 const& q)
    {
        float const ex = b.x - a.x;
        float const ey = b.y - a.y;
        float const len2 = ex * ex + ey * ey;
        float const u = len2 > 1e-6f ? std::clamp(((q.x - a.x) * ex + (q.y - a.y) * ey) / len2, 0.f, 1.f) : 0.f;
        float const dx = a.x + ex * u - q.x;
        float const dy = a.y + ey * u - q.y;
        return std::sqrt(dx * dx + dy * dy);
    }

    struct Met
    {
        std::uint32_t pools = 0;
        float deepest = 0.f;        // yd inside the deepest one (its pad included)

        void Add(float depth)
        {
            if (depth <= 0.f)
                return;
            ++pools;
            deepest = std::max(deepest, depth);
        }
    };

    inline Met Meets(std::vector<Circle> const& circles, Track const& t, float padYd)
    {
        Met m;
        for (Circle const& c : circles)
            m.Add(c.r + padYd - SegmentDistance(t.a, t.b, c.c));
        return m;
    }

    inline float Cost(Met const& m)
    {
        return m.pools ? kPoolCost * static_cast<float>(m.pools) + std::min(kDepthPerYd * m.deepest, kDepthCap) : 0.f;
    }

    inline float GroundCost(Ground g)
    {
        return g == Ground::Floor ? 0.f : g == Ground::Lava ? kLavaCost : kNoFloorCost;
    }

    // Keeps the `cap` circles nearest `from`.
    inline void KeepNearest(std::vector<Circle>& circles, Geo::Vec3 const& from, std::size_t cap)
    {
        if (circles.size() <= cap)
            return;
        auto const key = [&from](Circle const& c)
        {
            return Geo::Dist2d(from.x, from.y, c.c.x, c.c.y) - c.r;
        };
        std::nth_element(circles.begin(), circles.begin() + static_cast<std::ptrdiff_t>(cap), circles.end(),
            [&key](Circle const& a, Circle const& b) { return key(a) < key(b); });
        circles.resize(cap);
    }

    // Spots round the source for a player at `from`, at most `walkYd` from it (its own spot is not one of them).
    inline void Candidates(Geo::Vec3 const& source, Geo::Vec3 const& from, float walkYd, std::vector<Geo::Vec3>& out)
    {
        float const own = Geo::Dist2d(source.x, source.y, from.x, from.y);
        float const base = own > 1e-3f ? std::atan2(from.y - source.y, from.x - source.x) : 0.f;
        for (float turn : ClearLine::kCandidateTurnsDeg)
        {
            float const b = base + Geo::DegToRad(turn);
            for (float radial : kCandidateRadialYd)
            {
                float const r = std::max(own + radial, kMinSourceYd);
                Geo::Vec3 const p{ source.x + std::cos(b) * r, source.y + std::sin(b) * r, from.z };
                float const d = Geo::Dist2d(p.x, p.y, from.x, from.y);
                if (d > 0.1f && d <= walkYd)
                    out.push_back(p);
            }
        }
    }

    // Plan B of the HANDOFF section 7 #27: a script picks each player's spot itself and hands it out
    // (Mechanic::Spot). The best spot for one player: the fewest pools, then dry ground, then the shortest walk, at
    // least apartYd from every spot in `taken` when one exists, between minYd and maxYd of the source. `ground(from)`
    // answers with the flight's Probe from a spot (Mechanic::FlightEnd; asked of at most kMaxFlightChecks spots), or
    // knows no geometry (the overload). The player's own spot competes. nullopt: no spot in the band within walkYd.
    struct PickRule
    {
        float minYd = 0.f;
        float maxYd = 60.f;
        float walkYd = 20.f;
        float apartYd = 2.5f;
    };

    struct Picked
    {
        Geo::Vec3 spot;
        std::uint32_t pools = 0;
        Ground ground = Ground::Floor;
        float yards = 0.f;
    };

    template <class GroundFn>
    std::optional<Picked> Pick(Spec const& s, Geo::Vec3 const& source, Geo::Vec3 const& from,
        std::vector<Circle> const& circles, PickRule const& rule, std::vector<Geo::Vec3> const& taken,
        GroundFn&& ground)
    {
        struct Option
        {
            Picked p;
            float rest = 0.f;       // the walk and the crowd
            float score = 0.f;
        };
        std::vector<Geo::Vec3> spots{ from };
        Candidates(source, from, rule.walkYd, spots);
        std::vector<Option> options;
        for (Geo::Vec3 const& p : spots)
        {
            float const d = Geo::Dist2d(p.x, p.y, source.x, source.y);
            if (d < rule.minYd || d > rule.maxYd)
                continue;
            Option o;
            o.p.spot = p;
            o.p.yards = s.yards;
            o.rest = Geo::Dist2d(p.x, p.y, from.x, from.y);
            for (Geo::Vec3 const& t : taken)
                if (Geo::Dist2d(p.x, p.y, t.x, t.y) < rule.apartYd)
                {
                    o.rest += kLavaCost * 0.5f;     // shared only when nothing else is as clean
                    break;
                }
            Met const met = Meets(circles, TrackOf(s, source, p, s.yards), s.padYd);
            o.p.pools = met.pools;
            o.score = o.rest + Cost(met);
            options.push_back(o);
        }
        std::stable_sort(options.begin(), options.end(),
            [](Option const& a, Option const& b) { return a.score < b.score; });
        std::optional<Picked> best;
        float bestScore = 0.f;
        std::uint32_t asked = 0;
        for (Option const& o : options)
        {
            if (asked >= kMaxFlightChecks)
                break;
            if (best && o.rest >= bestScore)
                continue;       // not even a wall right behind it would make it better
            ++asked;
            Probe const probe = ground(o.p.spot);
            Picked p = o.p;
            p.yards = std::min(probe.yards, s.yards);
            p.ground = probe.ground;
            Met const met = Meets(circles, TrackOf(s, source, p.spot, p.yards), s.padYd);
            p.pools = met.pools;
            float const score = o.rest + Cost(met) + GroundCost(probe.ground);
            if (!best || score < bestScore)
            {
                best = p;
                bestScore = score;
            }
        }
        return best;
    }

    inline std::optional<Picked> Pick(Spec const& s, Geo::Vec3 const& source, Geo::Vec3 const& from,
        std::vector<Circle> const& circles, PickRule const& rule = {}, std::vector<Geo::Vec3> const& taken = {})
    {
        return Pick(s, source, from, circles, rule, taken, [&s](Geo::Vec3 const&)
        {
            Probe p;
            p.yards = s.yards;
            return p;
        });
    }
}

#endif
