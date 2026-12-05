/*
 * mod-boss-mechanics: the search sweep (Zul'Gurub BM-Z2, HANDOFF §3.2.4 and §7 #8 A; Arlokk's hunt AR2, gap F18).
 *
 * Something hides (a unit, or a fixed point for the drills) and the raid must find it: any player who comes within
 * Spec::findYd of it finds it. The script publishes search points over the room (GridPoints covers a polygon at
 * CoverSpacing); the registry splits them into one walking route per searcher (Plan: greedy on the earliest finish,
 * so the last searcher home sets the pace), marks a point searched once any player passes within Spec::sweptYd of it
 * (Sweep, on the segment walked since the last check, so a runner passing through counts), re-plans when a searcher
 * runs out of points while another has spare ones or a searcher stalls (NeedsReplan), and judges the finds
 * (FinderOf). Bots read their own route only (GoalOf), never the hidden unit, so the sweep is honest (SPEC ruling 101,
 * HANDOFF §7 #8 A): the bot that finds her is whoever walks past.
 *
 * Coverage: a square grid of spacing s leaves every floor spot within s / sqrt(2) of a point, and a searcher that
 * sweeps a point passes within sweptYd of it, so every spot is found when s / sqrt(2) + sweptYd <= findYd. Near the
 * outline the grid point of a cell can fall outside the room; GridPoints then adds the cell's point moved inside
 * (EdgePoint). CoverSpacing keeps a margin under the bound for those (tests/zg_bmz2_test.cpp checks the plaza).
 *
 * Pure header: no AzerothCore includes (tests/zg_bmz2_test.cpp compiles it with the host compiler).
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_SEARCH_H
#define MOD_BOSS_MECHANICS_MECHANIC_SEARCH_H

#include "MechanicDropSpot.h"
#include "MechanicGeometry.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace BossMechanics::Searches
{
    using Ms = std::chrono::milliseconds;

    constexpr float kInf = std::numeric_limits<float>::infinity();

    // AR2: a player within 8 yd of her finds her.
    constexpr float kDefaultFindYd = 8.f;
    // A point is searched once a player passes within this (the bots' region round it is this wide, so a bot that
    // arrives has searched it).
    constexpr float kDefaultSweptYd = 2.f;
    constexpr float kMinSweptYd = 0.5f;
    constexpr float kMinFindYd = 1.f;
    // The registry's sweep, stall and find check runs this often (the spec's own check is every 0.5 s; a quarter
    // second keeps a runner's segments short).
    constexpr Ms kDefaultCheck{ 250 };
    constexpr Ms kMinCheck{ 100 };
    // Points and hidden things one search holds: the plaza (3,426 sq yd) at 7.8 yd spacing is about 60 points;
    // Arlokk plus 4 clones at 40 is 5 hidden.
    constexpr std::size_t kMaxPoints = 256;
    constexpr std::size_t kMaxHidden = 8;
    constexpr float kDefaultZToleranceYd = 6.f;
    // The planner's walking speed (a player's run speed, 7 yd/s).
    constexpr float kPlanSpeedYdS = 7.f;
    // At most one re-plan this often (a plan is O(points^2) at worst: 256 points, about 65,000 steps).
    constexpr Ms kReplanEvery{ 500 };
    // A searcher that got no closer than kStallProgressYd to its point for kStallAfter is stalled (a human who does
    // not search, a bot rooted or dodging): its points go to the others at the next plan, and it plans as if it
    // started kStallPenalty late.
    constexpr Ms kStallAfter{ 3000 };
    constexpr float kStallProgressYd = 1.f;
    constexpr Ms kStallPenalty{ 30000 };
    // GridPoints: points stand this far inside the outline (a bot's region of sweptYd fits on the floor).
    constexpr float kGridInsetYd = 1.5f;
    // CoverSpacing: this share of the square-grid bound sqrt(2) * (findYd - sweptYd) (the outline's moved points sit
    // a little off the grid).
    constexpr float kCoverShare = 0.92f;

    // The grid spacing that finds anything within the room: sqrt(2) * (findYd - sweptYd) * kCoverShare, at least 1 yd.
    // findYd 8, sweptYd 2: 7.8 yd.
    inline float CoverSpacing(float findYd = kDefaultFindYd, float sweptYd = kDefaultSweptYd)
    {
        return std::max(1.f, std::sqrt(2.f) * (findYd - sweptYd) * kCoverShare);
    }

    // Signed distance from p to a polygon's outline on the plane: positive inside, negative outside.
    inline float OutlineDistance(std::vector<Geo::Vec3> const& room, Geo::Vec3 const& p)
    {
        float best = kInf;
        for (std::size_t i = 0; i < room.size(); ++i)
            best = std::min(best, DropSpot::SegmentDistance(p, room[i], room[(i + 1) % room.size()]));
        return DropSpot::InsidePolygon(room, p) ? best : -best;
    }

    // The point `inset` yd inside the outline nearest p (from p's nearest outline point, along the inward way);
    // false when that lands less than `inset` - 0.05 yd inside (a sharp corner).
    inline bool EdgePoint(std::vector<Geo::Vec3> const& room, Geo::Vec3 const& p, float inset, Geo::Vec3& out)
    {
        float best = kInf;
        for (std::size_t i = 0; i < room.size(); ++i)
        {
            Geo::Vec3 const& a = room[i];
            Geo::Vec3 const& b = room[(i + 1) % room.size()];
            float const vx = b.x - a.x;
            float const vy = b.y - a.y;
            float const l2 = vx * vx + vy * vy;
            float u = l2 > 0.f ? ((p.x - a.x) * vx + (p.y - a.y) * vy) / l2 : 0.f;
            u = std::clamp(u, 0.f, 1.f);
            Geo::Vec3 const c{ a.x + u * vx, a.y + u * vy, p.z };
            float const d = Geo::Dist2d(c.x, c.y, p.x, p.y);
            if (d < best)
            {
                best = d;
                // The inward normal of this edge (left of a->b, flipped when that side is outside).
                float const len = std::sqrt(l2);
                if (len > 1e-4f)
                {
                    float nx = -vy / len;
                    float ny = vx / len;
                    Geo::Vec3 const probe{ c.x + nx * 0.25f, c.y + ny * 0.25f, p.z };
                    if (!DropSpot::InsidePolygon(room, probe))
                    {
                        nx = -nx;
                        ny = -ny;
                    }
                    out = { c.x + nx * inset, c.y + ny * inset, p.z };
                }
            }
        }
        if (!std::isfinite(best))
            return false;
        return OutlineDistance(room, out) >= inset - 0.05f;
    }

    // The point `inset` yd from both edges at a convex corner (on the inward bisector, at most `limit` from the
    // corner); false at a reflex corner or when it is not that far inside.
    inline bool CornerPoint(std::vector<Geo::Vec3> const& room, std::size_t i, float inset, float limit,
        Geo::Vec3& out)
    {
        std::size_t const n = room.size();
        Geo::Vec3 const& v = room[i];
        Geo::Vec3 const& a = room[(i + n - 1) % n];
        Geo::Vec3 const& b = room[(i + 1) % n];
        float const la = Geo::Dist2d(v.x, v.y, a.x, a.y);
        float const lb = Geo::Dist2d(v.x, v.y, b.x, b.y);
        if (la < 1e-3f || lb < 1e-3f)
            return false;
        float const ux = (a.x - v.x) / la + (b.x - v.x) / lb;
        float const uy = (a.y - v.y) / la + (b.y - v.y) / lb;
        float const ul = std::hypot(ux, uy);
        if (ul < 1e-4f)
            return false;
        float const cosAngle = ((a.x - v.x) * (b.x - v.x) + (a.y - v.y) * (b.y - v.y)) / (la * lb);
        float const half = std::acos(std::clamp(cosAngle, -1.f, 1.f)) * 0.5f;
        float const along = std::min(inset / std::max(std::sin(half), 0.05f), limit);
        out = { v.x + ux / ul * along, v.y + uy / ul * along, v.z };
        return OutlineDistance(room, out) >= std::min(inset, along * std::sin(half)) - 0.05f;
    }

    // Search points over a room (a polygon of 3+ points on the plane, its z the points' z): a grid `spacing` apart,
    // centered on the room's bounding box, keeping the points at least `inset` inside the outline; then, for a cell
    // whose grid point falls outside (or too near the wall) but that may hold floor (the point within spacing /
    // sqrt(2) of the outline), its EdgePoint, and each convex corner's point (CornerPoint, a sharp tip the grid
    // misses), each unless a kept point lies within half a spacing. At most `cap` points (the first ones in that
    // order). The script drops points the floor does not hold (a pillar) and snaps z to the ground.
    inline std::vector<Geo::Vec3> GridPoints(std::vector<Geo::Vec3> const& room, float spacing,
        float inset = kGridInsetYd, std::size_t cap = kMaxPoints)
    {
        std::vector<Geo::Vec3> out;
        if (room.size() < 3 || !(spacing >= 1.f) || !(inset >= 0.f))
            return out;
        float minX = kInf;
        float minY = kInf;
        float maxX = -kInf;
        float maxY = -kInf;
        float z = 0.f;
        for (Geo::Vec3 const& v : room)
        {
            minX = std::min(minX, v.x);
            minY = std::min(minY, v.y);
            maxX = std::max(maxX, v.x);
            maxY = std::max(maxY, v.y);
            z += v.z;
        }
        z /= static_cast<float>(room.size());
        int const nx = static_cast<int>(std::floor((maxX - minX) / spacing));
        int const ny = static_cast<int>(std::floor((maxY - minY) / spacing));
        float const x0 = (minX + maxX) * 0.5f - static_cast<float>(nx) * spacing * 0.5f;
        float const y0 = (minY + maxY) * 0.5f - static_cast<float>(ny) * spacing * 0.5f;
        float const reach = spacing * 0.7072f;
        std::vector<Geo::Vec3> edge;
        for (int j = -1; j <= ny + 1; ++j)
            for (int i = -1; i <= nx + 1; ++i)
            {
                Geo::Vec3 const p{ x0 + static_cast<float>(i) * spacing, y0 + static_cast<float>(j) * spacing, z };
                float const d = OutlineDistance(room, p);
                if (d >= inset)
                    out.push_back(p);
                else if (d > -reach)
                    edge.push_back(p);
            }
        auto add = [&out, spacing](Geo::Vec3 const& q)
        {
            bool const near = std::any_of(out.begin(), out.end(), [&q, spacing](Geo::Vec3 const& k)
            {
                return Geo::Dist2d(k.x, k.y, q.x, q.y) < spacing * 0.5f;
            });
            if (!near)
                out.push_back(q);
        };
        for (Geo::Vec3 const& p : edge)
        {
            Geo::Vec3 q;
            if (EdgePoint(room, p, inset, q))
                add(q);
        }
        for (std::size_t i = 0; i < room.size(); ++i)
        {
            Geo::Vec3 q;
            if (CornerPoint(room, i, inset, reach, q))
                add(q);
        }
        if (out.size() > cap)
            out.resize(cap);
        return out;
    }

    // What the script publishes (Mechanic::Search). Guids are raw values (ObjectGuid::GetRawValue).
    struct Spec
    {
        std::vector<Geo::Vec3> points;              // the search points (the registry keeps the first kMaxPoints)
        std::vector<std::uint64_t> hiddenUnits;     // units to find, read live (Arlokk, the clones)
        std::vector<Geo::Vec3> hiddenPoints;        // fixed spots to find (the drills' stand-in)
        std::vector<std::uint64_t> searchers;       // who walks routes; empty: every eligible candidate
        float findYd = kDefaultFindYd;
        float sweptYd = kDefaultSweptYd;
        float zToleranceYd = kDefaultZToleranceYd;
        Ms check = kDefaultCheck;
        // Players a live Screen of the same owner lists do not search (the hard mode's screen stays on the Mark).
        bool exceptScreens = false;
        // Called once per find, inside the registry's tick (keep it short: set a flag, act in UpdateAI). `hidden` is
        // the unit's raw guid, or 0 for a hidden point; `index` the hidden thing's place (units first, then points).
        std::function<void(std::uint64_t hidden, std::uint32_t index, std::uint64_t finder)> onFound;

        Spec& Point(Geo::Vec3 const& p) { points.push_back(p); return *this; }
        Spec& Points(std::vector<Geo::Vec3> const& ps)
        {
            points.insert(points.end(), ps.begin(), ps.end());
            return *this;
        }
        Spec& HideUnit(std::uint64_t raw) { hiddenUnits.push_back(raw); return *this; }
        Spec& HideAt(Geo::Vec3 const& p) { hiddenPoints.push_back(p); return *this; }
        Spec& AddSearcher(std::uint64_t raw) { searchers.push_back(raw); return *this; }
        Spec& FindYd(float yd) { findYd = yd; return *this; }
        Spec& SweptYd(float yd) { sweptYd = yd; return *this; }
        Spec& ZTolerance(float yd) { zToleranceYd = yd; return *this; }
        Spec& Check(Ms every) { check = every; return *this; }
        Spec& ExceptScreens() { exceptScreens = true; return *this; }
        Spec& OnFound(std::function<void(std::uint64_t, std::uint32_t, std::uint64_t)> fn)
        {
            onFound = std::move(fn);
            return *this;
        }
    };

    // The spec as the registry keeps it: sizes clamped, points capped. False: nothing to find or nowhere to look.
    inline bool Normalize(Spec& s)
    {
        if (s.points.size() > kMaxPoints)
            s.points.resize(kMaxPoints);
        std::size_t const hidden = s.hiddenUnits.size() + s.hiddenPoints.size();
        if (hidden > kMaxHidden)
        {
            std::size_t const keepUnits = std::min(s.hiddenUnits.size(), kMaxHidden);
            s.hiddenUnits.resize(keepUnits);
            s.hiddenPoints.resize(kMaxHidden - keepUnits);
        }
        s.findYd = std::max(s.findYd, kMinFindYd);
        s.sweptYd = std::clamp(s.sweptYd, kMinSweptYd, s.findYd);
        s.zToleranceYd = std::max(s.zToleranceYd, 0.5f);
        s.check = std::max(s.check, kMinCheck);
        std::sort(s.searchers.begin(), s.searchers.end());
        s.searchers.erase(std::unique(s.searchers.begin(), s.searchers.end()), s.searchers.end());
        return !s.points.empty() && (s.hiddenUnits.size() + s.hiddenPoints.size()) > 0;
    }

    struct Searcher
    {
        std::uint64_t guid = 0;
        std::vector<std::uint16_t> route;   // point indices in walking order (swept ones are skipped)
        std::int32_t last = -1;             // the last point it swept itself (held once its route is done)
        std::int32_t watched = -1;          // the stall clock's point
        float bestYd = kInf;                // ... the closest it came to it
        Ms progressAt{ 0 };
        bool stalled = false;
        Geo::Vec3 stallAt;                  // where it stood when it stalled (F-b: the stall holds until it moves)
    };

    struct Find
    {
        std::uint32_t index = 0;            // the hidden thing (units first, then points)
        std::uint64_t finder = 0;
        Ms at{ 0 };
    };

    struct State
    {
        Spec spec;
        std::vector<std::uint8_t> swept;            // per point
        std::vector<Searcher> searchers;            // sorted by guid
        std::map<std::uint64_t, Geo::Vec3> trails;  // each player's position at the last check (sweep and find)
        std::vector<std::uint8_t> found;            // per hidden thing
        std::vector<Find> finds;
        bool opened = false;
        bool planDirty = true;
        Ms nextCheck{ 0 };
        Ms lastPlanAt{ 0 };
        std::uint32_t plans = 0;
        std::uint32_t sweptCount = 0;
        std::uint32_t stalls = 0;           // searchers that went stalled (each time)
    };

    inline std::size_t HiddenCount(Spec const& s)
    {
        return s.hiddenUnits.size() + s.hiddenPoints.size();
    }

    // A fresh state for a normalized spec.
    inline State Make(Spec spec)
    {
        State st;
        st.swept.assign(spec.points.size(), 0);
        st.found.assign(HiddenCount(spec), 0);
        st.spec = std::move(spec);
        return st;
    }

    inline bool AllFound(State const& s)
    {
        return !s.found.empty() && std::all_of(s.found.begin(), s.found.end(), [](std::uint8_t f) { return f != 0; });
    }

    inline std::size_t FoundCount(State const& s)
    {
        return static_cast<std::size_t>(std::count(s.found.begin(), s.found.end(), std::uint8_t(1)));
    }

    inline Searcher const* FindSearcher(State const& s, std::uint64_t guid)
    {
        auto it = std::lower_bound(s.searchers.begin(), s.searchers.end(), guid,
            [](Searcher const& r, std::uint64_t g) { return r.guid < g; });
        return it != s.searchers.end() && it->guid == guid ? &*it : nullptr;
    }

    // The first point of the route nobody has searched yet (-1: none left).
    inline std::int32_t CurrentOf(State const& s, Searcher const& r)
    {
        for (std::uint16_t i : r.route)
            if (i < s.swept.size() && !s.swept[i])
                return i;
        return -1;
    }

    inline std::size_t Unswept(State const& s, Searcher const& r)
    {
        std::size_t n = 0;
        for (std::uint16_t i : r.route)
            if (i < s.swept.size() && !s.swept[i])
                ++n;
        return n;
    }

    // Brings the searchers in line with `roster` (sorted, unique raw guids): new ones join with no route, gone ones
    // leave (their points are planned again). True when it changed (the plan is then dirty).
    inline bool SyncRoster(State& s, std::vector<std::uint64_t> const& roster)
    {
        bool same = roster.size() == s.searchers.size();
        for (std::size_t i = 0; same && i < roster.size(); ++i)
            same = roster[i] == s.searchers[i].guid;
        if (same)
            return false;
        std::vector<Searcher> next;
        next.reserve(roster.size());
        for (std::uint64_t g : roster)
        {
            if (Searcher const* old = FindSearcher(s, g))
                next.push_back(*old);
            else
            {
                Searcher r;
                r.guid = g;
                next.push_back(r);
            }
        }
        s.searchers = std::move(next);
        s.planDirty = true;
        return true;
    }

    // Splits the unswept points into routes, one per searcher (`at[i]` = searcher i's position). A searcher that is
    // not stalled keeps its current point first; then, over and over, the searcher that would finish its next point
    // earliest (its route's time so far plus the walk from its route's end to its nearest open point) takes that
    // point (ties: the lower searcher, then the lower point). A stalled searcher keeps nothing and starts
    // kStallPenalty late. Deterministic.
    // Returns whether any route changed (the registry bumps its revision only then).
    inline bool Plan(State& s, std::vector<Geo::Vec3> const& at, Ms now, float speedYdS = kPlanSpeedYdS)
    {
        std::size_t const n = s.searchers.size();
        std::size_t const np = s.spec.points.size();
        s.planDirty = false;
        s.lastPlanAt = now;
        ++s.plans;
        if (!n || at.size() != n)
            return false;
        // The routes' unswept points before (a plan that only drops searched points changes nothing).
        auto unswept = [&s](std::vector<std::uint16_t> const& route)
        {
            std::vector<std::uint16_t> out;
            for (std::uint16_t p : route)
                if (p < s.swept.size() && !s.swept[p])
                    out.push_back(p);
            return out;
        };
        std::vector<std::vector<std::uint16_t>> before;
        before.reserve(n);
        for (Searcher const& r : s.searchers)
            before.push_back(unswept(r.route));
        float const speed = std::max(speedYdS, 0.1f);
        std::vector<std::uint8_t> open(np, 0);
        for (std::size_t p = 0; p < np; ++p)
            open[p] = s.swept[p] ? 0 : 1;
        std::vector<float> t(n, 0.f);
        std::vector<Geo::Vec3> end(at);
        for (std::size_t i = 0; i < n; ++i)
        {
            Searcher& r = s.searchers[i];
            std::int32_t const cur = r.stalled ? -1 : CurrentOf(s, r);
            r.route.clear();
            if (r.stalled)
                t[i] = std::chrono::duration<float>(kStallPenalty).count();
            if (cur >= 0 && open[cur])
            {
                Geo::Vec3 const& p = s.spec.points[cur];
                r.route.push_back(static_cast<std::uint16_t>(cur));
                open[cur] = 0;
                t[i] = Geo::Dist2d(at[i].x, at[i].y, p.x, p.y) / speed;
                end[i] = p;
            }
        }
        std::vector<std::int32_t> bestP(n, -1);
        std::vector<float> bestD(n, kInf);
        auto nearest = [&](std::size_t i)
        {
            bestP[i] = -1;
            bestD[i] = kInf;
            for (std::size_t p = 0; p < np; ++p)
            {
                if (!open[p])
                    continue;
                float const d = Geo::Dist2d(end[i].x, end[i].y, s.spec.points[p].x, s.spec.points[p].y);
                if (d < bestD[i])
                {
                    bestD[i] = d;
                    bestP[i] = static_cast<std::int32_t>(p);
                }
            }
        };
        for (std::size_t i = 0; i < n; ++i)
            nearest(i);
        while (true)
        {
            std::size_t who = n;
            float finish = kInf;
            for (std::size_t i = 0; i < n; ++i)
            {
                if (bestP[i] < 0)
                    continue;
                float const f = t[i] + bestD[i] / speed;
                if (f < finish)
                {
                    finish = f;
                    who = i;
                }
            }
            if (who == n)
                break;
            std::int32_t const p = bestP[who];
            open[p] = 0;
            s.searchers[who].route.push_back(static_cast<std::uint16_t>(p));
            t[who] = finish;
            end[who] = s.spec.points[p];
            for (std::size_t i = 0; i < n; ++i)
                if (i == who || bestP[i] == p)
                    nearest(i);
        }
        for (std::size_t i = 0; i < n; ++i)
            if (unswept(s.searchers[i].route) != before[i])
                return true;
        return false;
    }

    // The latest planned finish (seconds from the plan, straight walks at `speedYdS`): the sweep's expected length.
    inline float PlannedSeconds(State const& s, std::vector<Geo::Vec3> const& at, float speedYdS = kPlanSpeedYdS)
    {
        float worst = 0.f;
        float const speed = std::max(speedYdS, 0.1f);
        for (std::size_t i = 0; i < s.searchers.size() && i < at.size(); ++i)
        {
            Geo::Vec3 from = at[i];
            float t = 0.f;
            for (std::uint16_t p : s.searchers[i].route)
            {
                Geo::Vec3 const& q = s.spec.points[p];
                t += Geo::Dist2d(from.x, from.y, q.x, q.y) / speed;
                from = q;
            }
            worst = std::max(worst, t);
        }
        return worst;
    }

    // A walk from `from` to `to` passes within `yd` of p (on the plane; height within `zTol` of either end).
    inline bool Passes(Geo::Vec3 const& p, Geo::Vec3 const& from, Geo::Vec3 const& to, float yd, float zTol)
    {
        if (std::min(std::fabs(p.z - from.z), std::fabs(p.z - to.z)) > zTol)
            return false;
        return DropSpot::SegmentDistance(p, from, to) <= yd;
    }

    // Marks the points a walk from `from` to `to` passes within sweptYd of; `who`'s `last` follows the last of them
    // (a searcher, or 0 / anyone else: only the points). Returns how many it searched first.
    inline std::uint32_t Sweep(State& s, std::uint64_t who, Geo::Vec3 const& from, Geo::Vec3 const& to)
    {
        std::uint32_t n = 0;
        std::int32_t lastHere = -1;
        float lastAlong = -1.f;
        for (std::size_t i = 0; i < s.spec.points.size(); ++i)
        {
            Geo::Vec3 const& p = s.spec.points[i];
            if (!Passes(p, from, to, s.spec.sweptYd, s.spec.zToleranceYd))
                continue;
            // The point the walk reached last: the farthest along it.
            float const along = (p.x - from.x) * (to.x - from.x) + (p.y - from.y) * (to.y - from.y);
            if (along >= lastAlong)
            {
                lastAlong = along;
                lastHere = static_cast<std::int32_t>(i);
            }
            if (s.swept[i])
                continue;
            s.swept[i] = 1;
            ++n;
        }
        s.sweptCount += n;
        if (lastHere >= 0 && who)
        {
            auto it = std::lower_bound(s.searchers.begin(), s.searchers.end(), who,
                [](Searcher const& r, std::uint64_t g) { return r.guid < g; });
            if (it != s.searchers.end() && it->guid == who)
                it->last = lastHere;
        }
        return n;
    }

    // One player's walk since the last check (from = to on the first check).
    struct Walker
    {
        std::uint64_t guid = 0;
        Geo::Vec3 from;
        Geo::Vec3 to;
    };

    // Who finds what hides at `hidden`: the walker whose walk passes nearest it, within findYd (ties: the lower guid);
    // 0 when nobody does.
    inline std::uint64_t FinderOf(Geo::Vec3 const& hidden, std::vector<Walker> const& walkers, float findYd, float zTol)
    {
        std::uint64_t best = 0;
        float bestD = kInf;
        for (Walker const& w : walkers)
        {
            if (std::min(std::fabs(hidden.z - w.from.z), std::fabs(hidden.z - w.to.z)) > zTol)
                continue;
            float const d = DropSpot::SegmentDistance(hidden, w.from, w.to);
            if (d > findYd)
                continue;
            if (d < bestD || (d == bestD && w.guid < best))
            {
                bestD = d;
                best = w.guid;
            }
        }
        return best;
    }

    // The stall clock of searcher `r` standing at `at` now (call once per check). F-b (R-FW m5): a stall is sticky
    // until the searcher moves more than kStallProgressYd from where it stalled, so a human who never moves keeps the
    // kStallPenalty start in Plan and is not handed fresh points (and re-planned away again) every few seconds.
    inline void TrackStall(State& s, Searcher& r, Geo::Vec3 const& at, Ms now)
    {
        if (r.stalled)
        {
            if (Geo::Dist2d(at.x, at.y, r.stallAt.x, r.stallAt.y) <= kStallProgressYd)
                return;
            r.stalled = false;
            r.watched = -1;                 // it moves again: the clock restarts at its current point
        }
        std::int32_t const cur = CurrentOf(s, r);
        if (cur < 0)
        {
            r.watched = -1;
            return;
        }
        Geo::Vec3 const& p = s.spec.points[cur];
        float const d = Geo::Dist2d(at.x, at.y, p.x, p.y);
        if (cur != r.watched)
        {
            r.watched = cur;
            r.bestYd = d;
            r.progressAt = now;
            r.stalled = false;
            return;
        }
        if (d < r.bestYd - kStallProgressYd)
        {
            r.bestYd = d;
            r.progressAt = now;
        }
        bool const was = r.stalled;
        r.stalled = now - r.progressAt >= kStallAfter;
        if (r.stalled && !was)
        {
            ++s.stalls;
            r.stallAt = at;
        }
    }

    // A plan is due: the roster changed, or (no plan within kReplanEvery) a searcher with nothing left to search
    // while another has a spare point beyond its current one, or a stalled searcher still holding points while
    // another can take them.
    inline bool NeedsReplan(State const& s, Ms now)
    {
        if (s.planDirty)
            return true;
        if (now - s.lastPlanAt < kReplanEvery)
            return false;
        bool idle = false;
        bool spare = false;
        bool stuck = false;
        bool free = false;
        for (Searcher const& r : s.searchers)
        {
            std::size_t const left = Unswept(s, r);
            if (!left && !r.stalled)
                idle = true;
            if (left >= 2)
                spare = true;
            if (r.stalled && left)
                stuck = true;
            if (!r.stalled)
                free = true;
        }
        return (idle && spare) || (stuck && free);
    }

    // The bot side: the point searcher `guid` standing at `bot` walks to now (an index into spec.points), or -1 when
    // it has none. Its route's first point nobody searched yet that it is not already standing on (within sweptYd:
    // the registry marks it at its next check); with none left, the last of those it stands on, else the last point
    // it searched itself (it holds there: "bots stay spread on their search points", SPEC Arlokk Bots).
    inline std::int32_t GoalOf(State const& s, std::uint64_t guid, Geo::Vec3 const& bot)
    {
        Searcher const* r = FindSearcher(s, guid);
        if (!r || !s.opened)
            return -1;
        std::int32_t here = -1;
        for (std::uint16_t i : r->route)
        {
            if (i >= s.swept.size() || s.swept[i])
                continue;
            Geo::Vec3 const& p = s.spec.points[i];
            if (Passes(p, bot, bot, s.spec.sweptYd, s.spec.zToleranceYd))
            {
                here = i;
                continue;
            }
            return i;
        }
        return here >= 0 ? here : r->last;
    }

    // `.mech list`: one line.
    inline std::string Describe(State const& s)
    {
        std::size_t stalled = 0;
        for (Searcher const& r : s.searchers)
            if (r.stalled)
                ++stalled;
        std::string out = "search: ";
        out += std::to_string(s.sweptCount) + " of " + std::to_string(s.spec.points.size()) + " point(s) searched, ";
        out += std::to_string(FoundCount(s)) + " of " + std::to_string(s.found.size()) + " found, ";
        out += std::to_string(s.searchers.size()) + " searcher(s) (" + std::to_string(stalled) + " stalled), ";
        out += std::to_string(s.plans) + " plan(s)";
        return out;
    }
}

#endif
