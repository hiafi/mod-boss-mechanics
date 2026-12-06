/*
 * mod-boss-mechanics: the Mark's lane aims (Zul'Gurub BM-Z2, HANDOFF §3.2.4; Arlokk's heroic Shadow Pounce AR10).
 *
 * A lane from a source (a found shadow clone, Arlokk herself) through a marked player and on to the far wall is a Line
 * whose `to` end is that player: the player carries it, the bots keep out of it, and the Mark's bot chooses where to
 * stand ("the Mark turns the lanes off the raid"). `DropSpotRule::AimOff(pad)` is that choice: the carrier's drop
 * solve scores every lane it carries aimed at its candidate spot (Solver::Detail::DropScore) and pays for each counted
 * ally the lane passes within `pad` of (AllyCost: on top of the hard rule, which already refuses a lane over an ally),
 * and offers spots that turn each lane away from the group (Candidates: from the lane's source, on rays turned off the
 * bearing from the group's centroid). The lanes then cross empty floor and the raid stands in the wedges between
 * them. Bots only: the hitbox, the marker and the resolve are unchanged. Mechanic::LockAim fixes a lane's far end
 * where the Mark stands (the spec's lock 2 s before the strike).
 *
 * Pure header: no AzerothCore includes (tests/zg_bmz2_test.cpp compiles it with the host compiler).
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_AIM_OFF_H
#define MOD_BOSS_MECHANICS_MECHANIC_AIM_OFF_H

#include "MechanicGeometry.h"
#include <cmath>
#include <vector>

namespace BossMechanics::AimOff
{
    // A lane this far clear of every counted ally costs nothing.
    constexpr float kDefaultPadYd = 3.f;
    // An ally inside the pad: a base and a cost per yard of it (a yard of walking costs 1: the Mark walks up to about
    // 25 yd to clear one ally by the whole pad).
    constexpr float kAllyBase = 10.f;
    constexpr float kAllyPerYd = 5.f;
    // Candidates: from each lane's source, at these distances, on the bearing away from the group's centroid turned
    // by these angles (degrees).
    constexpr float kCandidateTurnsDeg[] = { 0.f, 25.f, -25.f, 50.f, -50.f, 90.f, -90.f };
    constexpr float kCandidateDistYd[] = { 6.f, 10.f, 15.f };

    // One ally `clearance` yd outside a lane (its signed distance less the lane's margin and the ally's slack): free
    // at `pad` or more, else kAllyBase + kAllyPerYd per yard short of the pad.
    inline float AllyCost(float clearance, float pad)
    {
        float const gap = pad - clearance;
        return gap > 0.f ? kAllyBase + kAllyPerYd * gap : 0.f;
    }

    // Spots for the Mark that turn a lane from `source` off the group at `centroid`: on the bearing from the centroid
    // through the source (a Mark beyond the source sends the lane away from the group) turned by kCandidateTurnsDeg,
    // at kCandidateDistYd and at the bot's own distance from the source; z is the bot's.
    inline void Candidates(Geo::Vec3 const& source, Geo::Vec3 const& centroid, Geo::Vec3 const& bot,
        std::vector<Geo::Vec3>& out)
    {
        float const dx = source.x - centroid.x;
        float const dy = source.y - centroid.y;
        float const base = dx * dx + dy * dy > 1e-6f ? std::atan2(dy, dx)
            : std::atan2(bot.y - source.y, bot.x - source.x);
        float const own = Geo::Dist2d(source.x, source.y, bot.x, bot.y);
        for (float turn : kCandidateTurnsDeg)
        {
            float const b = base + Geo::DegToRad(turn);
            auto push = [&](float r)
            {
                if (r > 0.5f)
                    out.push_back({ source.x + std::cos(b) * r, source.y + std::sin(b) * r, bot.z });
            };
            for (float r : kCandidateDistYd)
                push(r);
            push(own);
        }
    }
}

#endif
