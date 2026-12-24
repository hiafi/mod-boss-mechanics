/*
 * mod-boss-mechanics: the ground a flight crosses and ends on, read from the map (Molten Core build BM-MC1; F20). The
 * engine half of MechanicClearBehind.h: NavOracle::Fly (the bots' solver), Mechanic::FlightEnd and
 * Mechanic::DryFloorNear (scripts) and the `flight` drill step ask the same functions, so a boss, its bots and its
 * drill agree on where a player lands.
 *
 *   - Run: a navmesh ray over dry floor: it ends at the first border (a wall, a ledge, the edge of the lava).
 *   - Throw: a collision ray 2 yd up (a wall ends it), then the highest surface under the landing: dry floor, lava or
 *     slime, or nothing. Lava lies on its own navmesh polygons over a bed of ground ones, so both are read.
 *
 * Note: the core moves a thrown BOT along the navmesh (MotionMaster::MoveKnockbackFrom), so it stops at the edge of a
 * lava gap; a client flies on. A script that burns whoever lands in lava reads Probe::ground at the throw instead of
 * waiting for the body.
 *
 * Call from the map's own thread. Cost: a Run is one nearest-polygon search and one mesh ray, a Throw two collision
 * rays (static, dynamic) and up to six nearest-polygon searches.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_FLIGHT_GROUND_H
#define MOD_BOSS_MECHANICS_MECHANIC_FLIGHT_GROUND_H

#include "MechanicClearBehind.h"
#include "MechanicGeometry.h"
#include "MechanicSolver.h"
#include <chrono>
#include <functional>
#include <optional>
#include <vector>

class Unit;

namespace BossMechanics
{
    struct ActiveMechanic;
    class Registry;
}

namespace BossMechanics::FlightGround
{
    // `on`: any unit on the map (its phase counts for game objects). No navmesh: the whole way, on dry floor.
    ClearBehind::Probe Of(Unit const* on, Geo::Vec3 const& from, Geo::Vec3 const& source,
        ClearBehind::Spec const& spec);

    // What someone falling onto (x, y) from about z lands on; `at` gets the surface there.
    ClearBehind::Ground GroundAt(Unit const* on, float x, float y, float z, Geo::Vec3* at = nullptr);

    // The dry floor nearest p with no lava within clearYd of it, at most maxYd off (p itself when it is that).
    std::optional<Geo::Vec3> DryFloorNear(Unit const* on, Geo::Vec3 const& p, float clearYd, float maxYd);

    // What a flight of `spec` that leaves at `landAt` may meet: every lasting circle (a ZoneSet's, a persistent zone's,
    // a mine's; whole sets, not the bots' nearest few) there within [landAt, landAt + spec.lasts], and the other
    // lasting shapes. Within `reachYd` + the flight of `from`, on its floor; at most kMaxCircles and kMaxShapes, the
    // nearest. Not a decoy, a front, a flee or ClearBehind zone, nor ground too big to clear (it holds the source and
    // is wider than the flight). `take` (optional) leaves mechanics out: what a bot has not seen, another boss's.
    void Blockers(Registry const& reg, Geo::Vec3 const& from, Geo::Vec3 const& source, float reachYd,
        ClearBehind::Spec const& spec, std::chrono::milliseconds landAt,
        std::function<bool(ActiveMechanic const&)> const& take, std::vector<ClearBehind::Circle>& circles,
        std::vector<Solver::Hazard>& shapes);
}

#endif
