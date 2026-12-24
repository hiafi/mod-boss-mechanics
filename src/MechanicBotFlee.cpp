/*
 * mod-boss-mechanics: the flee glue (Dire Maul BM-D2; MechanicBotFlee.h).
 */

#include "MechanicBotFlee.h"
#include "Group.h"
#include "Map.h"
#include "MechanicBotView.h"
#include "MechanicDropSpot.h"
#include "MechanicProviders.h"
#include "ModelIgnoreFlags.h"
#include "MoveSpline.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Unit.h"
#include <algorithm>
#include <chrono>

namespace BossMechanics::BotFlee
{
    namespace
    {
        constexpr float kTowardReachYd = 60.f;      // group members farther than this are not in the toward set
        constexpr Milliseconds kArrivalWindow{ 1000 };  // the hazards must keep the leg's end this long after arrival
        // The solver asks the bot to be in the leg's region by the straight way plus 3 yd (Solver::kLateSlackYd): a leg
        // whose way is this much longer has no spot, and the bot would stand still on the same leg from then on.
        constexpr float kDetourYd = 2.f;

        uint8 RoleBitsOf(Unit const* owner, Player const* p)
        {
            Role const r = GetRoleProvider().Get(owner, p);
            uint8 bits = 0;
            if (HasRole(r, Role::Tank))
                bits |= Flee::kTowardTank;
            if (HasRole(r, Role::Healer))
                bits |= Flee::kTowardHealer;
            if (HasRole(r, Role::Damage))
                bits |= IsMeleeDamageDealer(p) ? Flee::kTowardMelee : Flee::kTowardRanged;
            return bits;
        }
    }

    bool TankStays(Player const* bot, ActiveMechanic const& m)
    {
        if (!bot || !m.flee || !m.flee->tankStays)
            return false;
        Unit const* owner = ObjectAccessor::GetUnit(*bot, m.owner);
        return HasRole(GetRoleProvider().Get(owner, bot), Role::Tank);
    }

    std::optional<Leg> Plan(Player const* bot, std::vector<ActiveMechanic const*> const& flees,
        Solver::Input const& in, Milliseconds now)
    {
        if (!bot || flees.empty() || !bot->IsInWorld())
            return std::nullopt;

        // One spec: the first zone's numbers, every zone's blockers and toward units.
        Flee::Spec spec = *flees.front()->flee;
        Flee::Facts facts;
        facts.runner = { bot->GetPositionX(), bot->GetPositionY() };
        facts.runnerSpeed = bot->GetSpeed(MOVE_RUN);
        Unit const* owner = nullptr;
        for (std::size_t i = 0; i < flees.size(); ++i)
        {
            ActiveMechanic const& m = *flees[i];
            if (TankStays(bot, m))
                return std::nullopt;
            if (i > 0)
            {
                spec.blockers.insert(spec.blockers.end(), m.flee->blockers.begin(), m.flee->blockers.end());
                spec.toward.insert(spec.toward.end(), m.flee->toward.begin(), m.flee->toward.end());
                spec.towardRoles |= m.flee->towardRoles;
            }
            if (!owner)
                owner = ObjectAccessor::GetUnit(*bot, m.owner);
            Unit const* u = m.anchor.IsUnit() ? ObjectAccessor::GetUnit(*bot, m.anchor.unit) : nullptr;
            if (!u || !u->IsInWorld() || !u->IsAlive() || u->GetMapId() != bot->GetMapId())
                continue;
            Flee::Chaser c;
            c.pos = { u->GetPositionX(), u->GetPositionY() };
            c.speed = u->GetSpeed(MOVE_RUN);
            c.held = u->HasUnitState(UNIT_STATE_STUNNED | UNIT_STATE_ROOT);
            facts.chasers.push_back(c);
        }
        if (facts.chasers.empty())
            return std::nullopt;

        // The toward set: the spec's units, then the group members of its roles near the runner.
        ObjectGuid const self = bot->GetGUID();
        for (uint64 raw : spec.toward)
        {
            ObjectGuid const g(raw);
            if (g == self)
                continue;
            if (Unit const* u = ObjectAccessor::GetUnit(*bot, g))
                if (u->IsInWorld() && u->IsAlive() && u->GetMapId() == bot->GetMapId())
                    facts.toward.push_back({ u->GetPositionX(), u->GetPositionY() });
        }
        if (spec.towardRoles)
            if (Group const* group = const_cast<Player*>(bot)->GetGroup())
                for (GroupReference const* ref = group->GetFirstMember(); ref; ref = ref->next())
                {
                    Player const* p = ref->GetSource();
                    if (!p || p == bot || !p->IsInWorld() || !p->IsAlive() || p->GetMapId() != bot->GetMapId()
                        || p->GetExactDist2d(bot) > kTowardReachYd)
                        continue;
                    if (RoleBitsOf(owner, p) & spec.towardRoles)
                        facts.toward.push_back({ p->GetPositionX(), p->GetPositionY() });
                }

        // The walk under way (its spline's end) is the leg kept while it still scores.
        if (bot->movespline && bot->movespline->Initialized() && !bot->movespline->Finalized())
        {
            G3D::Vector3 const d = bot->movespline->FinalDestination();
            facts.current = Flee::Vec2{ d.x, d.y };
        }

        float const z = bot->GetPositionZ();
        NavOracle nav(bot);
        Flee::Inside const inside = [&in, &nav, z](Flee::Vec2 p)
        {
            Geo::Vec3 spot{ p.x, p.y, z };
            return DropSpot::InBounds(in.bounds, spot) && nav.Walkable(spot);
        };
        Flee::Ok const ok = [&](Flee::Vec2 p)
        {
            float const legYd = Flee::Dist(facts.runner, p);
            Milliseconds const arrive = now + Milliseconds(static_cast<int64>(
                1000.f * legYd / std::max(0.1f, facts.runnerSpeed)));
            if (!Solver::PointSafe(in, Geo::Vec3{ p.x, p.y, z }, arrive, arrive + kArrivalWindow))
                return false;
            Geo::Vec3 spot{ p.x, p.y, z };
            std::vector<Geo::Vec3> path;
            if (!nav.Walkable(spot) || !nav.Find(Geo::Vec3{ facts.runner.x, facts.runner.y, z }, spot, path))
                return false;
            float way = 0.f;
            for (std::size_t i = 1; i < path.size(); ++i)
                way += Geo::Dist2d(path[i - 1].x, path[i - 1].y, path[i].x, path[i].y);
            if (way > legYd + kDetourYd)
                return false;
            float const lift = bot->GetCollisionHeight();
            return bot->GetMap()->isInLineOfSight(facts.runner.x, facts.runner.y, z + lift, p.x, p.y, z + lift,
                bot->GetPhaseMask(), LINEOFSIGHT_ALL_CHECKS, VMAP::ModelIgnoreFlags::Nothing);
        };

        Flee::Choice const choice = Flee::Pick(spec, facts, inside, ok);
        Leg leg;
        leg.point = { choice.point.x, choice.point.y, z };
        leg.regionYd = spec.regionYd;
        leg.rest = choice.rest;
        leg.kept = choice.kept;
        return leg;
    }
}
