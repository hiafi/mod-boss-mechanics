/*
 * mod-boss-mechanics: fights under water (Blackfathom Deeps build BM-B2, F60 and the bot side of F59; ruling 1,
 * rule 102).
 *
 * Old Serra'kis fights on the floor of the Forgotten Pool, 4 to 27 yd under the surface (NAVMESH-REPORT 5.7). The
 * user's depth probe (2026-12-11) settled what "on the floor" means: the surface is at -31.774, the floor 6.1 to 15.1
 * yd under it at the probed points, and a player cannot stand or walk there: players swim at every point. Bots are
 * different: the server moves them along their spline and never makes them float, and nothing sets a bot's swim flag,
 * so a bot that walks a navmesh path along the pool floor (component 67, ground polygons) stays at floor z. Bots are
 * floor dwellers by construction; what this header adds is the volume they may be in and the rules that keep their
 * picks on the floor:
 * - a Volume: the pool's x/y box, its surface and its floor's z range (Holds: under the surface, in the box);
 * - the floor snap: inside a volume, a candidate spot is moved onto the floor under it (the oracle probes from the
 *   bottom of the volume up, so the nearest polygon is the floor, never the surface sheet over it), and a snap that
 *   lands at the surface, on the walkway or out of the box is refused (no pick in the water column, rule 102);
 * - the settle: a bot more than kFloorBandYd above the floor (after a dive, a knockback, a follow of a swimming human)
 *   gets every PathGenerator path refused (a start more than 7 yd off the mesh is a straight shortcut,
 *   PATHFIND_NOT_USING_PATH), so the oracle offers it a straight swim leg down to a floor spot instead, at most
 *   kMaxSwimLegYd long, when the vmap line between them is clear (MechanicBotView.cpp NavOracle);
 * - the column: humans swim anywhere between the floor and the surface, so a hitbox measured from the floor with a
 *   +-3 yd band lets a human rise out of it; Column gives the hitbox that reaches from the floor to the surface.
 *
 * A bot is in a volume when it swims by the engine's liquid read (Swims, SwimVolumeOf), never by Player::IsInWater
 * (the client's swim flag, false for every playerbot).
 *
 * Nothing for a bot to opt into: the volumes are keyed by map id (VolumeOf, VolumeOver), and
 * BossMechanics.Bots.Depth.Enable turns the bot side off. Boss scripts read the floor with Mechanic::PoolFloorZ and
 * shape their hitboxes with Column.
 *
 * Pure header: no AzerothCore includes (tests/blackfathom_deeps_bmb2_test.cpp compiles it with the host compiler).
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_DEPTH_H
#define MOD_BOSS_MECHANICS_MECHANIC_DEPTH_H

#include "MechanicGeometry.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace BossMechanics::Depth
{
    constexpr std::uint32_t kMapBlackfathomDeeps = 48;
    // No floor found (the core's INVALID_HEIGHT).
    constexpr float kNoFloor = -100000.f;
    // A point at least this far under the surface is in the water; nearer, it is at the surface (the walkway's
    // ankle-deep north end is 0.5 yd under it).
    constexpr float kSurfaceSlackYd = 0.5f;
    // A point this far under the floor's lowest z is still in the volume (a probe's rounding, a bot sunk in a crack).
    constexpr float kBelowFloorSlackYd = 3.f;
    // A bot this high or lower above the floor under it stands on the floor: PathGenerator's first polygon search
    // is 5 yd tall, so its paths start on the floor.
    constexpr float kFloorBandYd = 3.f;
    // A snapped spot this close under the surface or higher is the surface sheet or the walkway, never the floor.
    constexpr float kSheetMarginYd = 2.f;
    // The longest straight swim leg the oracle offers (a settle from high in the column to the floor).
    constexpr float kMaxSwimLegYd = 40.f;
    // Line of sight rays one oracle spends on swim legs at most (a solve tries about eight candidates a pass).
    constexpr std::uint32_t kMaxSwimRays = 32;
    // A dive leg or a scripted move ends a bot this far above the floor (DC's DcPoolExit floorLift).
    constexpr float kArrivalLiftYd = 1.5f;
    // A column hitbox reaches this far past the floor and the surface.
    constexpr float kColumnSlackYd = 1.f;
    // The engine's liquid status bits (GridTerrainData.h LiquidStatus: LIQUID_MAP_IN_WATER, LIQUID_MAP_UNDER_WATER;
    // MechanicBotView.cpp static_asserts them).
    constexpr std::uint32_t kLiquidInWater = 0x4;
    constexpr std::uint32_t kLiquidUnderWater = 0x8;
    // A unit swims, not wades, once the surface stands this share of its collision height over its feet (the core's
    // Unit::ProcessTerrainStatusUpdate, "exact mirror of client logic").
    constexpr float kSwimDepthShare = 0.75f;

    // Is a unit swimming, from the engine's liquid read (WorldObject::GetLiquidData: `status`, the surface `level`)
    // at its feet `z`? This is the bot-side test: Player::IsInWater is the client's swim flag (MOVEMENTFLAG_SWIMMING
    // in a movement packet, MovementHandler), which a playerbot never sends, so it is false for every bot (R-1-FW
    // MJ-1). The liquid read is the server's own (Map::PlayerRelocation refreshes it on every move of a player, bots'
    // spline steps included); `.gps` prints the same read (the user's floor probes: status 8, under water).
    inline bool Swims(std::uint32_t status, float level, float z, float collisionHeight)
    {
        return (status & (kLiquidInWater | kLiquidUnderWater)) != 0 && level - z > collisionHeight * kSwimDepthShare;
    }

    // One body of water a fight is held under.
    struct Volume
    {
        std::uint32_t id = 0;
        char const* name = "";
        std::uint32_t mapId = 0;
        float minX = 0.f, minY = 0.f, maxX = 0.f, maxY = 0.f;
        float surfaceZ = 0.f;           // the water surface
        float floorMinZ = 0.f;          // the floor's z range (its navmesh component)
        float floorMaxZ = 0.f;

        bool InBox(float x, float y) const
        {
            return x >= minX && x <= maxX && y >= minY && y <= maxY;
        }

        // In the box, under the surface, not under the floor.
        bool Holds(Geo::Vec3 const& p) const
        {
            return InBox(p.x, p.y) && p.z <= surfaceZ - kSurfaceSlackYd && p.z >= floorMinZ - kBelowFloorSlackYd;
        }

        // The floor probe's box (Detour findNearestPoly): centered under the floor's lowest point and tall enough to
        // reach just past the surface, so the nearest polygon in it is the lowest one under the point (the floor).
        float ProbeCenterZ() const
        {
            return floorMinZ - 1.f;
        }

        float ProbeHalfHeightYd() const
        {
            return surfaceZ - floorMinZ + 2.f;
        }
    };

    // A snapped spot: the floor, or not a spot (the surface sheet or the walkway, or out of the box).
    enum class Snap : std::uint8_t
    {
        Floor,
        Surface,
        Outside
    };

    inline Snap ClassifySnap(Volume const& v, Geo::Vec3 const& snapped)
    {
        if (!v.InBox(snapped.x, snapped.y))
            return Snap::Outside;
        if (snapped.z > v.surfaceZ - kSheetMarginYd)
            return Snap::Surface;
        return Snap::Floor;
    }

    inline bool RefuseSnap(Volume const& v, Geo::Vec3 const& snapped)
    {
        return ClassifySnap(v, snapped) != Snap::Floor;
    }

    // The point is higher above the floor under it than a bot on the floor stands (or there is no floor under it).
    inline bool AboveFloor(Geo::Vec3 const& p, float floorZ)
    {
        return floorZ <= kNoFloor || p.z - floorZ > kFloorBandYd;
    }

    inline float Dist3d(Geo::Vec3 const& a, Geo::Vec3 const& b)
    {
        return std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (b.z - a.z) * (b.z - a.z));
    }

    // Why a straight swim leg is or is not offered (the engine then casts the line of sight ray for Ok).
    enum class SwimVerdict : std::uint8_t
    {
        Ok,
        NotInVolume,    // `from` is not under this volume's surface, or `to` is out of its box
        NotFloor,       // `to` is not a floor spot (its floor is more than kFloorBandYd under it, or it is the sheet)
        OnFloor,        // `from` stands on the floor: the navmesh decides (no swim leg)
        TooLong         // longer than kMaxSwimLegYd
    };

    // `fromFloorZ`: the floor under `from` (kNoFloor: none); `toFloorZ`: the floor under `to` (the oracle re-snaps it).
    inline SwimVerdict JudgeSwimLeg(Volume const& v, Geo::Vec3 const& from, float fromFloorZ, Geo::Vec3 const& to,
        float toFloorZ)
    {
        if (!v.Holds(from) || !v.InBox(to.x, to.y))
            return SwimVerdict::NotInVolume;
        if (toFloorZ <= kNoFloor || RefuseSnap(v, Geo::Vec3{ to.x, to.y, toFloorZ })
            || std::fabs(to.z - toFloorZ) > kFloorBandYd)
            return SwimVerdict::NotFloor;
        if (!AboveFloor(from, fromFloorZ))
            return SwimVerdict::OnFloor;
        if (Dist3d(from, to) > kMaxSwimLegYd)
            return SwimVerdict::TooLong;
        return SwimVerdict::Ok;
    }

    // A hitbox from the floor to the surface: the shape's z and its zTolerance (Geometry: |dz| <= zTolerance).
    struct ColumnBand
    {
        float z = 0.f;
        float zTolerance = 0.f;
    };

    inline ColumnBand Column(Volume const& v, float floorZ)
    {
        float const top = v.surfaceZ;
        float const bottom = std::min(floorZ, top);
        return { (top + bottom) * 0.5f, (top - bottom) * 0.5f + kColumnSlackYd };
    }

    // The zTolerance a shape anchored at `anchorZ` (a unit: the boss swims at floor + 3) needs to reach both the floor
    // under it and the surface.
    inline float ColumnTolerance(Volume const& v, float anchorZ, float floorZ)
    {
        return std::max(v.surfaceZ - anchorZ, anchorZ - floorZ) + kColumnSlackYd;
    }

    // Where a dive leg or a scripted move should end a bot: kArrivalLiftYd over the floor, never at the surface.
    inline Geo::Vec3 ArrivalSpot(Volume const& v, float x, float y, float floorZ)
    {
        return { x, y, std::min(floorZ + kArrivalLiftYd, v.surfaceZ - kSheetMarginYd) };
    }

    // Blackfathom Deeps: the Forgotten Pool (Old Serra'kis). The box is the floor's navmesh component 67
    // (NAVMESH-REPORT 5.7: x -871.2..-679.8, y -193.2..4.8, z -58.6..-35.2) padded 0.3 yd; the surface is the user's
    // probe (2026-12-11, -31.774 at every point; the navmesh sheet reads -31.4). The walkway over it (-29.6), the
    // Kelris hall (-25.8) and the ramp top (-31.28) lie above the surface slack, so they are never in it.
    inline Volume const& BlackfathomDeepsForgottenPool()
    {
        static Volume const pool{ 1, "the Forgotten Pool", kMapBlackfathomDeeps, -871.5f, -193.5f, -679.5f, 5.1f,
            -31.774f, -58.6f, -35.2f };
        return pool;
    }

    // The volume of a map that holds `p` (nullptr: none).
    inline Volume const* VolumeOf(std::uint32_t mapId, Geo::Vec3 const& p)
    {
        if (mapId == kMapBlackfathomDeeps)
        {
            Volume const& pool = BlackfathomDeepsForgottenPool();
            if (pool.Holds(p))
                return &pool;
        }
        return nullptr;
    }

    // The volume a bot plans in (NavOracle's depth branch): it swims (Swims) and its position is in a volume.
    // nullptr: neither, or not swimming (a bot on dry ground under the surface's height in the box stays out).
    inline Volume const* SwimVolumeOf(std::uint32_t mapId, Geo::Vec3 const& p, bool swims)
    {
        return swims ? VolumeOf(mapId, p) : nullptr;
    }

    // The volume of a map whose box holds (x, y) at any height (a boss script's floor lookup; nullptr: none).
    inline Volume const* VolumeOver(std::uint32_t mapId, float x, float y)
    {
        if (mapId == kMapBlackfathomDeeps)
        {
            Volume const& pool = BlackfathomDeepsForgottenPool();
            if (pool.InBox(x, y))
                return &pool;
        }
        return nullptr;
    }
}

#endif
