/*
 * mod-boss-mechanics: ZoneSet (Zul'Gurub BM-Z1, HANDOFF §3.2.4, §7 #3 A; LESSONS Z65, Z80): one registry mechanic
 * holding many lasting circles, with one bot query. Jeklik's hard mode fire never burns out: about 195 patches at 20
 * players and 390 at 40, against the registry's 256 mechanics per map (BossMechanics.MaxActivePerMap). A set counts
 * once against that cap however many circles it holds.
 *
 *     MechanicHandle fire = Mechanic::ZoneSet(me, ZoneSets::Spec().Tick(1000ms)).Damage(20.f)
 *         .School(SPELL_SCHOOL_FIRE).Color(Color::Orange).Tag(JK5);                    // at the pull
 *     uint32 patch = Mechanic::ZoneSetAdd(me, fire, landing, 6.f, 2000ms, 45s);         // each bomb (0s: forever)
 *
 * - The set's own shape is a zero circle at its registration point: every reader that does not know sets (a Hide's
 *   WatchZones, a pass's FewestZones, the telegraph) sees nothing. The registry knows it: Contains and ContainsPoint
 *   answer for the live circles, HotWindows for the circles not yet over, and the set never expires by itself (it ends
 *   with Cancel or its encounter).
 * - Damage: every `Spec::tick` one resolve pass over the live circles (a player standing in two is hit once); the
 *   options are a Zone's (Damage, TankDamage, School, Spell, Rider, Weakened, WeakenedOncePerPlayer, Eligible, Tag,
 *   OnHit, OnResolve). A set with no damage is a bot hazard only (a script's own fire spell does the damage).
 * - Bots: the view expands the set into one Interval hazard per circle, only the `Bots.ZoneSetMaxCircles` nearest
 *   whose edge lies within the bot's reach over the horizon (Hazards below), all with the set's mechanic id.
 * - Rings: each circle draws one ring marker (the outline layer, the set's color) from its add to its end, while the
 *   map's ZoneSet rings stay within `BossMechanics.Telegraph.ZoneSetMarkerBudget` (or the map's own budget in
 *   `ZoneSetMarkerBudget.Maps`, "309:300" by default: Zul'Gurub GAP-1); past it the oldest rings go (the
 *   circle keeps its hazard, its damage and the script's own spell look) and never come back (RingsToDrop).
 *
 * No AzerothCore includes: tests/zg_bmz1_test.cpp compiles this with the host compiler.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_ZONE_SET_H
#define MOD_BOSS_MECHANICS_MECHANIC_ZONE_SET_H

#include "MechanicSolver.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <tuple>
#include <vector>

namespace BossMechanics::ZoneSets
{
    using Ms = std::chrono::milliseconds;

    // "Never": the same value as Registry::kForever and Solver::kForever.
    constexpr Ms kForever{ std::numeric_limits<std::int64_t>::max() / 4 };
    // A circle smaller than this is refused (ZoneSetAdd returns 0).
    constexpr float kMinRadiusYd = 0.5f;

    // The set's options, fixed at its registration.
    struct Spec
    {
        Ms tick{ 1000 };            // one resolve pass every tick while a circle is live (at least 100 ms)
        bool rings = true;          // draw a ring per circle within the map's budget
        float zTolerance = 6.f;     // |dz| a circle reaches (its floor only)

        Spec& Tick(Ms ms) { tick = ms; return *this; }
        Spec& NoRings() { rings = false; return *this; }
        Spec& ZTolerance(float yd) { zTolerance = yd; return *this; }
    };

    struct Circle
    {
        std::uint32_t id = 0;
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
        float radius = 0.f;
        Ms addedAt{ 0 };
        Ms from{ 0 };               // live from here (the landing)
        Ms until{ kForever };       // ...to here (kForever: until removed, cancelled or the encounter ends)
        std::uint64_t ring = 0;     // its ring marker (raw ObjectGuid; 0: none now)
        bool ringDropped = false;   // the budget took its ring: it is never drawn again
    };

    struct State
    {
        Spec spec;
        std::vector<Circle> circles;    // in add order, oldest first
        std::uint32_t nextId = 1;
        Ms nextTick{ 0 };
        std::uint32_t passes = 0;       // resolve passes run (the pass id of the next one)
        Ms judgeAt{ 0 };                // the time the current resolve pass judges at (InsideCtx)
        // counters (`.mech list`)
        std::uint32_t added = 0;
        std::uint32_t removed = 0;      // run out, or ZoneSetRemove
        std::uint32_t ringsDropped = 0; // rings the budget took
    };

    inline bool Live(Circle const& c, Ms now)
    {
        return now >= c.from && now < c.until;
    }

    inline bool Over(Circle const& c, Ms now)
    {
        return now >= c.until;
    }

    inline bool Inside(Circle const& c, float x, float y, float z, float zTolerance)
    {
        float const dx = x - c.x;
        float const dy = y - c.y;
        return std::fabs(z - c.z) <= zTolerance && dx * dx + dy * dy <= c.radius * c.radius;
    }

    // Inside a live circle now (the resolve pass, Contains, InZone conditions).
    inline bool ContainsLive(State const& s, float x, float y, float z, Ms now)
    {
        for (Circle const& c : s.circles)
            if (Live(c, now) && Inside(c, x, y, z, s.spec.zTolerance))
                return true;
        return false;
    }

    // The hot windows at a point: one [from, until] per circle not yet over that holds it.
    struct Window
    {
        Ms from{ 0 };
        Ms to{ 0 };
    };

    inline std::vector<Window> WindowsAt(State const& s, float x, float y, float z, Ms now)
    {
        std::vector<Window> out;
        for (Circle const& c : s.circles)
            if (!Over(c, now) && Inside(c, x, y, z, s.spec.zTolerance))
                out.push_back({ c.from, c.until });
        return out;
    }

    // A circle round every live circle (the resolve pass's search): its centre, radius and the height spread.
    struct Bound
    {
        bool any = false;
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
        float radius = 0.f;
        float zSpan = 0.f;      // the farthest live circle's |dz| from z
    };

    inline Bound LiveBound(State const& s, Ms now)
    {
        Bound b;
        float minX = 0.f, maxX = 0.f, minY = 0.f, maxY = 0.f, minZ = 0.f, maxZ = 0.f;
        for (Circle const& c : s.circles)
        {
            if (!Live(c, now))
                continue;
            if (!b.any)
            {
                minX = maxX = c.x;
                minY = maxY = c.y;
                minZ = maxZ = c.z;
                b.any = true;
                continue;
            }
            minX = std::min(minX, c.x);
            maxX = std::max(maxX, c.x);
            minY = std::min(minY, c.y);
            maxY = std::max(maxY, c.y);
            minZ = std::min(minZ, c.z);
            maxZ = std::max(maxZ, c.z);
        }
        if (!b.any)
            return b;
        b.x = (minX + maxX) * 0.5f;
        b.y = (minY + maxY) * 0.5f;
        b.z = (minZ + maxZ) * 0.5f;
        b.zSpan = (maxZ - minZ) * 0.5f;
        for (Circle const& c : s.circles)
            if (Live(c, now))
                b.radius = std::max(b.radius, std::hypot(c.x - b.x, c.y - b.y) + c.radius);
        return b;
    }

    // Drops the circles that are over; their rings (raw guids, non-zero) go to `rings` for despawning. Returns the
    // count dropped.
    inline std::size_t Prune(State& s, Ms now, std::vector<std::uint64_t>& rings)
    {
        std::size_t const before = s.circles.size();
        for (Circle const& c : s.circles)
            if (Over(c, now) && c.ring)
                rings.push_back(c.ring);
        s.circles.erase(std::remove_if(s.circles.begin(), s.circles.end(), [now](Circle const& c)
        {
            return Over(c, now);
        }), s.circles.end());
        std::size_t const n = before - s.circles.size();
        s.removed += static_cast<std::uint32_t>(n);
        return n;
    }

    // The circles a bot plans with: not over, edge within `reachYd` of (x, y) on the plane, nearest edge first, at most
    // `cap` (0: none). Indices into s.circles.
    inline std::vector<std::size_t> Nearest(State const& s, float x, float y, float reachYd, std::size_t cap, Ms now)
    {
        std::vector<std::pair<float, std::size_t>> near;
        for (std::size_t i = 0; i < s.circles.size(); ++i)
        {
            Circle const& c = s.circles[i];
            if (Over(c, now))
                continue;
            float const edge = std::hypot(c.x - x, c.y - y) - c.radius;
            if (edge <= reachYd)
                near.emplace_back(edge, i);
        }
        std::sort(near.begin(), near.end(), [&s](auto const& a, auto const& b)
        {
            if (a.first != b.first)
                return a.first < b.first;
            return s.circles[a.second].id < s.circles[b.second].id;
        });
        if (near.size() > cap)
            near.resize(cap);
        std::vector<std::size_t> out;
        out.reserve(near.size());
        for (auto const& n : near)
            out.push_back(n.second);
        return out;
    }

    // The bot hazards of a set (MechanicBotView): one Interval circle per Nearest circle, `marginYd` round it, all with
    // the set's mechanic id. Appended to `out`; the count added. `crossable` (Zul'Gurub BR-VJ; the view's
    // ViewRules::CrossableByDefault since bot-pool-crossing A, never a lethal set): each circle is a standing zone a
    // bot keeps out of but may route through at a cost when no clean way exists (Solver::Hazard::crossable). Off
    // unless the caller passes it.
    inline std::size_t Hazards(State const& s, std::uint32_t mechanicId, float x, float y, float reachYd,
        std::size_t cap, float marginYd, Ms now, std::vector<Solver::Hazard>& out, bool crossable = false)
    {
        std::vector<std::size_t> const picked = Nearest(s, x, y, reachYd, cap, now);
        for (std::size_t i : picked)
        {
            Circle const& c = s.circles[i];
            Solver::Hazard h;
            h.id = mechanicId;
            h.shape = Shape::Circle(c.radius);
            h.shape.zTolerance = s.spec.zTolerance;
            h.poses.push_back({ c.x, c.y, c.z, 0.f });
            h.marginYd = marginYd;
            h.timing = Solver::MakeInterval(c.from, c.until >= kForever ? Solver::kForever : c.until);
            h.crossable = crossable;
            out.push_back(std::move(h));
        }
        return picked.size();
    }

    // ----------------------------------------------------------------------------------------------------------------
    // The ring budget (§7 #3 A): BossMechanics.Telegraph.ZoneSetMarkerBudget rings per map, over every set on it
    // ----------------------------------------------------------------------------------------------------------------

    struct RingRef
    {
        std::uint32_t mechanicId = 0;
        std::uint32_t circleId = 0;
        Ms addedAt{ 0 };
    };

    // Which drawn rings go so that `incoming` new rings fit under `budget`: the oldest first (added earlier, then the
    // lower mechanic and circle id). Returns them; when `incoming` alone is over the budget every drawn ring goes (and
    // the caller draws only the budget's worth of the new ones).
    inline std::vector<RingRef> RingsToDrop(std::vector<RingRef> drawn, std::size_t budget, std::size_t incoming)
    {
        std::vector<RingRef> out;
        if (drawn.size() + incoming <= budget)
            return out;
        std::sort(drawn.begin(), drawn.end(), [](RingRef const& a, RingRef const& b)
        {
            return std::tie(a.addedAt, a.mechanicId, a.circleId) < std::tie(b.addedAt, b.mechanicId, b.circleId);
        });
        std::size_t const over = std::min(drawn.size(), drawn.size() + incoming - budget);
        out.assign(drawn.begin(), drawn.begin() + static_cast<std::ptrdiff_t>(over));
        return out;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Per-map ring budgets (Zul'Gurub GAP-1, user ruling 2026-12-03): BossMechanics.Telegraph.ZoneSetMarkerBudget.Maps,
    // "map:budget" pairs separated by spaces (default "309:300": Jeklik's fire and wake). A map not listed uses
    // ZoneSetMarkerBudget.
    // ----------------------------------------------------------------------------------------------------------------

    constexpr char const* kDefaultBudgetMaps = "309:300";
    constexpr std::uint32_t kMaxRingBudget = 2000;

    struct MapBudget
    {
        std::uint32_t mapId = 0;
        std::uint32_t budget = 0;
    };

    // Parses `text` into `out` (a later pair for the same map replaces the earlier). False with `err` set on a
    // malformed pair or a budget above kMaxRingBudget; `out` is then left empty. An empty text is no pair (true).
    inline bool ParseBudgetMaps(std::string const& text, std::vector<MapBudget>& out, std::string& err)
    {
        out.clear();
        std::size_t i = 0;
        while (i < text.size())
        {
            while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == ','))
                ++i;
            if (i >= text.size())
                break;
            std::size_t const end = text.find_first_of(" \t,", i);
            std::string const pair = text.substr(i, end == std::string::npos ? std::string::npos : end - i);
            i = end == std::string::npos ? text.size() : end;
            std::size_t const colon = pair.find(':');
            auto digits = [](std::string const& t)
            {
                return !t.empty() && t.size() <= 9 && t.find_first_not_of("0123456789") == std::string::npos;
            };
            std::string const map = colon == std::string::npos ? std::string() : pair.substr(0, colon);
            std::string const budget = colon == std::string::npos ? std::string() : pair.substr(colon + 1);
            if (!digits(map) || !digits(budget))
            {
                err = "'" + pair + "' is not map:budget";
                out.clear();
                return false;
            }
            MapBudget b{ std::uint32_t(std::stoul(map)), std::uint32_t(std::stoul(budget)) };
            if (b.budget > kMaxRingBudget)
            {
                err = "'" + pair + "' is over " + std::to_string(kMaxRingBudget);
                out.clear();
                return false;
            }
            out.erase(std::remove_if(out.begin(), out.end(), [&b](MapBudget const& x) { return x.mapId == b.mapId; }),
                out.end());
            out.push_back(b);
        }
        return true;
    }

    // The ring budget of `mapId`: its pair's, else `fallback`.
    inline std::size_t BudgetFor(std::vector<MapBudget> const& maps, std::uint32_t mapId, std::size_t fallback)
    {
        for (MapBudget const& b : maps)
            if (b.mapId == mapId)
                return b.budget;
        return fallback;
    }

    // Adds a circle (no ring yet: the registry draws it). Returns its id (0: refused, radius below kMinRadiusYd or not
    // finite). `until` kForever: until removed.
    inline std::uint32_t Add(State& s, float x, float y, float z, float radius, Ms now, Ms from, Ms until)
    {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(radius)
            || radius < kMinRadiusYd)
            return 0;
        Circle c;
        c.id = s.nextId++;
        if (!s.nextId)
            s.nextId = 1;
        c.x = x;
        c.y = y;
        c.z = z;
        c.radius = radius;
        c.addedAt = now;
        c.from = std::max(from, now);
        c.until = std::max(until, c.from);
        s.circles.push_back(c);
        ++s.added;
        return c.id;
    }

    inline Circle* Find(State& s, std::uint32_t id)
    {
        for (Circle& c : s.circles)
            if (c.id == id)
                return &c;
        return nullptr;
    }

    inline std::size_t LiveCount(State const& s, Ms now)
    {
        return static_cast<std::size_t>(std::count_if(s.circles.begin(), s.circles.end(), [now](Circle const& c)
        {
            return Live(c, now);
        }));
    }
}

#endif
