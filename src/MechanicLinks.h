/*
 * mod-boss-mechanics: hop links between navmesh islands (Blackfathom Deeps build BM-B1, F17; ruling 12, rule 101).
 *
 * Some fights stand on islands the navmesh does not link: Baron Aquanis's three rocks in Blackfathom Deeps' first
 * pool are separate mesh components (NAVMESH-REPORT 5.1), so the path oracle refuses any spot on another rock ("a
 * blind line over a pit to an island", MechanicBotView.h) and a bot on a flooded rock had nowhere to go. A hop link is
 * one jump between two islands, one direction: a take-off and a landing captured in game, the take-off's heading and a
 * run-up behind it. Every link here needs full run speed (the user's 2026-12-11 captures: a standing jump falls
 * short), so the bot walks to the run-up's start (Approach), runs to the take-off and jumps there at its run speed (a
 * server MoveJump); a slowed, rooted or swimming bot is refused.
 *
 * The bot side (MechanicBotView.cpp NavOracle, MechanicBotBrain.cpp StepLinkHop): the oracle of a solve offers a spot
 * on another island through the links (Route: fewest hops), as one path [walk to the approach, the run-up, the jump,
 * walk on], and the brain finds the jumps in its plan's path (HopLegs) and flies them. Nothing for a boss script to
 * call: the tables below are keyed by map id (ForMap), and BossMechanics.Bots.Links.Enable turns them all off.
 *
 * Pure header: no AzerothCore includes (tests/blackfathom_deeps_bmb1_test.cpp compiles it with the host compiler).
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_LINKS_H
#define MOD_BOSS_MECHANICS_MECHANIC_LINKS_H

#include "MechanicGeometry.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace BossMechanics::Links
{
    // Movement::gravity (MovementUtil.cpp), as MechanicJump.h: MoveJump's apex is speedZ^2 / (2 g).
    constexpr float kGravity = 19.29110527038574f;
    // A player's run speed (baseMoveSpeed[MOVE_RUN]): the speed the links were captured at.
    constexpr float kFullRunSpeed = 7.f;
    // A bot runs the jump only at this share of full run speed or more (Unit::GetSpeedRate(MOVE_RUN)): any real slow
    // (Baron's Frostbolt halves it) is refused; rounding and a bot's own speed buffs are not.
    constexpr float kMinRunRate = 0.95f;
    // The run-up: the approach stands this far behind the take-off on its heading.
    constexpr float kRunUpYd = 3.f;
    // The jump's apex over the take-off height (a player's jump: about 1.6 yd).
    constexpr float kApexYd = 1.6f;
    // The bot launches once within this of the take-off (its run-up spline may stop just short of it).
    constexpr float kTakeoffYd = 1.f;
    // Two path points are the same point within this (HopLegs: the oracle copies the link's points into the path).
    constexpr float kSamePointYd = 0.05f;
    // The most hops one route may take (the rocks need two: ridge to big island goes through the small island).
    constexpr std::uint32_t kMaxHops = 3;
    constexpr std::uint8_t kNoIsland = 0;

    // One island: an x/y box and a z band (the rock's top; the water under it is not the island).
    struct Island
    {
        std::uint8_t id = kNoIsland;
        char const* name = "";
        float minX = 0.f, minY = 0.f, maxX = 0.f, maxY = 0.f;
        float zMin = 0.f, zMax = 0.f;

        bool Holds(Geo::Vec3 const& p) const
        {
            return p.x >= minX && p.x <= maxX && p.y >= minY && p.y <= maxY && p.z >= zMin && p.z <= zMax;
        }
    };

    // One jump, one direction. `facing` is the take-off's heading (radians); the approach is runUpYd behind it.
    struct HopLink
    {
        std::uint32_t id = 0;
        std::uint8_t from = kNoIsland;
        std::uint8_t to = kNoIsland;
        Geo::Vec3 takeoff;
        Geo::Vec3 landing;
        float facing = 0.f;
        float runUpYd = kRunUpYd;
        float minRunRate = kMinRunRate;

        Geo::Vec3 Approach() const
        {
            return { takeoff.x - std::cos(facing) * runUpYd, takeoff.y - std::sin(facing) * runUpYd, takeoff.z };
        }

        float JumpYd() const { return Geo::Dist2d(takeoff.x, takeoff.y, landing.x, landing.y); }
    };

    // A map's links. `area` (a box around the islands and the water between them, with `waterZ` the highest point a
    // probe there may snap to and still be water): while a bot stands on an island, a candidate spot the probe snaps
    // to the water there is no spot for it (RefuseProbe): the oracle would refuse the path anyway, and the probe is
    // far cheaper than the path check it saves (a solve has eight).
    struct LinkMap
    {
        std::uint32_t mapId = 0;
        std::vector<Island> islands;
        std::vector<HopLink> links;
        float areaMinX = 0.f, areaMinY = 0.f, areaMaxX = 0.f, areaMaxY = 0.f;
        float waterZ = 0.f;

        HopLink const* Link(std::uint32_t id) const
        {
            for (HopLink const& l : links)
                if (l.id == id)
                    return &l;
            return nullptr;
        }
    };

    // The island holding `p` (kNoIsland: none).
    inline std::uint8_t IslandOf(LinkMap const& map, Geo::Vec3 const& p)
    {
        for (Island const& i : map.islands)
            if (i.Holds(p))
                return i.id;
        return kNoIsland;
    }

    inline bool InArea(LinkMap const& map, Geo::Vec3 const& p)
    {
        return p.x >= map.areaMinX && p.x <= map.areaMaxX && p.y >= map.areaMinY && p.y <= map.areaMaxY;
    }

    // A walkability probe snapped to `snapped`, for a bot on island `botIsland`: refused when it is water inside the
    // links' area (the bot is on an island: it can reach only an island, through a link).
    inline bool RefuseProbe(LinkMap const& map, std::uint8_t botIsland, Geo::Vec3 const& snapped)
    {
        return botIsland != kNoIsland && InArea(map, snapped) && snapped.z <= map.waterZ
            && IslandOf(map, snapped) == kNoIsland;
    }

    // The links from island `from` to island `to`, in order: the fewest hops (breadth first), ties to the lowest link
    // ids, at most kMaxHops. Empty: the same island, an unknown island or no way.
    inline std::vector<std::uint32_t> Route(LinkMap const& map, std::uint8_t from, std::uint8_t to)
    {
        std::vector<std::uint32_t> out;
        if (from == kNoIsland || to == kNoIsland || from == to)
            return out;
        std::vector<HopLink const*> order;
        for (HopLink const& l : map.links)
            order.push_back(&l);
        std::sort(order.begin(), order.end(), [](HopLink const* a, HopLink const* b) { return a->id < b->id; });
        struct Node
        {
            std::uint8_t island;
            std::size_t parent;     // index into `nodes` (npos: the start)
            std::uint32_t link;
            std::uint32_t depth;
        };
        constexpr std::size_t npos = static_cast<std::size_t>(-1);
        std::vector<Node> nodes{ { from, npos, 0, 0 } };
        std::vector<std::uint8_t> seen{ from };
        for (std::size_t head = 0; head < nodes.size(); ++head)
        {
            Node const node = nodes[head];
            if (node.island == to)
            {
                for (std::size_t i = head; nodes[i].parent != npos; i = nodes[i].parent)
                    out.push_back(nodes[i].link);
                std::reverse(out.begin(), out.end());
                return out;
            }
            if (node.depth >= kMaxHops)
                continue;
            for (HopLink const* l : order)
            {
                if (l->from != node.island || std::find(seen.begin(), seen.end(), l->to) != seen.end())
                    continue;
                seen.push_back(l->to);
                nodes.push_back({ l->to, head, l->id, node.depth + 1 });
            }
        }
        return out;
    }

    // Can a bot running at `runRate` of full run speed (Unit::GetSpeedRate(MOVE_RUN)) take the link?
    inline bool SpeedOk(HopLink const& link, float runRate)
    {
        return std::isfinite(runRate) && runRate >= link.minRunRate;
    }

    // Is `p` on the link's run-up: between the approach and the take-off (or up to kTakeoffYd past it), within
    // `lateralYd` of its line? A bot walking in along the heading starts its run there, not at the approach itself.
    inline bool OnRunUp(HopLink const& link, Geo::Vec3 const& p, float lateralYd)
    {
        Geo::Vec3 const a = link.Approach();
        float const cx = std::cos(link.facing);
        float const cy = std::sin(link.facing);
        float const dx = p.x - a.x;
        float const dy = p.y - a.y;
        float const along = dx * cx + dy * cy;
        float const across = std::fabs(-dx * cy + dy * cx);
        return along >= -lateralYd && along <= link.runUpYd + kTakeoffYd && across <= lateralYd;
    }

    // MoveJump's speeds for the jump at `runSpeed` (yd/s): the horizontal speed is the run speed (never below full run
    // speed times the link's rate, so a fast bot is not slowed), the vertical one gives kApexYd. flightMs: the
    // spline's length (distance / horizontal speed).
    struct JumpSpeeds
    {
        float xy = 0.f;
        float z = 0.f;
        std::uint32_t flightMs = 0;
    };

    inline JumpSpeeds SpeedsFor(HopLink const& link, Geo::Vec3 const& from, float runSpeed)
    {
        JumpSpeeds s;
        s.xy = std::max(std::isfinite(runSpeed) ? runSpeed : 0.f, kFullRunSpeed * link.minRunRate);
        s.z = std::sqrt(2.f * kGravity * kApexYd);
        float const yd = Geo::Dist2d(from.x, from.y, link.landing.x, link.landing.y);
        s.flightMs = static_cast<std::uint32_t>(std::lround(yd / s.xy * 1000.f));
        return s;
    }

    inline bool SamePoint(Geo::Vec3 const& a, Geo::Vec3 const& b)
    {
        return Geo::Dist2d(a.x, a.y, b.x, b.y) <= kSamePointYd && std::fabs(a.z - b.z) <= kSamePointYd;
    }

    // One jump of a path: the take-off is path[index], the landing path[index + 1].
    struct HopLeg
    {
        std::size_t index = 0;
        std::uint32_t link = 0;
    };

    // The jumps of an oracle path: every consecutive pair that is a link's take-off then its landing, in order.
    inline std::vector<HopLeg> HopLegs(LinkMap const& map, std::vector<Geo::Vec3> const& path)
    {
        std::vector<HopLeg> out;
        for (std::size_t i = 0; i + 1 < path.size(); ++i)
            for (HopLink const& l : map.links)
                if (SamePoint(path[i], l.takeoff) && SamePoint(path[i + 1], l.landing))
                {
                    out.push_back({ i, l.id });
                    break;
                }
        return out;
    }

    // Appends `pts` to `out`, dropping a first point that repeats `out`'s last.
    inline void Append(std::vector<Geo::Vec3>& out, std::vector<Geo::Vec3> const& pts)
    {
        for (Geo::Vec3 const& p : pts)
            if (out.empty() || !SamePoint(out.back(), p))
                out.push_back(p);
    }

    // The path through `route` from `from` to `to`: Walk(a, b, legOut) is the oracle's walk on one island (false: no
    // way). Each hop adds the walk to its approach, the run-up (approach to take-off, as captured: no walk asked) and
    // the jump (take-off to landing). false: a walk failed or the route is empty.
    template <class Walk>
    bool PathThrough(LinkMap const& map, std::vector<std::uint32_t> const& route, Geo::Vec3 const& from,
        Geo::Vec3 const& to, Walk&& walk, std::vector<Geo::Vec3>& out)
    {
        out.clear();
        if (route.empty())
            return false;
        Geo::Vec3 cur = from;
        std::vector<Geo::Vec3> leg;
        for (std::uint32_t id : route)
        {
            HopLink const* l = map.Link(id);
            if (!l)
                return false;
            Geo::Vec3 const approach = l->Approach();
            leg.clear();
            if (!walk(cur, approach, leg))
                return false;
            Append(out, leg);
            Append(out, { approach, l->takeoff, l->landing });
            cur = l->landing;
        }
        leg.clear();
        if (!walk(cur, to, leg))
            return false;
        Append(out, leg);
        return true;
    }

    // ---- The tables -------------------------------------------------------------------------------------------------

    // Blackfathom Deeps (map 48): Baron Aquanis's three rocks in the first pool (NAVMESH-REPORT 5.1: components 44, 45
    // and 51; rock tops -54.4 to -51.7, the water at -58.1). Boxes: the components' extents plus half a yard (the big
    // island's west edge a yard: its take-off stands on the edge). Take-offs and landings:
    // the user's in-game captures (GPS-TASKS, 2026-12-11), every rock top at z -53.128; all four need full run speed.
    // The ridge to the big island (9.4 yd) is no hop: that way goes through the small island.
    constexpr std::uint32_t kMapBlackfathomDeeps = 48;
    constexpr std::uint8_t kBfdRidge = 1;
    constexpr std::uint8_t kBfdSmallIsland = 2;
    constexpr std::uint8_t kBfdBigIsland = 3;
    constexpr std::uint32_t kBfdRidgeToSmall = 101;
    constexpr std::uint32_t kBfdSmallToRidge = 102;
    constexpr std::uint32_t kBfdSmallToBig = 103;
    constexpr std::uint32_t kBfdBigToSmall = 104;

    inline LinkMap const& BlackfathomDeepsRocks()
    {
        static LinkMap const map = []
        {
            LinkMap m;
            m.mapId = kMapBlackfathomDeeps;
            float const top = -53.128f;
            float const zMin = -56.f;       // above the water (-58.1), below every rock top (-54.4)
            float const zMax = -50.f;
            m.islands = {
                { kBfdRidge, "ridge", -355.3f, 31.7f, -331.3f, 44.3f, zMin, zMax },
                { kBfdSmallIsland, "small island", -345.3f, 47.3f, -328.7f, 61.7f, zMin, zMax },
                { kBfdBigIsland, "big island", -324.2f, 33.3f, -298.3f, 63.3f, zMin, zMax }
            };
            m.links = {
                { kBfdRidgeToSmall, kBfdRidge, kBfdSmallIsland, { -337.728f, 42.625f, top },
                  { -335.207f, 49.034f, top }, 1.200f, kRunUpYd, kMinRunRate },
                { kBfdSmallToRidge, kBfdSmallIsland, kBfdRidge, { -334.823f, 49.236f, top },
                  { -337.459f, 42.760f, top }, 4.306f, kRunUpYd, kMinRunRate },
                { kBfdSmallToBig, kBfdSmallIsland, kBfdBigIsland, { -329.717f, 49.536f, top },
                  { -323.251f, 49.448f, top }, 6.270f, kRunUpYd, kMinRunRate },
                { kBfdBigToSmall, kBfdBigIsland, kBfdSmallIsland, { -323.719f, 49.042f, top },
                  { -329.737f, 48.981f, top }, 3.152f, kRunUpYd, kMinRunRate }
            };
            // The first pool round the rocks: the water sheet is at -58.1; a probe snapped there is water.
            m.areaMinX = -370.f;
            m.areaMinY = 20.f;
            m.areaMaxX = -285.f;
            m.areaMaxY = 80.f;
            m.waterZ = -57.f;
            return m;
        }();
        return map;
    }

    // The links of a map (nullptr: none).
    inline LinkMap const* ForMap(std::uint32_t mapId)
    {
        if (mapId == kMapBlackfathomDeeps)
            return &BlackfathomDeepsRocks();
        return nullptr;
    }
}

#endif
