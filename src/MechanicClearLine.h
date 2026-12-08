/*
 * mod-boss-mechanics: the clear-line rule and the farthest pick (Dire Maul build BM-D3, F65; Guard Slip'kik's Yank
 * GS5 and King Gordok's hard mode Yank HM13).
 *
 * "Every 18 sec he hooks the farthest player with a ball and chain: a line from him to them, then they are dragged to
 * him. A trap on that line is sprung on them. The group knows who is farthest, so that player keeps a clear line to
 * him." Two pieces:
 *
 *   - The farthest pick (FarthestPick): who the Yank goes to (the script, at the mark: stick 0) and who carries the
 *     standing line before it (the script, every second or so, with a stick so a near tie does not flip the carrier
 *     back and forth). Plane distance from the source; ties to the lower guid.
 *   - The clear line (DropSpotRule::ClearLine, Solver::Detail::ClearLineScore): on a lane aimed at the carrier (a Line
 *     whose `to` is that player), the carrier's drop solve pays for every lasting hazard (a mine, a persistent zone: a
 *     trap, a tripwire, a fire patch) the straight line from the lane's source to its spot passes through, the lane's
 *     half width and `pad` included, and is offered spots round the source at its own distance and a little farther,
 *     turned off its current bearing. A crossing costs more than any walk in a room, so the carrier walks round the
 *     web to a clear bearing when one exists. KeepFarthest(lead) adds a cost per yard the carrier stands short of the
 *     farthest other member plus `lead`, so the carrier stays the one the Yank picks.
 *
 * Bots only: the hitbox, the marker and the resolve are unchanged (the drag and the traps it springs are the script's).
 * Pure header: no AzerothCore includes (tests/clear_line_test.cpp compiles it with the host compiler).
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_CLEAR_LINE_H
#define MOD_BOSS_MECHANICS_MECHANIC_CLEAR_LINE_H

#include "MechanicGeometry.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace BossMechanics::ClearLine
{
    // The line keeps this far off a hazard beyond the lane's half width (yd).
    constexpr float kDefaultPadYd = 1.f;
    // The line is sampled this often (yd); a 1 yd tripwire is never stepped over.
    constexpr float kSampleYd = 0.5f;
    // A crossed hazard: a base and a cost per yard the line's band reaches into it (capped), above any walk in a room.
    constexpr float kCrossBase = 60.f;
    constexpr float kCrossPerYd = 10.f;
    constexpr float kCrossCapYd = 4.f;
    // KeepFarthest: the carrier stands this far beyond the farthest other member by default, and pays this per yard
    // short of that (a yard of walking costs 1).
    constexpr float kDefaultLeadYd = 2.f;
    constexpr float kFarPerYd = 3.f;
    // The script's standing pick: another player must be this much farther to take the line over.
    constexpr float kDefaultStickYd = 3.f;
    // Candidates: round the source, at the carrier's distance (and these farther), on its bearing turned by these.
    constexpr float kCandidateTurnsDeg[] = { 0.f, 8.f, -8.f, 16.f, -16.f, 25.f, -25.f, 35.f, -35.f, 50.f, -50.f, 70.f,
        -70.f, 90.f, -90.f, 120.f, -120.f, 150.f, -150.f, 180.f };
    constexpr float kCandidateOutYd[] = { 0.f, 3.f };

    struct Who
    {
        std::uint64_t guid = 0;
        Geo::Vec3 p;
    };

    // The farthest of `players` from `source` on the plane, ties to the lower guid; 0 with nobody. With `current` among
    // them, it keeps the pick unless another stands more than `stickYd` farther (the standing line's carrier; the
    // Yank itself passes stickYd 0 and hooks whoever is farthest then).
    inline std::uint64_t FarthestPick(Geo::Vec3 const& source, std::vector<Who> const& players,
        std::uint64_t current = 0, float stickYd = 0.f)
    {
        std::uint64_t best = 0;
        float bestD = -1.f;
        float currentD = -1.f;
        for (Who const& w : players)
        {
            float const d = Geo::Dist2d(source.x, source.y, w.p.x, w.p.y);
            if (w.guid == current)
                currentD = d;
            if (d > bestD || (d == bestD && w.guid < best))
            {
                bestD = d;
                best = w.guid;
            }
        }
        if (current && currentD >= 0.f && bestD <= currentD + std::max(0.f, stickYd))
            return current;
        return best;
    }

    // The cost of one hazard the line's band reaches `depth` yd into (<= 0: clear, free).
    inline float CrossCost(float depth)
    {
        return depth > 0.f ? kCrossBase + kCrossPerYd * std::min(depth, kCrossCapYd) : 0.f;
    }

    // The smallest of sd(q) over points q along [from, to] at most kSampleYd apart, both ends included (sd: a signed
    // distance to one hazard, negative inside).
    template <class Sd>
    float Deepest(Geo::Vec3 const& from, Geo::Vec3 const& to, Sd&& sd)
    {
        float const len = Geo::Dist2d(from.x, from.y, to.x, to.y);
        std::uint32_t const steps = std::max<std::uint32_t>(1, static_cast<std::uint32_t>(std::ceil(len / kSampleYd)));
        float best = sd(from);
        for (std::uint32_t k = 1; k <= steps; ++k)
        {
            float const u = static_cast<float>(k) / static_cast<float>(steps);
            best = std::min(best, sd(Geo::Vec3{ from.x + (to.x - from.x) * u, from.y + (to.y - from.y) * u,
                from.z + (to.z - from.z) * u }));
        }
        return best;
    }

    // KeepFarthest: how far from `source` the carrier must stand (the farthest of `others` plus `lead`); 0 with nobody.
    inline float FarNeed(Geo::Vec3 const& source, std::vector<Geo::Vec3> const& others, float lead)
    {
        float far = -1.f;
        for (Geo::Vec3 const& o : others)
            far = std::max(far, Geo::Dist2d(source.x, source.y, o.x, o.y));
        return far < 0.f ? 0.f : far + lead;
    }

    // KeepFarthest's cost at `dist` yd from the source.
    inline float FarCost(float need, float dist)
    {
        return need > 0.f ? kFarPerYd * std::max(0.f, need - dist) : 0.f;
    }

    // Spots round `source` for a carrier at `bot`: at its own distance (at least minYd) and kCandidateOutYd farther,
    // on its bearing turned by kCandidateTurnsDeg; z is the bot's.
    inline void Candidates(Geo::Vec3 const& source, Geo::Vec3 const& bot, float minYd, std::vector<Geo::Vec3>& out)
    {
        float const dx = bot.x - source.x;
        float const dy = bot.y - source.y;
        float const base = dx * dx + dy * dy > 1e-6f ? std::atan2(dy, dx) : 0.f;
        float const own = std::max(Geo::Dist2d(source.x, source.y, bot.x, bot.y), minYd);
        for (float turn : kCandidateTurnsDeg)
        {
            float const b = base + Geo::DegToRad(turn);
            for (float out2 : kCandidateOutYd)
            {
                float const r = own + out2;
                if (r > 0.5f)
                    out.push_back({ source.x + std::cos(b) * r, source.y + std::sin(b) * r, bot.z });
            }
        }
    }
}

#endif
