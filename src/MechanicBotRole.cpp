/*
 * mod-boss-mechanics: role constraints v2 and the tank tasks' inputs (STAGE-M3-HANDOFF §3.7, §3.8, WP-C).
 */

#include "MechanicBotGuard.h"

#if BOSS_MECHANICS_WITH_BOTS

#include "MechanicBotRole.h"
#include "BossMechanicsConfig.h"
#include "Creature.h"
#include "Group.h"
#include "Map.h"
#include "MechanicBotBrain.h"
#include "MechanicDescriptorView.h"
#include "MechanicRegistry.h"
#include "MechanicViewRules.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "PlayerbotAIConfig.h"
#include "Playerbots.h"
#include <algorithm>
#include <cmath>
#include <list>

namespace BossMechanics
{
    namespace
    {
        // Role band (M2's numbers, §3.4 of the M2 handoff).
        constexpr float kMeleeSlackYd = 0.5f;
        constexpr float kRangedMinYd = 8.f;
        constexpr float kRangedExtraYd = 6.f;
        constexpr float kFollowExtraYd = 2.f;
        // Healer Reach: members within HealDistance - kReachSlackYd; each yard beyond costs kReachWeightPerYd.
        constexpr float kReachSlackYd = 2.f;
        constexpr float kReachWeightPerYd = 1.f;
        // Tank facing ring: bearings every kRingStepDeg, radius kept kRingInsetYd inside [stop, melee range].
        constexpr float kRingStepDeg = 15.f;
        constexpr float kRingInsetYd = 0.5f;
        // Tank facing: oracle path calls per re-facing search.
        constexpr uint32 kRefacePathChecks = 3;
        // Drag-out: the victim stands inside, or within this of, a lasting hazard.
        constexpr float kDragNearYd = 3.f;
        // Drag-out: a hazard counts as lasting when it stays hot at least this much longer.
        constexpr Milliseconds kDragLasting{ 2000 };
        // Drag-out (Gnomeregan fallout fix B): a drag that hit Park.HoldCapMs rests this long, then a new episode.
        constexpr Milliseconds kDragRearm{ 4000 };

        Geo::Vec3 PosOf(WorldObject const* o)
        {
            return { o->GetPositionX(), o->GetPositionY(), o->GetPositionZ() };
        }

        bool SameMap(Player const* a, Player const* b)
        {
            return a && b && a->IsInWorld() && b->IsInWorld() && a->GetMap() == b->GetMap();
        }

        // f(Player* member) for every other alive group member on the bot's map.
        template <class F>
        void ForEachMember(Player* bot, F&& f)
        {
            Group* group = bot->GetGroup();
            if (!group)
                return;
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->GetSource();
                if (!member || member == bot || !SameMap(bot, member) || !member->IsAlive() || member->IsGameMaster())
                    continue;
                f(member);
            }
        }
    }

    Player* BotRole::NearestGroupTank(Player* bot)
    {
        Player* best = nullptr;
        float bestDist = 0.f;
        ForEachMember(bot, [&](Player* member)
        {
            if (!PlayerbotAI::IsTank(member))
                return;
            float const d = bot->GetExactDist2d(member);
            if (!best || d < bestDist)
            {
                best = member;
                bestDist = d;
            }
        });
        return best;
    }

    float BotRole::HealerReachYd()
    {
        return std::max(0.f, sPlayerbotAIConfig.HealDistance - kReachSlackYd);
    }

    float BotRole::HealerTankYd(Player* bot)
    {
        if (!bot->IsInCombat() || !PlayerbotAI::IsHeal(bot))
            return -1.f;
        Player const* tank = NearestGroupTank(bot);
        return tank ? bot->GetExactDist2d(tank) : -1.f;
    }

    Solver::RoleBand BotRole::RoleBandOf(PlayerbotAI* botAI, Player* bot, BotConfig const& cfg)
    {
        Solver::RoleBand band;
        if (bot->IsInCombat())
        {
            Unit* anchor = bot->GetVictim();
            bool const healer = PlayerbotAI::IsHeal(bot);
            if (healer)
                if (Player* tank = NearestGroupTank(bot))
                    anchor = tank;
            if (!anchor || !anchor->IsInWorld() || anchor->GetMap() != bot->GetMap())
                return band;
            band.present = true;
            band.anchor = PosOf(anchor);
            if (healer || (PlayerbotAI::IsRanged(bot) && !PlayerbotAI::IsTank(bot)))
            {
                band.minYd = kRangedMinYd;
                band.maxYd = cfg.rangedDistanceYd + kRangedExtraYd;
            }
            else
            {
                band.minYd = 0.f;
                band.maxYd = std::max(0.f, bot->GetMeleeRange(anchor) - kMeleeSlackYd);
            }
            return band;
        }

        Player* anchor = botAI->GetMaster();
        if (anchor == bot || !SameMap(bot, anchor))
            anchor = botAI->GetGroupLeader();
        if (!anchor || anchor == bot || !SameMap(bot, anchor))
            return band;
        band.present = true;
        band.anchor = PosOf(anchor);
        band.minYd = 0.f;
        band.maxYd = sPlayerbotAIConfig.FollowDistance + kFollowExtraYd;
        return band;
    }

    Unit* BotRole::RangedSightTargetOf(Player* bot)
    {
        if (!bot->IsInCombat() || PlayerbotAI::IsHeal(bot) || PlayerbotAI::IsTank(bot) || !PlayerbotAI::IsRanged(bot))
            return nullptr;
        Unit* target = bot->GetVictim();
        if (!target)
            if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot))
                if (Value<Unit*>* cur = botAI->GetAiObjectContext()->GetValue<Unit*>("current target"))
                    target = cur->Get();
        if (!target || !target->IsAlive() || !target->IsInWorld() || target->GetMap() != bot->GetMap())
            return nullptr;
        return target;
    }

    void BotRole::FillSightReach(Player* bot, BotConfig const& cfg, Solver::Input& in)
    {
        in.sight = Solver::Sight();
        in.reach = Solver::Reach();
        if (!bot->IsInCombat())
            return;
        // Maraudon CLEAR2: ranged DPS had no sight term, so every escape, Fallback and hold spot was blind to the
        // Corruption Spewer between them and Noxxion (hundreds of failed casts). One point at the current target,
        // scored like the healer's tank point. No Reach: DC and stock own spell range.
        if (!PlayerbotAI::IsHeal(bot))
        {
            Unit* target = RangedSightTargetOf(bot);
            if (!target || !cfg.rangedMaxSightChecks || cfg.rangedSightWeight <= 0.f)
                return;
            in.sight.maxChecks = cfg.rangedMaxSightChecks;
            in.sight.points.push_back(PosOf(target));
            in.sight.weights.push_back(cfg.rangedSightWeight);
            return;
        }
        Player* tank = NearestGroupTank(bot);
        in.sight.maxChecks = cfg.healerMaxSightChecks;
        if (cfg.healerMaxSightChecks && cfg.healerSightWeight > 0.f)
        {
            if (tank)
            {
                in.sight.points.push_back(PosOf(tank));
                in.sight.weights.push_back(cfg.healerSightWeight);
            }
            ForEachMember(bot, [&](Player* member)
            {
                if (member == tank)
                    return;
                in.sight.points.push_back(PosOf(member));
                in.sight.weights.push_back(cfg.healerSightWeight * 0.5f);
            });
        }
        in.reach.maxYd = HealerReachYd();
        in.reach.weightPerYd = kReachWeightPerYd;
        ForEachMember(bot, [&](Player* member) { in.reach.points.push_back(PosOf(member)); });
    }

    bool BotRole::PlannedSpotOf(Player const* member, Geo::Vec3& spot, float& facing)
    {
        if (!member)
            return false;
        PlayerbotAI* ai = GET_PLAYERBOT_AI(const_cast<Player*>(member));
        if (!ai || IsSelfBot(const_cast<Player*>(member)))
            return false;
        MechanicBotState const* st = BotBrain::StateOf(ai);
        if (!st)
            return false;
        bool const planned = st->mode == MechanicBotMode::Escape || st->mode == MechanicBotMode::Hold
            || st->mode == MechanicBotMode::Freeze;
        // No plan and no facing to hold: the view places it at its current spot with drift slack.
        if (!planned && !st->lookOwed)
            return false;
        spot = planned ? st->plan.target : PosOf(member);
        facing = st->lookOwed ? st->lookFacing : (st->plan.hasFacing ? st->plan.facing : member->GetOrientation());
        return true;
    }

    float BotRole::ChaseStopYd(Unit const* chaser, Unit const* target)
    {
        // TargetedMovementGenerator's GetChaseRange (hover ignored: bosses that chase on foot) + CONTACT_DISTANCE.
        return chaser->GetCombatReach() + target->GetCombatReach() + CONTACT_DISTANCE;
    }

    void BotRole::UpdateFrontalSources(Player* bot, Registry const& reg, MechanicBotState& st, BotConfig const& cfg,
        Milliseconds now)
    {
        if (!cfg.tankFacingEnable || !bot->IsInCombat())
        {
            st.frontalSources.clear();
            return;
        }
        // Learn: every tank-exempt shape whose exempt victim is the bot, sourced on a creature, that faces the victim
        // (a rear or side shape needs no facing: STAGE-M3-R-REPORT M-1). Every distinct front shape is kept.
        for (uint32 id : st.viewInfo.tankFrontals)
        {
            ActiveMechanic const* m = reg.Find(id);
            if (!m || !m->anchor.IsUnit() || !m->anchor.unit.IsCreatureOrVehicle() || !ViewRules::FacesVictim(m->shape))
                continue;
            auto it = std::find_if(st.frontalSources.begin(), st.frontalSources.end(),
                [&](MechanicBotState::FrontalSource const& f) { return f.source == m->anchor.unit; });
            if (it == st.frontalSources.end())
                it = st.frontalSources.insert(st.frontalSources.end(), MechanicBotState::FrontalSource());
            it->source = m->anchor.unit;
            ViewRules::RememberFrontShape(it->shapes, m->shape);
            it->marginYd = cfg.safetyMarginYd;
        }
        // Wailing Caverns BM-W1 (F25): with aimed units, the victim's own victim-facing cones and lines are learned
        // whether or not they spare the tank (Verdan's Slam hits it too): the aim needs the shape. Never a decoy.
        Unit const* victim = bot->GetVictim();
        if (st.descriptor.Active() && !st.descriptor.descriptor.frontalAims.empty() && victim
            && victim->GetGUID().IsCreatureOrVehicle())
        {
            ObjectGuid const source = victim->GetGUID();
            reg.ForEachActive(now, [&](ActiveMechanic const& m)
            {
                if (!m.IsShapeKind() || m.decoy || !m.anchor.IsUnit() || m.anchor.unit != source
                    || !ViewRules::FacesVictim(m.shape))
                    return;
                auto it = std::find_if(st.frontalSources.begin(), st.frontalSources.end(),
                    [&](MechanicBotState::FrontalSource const& f) { return f.source == source; });
                if (it == st.frontalSources.end())
                    it = st.frontalSources.insert(st.frontalSources.end(), MechanicBotState::FrontalSource());
                it->source = source;
                ViewRules::RememberFrontShape(it->shapes, m.shape);
                it->marginYd = cfg.safetyMarginYd;
            });
        }
        // Forget: the source is gone, dead, or no longer on the bot.
        std::erase_if(st.frontalSources, [&](MechanicBotState::FrontalSource const& f)
        {
            Creature const* c = ObjectAccessor::GetCreature(*bot, f.source);
            return f.shapes.empty() || !c || !c->IsAlive() || c->GetVictim() != bot;
        });
        // Sunken Temple F-1b (D5 F75): the members the descriptor aims the frontal at (a unit entry on a player,
        // `when` holding) never block a re-facing: the Avatar's carriers must stand in Drain Blood.
        std::vector<std::uint64_t> aimedMembers;
        if (!st.frontalSources.empty() && st.descriptor.Active())
        {
            Desc::Context const ctx = ContextOf(st.descriptor, bot);
            for (FrontalAimEntry const& e : st.descriptor.descriptor.frontalAims)
            {
                if (!e.guid || !(e.weight > 0.f) || !std::isfinite(e.weight))
                    continue;
                Player const* member = ObjectAccessor::GetPlayer(*bot, ObjectGuid(e.guid));
                if (!member || !SameMap(bot, member))
                    continue;
                if (Desc::Holds(e.when, FactsOf(st.descriptor, reg, member, now), ctx))
                    aimedMembers.push_back(e.guid);
            }
        }
        for (MechanicBotState::FrontalSource& f : st.frontalSources)
            f.aimedMembers = aimedMembers;
    }

    namespace
    {
        // Every other alive group member's planned spot (else where it stands), for the frontal tests; Sunken Temple
        // F-1b (D5 F75): never a member the descriptor aims `f` at (ViewRules::BlockingMembers).
        std::vector<Geo::Vec3> MemberSpots(Player* bot, MechanicBotState::FrontalSource const& f)
        {
            std::vector<ViewRules::MemberSpot> spots;
            ForEachMember(bot, [&](Player* member)
            {
                Geo::Vec3 spot = PosOf(member);
                float facing = 0.f;
                BotRole::PlannedSpotOf(member, spot, facing);
                spots.push_back({ member->GetGUID().GetRawValue(), spot });
            });
            return ViewRules::BlockingMembers(spots, f.aimedMembers);
        }

        // BM-S (F51): protected units farther than this beyond the shapes' reach from the source are never held.
        constexpr float kProtectSearchExtraYd = 2.f;
    }

    bool BotRole::FrontalHitsGroup(Player* bot, Unit const* source, MechanicBotState::FrontalSource const& f,
        Geo::Vec3 const& tankAt, float facingSlackDeg)
    {
        return ViewRules::FrontalHits(f.shapes, PosOf(source), tankAt, MemberSpots(bot, f), f.marginYd,
            facingSlackDeg);
    }

    namespace
    {
        // BM-S (F51) / BM-W1 (F25): the live units of `entries` near `source` (`when` holding, each with its entry's
        // weight; a unit listed twice counts its largest weight once).
        std::vector<ViewRules::ProtectedUnit> UnitsNear(Player* bot, Registry const& reg, DescriptorView& v,
            Unit const* source, MechanicBotState::FrontalSource const& f, Milliseconds now,
            std::vector<FrontalProtectEntry> const& entries)
        {
            std::vector<ViewRules::ProtectedUnit> out;
            if (!v.Active() || entries.empty() || !source)
                return out;
            float reach = 0.f;
            for (Shape const& shape : f.shapes)
                reach = std::max(reach, Geo::Bounds(shape));
            reach += f.marginYd + kProtectSearchExtraYd;
            Desc::Context const ctx = ContextOf(v, bot);
            std::vector<std::pair<ObjectGuid, float>> seen;     // a unit listed twice counts its largest weight once
            auto consider = [&](Unit const* u, FrontalProtectEntry const& e)
            {
                if (!u || !u->IsInWorld() || !u->IsAlive() || u->GetMap() != bot->GetMap() || u == source)
                    return;
                if (source->GetExactDist2d(u) > reach)
                    return;
                if (!Desc::Holds(e.when, FactsOf(v, reg, u, now), ctx))
                    return;
                auto it = std::find_if(seen.begin(), seen.end(), [u](auto const& x)
                {
                    return x.first == u->GetGUID();
                });
                if (it == seen.end())
                    seen.emplace_back(u->GetGUID(), e.weight);
                else
                    it->second = std::max(it->second, e.weight);
            };
            for (FrontalProtectEntry const& e : entries)
            {
                if (!(e.weight > 0.f) || !std::isfinite(e.weight))
                    continue;
                if (e.guid)
                {
                    consider(ObjectAccessor::GetUnit(*bot, ObjectGuid(e.guid)), e);
                    continue;
                }
                if (!e.entry)
                    continue;
                std::list<Creature*> found;
                source->GetCreatureListWithEntryInGrid(found, e.entry, reach);
                for (Creature const* c : found)
                    consider(c, e);
            }
            for (auto const& [guid, weight] : seen)
                if (Unit const* u = ObjectAccessor::GetUnit(*bot, guid))
                    out.push_back({ PosOf(u), weight });
            return out;
        }
    }

    std::vector<ViewRules::ProtectedUnit> BotRole::ProtectedUnits(Player* bot, Registry const& reg,
        MechanicBotState& st, Unit const* source, MechanicBotState::FrontalSource const& f, Milliseconds now)
    {
        return UnitsNear(bot, reg, st.descriptor, source, f, now, st.descriptor.descriptor.frontalProtects);
    }

    std::vector<ViewRules::ProtectedUnit> BotRole::AimedUnits(Player* bot, Registry const& reg,
        MechanicBotState& st, Unit const* source, MechanicBotState::FrontalSource const& f, Milliseconds now)
    {
        return UnitsNear(bot, reg, st.descriptor, source, f, now, st.descriptor.descriptor.frontalAims);
    }

    ViewRules::FrontalScore BotRole::FrontalScoreAt(Player* bot, Unit const* source,
        MechanicBotState::FrontalSource const& f, Geo::Vec3 const& tankAt, float facingSlackDeg,
        std::vector<ViewRules::ProtectedUnit> const& protects, std::vector<ViewRules::ProtectedUnit> const& aims)
    {
        return ViewRules::ScoreFrontal(f.shapes, PosOf(source), tankAt, MemberSpots(bot, f), protects, f.marginYd,
            facingSlackDeg, aims);
    }

    bool BotRole::TankRefacePlan(Player* bot, Unit const* source, MechanicBotState::FrontalSource const& f,
        Solver::Input const& in, float facingSlackDeg, Solver::PathOracle& oracle, Solver::Plan& out,
        std::vector<ViewRules::ProtectedUnit> const& protects, ViewRules::FrontalScore const& now,
        std::vector<ViewRules::ProtectedUnit> const& aims)
    {
        Geo::Vec3 const s = PosOf(source);
        float const lo = ChaseStopYd(source, bot) + kRingInsetYd;
        float const hi = std::max(lo, source->GetMeleeRange(bot) - kRingInsetYd);
        float const r = std::clamp(Geo::Dist2d(s.x, s.y, in.bot.x, in.bot.y), lo, hi);
        float const here = std::atan2(in.bot.y - s.y, in.bot.x - s.x);
        int const steps = static_cast<int>(std::lround(360.f / kRingStepDeg));
        Milliseconds const horizonEnd = in.now + in.params.horizon;
        std::vector<Geo::Vec3> const members = MemberSpots(bot, f);
        uint32 checks = 0;
        // The path check of one candidate: true = `out` is the plan.
        auto tryPath = [&](Geo::Vec3 const& p) -> bool
        {
            ++checks;
            std::vector<Geo::Vec3> path;
            if (!oracle.Find(in.bot, p, path) || path.empty())
                return false;
            Solver::PathCheck const pc = Solver::CheckPath(in, path, in.now, false);
            if (!pc.ok)
                return false;
            out = Solver::Plan();
            out.outcome = Solver::Outcome::Move;
            out.target = path.back();
            out.path = std::move(path);
            out.arriveAt = pc.arriveAt;
            out.holdUntil = pc.arriveAt;
            out.pathChecks = checks;
            return true;
        };
        // BM-S (F51): member-free points that still hold a protected unit wait for the second round.
        std::vector<Geo::Vec3> deferred;
        std::vector<ViewRules::FrontalScore> deferredScores;
        // Nearest bearings first: +step, -step, +2 step, ...
        for (int k = 1; k <= steps / 2 && checks < kRefacePathChecks; ++k)
        {
            for (int sign : { 1, -1 })
            {
                float const b = here + sign * k * Geo::DegToRad(kRingStepDeg);
                Geo::Vec3 p{ s.x + std::cos(b) * r, s.y + std::sin(b) * r, in.bot.z };
                if (!oracle.Walkable(p))
                    continue;
                ViewRules::FrontalScore const score = ViewRules::ScoreFrontal(f.shapes, s, p, members, protects,
                    f.marginYd, facingSlackDeg, aims);
                if (score.members)
                    continue;
                float const travelYd = Geo::Dist2d(in.bot.x, in.bot.y, p.x, p.y);
                Milliseconds const arrival = in.now + in.params.startDelay
                    + Milliseconds(static_cast<int64>(travelYd / std::max(0.1f, in.speed) * 1000.f));
                if (!Solver::TargetOk(in, p, arrival, std::max(arrival, horizonEnd)))
                    continue;
                // BM-W1 (F25): with aims every member-free point is ranked (most aim weight first), never taken in
                // bearing order.
                if (score.weight > 0.f || !aims.empty())
                {
                    deferred.push_back(p);
                    deferredScores.push_back(score);
                    continue;
                }
                if (checks >= kRefacePathChecks)
                    return false;
                if (tryPath(p))
                    return true;
            }
        }
        // BM-S (F51): no point spares every protected unit: the member-free ones that hold less than now, least
        // weight first (ViewRules::RefaceOrder; never one that holds a member).
        for (std::size_t i : ViewRules::RefaceOrder(deferredScores, now))
        {
            if (checks >= kRefacePathChecks)
                return false;
            if (tryPath(deferred[i]))
                return true;
        }
        return false;
    }

    bool BotRole::FillPark(Player* bot, Registry const& reg, MechanicBotState& st, BotConfig const& cfg,
        Milliseconds now, Solver::Input& in)
    {
        in.park = Solver::Park();
        st.parking = false;
        if (!cfg.parkEnable || !bot->IsInCombat())
        {
            st.parkSince.clear();
            st.dragSince.clear();
            return false;
        }
        std::erase_if(st.parkSince, [&reg, now](auto const& kv)
        {
            ActiveMechanic const* m = reg.Find(kv.first);
            return !m || !m->IsActive(now);
        });
        Milliseconds const cap(cfg.parkHoldCapMs);
        auto capped = [&](uint32 key)
        {
            auto it = st.parkSince.try_emplace(key, now).first;
            return now - it->second > cap;
        };

        // A Park zone whose parked unit is the bot's victim: the first one, or (WP-RF) among ParkTogether zones the
        // newest (a rolling front's next ring: its slice is the one still to come; the older ring's band has passed
        // or is passing, and the hazards keep the tank out of it until it has).
        ActiveMechanic const* chosen = nullptr;
        Unit const* chosenUnit = nullptr;
        for (uint32 id : st.viewInfo.parks)
        {
            ActiveMechanic const* m = reg.Find(id);
            if (!m || !m->park || !m->IsActive(now))
                continue;
            Unit const* parked = ObjectAccessor::GetUnit(*bot, m->ParkedUnit());
            if (!parked || !parked->IsAlive() || parked->GetVictim() != bot || capped(id))
                continue;
            if (!chosen || (chosen->parkTogether && m->parkTogether && m->resolveAt > chosen->resolveAt))
            {
                chosen = m;
                chosenUnit = parked;
            }
            if (!chosen->parkTogether)
                break;
        }
        if (chosen)
        {
            ActiveMechanic const* m = chosen;
            Unit const* parked = chosenUnit;
            uint32 const id = m->id;
            Geo::Pose pose;
            Shape const shape = reg.EffectiveShape(*m, pose);
            Solver::Park& pk = in.park;
            pk.present = true;
            pk.inside = true;
            pk.together = m->parkTogether;      // WP-RF: a front's slice, the tank inside it with the boss
            pk.boss = PosOf(parked);
            pk.stopYd = ChaseStopYd(parked, bot);
            pk.triggerYd = parked->GetMeleeRange(bot);
            pk.depthYd = cfg.parkDepthYd;
            pk.zone.id = id;
            pk.zone.shape = shape;
            pk.zone.poses = { pose };
            pk.zone.marginYd = ViewRules::RegionMarginYd(shape, cfg.safetyMarginYd);
            pk.zone.from = m->resolveAt;
            pk.zone.to = m->expireAt;
            // Dire Maul BM-D1 (F18, MechanicRef::ParkClear): the stop must also clear every lasting hazard by
            // Park.DepthYd, as a drag-out's does (Solver::Detail::ParkStopOk): the bot's own lasting hazards and the
            // lasting zones other members are eligible for, wherever they lie, the parked zone itself aside. Zevrim
            // parked on the tank's lane and out of every pool and old wall at once. Off: Park as before (avoid empty).
            if (m->parkClear)
            {
                for (Solver::Hazard const& h : in.hazards)
                    if (h.id != id && Solver::Detail::DragLasting(h, now))
                        pk.avoid.push_back(h);
                reg.ForEachActive(now, [&](ActiveMechanic const& other)
                {
                    if (other.id == id || !other.IsShapeKind() || !other.persist || other.mine || other.decoy
                        || reg.IsEligible(other, bot) || reg.EligiblePlayers(other).empty())
                        return;
                    Solver::Hazard h;
                    h.id = other.id;
                    Geo::Pose otherPose;
                    h.shape = reg.EffectiveShape(other, otherPose);
                    h.poses = { otherPose };
                    h.marginYd = cfg.safetyMarginYd;
                    h.timing = Solver::MakeInterval(other.resolveAt, other.persist->until);
                    if (Solver::Detail::DragLasting(h, now))
                        pk.avoid.push_back(std::move(h));
                });
            }
            st.parking = true;
            return true;
        }

        // A live hard region (a claimed shelter or a Stack) is the bot's job and a mob following it in is harmless:
        // no drag-out. Maraudon CLEAR4 (tr-20261219-140213-5): the drag re-added Vyletongue's ranged-only 21 yd
        // keep-off ring round the claimed cloud, unlifted, so every shelter spot failed ParkOk and the tank froze.
        if (std::any_of(in.regions.begin(), in.regions.end(),
                [&in](Solver::Region const& r) { return r.hard && Solver::Detail::RegionLive(in, r); }))
            return false;

        // Drag-out: the bot's victim stands in (or next to) a lasting hazard the bot is eligible for.
        Unit* victim = bot->GetVictim();
        if (!victim || !victim->IsAlive() || victim->GetVictim() != bot || victim->IsPlayer())
            return false;
        Geo::Vec3 const v = PosOf(victim);
        Solver::Park& pk = in.park;
        auto lastingNear = [&](Solver::Hazard const& h)
        {
            return !h.synthetic && h.timing.type == Solver::TimingType::Interval && h.timing.from <= now
                && h.timing.to >= now + kDragLasting && Solver::Detail::MinSd(h.shape, h.poses, v) <= kDragNearYd;
        };
        for (Solver::Hazard const& h : in.hazards)
        {
            if (!lastingNear(h))
                continue;
            pk.avoid.push_back(h);
        }
        // Lasting zones the tank is not eligible for (a role=nontank puddle) are not in its view, but the melee at
        // the victim take them: drag out of those too (STAGE-M3-R-REPORT n-2).
        reg.ForEachActive(now, [&](ActiveMechanic const& m)
        {
            if (!m.IsShapeKind() || !m.persist || m.mine || m.decoy || reg.IsEligible(m, bot)
                || reg.EligiblePlayers(m).empty())
                return;
            Solver::Hazard h;
            h.id = m.id;
            Geo::Pose pose;
            h.shape = reg.EffectiveShape(m, pose);
            h.poses = { pose };
            h.marginYd = cfg.safetyMarginYd;
            h.timing = Solver::MakeInterval(m.resolveAt, m.persist->until);
            if (!lastingNear(h))
                return;
            pk.avoid.push_back(std::move(h));
        });
        // Fix B: the hold cap runs per drag-out episode (Solver::DragOutCapped), not per hazard lifetime. Review R
        // M-3: the clock runs only on the hazards the drag has not yet satisfied (the victim's spot is short of
        // Park.DepthYd outside them, Solver::DragUnsatisfied); a done drag ends its episode though the pool stays
        // within kDragNearYd, so each new pool under him gets a fresh cap.
        std::vector<uint32> const near = Solver::DragUnsatisfied(pk.avoid, v, cfg.parkDepthYd);
        if (Solver::DragOutCapped(st.dragSince, near, now, cap, kDragRearm) || pk.avoid.empty())
        {
            pk = Solver::Park();
            return false;
        }
        pk.present = true;
        pk.inside = false;
        pk.boss = v;
        // Round 3 (HEROIC-3 fix 3): the group's center steers the drag (Solver::Detail::DragScore). Review R2-M1 (a):
        // the living members in combat within kDragGroupMaxYd of the boss only, at least two of them.
        std::vector<Geo::Vec3> members;
        ForEachMember(bot, [&](Player* member)
        {
            if (member->IsInCombat())
                members.push_back(PosOf(member));
        });
        pk.hasGroup = Solver::DragGroupCenter(members, v, pk.group);
        pk.stopYd = ChaseStopYd(victim, bot);
        pk.triggerYd = victim->GetMeleeRange(bot);
        pk.depthYd = cfg.parkDepthYd;
        st.parking = true;
        return true;
    }
}

#endif
