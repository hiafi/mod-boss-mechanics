/*
 * mod-boss-mechanics: the ground a flight crosses and ends on (MechanicFlightGround.h; Molten Core build BM-MC1).
 */

#include "MechanicFlightGround.h"
#include "DetourNavMesh.h"
#include "DetourNavMeshQuery.h"
#include "Map.h"
#include "MapDefines.h"
#include "MechanicRegistry.h"
#include "Object.h"
#include "Unit.h"
#include <algorithm>
#include <cmath>

namespace BossMechanics::FlightGround
{
    namespace
    {
        constexpr int kRayPolys = 96;               // polygons one ray may cross (60 yd)
        constexpr float kStartYd = 2.f;             // the start's nearest dry polygon
        constexpr float kStartUpYd = 5.f;
        constexpr float kLandYd = 0.75f;            // a landing's surface lies this near under it on the plane
        constexpr float kLandUpYd = 14.f;           // ...and this near its height
        constexpr float kAboveYd = 3.f;             // a surface higher than this over the start is no landing
        constexpr float kLavaOverYd = 0.3f;         // lava this little under the floor still burns
        constexpr float kFlyYd = 2.f;               // the collision ray's height
        constexpr float kBackYd = 0.5f;             // a wall stops the body this far short
        constexpr float kSlackProbeYd = 1.5f;       // the landing is also read this much short and long
        constexpr float kFloorBandYd = 12.f;        // a pool farther above or below is on another floor

        dtNavMeshQuery const* QueryOf(Unit const* on)
        {
            return on && on->IsInWorld() ? on->GetMap()->GetMapCollisionData().GetMMapData().GetNavMeshQuery()
                : nullptr;
        }

        // The polygon of `include` nearest (x, y, z). Detour works in (y, z, x).
        bool Nearest(dtNavMeshQuery const* query, uint16 include, uint16 exclude, float x, float y, float z,
            float outYd, float upYd, dtPolyRef& ref, float (&at)[3])
        {
            dtQueryFilter filter;
            filter.setIncludeFlags(include);
            filter.setExcludeFlags(exclude);
            float const center[3] = { y, z, x };
            float const extents[3] = { outYd, upYd, outYd };
            ref = 0;
            return dtStatusSucceed(query->findNearestPoly(center, extents, &filter, &ref, at)) && ref
                && Geo::Dist2d(at[2], at[0], x, y) <= outYd;
        }

        constexpr uint16 kDry = NAV_GROUND | NAV_WATER;
        constexpr uint16 kNotDry = NAV_MAGMA | NAV_SLIME | NAV_GROUND_STEEP;

        ClearBehind::Ground Worse(ClearBehind::Ground a, ClearBehind::Ground b)
        {
            return ClearBehind::GroundCost(a) >= ClearBehind::GroundCost(b) ? a : b;
        }

        ClearBehind::Probe Whole(Geo::Vec3 const& from, Geo::Vec3 const& source, ClearBehind::Spec const& spec)
        {
            ClearBehind::Probe p;
            p.yards = spec.yards;
            p.end = ClearBehind::Along(source, from, spec.yards);
            return p;
        }

        ClearBehind::Probe RunOf(dtNavMeshQuery const* query, Geo::Vec3 const& from, Geo::Vec3 const& source,
            ClearBehind::Spec const& spec)
        {
            ClearBehind::Probe out = Whole(from, source, spec);
            float start[3] = { 0.f, 0.f, 0.f };
            dtPolyRef ref = 0;
            if (!Nearest(query, kDry, kNotDry, from.x, from.y, from.z, kStartYd, kStartUpYd, ref, start))
                return out;     // off the mesh (a platform): nothing is known of it
            dtQueryFilter filter;
            filter.setIncludeFlags(kDry);
            filter.setExcludeFlags(kNotDry);
            float const end[3] = { out.end.y, out.end.z, out.end.x };
            float t = 0.f;
            float normal[3] = { 0.f, 0.f, 0.f };
            dtPolyRef polys[kRayPolys];
            int count = 0;
            if (dtStatusFailed(query->raycast(ref, start, end, &filter, &t, normal, polys, &count, kRayPolys)))
                return out;
            if (t < 1.f)        // FLT_MAX: no border on the way
            {
                out.wall = true;
                out.yards = std::max(0.f, spec.yards * t - kBackYd);
                out.end = ClearBehind::Along(source, from, out.yards);
            }
            float at[3] = { 0.f, 0.f, 0.f };
            if (Nearest(query, kDry, kNotDry, out.end.x, out.end.y, from.z, kStartYd, kLandUpYd, ref, at))
                out.end.z = at[1];
            return out;
        }

        ClearBehind::Probe ThrowOf(Unit const* on, Geo::Vec3 const& from, Geo::Vec3 const& source,
            ClearBehind::Spec const& spec)
        {
            ClearBehind::Probe out = Whole(from, source, spec);
            float const z = from.z + kFlyYd;
            float hx = out.end.x;
            float hy = out.end.y;
            float hz = z;
            auto& collision = on->GetMap()->GetMapCollisionData();
            if (collision.GetStaticTree().GetObjectHitPos(from.x, from.y, z, hx, hy, z, hx, hy, hz, -kBackYd))
                out.wall = true;
            float dx = hx;
            float dy = hy;
            if (collision.GetDynamicTree().GetObjectHitPos(on->GetPhaseMask(), from.x, from.y, z, hx, hy, z, dx, dy, hz,
                -kBackYd))
            {
                out.wall = true;
                hx = dx;
                hy = dy;
            }
            if (out.wall)
            {
                out.yards = std::min(spec.yards, Geo::Dist2d(from.x, from.y, hx, hy));
                out.end = ClearBehind::Along(source, from, out.yards);
            }
            Geo::Vec3 floor = out.end;
            out.ground = GroundAt(on, out.end.x, out.end.y, from.z, &floor);
            out.end.z = floor.z;
            float const slack = std::min(spec.slackYd, kSlackProbeYd);
            if (slack > 0.f && out.ground == ClearBehind::Ground::Floor)
            {
                Geo::Vec3 const near = ClearBehind::Along(source, from, std::max(0.f, out.yards - slack));
                out.ground = Worse(out.ground, GroundAt(on, near.x, near.y, from.z));
                if (!out.wall && out.ground == ClearBehind::Ground::Floor)
                {
                    Geo::Vec3 const far = ClearBehind::Along(source, from, out.yards + slack);
                    // Past the landing only lava counts: a wall or a ledge there stops nobody.
                    if (GroundAt(on, far.x, far.y, from.z) == ClearBehind::Ground::Lava)
                        out.ground = ClearBehind::Ground::Lava;
                }
            }
            return out;
        }
    }

    ClearBehind::Ground GroundAt(Unit const* on, float x, float y, float z, Geo::Vec3* at)
    {
        if (at)
            *at = { x, y, z };
        dtNavMeshQuery const* query = QueryOf(on);
        if (!query)
            return ClearBehind::Ground::Floor;
        dtPolyRef ref = 0;
        float dry[3] = { 0.f, 0.f, 0.f };
        float lava[3] = { 0.f, 0.f, 0.f };
        bool const isDry = Nearest(query, kDry | NAV_GROUND_STEEP, NAV_MAGMA | NAV_SLIME, x, y, z, kLandYd, kLandUpYd,
            ref, dry) && dry[1] <= z + kAboveYd;
        bool const isLava = Nearest(query, NAV_MAGMA | NAV_SLIME, 0, x, y, z, kLandYd, kLandUpYd, ref, lava)
            && lava[1] <= z + kAboveYd;
        if (!isDry && !isLava)
            return ClearBehind::Ground::None;
        bool const burns = isLava && (!isDry || lava[1] >= dry[1] - kLavaOverYd);
        if (at)
            at->z = burns ? lava[1] : dry[1];
        return burns ? ClearBehind::Ground::Lava : ClearBehind::Ground::Floor;
    }

    ClearBehind::Probe Of(Unit const* on, Geo::Vec3 const& from, Geo::Vec3 const& source,
        ClearBehind::Spec const& spec)
    {
        dtNavMeshQuery const* query = QueryOf(on);
        if (!query)
            return Whole(from, source, spec);
        return spec.flight == ClearBehind::Flight::Run ? RunOf(query, from, source, spec)
            : ThrowOf(on, from, source, spec);
    }

    std::optional<Geo::Vec3> DryFloorNear(Unit const* on, Geo::Vec3 const& p, float clearYd, float maxYd)
    {
        dtNavMeshQuery const* query = QueryOf(on);
        if (!query)
            return p;
        constexpr int kBearings = 16;
        constexpr int kClearBearings = 8;
        for (float r = 0.f; r <= maxYd + 0.01f; r += 1.f)
            for (int i = 0; i < (r > 0.f ? kBearings : 1); ++i)
            {
                float const b = Geo::kTwoPi * static_cast<float>(i) / kBearings;
                float const x = p.x + std::cos(b) * r;
                float const y = p.y + std::sin(b) * r;
                Geo::Vec3 at;
                dtPolyRef ref = 0;
                float dry[3] = { 0.f, 0.f, 0.f };
                if (GroundAt(on, x, y, p.z, &at) != ClearBehind::Ground::Floor
                    || !Nearest(query, kDry, kNotDry, x, y, p.z, kLandYd, kLandUpYd, ref, dry))
                    continue;
                bool clear = true;
                for (int k = 0; clear && clearYd > 0.f && k < kClearBearings; ++k)
                {
                    float const c = Geo::kTwoPi * static_cast<float>(k) / kClearBearings;
                    clear = GroundAt(on, x + std::cos(c) * clearYd, y + std::sin(c) * clearYd, p.z)
                        != ClearBehind::Ground::Lava;
                }
                if (clear)
                    return at;
            }
        return std::nullopt;
    }

    void Blockers(Registry const& reg, Geo::Vec3 const& from, Geo::Vec3 const& source, float reachYd,
        ClearBehind::Spec const& spec, std::chrono::milliseconds landAt,
        std::function<bool(ActiveMechanic const&)> const& take, std::vector<ClearBehind::Circle>& circles,
        std::vector<Solver::Hazard>& shapes)
    {
        circles.clear();
        shapes.clear();
        float const reach = reachYd + spec.yards + spec.slackYd + spec.padYd;
        std::chrono::milliseconds const over = landAt + spec.lasts;
        auto add = [&](float x, float y, float z, float r)
        {
            if (std::fabs(z - from.z) > kFloorBandYd || Geo::Dist2d(from.x, from.y, x, y) - r > reach
                || (r >= spec.yards && Geo::Dist2d(source.x, source.y, x, y) <= r))
                return;
            circles.push_back({ { x, y, z }, r });
        };
        reg.ForEachActive(landAt, [&](ActiveMechanic const& m)
        {
            if (!m.IsShapeKind() || m.decoy || m.front || m.flee || m.clearBehind || m.projectile || (take && !take(m)))
                return;
            if (m.zoneSet)
            {
                for (ZoneSets::Circle const& c : m.zoneSet->circles)
                    if (c.from <= over && c.until > landAt)
                        add(c.x, c.y, c.z, c.radius);
                return;
            }
            if (m.mine ? (m.mine->armAt > over || m.expireAt <= landAt)
                : (!m.persist || m.resolveAt > over || m.persist->until <= landAt))
                return;
            Geo::Pose pose;
            Shape const shape = reg.EffectiveShape(m, pose);
            if (shape.type == ShapeType::Circle)
            {
                add(pose.x, pose.y, pose.z, shape.radius);
                return;
            }
            float const bounds = Geo::Bounds(shape);
            if (std::fabs(pose.z - from.z) > kFloorBandYd
                || Geo::Dist2d(from.x, from.y, pose.x, pose.y) - bounds > reach
                || (bounds >= spec.yards && Solver::SignedDistance(shape, pose, { source.x, source.y, pose.z }) <= 0.f))
                return;
            Solver::Hazard h;
            h.id = m.id;
            h.shape = shape;
            h.poses.push_back(pose);
            shapes.push_back(std::move(h));
        });
        ClearBehind::KeepNearest(circles, from, ClearBehind::kMaxCircles);
        if (shapes.size() > ClearBehind::kMaxShapes)
        {
            std::sort(shapes.begin(), shapes.end(), [&from](Solver::Hazard const& a, Solver::Hazard const& b)
            {
                return Solver::SignedDistance(a.shape, a.poses.front(), from)
                    < Solver::SignedDistance(b.shape, b.poses.front(), from);
            });
            shapes.resize(ClearBehind::kMaxShapes);
        }
    }
}
