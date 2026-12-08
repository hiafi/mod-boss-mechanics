/*
 * mod-boss-mechanics: the flee glue (Dire Maul BM-D2; FACTS-FRAMEWORK F60). The view (PlayerPass) collects every Zone
 * with a Flee spec (MechanicRef::Flee) whose eligible players include the bot and asks Plan for the next leg; the view
 * then gives the bot a small region at the leg's end and a Runner task (BotTaskRole::Runner). The pure planner is
 * MechanicFlee.h; this file fills its facts from the world: the chasers (each zone's anchor unit, its run speed, held
 * while stunned or rooted), the toward set (the spec's units plus the group members of its roles), the bot's walk under
 * way (its spline's end), the fight's bounds and the hazards at arrival (Solver::PointSafe) plus a line-of-sight ray
 * (no leg through a wall).
 *
 * AzerothCore only (no playerbots types), as the view.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_BOT_FLEE_H
#define MOD_BOSS_MECHANICS_MECHANIC_BOT_FLEE_H

#include "MechanicRegistry.h"
#include "MechanicSolver.h"
#include <optional>
#include <vector>

class Player;

namespace BossMechanics::BotFlee
{
    struct Leg
    {
        Geo::Vec3 point;
        float regionYd = 2.f;
        bool rest = false;      // every chaser held and far: stand where it is
        bool kept = false;      // the walk under way was kept
    };

    // The bot's next leg for these flee zones (one plan: every zone's anchor is a chaser). nullopt: no leg (a tank
    // runner of a TankStays spec, or no live chaser on the bot's map); the bot keeps to the normal view.
    std::optional<Leg> Plan(Player const* bot, std::vector<ActiveMechanic const*> const& flees,
        Solver::Input const& in, Milliseconds now);

    // Does the tank-stays rule keep this bot off the run (a tank runner of a TankStays spec)?
    bool TankStays(Player const* bot, ActiveMechanic const& m);
}

#endif
