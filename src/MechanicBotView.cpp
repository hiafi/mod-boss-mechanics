/*
 * mod-boss-mechanics: the bots' view of the registry and the navmesh path oracle (STAGE-M2-HANDOFF §3.5, WP-B), the
 * player kinds, reservations and line of sight (STAGE-M3-HANDOFF §3.4, §3.6, WP-V).
 */

#include "MechanicBotView.h"
#include "BossMechanicsConfig.h"
#include "DetourNavMeshQuery.h"
#include "Log.h"
#include "Map.h"
#include "MapDefines.h"
#include "MechanicAssign.h"
#include "MechanicBotFlee.h"
#include "MechanicFlightGround.h"
#include "MechanicProviders.h"
#include "MechanicRegistry.h"
#include "MechanicViewRules.h"
#include "ModelIgnoreFlags.h"
#include "MoveSpline.h"
#include "ObjectAccessor.h"
#include "PathGenerator.h"
#include "Player.h"
#include "StringFormat.h"
#include "Unit.h"
#include "WorldSession.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace BossMechanics
{
    namespace
    {
        constexpr char const* kLog = "module.bossmechanics.bots";

        // Gnomeregan HEROIC-13 G: the exclusive Soak groups' claim lines print once per change of the claims or the
        // reasons, not once per bot and pass (every bot computes the same claims). `key`: the map instance, tag and
        // owner; `sig`: a hash of the claim content (never the poses). Any map thread.
        bool ClaimLineChanged(uint64 key, uint64 sig)
        {
            static std::mutex lock;
            static std::unordered_map<uint64, uint64> last;
            std::lock_guard<std::mutex> guard(lock);
            if (last.size() > 512)
                last.clear();
            auto [it, added] = last.try_emplace(key, sig);
            if (!added && it->second == sig)
                return false;
            it->second = sig;
            return true;
        }

        // FNV-1a over 64-bit words (the claim log's key and signature).
        void HashMix(uint64& h, uint64 v)
        {
            for (int i = 0; i < 8; ++i)
            {
                h ^= (v >> (i * 8)) & 0xFF;
                h *= 1099511628211ULL;
            }
        }

        // A path whose end lands farther than this from the asked point goes somewhere else (the solver validates
        // and scores the real end of every accepted path, so this only keeps a candidate from turning into another).
        constexpr float kMaxEndShiftYd = 3.f;
        // Debug: an accepted end this far from the asked point counts as shifted.
        constexpr float kShiftedYd = 0.5f;
        // Walkability probe: a walkable polygon must lie within this horizontally (the snap distance), and within
        // kProbeUpYd vertically (ramps and stairs: the candidates carry the bot's z; PathGenerator's first search box
        // is as tall).
        constexpr float kProbeSnapYd = 1.f;
        constexpr float kProbeUpYd = 5.f;
        constexpr float kProbeMovedYd = 0.05f;
        // NavOracle::MeshReaches: the polygons one ray may cross. Straight: how far from the probed height its end may
        // lie, and how far short of the point (on a polygon's edge) the ray may stop.
        // A path's last hop: its points carry the floor's height (a game object's too, above the mesh), its end may
        // overhang the mesh a little, its start is found as PathGenerator does.
        constexpr int kLinePolys = 64;
        constexpr float kLineEndZYd = 1.f;
        constexpr float kLineShortYd = 0.1f;
        constexpr float kHopEndZYd = 5.f;
        constexpr float kEndBelowYd = 1.5f;     // an end this far under the mesh is a drop off a rim
        constexpr float kHopShortYd = 0.5f;
        constexpr float kHopStartYd = 3.f;
        // MeshUnder: the samples of a hop no longer than about one PathGenerator step (4 yd).
        constexpr float kHopSampledYd = 5.f;
        constexpr float kHopSampleYd = 0.5f;
        constexpr float kHopSampleUpYd = 2.f;
        // The steepest hop of a path: a slope (1.75 per yard, the mesh's 60 degrees) and a step.
        constexpr float kHopDropYd = 3.f;
        constexpr float kHopDropPerYd = 1.75f;
        // A path whose first point is this close to `from` already starts there.
        constexpr float kPathStartToleranceYd = 0.1f;
        // Drift: the anchor is assumed to move for at most this long before the hazard's first window.
        constexpr Milliseconds kMaxDriftLead{ 1000 };
        // Hazards whose shape lies farther than (run speed x horizon) + this from the bot are left out.
        constexpr float kReachSlackYd = 5.f;
        // Stratholme X1: a walking carrier's soft circle (Input::softHazards) is widened by this (its next steps).
        constexpr float kLiveCarrierSlackYd = 0.5f;
        // Self-check: windows may differ by this much (rounding).
        constexpr Milliseconds kSelfCheckToleranceMs{ 1 };

        Geo::Vec3 ToVec(Position const& p)
        {
            return { p.GetPositionX(), p.GetPositionY(), p.GetPositionZ() };
        }

        // Wailing Caverns BM-W1 (F27, DropSpotRule::LongestRay): the free ray lengths from `owner` on the
        // DropSpot::kLongestRayBearings bearings (bearing i = i * 15 degrees), each the owner's own
        // GetFirstCollisionPosition (the charge's collision test), recast only when the owner has moved
        // kLongestRayRecastYd or the ray length changed. Cached per map instance and mechanic, per map thread.
        std::vector<float> const& LongestRayLengths(Unit* owner, uint32 mechanicId, float rayYd)
        {
            struct Cached
            {
                float x = 0.f;
                float y = 0.f;
                float rayYd = 0.f;
                std::vector<float> lengths;
            };
            thread_local std::unordered_map<uint64, Cached> cache;
            uint64 const key = (uint64(owner->GetMap()->GetInstanceId()) << 32) | mechanicId;
            float const x = owner->GetPositionX();
            float const y = owner->GetPositionY();
            auto it = cache.find(key);
            if (it != cache.end() && it->second.rayYd == rayYd
                && Geo::Dist2d(it->second.x, it->second.y, x, y) < DropSpot::kLongestRayRecastYd)
                return it->second.lengths;
            if (cache.size() > 256)
            {
                cache.clear();
                it = cache.end();
            }
            if (it == cache.end())
                it = cache.try_emplace(key).first;
            Cached& c = it->second;
            c.x = x;
            c.y = y;
            c.rayYd = rayYd;
            c.lengths.assign(DropSpot::kLongestRayBearings, 0.f);
            float const step = 2.f * float(M_PI) / float(DropSpot::kLongestRayBearings);
            for (uint32 i = 0; i < DropSpot::kLongestRayBearings; ++i)
            {
                // GetFirstCollisionPosition(dist, angle) turns `angle` by the owner's orientation: pass the bearing
                // relative to it.
                Position const end = owner->GetFirstCollisionPosition(rayYd, float(i) * step - owner->GetOrientation());
                c.lengths[i] = Geo::Dist2d(x, y, end.GetPositionX(), end.GetPositionY());
            }
            return c.lengths;
        }

        // The LongestRay preferred spot for `carrier` (DropSpot::PickLongestRay, DropSpot::LongestRayStandYd), at the
        // owner's z (the solver reads a preferred spot on x, y); nullopt when no ray is free.
        std::optional<Geo::Vec3> LongestRaySpot(Unit* owner, Player const* carrier, uint32 mechanicId,
            DropSpotRule const& rule)
        {
            std::vector<float> const& lengths = LongestRayLengths(owner, mechanicId, rule.longestRayYd);
            float const step = 2.f * float(M_PI) / float(DropSpot::kLongestRayBearings);
            float const ox = owner->GetPositionX();
            float const oy = owner->GetPositionY();
            float const mine = std::atan2(carrier->GetPositionY() - oy, carrier->GetPositionX() - ox);
            int const pick = DropSpot::PickLongestRay(lengths, 0.f, step, mine);
            if (pick < 0)
                return std::nullopt;
            float const stand = DropSpot::LongestRayStandYd(lengths[pick], rule.longestRayStandYd, rule.maxRangeYd);
            float const b = float(pick) * step;
            return Geo::Vec3{ ox + std::cos(b) * stand, oy + std::sin(b) * stand, owner->GetPositionZ() };
        }

        bool UnitMoves(Unit const* u)
        {
            return u->isMoving() || (u->movespline && !u->movespline->Finalized());
        }

        // Run speed of the fastest moving unit the hazard is anchored on (0 when none moves). `unitAnchored` is set
        // when either anchor is a unit at all.
        float AnchorDriftSpeed(Player const* bot, ActiveMechanic const& m, bool& unitAnchored)
        {
            float speed = 0.f;
            auto consider = [&](Anchor const& a)
            {
                if (!a.IsUnit())
                    return;
                unitAnchored = true;
                if (Unit const* u = ObjectAccessor::GetUnit(*bot, a.unit))
                    if (UnitMoves(u))
                        speed = std::max(speed, u->GetSpeed(MOVE_RUN));
            };
            consider(m.anchor);
            if (m.to)
                consider(*m.to);
            return speed;
        }

        // bot-pool-crossing A: the facts ViewRules::CrossableByDefault reads. A ZoneSet is lasting and on points.
        ViewRules::CrossFacts CrossFactsOf(ActiveMechanic const& m, bool unitAnchored)
        {
            ViewRules::CrossFacts f;
            f.persist = m.persist.has_value() || m.zoneSet.has_value();
            f.unitAnchored = unitAnchored;
            f.mine = m.mine.has_value();
            f.projectile = m.projectile.has_value();
            f.lethal = m.lethal;
            f.front = m.front.has_value();
            f.decoy = m.decoy;
            f.damage = m.damage.HasDamage();
            f.weakened = m.weakened;
            f.rider = m.damage.riderSpell != 0;
            f.optIn = m.crossable;
            f.noCross = m.noCross;
            return f;
        }

        // bot-pool-crossing B: one tick's flat damage on this bot (its role's share, as the resolve deals it).
        uint32 CrossTickDamage(Registry const& reg, ActiveMechanic const& m, Player const* bot)
        {
            return static_cast<uint32>(std::max<int32>(0, reg.ResolveDamageFor(m.id, bot)));
        }

        bool AnchoredOn(ActiveMechanic const& m, ObjectGuid const& guid)
        {
            return (m.anchor.IsUnit() && m.anchor.unit == guid) || (m.to && m.to->IsUnit() && m.to->unit == guid);
        }

        // Timing of one hazard and the start of its first window (for the drift lead).
        Solver::Timing TimingOf(ActiveMechanic const& m, Milliseconds now, Milliseconds hold, Milliseconds& firstAt)
        {
            Solver::Timing t;
            if (m.mine && m.detonateRequested)
                t = Solver::MakeInstant(now, hold);     // Detonate(): blows up on the next full update, anyone inside
            else if (m.mine)
            {
                Milliseconds const expire = m.expireAt >= Registry::kForever ? Solver::kForever : m.expireAt;
                // Armed only once the registry armed it: the arming update detonates on anyone inside, and it may
                // come a tick or more after armAt, so until then the strict window runs on to now (no grace).
                if (m.mine->armed)
                    t = Solver::MakeMineArmed(m.mine->armAt, expire, m.mine->grace);
                else
                {
                    t = Solver::MakeMineArming(m.mine->armAt, expire, m.mine->grace);
                    t.strictTo = now;
                }
            }
            else if (m.projectile && !m.projectile->unit.IsEmpty())
                t = Solver::MakeInterval(m.resolveAt, m.expireAt);  // tracked: per-point windows unreliable
            else if (m.projectile)
                t = Solver::MakeProjectile(ProjectileParamsOf(m), m.resolveAt);
            else if (m.persist)
                t = Solver::MakeInterval(m.detonateRequested && !m.resolved ? std::min(now, m.resolveAt)
                    : m.resolveAt, m.persist->until);
            else
            {
                // Plain: resolves on the first full map update at or after resolveAt (the next one when detonated),
                // so it stays live `hold` past that.
                t = Solver::MakeInstant(m.detonateRequested ? std::min(now, m.resolveAt) : m.resolveAt, hold);
            }
            firstAt = t.from;
            return t;
        }

        // Up to three interior points of the shape (shape-local layout, then posed), for the Debug self-check.
        std::array<Geo::Vec3, 3> SamplePoints(Shape const& shape, Geo::Pose const& pose)
        {
            float const f = Geo::ShapeFacing(shape, pose);
            auto at = [&](float bearing, float dist)
            {
                return Geo::Vec3{ pose.x + std::cos(bearing) * dist, pose.y + std::sin(bearing) * dist, pose.z };
            };
            switch (shape.type)
            {
                case ShapeType::Circle:
                    return { at(f, 0.f), at(f, shape.radius * 0.5f), at(f + Geo::kPi, shape.radius * 0.5f) };
                case ShapeType::Donut:
                {
                    float const mid = (shape.inner + shape.radius) * 0.5f;
                    return { at(f, mid), at(f + Geo::kTwoPi / 3.f, mid), at(f - Geo::kTwoPi / 3.f, mid) };
                }
                case ShapeType::Cone:
                    return { at(f, shape.length * 0.25f), at(f, shape.length * 0.5f), at(f, shape.length * 0.75f) };
                case ShapeType::Line:
                {
                    float const span = std::max(0.f, shape.length - shape.excludeStart);
                    return { at(f, shape.excludeStart + span * 0.25f), at(f, shape.excludeStart + span * 0.5f),
                        at(f, shape.excludeStart + span * 0.75f) };
                }
            }
            return { at(f, 0.f), at(f, 0.f), at(f, 0.f) };
        }

        bool Near(Milliseconds a, Milliseconds b)
        {
            return (a > b ? a - b : b - a) <= kSelfCheckToleranceMs;
        }

        // Debug: the solver's windows at three interior points must match Registry::HotWindows, transformed the way
        // TimingOf intends (plain: `to` + hold; mines: `from` only; tracked projectiles and pending detonations are
        // not comparable). Returns the mismatches (logged).
        uint32 SelfCheck(Registry const& reg, ActiveMechanic const& m, Solver::Hazard const& h, Milliseconds hold)
        {
            if (m.detonateRequested || (m.projectile && !m.projectile->unit.IsEmpty()) || h.poses.empty())
                return 0;
            // The registry has no margin and one pose: compare against the hazard without either (the solver widens a
            // projectile's body by the margin).
            Solver::Hazard exact = h;
            exact.marginYd = 0.f;
            exact.poses.resize(1);
            Geo::Pose const& pose = exact.poses.front();
            uint32 mismatches = 0;
            for (Geo::Vec3 const& p : SamplePoints(exact.shape, pose))
            {
                if (!Geo::Contains(exact.shape, pose, p))
                    continue;
                std::vector<HotWindow> const expect = reg.HotWindows(m, Position(p.x, p.y, p.z));
                std::vector<HotWindow> const got = Solver::WindowsAt(exact, p);
                bool ok = !expect.empty() && !got.empty();
                if (ok && m.mine)
                    ok = Near(got.front().from, expect.front().from);
                else if (ok)
                {
                    ok = got.size() == expect.size();
                    bool const plain = !m.projectile && !m.persist;
                    for (std::size_t i = 0; ok && i < got.size(); ++i)
                        ok = Near(got[i].from, expect[i].from)
                            && Near(got[i].to, plain ? expect[i].to + hold : expect[i].to);
                }
                if (ok)
                    continue;
                ++mismatches;
                auto const first = [](std::vector<HotWindow> const& w)
                {
                    return w.empty() ? std::pair<int64, int64>(0, 0)
                        : std::pair<int64, int64>(w.front().from.count(), w.front().to.count());
                };
                auto const [gotFrom, gotTo] = first(got);
                auto const [expFrom, expTo] = first(expect);
                LOG_WARN(kLog, "Self-check: mechanic {} ({} {}) at ({:.2f}, {:.2f}): solver {} window(s) from {} to "
                    "{}, registry {} window(s) from {} to {}", m.id, KindName(m.kind), ShapeName(m.shape.type), p.x,
                    p.y, got.size(), gotFrom, gotTo, expect.size(), expFrom, expTo);
            }
            return mismatches;
        }

        // Distance from (x, y) to the frame's rectangle (0 inside).
        float DistToFrame(Frame const& f, float x, float y)
        {
            float const c = std::cos(f.angle);
            float const s = std::sin(f.angle);
            float const dx = x - f.x;
            float const dy = y - f.y;
            float const fx = c * dx + s * dy;
            float const fy = -s * dx + c * dy;
            float const ox = fx < 0.f ? -fx : (fx > f.sizeX ? fx - f.sizeX : 0.f);
            float const oy = fy < 0.f ? -fy : (fy > f.sizeY ? fy - f.sizeY : 0.f);
            return std::hypot(ox, oy);
        }

        // ------------------------------------------------------------------------------------------------------------
        // Player kinds (M3, §3.4): regions, allies, carried shapes, synthetic hazards, Freeze, tasks
        // ------------------------------------------------------------------------------------------------------------

        // Self-check of a region: the solver's containment (margin 0, the live pose) at three interior points and one
        // point outside must agree with Registry::ContainsPoint for `who`. `outside` = also test the exterior point.
        uint32 RegionSelfCheck(Registry const& reg, ActiveMechanic const& m, Shape const& shape, Geo::Pose const& pose,
            ObjectGuid who, bool outside)
        {
            std::vector<Geo::Vec3> points;
            for (Geo::Vec3 const& p : SamplePoints(shape, pose))
                points.push_back(p);
            if (outside)
            {
                float const back = Geo::ShapeFacing(shape, pose) + Geo::kPi;
                float const d = Geo::Bounds(shape) + 1.f;
                points.push_back({ pose.x + std::cos(back) * d, pose.y + std::sin(back) * d, pose.z });
            }
            uint32 mismatches = 0;
            for (Geo::Vec3 const& p : points)
            {
                bool const got = Solver::SignedDistance(shape, pose, p) <= 0.f;
                if (got != Geo::Contains(shape, pose, p))
                    continue;   // on the edge (the two tests differ by their epsilon): not comparable
                bool const expect = reg.ContainsPoint(m, Position(p.x, p.y, p.z), who);
                if (got == expect)
                    continue;
                ++mismatches;
                LOG_WARN(kLog, "Self-check: {} {} ({}) at ({:.2f}, {:.2f}): solver {}, registry {}", KindName(m.kind),
                    m.id, ShapeName(shape.type), p.x, p.y, got ? "inside" : "outside",
                    expect ? "inside" : "outside");
            }
            return mismatches;
        }

        // The judge window of a player kind (§3.2 "Timing"): [resolveAt, resolveAt + hold] (from = now when a
        // detonation is pending), lasting Stack/Soak [resolveAt, until], HoldStill [resolveAt, expireAt].
        void PlayerWindow(ActiveMechanic const& m, Milliseconds now, Milliseconds hold, Milliseconds& from,
            Milliseconds& to)
        {
            Milliseconds const at = m.detonateRequested && !m.resolved ? std::min(now, m.resolveAt) : m.resolveAt;
            if (m.kind == Kind::HoldStill)
            {
                from = m.resolveAt;
                to = m.expireAt;
            }
            else if (m.persist)
            {
                from = at;
                to = m.persist->until >= Registry::kForever ? Solver::kForever : m.persist->until;
            }
            else
            {
                from = at;
                to = at + hold;
            }
        }

        Solver::Timing WindowTiming(ActiveMechanic const& m, Milliseconds from, Milliseconds to)
        {
            return m.persist ? Solver::MakeInterval(from, to) : Solver::MakeInstant(from, to - from);
        }

        bool Has(std::vector<ObjectGuid> const& list, ObjectGuid const& g)
        {
            return std::find(list.begin(), list.end(), g) != list.end();
        }

        Reservation const* ReservationOf(ActiveMechanic const& m, ObjectGuid const& g, Milliseconds now)
        {
            for (Reservation const& r : m.reservations)
                if (r.bot == g && r.until > now)
                    return &r;
            return nullptr;
        }

        // One pass over the player kinds for one bot (RefreshAllies, and BuildInput through it).
        class PlayerPass
        {
        public:
            PlayerPass(Registry const& reg, Player const* bot, Milliseconds now, BotViewOptions const& opt,
                BotViewHooks const* hooks, Solver::Input& in, BotViewInfo& info)
                : _reg(reg), _bot(bot), _self(bot->GetGUID()), _now(now), _opt(opt), _hooks(hooks), _in(in),
                _info(info) { }

            void Run(PerceptionFilter const* perceive, bool countHidden)
            {
                for (Solver::Hazard const& h : _in.hazards)
                    _baseHazards.emplace(h.id, &h - _in.hazards.data());

                std::vector<Solver::Hazard> extra;
                _reg.ForEachActive(_now - _opt.postResolveHold, [&](ActiveMechanic const& m)
                {
                    if (m.decoy)
                        return;     // a decoy is empty floor to the bots (Judge::DecoyFits)
                    if (m.bounds)
                        BoundsOf(m, *m.bounds);
                    if (m.clearBehind)
                        NoteThrow(m, perceive);
                    if (m.IsShapeKind())
                    {
                        if (m.flee && Has(Eligible(m), _self))
                            _flees.push_back(&m);   // Dire Maul BM-D2 (F60): planned after the pass
                        ShapeTasks(m);
                        ShapeKind(m, extra, perceive, countHidden);
                        return;
                    }
                    if (!Perceived(m, perceive, countHidden))
                        return;
                    switch (m.kind)
                    {
                        case Kind::Spread:
                        case Kind::RunOut:
                            Carriers(m, extra);
                            break;
                        case Kind::Stack:
                            if (m.IsCluster())
                                Cluster(m);
                            else
                                StackOrSoak(m, extra);
                            break;
                        case Kind::Soak:
                            StackOrSoak(m, extra);
                            break;
                        case Kind::Bait:
                            Bait(m, extra);
                            break;
                        case Kind::HoldStill:
                            HoldStill(m);
                            break;
                        case Kind::Spot:
                            SpotKind(m);
                            break;
                        case Kind::Jump:
                            JumpKind(m);
                            break;
                        case Kind::Hide:
                            HideKind(m, extra);
                            break;
                        case Kind::Gaze:
                            GazeKind(m);
                            break;
                        case Kind::Search:
                            SearchKind(m);      // Zul'Gurub BM-Z2
                            break;
                        case Kind::Screen:
                            ScreenKind(m);      // Zul'Gurub BM-Z2
                            break;
                        case Kind::Pools:
                            PoolsKind(m, extra);    // Zul'Gurub BM-Z3
                            break;
                        default:
                            break;
                    }
                });
                FleeLegs();
                Throws(perceive);
                for (Solver::Hazard& h : extra)
                    _in.hazards.push_back(std::move(h));
                // X2: the drop's enterable spots open for the carrier (Solver::LiftEnterable).
                Solver::LiftEnterable(_in, _dropEnterable);
                // Maraudon BM-MA1 (F39): the Zones open claim windows lift for this claimer.
                Solver::LiftForClaim(_in, _claimLifts);
            }

        private:
            // Molten Core BM-MC1 (F17): a ClearBehind mechanic that will send this bot: it carries it, or it is one of
            // the eligible of a shape nobody carries. Before its resolve only.
            void NoteThrow(ActiveMechanic const& m, PerceptionFilter const* perceive)
            {
                if (m.resolveAt <= _now || m.detonateRequested)
                    return;
                bool takes = false;
                if (!m.IsShapeKind())
                    takes = Has(_reg.Carriers(m), _self);
                else if (m.ClearBehindStands())
                    takes = Has(Eligible(m), _self) && !_reg.IsTankExempted(m, _bot);
                else
                    takes = (m.anchor.IsUnit() && m.anchor.unit == _self)
                        || (m.to && m.to->IsUnit() && m.to->unit == _self);
                if (!takes)
                    return;
                Milliseconds until = Solver::kForever;
                if (perceive && *perceive && !(*perceive)(m.id, until))
                {
                    _info.nextPerceptionAt = std::min(_info.nextPerceptionAt, until);
                    return;
                }
                _throws.push_back(&m);
                if (m.ClearBehindStands())
                    AddTask(m, BotTaskRole::Thrown, m.resolveAt, m.resolveAt);
            }

            // Perceived without its counters: ground the generic path counts, or out of the bot's reach.
            static bool Seen(ActiveMechanic const& m, PerceptionFilter const* perceive)
            {
                Milliseconds until = Solver::kForever;
                return !perceive || !*perceive || m.lethal || (*perceive)(m.id, until);
            }

            // The flights the bot is due (at most ClearBehind::kMaxThrows, the earliest), each with the pools and traps
            // it has seen that will be there (whole ZoneSets, not the nearest few its hazards hold).
            void Throws(PerceptionFilter const* perceive)
            {
                _in.throws.clear();
                if (_throws.empty())
                    return;
                std::sort(_throws.begin(), _throws.end(), [](ActiveMechanic const* a, ActiveMechanic const* b)
                {
                    return a->resolveAt != b->resolveAt ? a->resolveAt < b->resolveAt : a->id < b->id;
                });
                if (_throws.size() > ClearBehind::kMaxThrows)
                    _throws.resize(ClearBehind::kMaxThrows);
                for (ActiveMechanic const* m : _throws)
                {
                    Solver::Throw t;
                    t.id = m->id;
                    t.spec = *m->clearBehind;
                    t.landAt = m->resolveAt;
                    // The point named, else the unit a shape nobody carries sits on, else the owner.
                    ObjectGuid const from = m->ClearBehindStands() && m->anchor.IsUnit() ? m->anchor.unit : m->owner;
                    if (t.spec.fromPoint)
                        t.source = t.spec.source;
                    else if (Unit const* unit = ObjectAccessor::GetUnit(*_bot, from); unit && unit->IsInWorld())
                    {
                        t.source = ToVec(unit->GetPosition());
                        NoteMoving(unit);
                    }
                    else
                        continue;
                    if (m->ClearBehindStands())
                    {
                        t.shaped = true;
                        t.hit = _reg.EffectiveShape(*m, t.hitPose);
                    }
                    float const walk = _in.speed * std::chrono::duration<float>(m->resolveAt - _now).count();
                    FlightGround::Blockers(_reg, _in.bot, t.source, walk, t.spec, t.landAt,
                        [&](ActiveMechanic const& b)
                        {
                            return b.id != m->id && _reg.IsEligible(b, _bot) && Seen(b, perceive);
                        }, t.circles, t.shapes);
                    _in.throws.push_back(std::move(t));
                }
            }

            // Dire Maul BM-D2 (F60): the runner's next leg (BotFlee::Plan, every flee zone it runs from at once) is a
            // small region with a Runner task on each zone; a tank of a TankStays spec, or no live chaser: nothing.
            void FleeLegs()
            {
                if (_flees.empty())
                    return;
                std::optional<BotFlee::Leg> const leg = BotFlee::Plan(_bot, _flees, _in, _now);
                if (!leg)
                    return;
                _info.movingAnchors = true;     // the chasers move: the brain rebuilds the view on its recheck
                Geo::Pose pose;
                pose.x = leg->point.x;
                pose.y = leg->point.y;
                pose.z = leg->point.z;
                for (std::size_t i = 0; i < _flees.size(); ++i)
                {
                    ActiveMechanic const& m = *_flees[i];
                    Milliseconds firstAt{ 0 };
                    Solver::Timing const t = TimingOf(m, _now, _opt.postResolveHold, firstAt);
                    Milliseconds const to = std::max(t.from, t.to);
                    if (i == 0)
                        AddRegion(m, Shape::Circle(leg->regionYd), { pose }, _now, to);
                    AddTask(m, BotTaskRole::Runner, _now, to);
                }
            }

            bool Perceived(ActiveMechanic const& m, PerceptionFilter const* perceive, bool countHidden)
            {
                if (!perceive || !*perceive)
                    return true;
                Milliseconds until = Solver::kForever;
                if ((*perceive)(m.id, until))
                    return true;
                if (countHidden)
                    ++_info.hidden;
                _info.nextPerceptionAt = std::min(_info.nextPerceptionAt, until);
                return false;
            }

            void AddTask(ActiveMechanic const& m, BotTaskRole role, Milliseconds from, Milliseconds to, uint8 slot = 0)
            {
                BotTask t;
                t.mechanicId = m.id;
                t.kind = m.kind;
                t.role = role;
                t.from = from;
                t.to = to;
                t.slot = slot;
                _info.tasks.push_back(t);
            }

            std::vector<ObjectGuid> const& Eligible(ActiveMechanic const& m)
            {
                if (_eligibleFor != m.id)
                {
                    _eligible = _reg.EligiblePlayers(m);
                    _eligibleFor = m.id;
                }
                return _eligible;
            }

            bool IsBot(ObjectGuid const& g) const
            {
                return g == _self || (_hooks && _hooks->isBot && _hooks->isBot(g));
            }

            // Where `g` will stand at m's judge time (§3.4). nullopt: no reservation and the unit is not here.
            std::optional<ViewRules::Spot> SpotOf(ActiveMechanic const& m, ObjectGuid const& g)
            {
                ViewRules::SpotInputs s;
                if (Reservation const* r = ReservationOf(m, g, _now))
                {
                    s.hasReservation = true;
                    s.reserved = ToVec(r->point);
                    s.reservedFacing = r->facing;
                    return ViewRules::PlannedSpot(s, _opt.humanSlackYd, _opt.movingAnchorRecheck);
                }
                Unit const* u = ObjectAccessor::GetUnit(*_bot, g);
                if (!u || !u->IsInWorld() || u->GetMap() != _bot->GetMap())
                    return std::nullopt;
                s.isBot = IsBot(g);
                if (s.isBot && g != _self && _hooks && _hooks->plannedSpot)
                    s.hasPlan = _hooks->plannedSpot(g, s.plan, s.planFacing);
                s.now = ToVec(u->GetPosition());
                s.nowFacing = u->GetOrientation();
                s.moving = UnitMoves(u);
                s.speed = u->GetSpeed(MOVE_RUN);
                return ViewRules::PlannedSpot(s, _opt.humanSlackYd, _opt.movingAnchorRecheck);
            }

            // Index of g's ally entry in Input::allies (one per player and spot).
            std::optional<uint32> AllyIndex(ActiveMechanic const& m, ObjectGuid const& g)
            {
                std::optional<ViewRules::Spot> spot = SpotOf(m, g);
                if (!spot)
                    return std::nullopt;
                uint64 const raw = g.GetRawValue();
                for (std::size_t i = 0; i < _in.allies.size(); ++i)
                {
                    Solver::Ally const& a = _in.allies[i];
                    if (a.guid == raw && Geo::Dist2d(a.p.x, a.p.y, spot->p.x, spot->p.y) < 0.01f
                        && a.slackYd == spot->slackYd)
                        return static_cast<uint32>(i);
                }
                _in.allies.push_back({ raw, spot->p, spot->slackYd });
                return static_cast<uint32>(_in.allies.size() - 1);
            }

            std::vector<uint32> AllyIndices(ActiveMechanic const& m, std::vector<ObjectGuid> const& players,
                ObjectGuid const& skip = ObjectGuid::Empty)
            {
                std::vector<uint32> out;
                for (ObjectGuid const& g : players)
                {
                    if (g == _self || (!skip.IsEmpty() && g == skip))
                        continue;
                    if (std::optional<uint32> idx = AllyIndex(m, g))
                        out.push_back(*idx);
                }
                return out;
            }

            // A moving unit's drift before `from` (as the M2 hazards: at least one recheck, at most 1 s).
            float DriftOf(Unit const* u, Milliseconds from) const
            {
                if (!u || !UnitMoves(u))
                    return 0.f;
                Milliseconds const lead = std::clamp(from - _now, _opt.movingAnchorRecheck,
                    std::max(kMaxDriftLead, _opt.movingAnchorRecheck));
                return u->GetSpeed(MOVE_RUN) * std::chrono::duration<float>(lead).count();
            }

            // The poses of a get-in region on m's shape: the anchor's planned spot when the anchor is a group bot
            // with a plan; the live pose and its drift pose when the anchor is a moving unit; else the live pose.
            std::vector<Geo::Pose> RegionPoses(ActiveMechanic const& m, Shape const& shape, Geo::Pose const& live,
                Milliseconds from)
            {
                if (!m.anchor.IsUnit() || m.anchor.unit == _self)
                    return { live };
                if (std::optional<ViewRules::Spot> spot = SpotOf(m, m.anchor.unit); spot && spot->Planned())
                {
                    Geo::Pose p = live;
                    p.x = spot->p.x;
                    p.y = spot->p.y;
                    p.z = spot->p.z;
                    if (m.anchor.followFacing && !m.to)
                        p.o = spot->facing;
                    return { p };
                }
                Unit const* u = ObjectAccessor::GetUnit(*_bot, m.anchor.unit);
                NoteMoving(u);
                float const drift = ViewRules::RegionDriftYd(shape, DriftOf(u, from));
                return ViewRules::MovingPoses(live, u ? u->GetOrientation() : live.o, drift);
            }

            // A region or carried shape follows a moving unit: the brain rebuilds the view every
            // MovingAnchorRecheckMs and tracks the region (STAGE-M3-R-REPORT m-6).
            void NoteMoving(Unit const* u)
            {
                if (u && UnitMoves(u))
                    _info.movingAnchors = true;
            }

            void AddRegion(ActiveMechanic const& m, Shape const& shape, std::vector<Geo::Pose> poses,
                Milliseconds from, Milliseconds to)
            {
                Solver::Region r;
                r.id = m.id;
                r.shape = shape;
                r.poses = std::move(poses);
                r.marginYd = ViewRules::RegionMarginYd(shape, _opt.safetyMarginYd);
                r.from = from;
                r.to = to;
                r.ordered = m.inTurn;       // Uldaman BM-U (F34): taken in turn ...
                r.orderGroup = m.owner.GetRawValue();   // ... with its own owner's only (F-2d, R-2-FW n-5)
                r.mustMeet = m.mustMeet;    // Gnomeregan HEROIC-12 fix A (a Stack's; a Soak claim's, WC CLEAR1)
                _in.regions.push_back(std::move(r));
            }

            // ---- shape kinds ----

            void ShapeTasks(ActiveMechanic const& m)
            {
                bool const exempt = m.tankExempt && _reg.ExemptVictim(m) == _self;
                Unit const* victim = _bot->GetVictim();
                // The unit's own tank walks it; the melee and the other tank on it keep playing (as FillPark judges).
                bool const parks = m.park && victim && victim->GetGUID() == m.ParkedUnit()
                    && victim->GetVictim() == _bot;
                if (!exempt && !parks)
                    return;
                Milliseconds firstAt{ 0 };
                Solver::Timing const t = TimingOf(m, _now, _opt.postResolveHold, firstAt);
                Milliseconds const to = std::max(t.from, t.to);
                if (exempt)
                {
                    _info.tankFrontals.push_back(m.id);
                    AddTask(m, BotTaskRole::Tank, t.from, to);
                }
                if (parks)
                {
                    _info.parks.push_back(m.id);
                    AddTask(m, BotTaskRole::Parker, t.from, to);
                }
            }

            // Tank and parking tasks are never hidden (they are not dodges); a carried shape goes through the
            // perception filter; the planned-spot pose only copies a hazard BuildInput kept (it already passed it).
            void ShapeKind(ActiveMechanic const& m, std::vector<Solver::Hazard>& extra,
                PerceptionFilter const* perceive, bool countHidden)
            {
                bool const onMe = m.anchor.IsUnit() && m.anchor.unit == _self;
                bool const atMe = !onMe && m.to && m.to->IsUnit() && m.to->unit == _self;
                if (onMe || atMe)
                {
                    if (Perceived(m, perceive, countHidden))
                        CarriedShape(m, onMe);
                    return;
                }
                PlannedPose(m, extra);
            }

            // A Zone anchored on the bot (OnBot) or aimed at it (AimedAtBot): keep the allies out of it (§3.4).
            void CarriedShape(ActiveMechanic const& m, bool onMe)
            {
                Geo::Pose pose;
                Shape const shape = _reg.EffectiveShape(m, pose);
                Milliseconds firstAt{ 0 };
                Solver::Carried c;
                c.id = m.id;
                c.shape = shape;
                c.mode = onMe ? Solver::Carried::Mode::OnBot : Solver::Carried::Mode::AimedAtBot;
                c.source = pose;
                c.marginYd = _opt.safetyMarginYd;
                c.angleMarginDeg = _opt.lookAwayMarginDeg;
                c.timing = TimingOf(m, _now, _opt.postResolveHold, firstAt);
                if (onMe)
                {
                    bool const directed = shape.type == ShapeType::Line
                        || (shape.type == ShapeType::Cone && shape.angleDeg < 360.f);
                    c.chooseFacing = directed && m.anchor.followFacing && !m.to;
                    c.fixedFacing = m.anchor.followFacing ? _bot->GetOrientation() : m.anchor.point.GetOrientation();
                    if (m.to)
                        c.fixedFacing = pose.o;     // Line(me, unit): aimed by the other end
                    Unit const* victim = _bot->GetVictim();
                    c.preferredFacing = victim && victim->IsInWorld() && victim->GetMap() == _bot->GetMap()
                        ? _bot->GetAbsoluteAngle(victim) : _bot->GetOrientation();
                }
                if (!onMe && m.anchor.IsUnit())
                    NoteMoving(ObjectAccessor::GetUnit(*_bot, m.anchor.unit));
                ObjectGuid const exempt = m.tankExempt ? _reg.ExemptVictim(m) : ObjectGuid::Empty;
                c.allies = AllyIndices(m, Eligible(m), exempt);
                _in.carried.push_back(std::move(c));
                AddTask(m, BotTaskRole::Carrier, firstAt, std::max(firstAt, TimingEndOf(_in.carried.back().timing)));
                if (m.dropSpot)
                    DropOf(m, _in.carried.back());
            }

            // Stratholme X2: the drop spot rule of a shape the bot carries (the earliest landing when it carries
            // several), as solver input (MechanicDropSpot.h).
            void DropOf(ActiveMechanic const& m, Solver::Carried const& c)
            {
                DropSpotRule const& rule = *m.dropSpot;
                Milliseconds const landAt = c.timing.from;
                if (_in.drop.present && _in.drop.landAt <= landAt)
                    return;
                Solver::Drop d;
                d.present = true;
                d.id = m.id;
                d.landAt = landAt;
                d.enterAt = landAt - rule.maxDwell;
                if (rule.roomPolygon.size() >= 3)
                    for (Position const& p : rule.roomPolygon)
                        d.room.push_back(ToVec(p));
                d.roomCenter = ToVec(rule.roomCenter);
                d.roomRadius = rule.roomRadius;
                // F-1b: the hard bounds; a single area doubles as the room when the rule names none. Both only when
                // the bounds bind this bot (WP-DS: For(bits)): a role-scoped bound that leaves it out is no room for
                // it either (Blackrock Depths R-1-FW NIT-3).
                if (rule.bounds && BoundsBind(*rule.bounds, m.owner))
                {
                    AddBounds(*rule.bounds);
                    if (d.room.empty() && d.roomRadius <= 0.f && rule.bounds->areas.size() == 1)
                    {
                        SpotBounds::Area const& a = rule.bounds->areas.front();
                        for (Position const& p : a.polygon)
                            d.room.push_back(ToVec(p));
                        if (d.room.size() < 3)
                        {
                            d.room.clear();
                            d.roomCenter = ToVec(a.center);
                            d.roomRadius = a.radius;
                        }
                    }
                }
                d.edge = rule.edge;
                d.away = rule.away;
                d.behind = rule.behind;
                d.travelFacing = rule.travelFacing;
                if (Unit const* owner = ObjectAccessor::GetUnit(*_bot, m.owner); owner && rule.maxRangeYd > 0.f)
                {
                    d.maxRangeYd = rule.maxRangeYd;
                    d.rangeFrom = ToVec(owner->GetPosition());
                }
                _dropEnterable.clear();
                for (DropSpotRule::Circle const& pc : rule.prefer)
                {
                    // Maraudon BM-MA1 (F87): a spot on a live unit (PreferUnit), at its position now.
                    if (!pc.unit.IsEmpty())
                    {
                        Unit const* u = ObjectAccessor::GetUnit(*_bot, pc.unit);
                        if (!u || !u->IsInWorld() || !u->IsAlive() || u->GetMap() != _bot->GetMap())
                            continue;
                        d.prefer.push_back({ ToVec(u->GetPosition()), pc.radius, false });
                        NoteMoving(u);
                        continue;
                    }
                    d.prefer.push_back({ ToVec(pc.center), pc.radius, pc.enterable != 0 });
                    if (pc.enterable)
                        _dropEnterable.push_back(pc.enterable);
                }
                for (DropSpotRule::Circle const& ac : rule.avoid)
                    d.avoid.push_back({ ToVec(ac.center), ac.radius, false });
                // Wailing Caverns BM-W1 (F27): the longest free ray's spot, one more preferred spot (not enterable).
                if (rule.longestRayYd > 0.f)
                    if (Unit* owner = ObjectAccessor::GetUnit(*_bot, m.owner); owner && owner->IsInWorld())
                        if (std::optional<Geo::Vec3> spot = LongestRaySpot(owner, _bot, m.id, rule))
                            d.prefer.push_back({ *spot, rule.longestRayRadiusYd, false });
                d.aimPadYd = rule.aimPadYd;     // Zul'Gurub BM-Z2 (AR10)
                d.clearLine = rule.clearLine;   // Dire Maul BM-D3 (F65)
                d.clearPadYd = rule.clearPadYd;
                d.farLeadYd = rule.farLeadYd;
                _in.drop = std::move(d);
            }

            // Stratholme F-1b: a mechanic's hard bounds (MechanicRef::Within) hold for this bot while the mechanic's
            // owner fights it (another fight's room on the same map never binds it).
            void BoundsOf(ActiveMechanic const& m, SpotBounds const& b)
            {
                Unit const* owner = ObjectAccessor::GetUnit(*_bot, m.owner);
                if (!owner || !owner->IsAlive() || !_bot->IsInCombatWith(owner) || !BoundsBind(b, m.owner))
                    return;
                AddBounds(b);
            }

            // Blackrock Depths WP-DS: do the bounds bind this bot (SpotBounds::For)? Tank and Healer by the role
            // provider (the owner's victim is the tank); a damage dealer by the glue's selfMelee (unknown: either bit).
            bool BoundsBind(SpotBounds const& b, ObjectGuid const& ownerGuid) const
            {
                if ((b.who & BoundsFor::All) == BoundsFor::All)
                    return true;
                Role const role = GetRoleProvider().Get(ObjectAccessor::GetUnit(*_bot, ownerGuid), _bot);
                if (HasRole(role, Role::Tank))
                    return b.who & BoundsFor::Tank;
                if (HasRole(role, Role::Healer))
                    return b.who & BoundsFor::Healer;
                std::optional<bool> const melee = _hooks ? _hooks->selfMelee : std::nullopt;
                uint8 const dps = !melee ? (BoundsFor::Melee | BoundsFor::Ranged)
                    : *melee ? BoundsFor::Melee : BoundsFor::Ranged;
                return b.who & dps;
            }

            void AddBounds(SpotBounds const& b)
            {
                Solver::Bounds out;
                for (SpotBounds::Area const& a : b.areas)
                {
                    Solver::BoundsArea area;
                    if (a.polygon.size() >= 3)
                        for (Position const& p : a.polygon)
                            area.polygon.push_back(ToVec(p));
                    area.center = ToVec(a.center);
                    area.radius = a.radius;
                    area.zMin = a.zMin;
                    area.zMax = a.zMax;
                    out.areas.push_back(std::move(area));
                }
                for (SpotBounds::KeepOutCircle const& k : b.keepOut)
                    out.keepOut.push_back({ ToVec(k.center), k.radius, false });
                out.pathInside = b.pathInside;
                out.strict = b.strict;
                out.insideFirst = b.insideFirst;
                for (Solver::Bounds const& have : _in.bounds)
                    if (DropSpot::SameBounds(have, out))
                        return;
                _in.bounds.push_back(std::move(out));
            }

            static Milliseconds TimingEndOf(Solver::Timing const& t)
            {
                return std::max(t.from, t.to);
            }

            // A Zone anchored on (or aimed at) another group bot with a plan: one more pose at its planned spot
            // (§3.4), as a synthetic copy of the registry hazard (only when that hazard is in the view).
            void PlannedPose(ActiveMechanic const& m, std::vector<Solver::Hazard>& extra)
            {
                auto base = _baseHazards.find(m.id);
                if (base == _baseHazards.end())
                    return;
                Solver::Hazard const& h = _in.hazards[base->second];
                if (h.poses.empty())
                    return;
                Geo::Pose planned = h.poses.front();
                bool found = false;
                if (m.to && m.to->IsUnit())
                {
                    std::optional<ViewRules::Spot> spot = SpotOf(m, m.to->unit);
                    if (spot && spot->Planned())
                    {
                        Geo::Pose src = planned;
                        if (m.anchor.IsUnit() && m.anchor.unit != m.to->unit)
                            if (std::optional<ViewRules::Spot> from = SpotOf(m, m.anchor.unit);
                                from && from->Planned())
                            {
                                src.x = from->p.x;
                                src.y = from->p.y;
                                src.z = from->p.z;
                            }
                        if (Geo::Dist2d(src.x, src.y, spot->p.x, spot->p.y) > 0.01f)
                            src.o = std::atan2(spot->p.y - src.y, spot->p.x - src.x);
                        planned = src;
                        found = true;
                    }
                }
                else if (m.anchor.IsUnit())
                {
                    std::optional<ViewRules::Spot> spot = SpotOf(m, m.anchor.unit);
                    if (spot && spot->Planned())
                    {
                        planned.x = spot->p.x;
                        planned.y = spot->p.y;
                        planned.z = spot->p.z;
                        if (m.anchor.followFacing)
                            planned.o = spot->facing;
                        found = true;
                    }
                }
                if (!found)
                    return;
                Solver::Hazard copy = h;
                copy.synthetic = true;
                copy.poses.clear();
                copy.poses.push_back(planned);
                if (h.poses.size() == 3)    // a turning anchor: keep its +-slack around the planned facing
                {
                    // A planned facing is a look-away the carrier holds itself (ViewRules::PlannedFacingSlackDeg).
                    float const slack = Geo::DegToRad(ViewRules::PlannedFacingSlackDeg(
                        Geo::RadToDeg(std::fabs(Geo::WrapPi(h.poses[2].o - h.poses[0].o))), _opt.lookAwayMarginDeg));
                    Geo::Pose left = planned;
                    left.o = Geo::WrapPi(planned.o - slack);
                    Geo::Pose right = planned;
                    right.o = Geo::WrapPi(planned.o + slack);
                    copy.poses.push_back(left);
                    copy.poses.push_back(right);
                }
                extra.push_back(std::move(copy));
            }

            // ---- Spread / RunOut ----

            void Carriers(ActiveMechanic const& m, std::vector<Solver::Hazard>& extra)
            {
                // F-1b (R-1-KIT F2): a hit with no warning (DungeonKit's RegistryHit) is no job for anyone.
                if (ViewRules::Undodgeable(m.createdAt, m.resolveAt, m.persist.has_value()))
                    return;
                std::vector<ObjectGuid> const& eligible = Eligible(m);
                bool const meEligible = Has(eligible, _self);
                if (m.selfTrigger.auraSpell && meEligible
                    && std::find(_info.selfTriggerAuras.begin(), _info.selfTriggerAuras.end(),
                        m.selfTrigger.auraSpell) == _info.selfTriggerAuras.end())
                    _info.selfTriggerAuras.push_back(m.selfTrigger.auraSpell);

                std::vector<ObjectGuid> const carriers = _reg.Carriers(m);
                bool const meCarrier = Has(carriers, _self);
                Milliseconds from{ 0 }, to{ 0 };
                PlayerWindow(m, _now, _opt.postResolveHold, from, to);
                Solver::Timing const timing = WindowTiming(m, from, to);
                float const r = m.shape.radius;
                float const zTol = m.shape.zTolerance;

                if (m.kind == Kind::RunOut && m.measuredFrom == MeasuredFrom::Owner)
                {
                    // Only the carrier is hit, and only within r of the owner: a circle hazard on the owner.
                    if (!meCarrier || !meEligible)
                        return;
                    Unit const* owner = ObjectAccessor::GetUnit(*_bot, m.owner);
                    Geo::Pose const op = owner ? Geo::Pose{ owner->GetPositionX(), owner->GetPositionY(),
                        owner->GetPositionZ(), owner->GetOrientation() } : m.lastPose;
                    float const drift = DriftOf(owner, from);
                    ViewRules::Spot spot;
                    spot.p = { op.x, op.y, op.z };
                    spot.slackYd = drift;
                    extra.push_back(ViewRules::CarrierHazard(m.id, r, zTol, spot, _opt.safetyMarginYd, timing));
                    AddTask(m, BotTaskRole::Carrier, from, to);
                    _info.tasks.back().holds = ViewRules::CarrierTaskHolds(m.contagion);
                    return;
                }

                // Stormwind Stockade BM-S (F33): a per-player Spread; my radius by my stacks now, each pair at the
                // larger of its two radii (§7 #22 A).
                bool const perPlayer = _reg.PerPlayerRadius(m);
                float const mine = perPlayer ? _reg.SpreadRadiusOf(m, _bot) : r;
                if (meCarrier)
                {
                    // My circle hits every eligible player but me (players only, decision §7.8); a Contagion's
                    // carriers are not each other's allies (Sunken Temple CLEAR2).
                    std::vector<ObjectGuid> const kept = ViewRules::CarriedAllies(eligible, carriers, _self,
                        m.contagion);
                    if (!perPlayer)
                        _in.carried.push_back(ViewRules::CarriedCircle(m.id, r, zTol, _opt.safetyMarginYd, timing,
                            AllyIndices(m, kept)));
                    else
                    {
                        // One carried circle per distinct pair range: an ally with a wider circle keeps out of it.
                        std::vector<std::pair<uint32, float>> allies;
                        for (ObjectGuid const& g : kept)
                        {
                            if (std::optional<uint32> idx = AllyIndex(m, g))
                                allies.emplace_back(*idx, _reg.SpreadRadiusOf(m, ObjectAccessor::GetUnit(*_bot, g)));
                        }
                        for (SpreadRange::PairGroup& g : SpreadRange::GroupByPairRange(mine, allies))
                            _in.carried.push_back(ViewRules::CarriedCircle(m.id, g.radiusYd, zTol,
                                _opt.safetyMarginYd, timing, std::move(g.allies)));
                    }
                    std::vector<uint64> raws;
                    raws.reserve(carriers.size());
                    for (ObjectGuid const& c : carriers)
                        raws.push_back(c.GetRawValue());
                    uint32 const slot = Assign::SlotOf(raws, _self.GetRawValue());
                    if (_in.slotCount == 0)
                    {
                        _in.slot = slot;
                        _in.slotCount = static_cast<uint32>(carriers.size());
                    }
                    AddTask(m, BotTaskRole::Carrier, from, to, static_cast<uint8>(std::min<uint32>(slot, 255)));
                    _info.tasks.back().holds = ViewRules::CarrierTaskHolds(m.contagion);
                }
                if (!meEligible)
                    return;

                // Sunken Temple CLEAR2: a Contagion's carrier ignores the other carriers' circles (they never jump
                // to it), so carriers can share the Avatar's Drain cone.
                if (!ViewRules::SeesOtherCarrier(meCarrier, m.contagion))
                    return;
                // Every other carrier's circle hits me: a hazard at its planned spot (the other side of §3.2).
                for (ObjectGuid const& c : carriers)
                {
                    if (c == _self)
                        continue;
                    Unit const* cu = ObjectAccessor::GetUnit(*_bot, c);
                    if (!cu || !cu->IsAlive())
                        continue;
                    // BM-S (F33): the pair range with this carrier (r when the Spread has one radius).
                    float const pairR = perPlayer ? SpreadRange::PairRange(_reg.SpreadRadiusOf(m, cu), mine) : r;
                    std::optional<ViewRules::Spot> spot = SpotOf(m, c);
                    if (spot && ViewRules::PlaceOtherCircle(*spot))
                    {
                        extra.push_back(ViewRules::CarrierHazard(m.id, pairR, zTol, *spot, _opt.safetyMarginYd,
                            timing));
                        if (_opt.debug && !spot->Planned())
                            _info.selfCheckMismatches += RegionSelfCheck(_reg, m, Shape::Circle(pairR),
                                { cu->GetPositionX(), cu->GetPositionY(), cu->GetPositionZ(), 0.f }, _self, false);
                    }
                    // Stratholme X1: a bot carrier also at its live spot, as a soft blocker for the route search (it
                    // may still walk to its planned spot, through the others' way; a human's live spot is the hard
                    // circle above). F-1b (R-1-BM M-1): an aura-keyed carrier's blocker is hot from now on.
                    if (!spot || spot->source != ViewRules::SpotSource::HumanNow)
                    {
                        ViewRules::Spot live;
                        live.p = { cu->GetPositionX(), cu->GetPositionY(), cu->GetPositionZ() };
                        live.slackYd = kLiveCarrierSlackYd;
                        live.source = ViewRules::SpotSource::BotNow;
                        _in.softHazards.push_back(ViewRules::CarrierHazard(m.id, pairR, zTol, live,
                            _opt.safetyMarginYd, ViewRules::SoftCarrierTiming(timing, _now,
                                m.selfTrigger.auraSpell != 0)));
                    }
                }
                if (!meCarrier)
                    AddTask(m, BotTaskRole::Avoider, from, to);
            }

            // ---- Stack, Soak ----

            void StackOrSoak(ActiveMechanic const& m, std::vector<Solver::Hazard>& extra)
            {
                // Scarlet Monastery F2: the `to` end of a line that backs off is neither a claimer nor an avoider of
                // it: it walks back along the line and holds (BackOffEnd).
                if (BacksOff(m) && m.to->unit == _self)
                {
                    BackOffEnd(m);
                    return;
                }
                std::vector<ObjectGuid> const& eligible = Eligible(m);
                bool const onMe = m.anchor.IsUnit() && m.anchor.unit == _self;
                if (!Has(eligible, _self))
                {
                    // T1 world bosses F-1b: KeepOutIneligible Soaks send an ineligible candidate out (Brand shares).
                    if (m.kind == Kind::Soak && ViewRules::KeepsOutIneligible(m.keepOutIneligible, m.decoy,
                            m.keepOutIneligible && _reg.IsCandidate(m, _bot), onMe))
                    {
                        Milliseconds from{ 0 }, to{ 0 };
                        PlayerWindow(m, _now, _opt.postResolveHold, from, to);
                        Geo::Pose live;
                        Shape const shape = _reg.EffectiveShape(m, live);
                        KeepOut(m, shape, live, from, to, extra);
                    }
                    return;
                }
                Milliseconds from{ 0 }, to{ 0 };
                PlayerWindow(m, _now, _opt.postResolveHold, from, to);
                Geo::Pose live;
                Shape const shape = _reg.EffectiveShape(m, live);
                if (_opt.debug)
                    _info.selfCheckMismatches += RegionSelfCheck(_reg, m, shape, live, _self, true);

                if (m.kind == Kind::Stack)
                {
                    if (onMe)
                    {
                        AddTask(m, BotTaskRole::Leader, from, to);  // the others come to me: hold
                        return;
                    }
                    AddRegion(m, shape, RegionPoses(m, shape, live, from), from, to);
                    AddTask(m, BotTaskRole::Member, from, to);
                    return;
                }

                // Soak: who claims (§3.6), the same answer on every bot.
                std::vector<uint64> const claimers = m.oneClaimPerBot ? GroupClaimers(m)
                    : Assign::SoakClaimers(ClaimantsOf(m, eligible, shape, live), SoakRuleOf(m, from));
                auto const mine = std::find(claimers.begin(), claimers.end(), _self.GetRawValue());
                if (mine != claimers.end())
                {
                    uint8 const rank = static_cast<uint8>(std::min<std::ptrdiff_t>(mine - claimers.begin(), 255));
                    // Maraudon BM-MA1 (F39): a claim window (opt-in; off, the claim below as before).
                    if (m.claimLead > Milliseconds(0) && !onMe)
                    {
                        ClaimWindowed(m, shape, live, from, to, rank, extra);
                        return;
                    }
                    if (!onMe)
                        ClaimRegion(m, shape, live, from, to);
                    AddTask(m, BotTaskRole::Claimer, from, to, rank);
                    return;
                }
                if (onMe)
                    return;     // anchored on me and not mine to take: nothing I can do
                // Not a claimer (or count 0): keep out of it (decision §7.3).
                KeepOut(m, shape, live, from, to, extra);
            }

            // Maraudon BM-MA1 (F39, MechanicRef::ClaimWindow, LiftForClaimer): the claimer steps in for the last
            // claimLead before the resolve. Until its window opens (ViewRules::ClaimWindowOpenAt: its walk in must
            // start) it has no claim region and keeps out of the shape (a synthetic hazard until then; the view is
            // rebuilt at the opening, nextPerceptionAt, and every kViewRefresh while it holds the claim); from then on
            // the region is live and the lifted Zones (the shelter's own) are not hot for it (Solver::LiftForClaim).
            // The window ends at resolveAt + claimStay (ViewRules::ClaimWindowEnd): past it the pass gives nothing (no
            // region, task or lift), so the Zones are whole again and the claimer walks out. The claim itself (who
            // claims, the reservation, the hold) is the plain Soak's.
            void ClaimWindowed(ActiveMechanic const& m, Shape const& shape, Geo::Pose const& live, Milliseconds from,
                Milliseconds to, uint8 rank, std::vector<Solver::Hazard>& extra)
            {
                to = ViewRules::ClaimWindowEnd(from, to, m.claimStay, m.persist.has_value());
                if (_now > to)
                    return;
                float const sd = Solver::SignedDistance(shape, live, _in.bot);
                float const way = std::isfinite(sd) ? std::max(0.f, sd) : 0.f;    // to the edge: in at enterAt
                Milliseconds const openAt = ViewRules::ClaimWindowOpenAt(from, m.claimLead, way, _in.speed,
                    _opt.params.startDelay, m.createdAt);
                if (m.anchor.IsUnit())
                    NoteMoving(ObjectAccessor::GetUnit(*_bot, m.anchor.unit));
                if (_now < openAt)
                {
                    Solver::Hazard h;
                    h.id = m.id;
                    h.shape = shape;
                    h.poses.push_back(live);
                    h.marginYd = _opt.safetyMarginYd;
                    h.timing = Solver::MakeInterval(_now, openAt);
                    h.synthetic = true;
                    extra.push_back(std::move(h));
                    _info.nextPerceptionAt = std::min(_info.nextPerceptionAt, openAt);
                    AddTask(m, BotTaskRole::Claimer, from, to, rank);
                    return;
                }
                ClaimRegion(m, shape, live, from, to);
                AddTask(m, BotTaskRole::Claimer, from, to, rank);
                if (!m.claimLifts.empty())
                {
                    _claimLifts.push_back({ m.claimLifts, openAt });
                    // Rebuilt when the window ends (the next pass puts the Zones back).
                    _info.nextPerceptionAt = std::min(_info.nextPerceptionAt, to + Milliseconds(1));
                }
            }

            // A Soak's keep-out: the shape (at the anchor's planned spot too) as a hazard over the window, and an
            // Avoider task (a non-claimer, or an ineligible candidate of a KeepOutIneligible Soak).
            void KeepOut(ActiveMechanic const& m, Shape const& shape, Geo::Pose const& live, Milliseconds from,
                Milliseconds to, std::vector<Solver::Hazard>& extra)
            {
                Solver::Hazard h;
                h.id = m.id;
                h.shape = shape;
                h.poses.push_back(live);
                float drift = 0.f;
                if (m.anchor.IsUnit())
                {
                    std::optional<ViewRules::Spot> spot = SpotOf(m, m.anchor.unit);
                    if (spot && spot->Planned())
                    {
                        Geo::Pose p = live;
                        p.x = spot->p.x;
                        p.y = spot->p.y;
                        p.z = spot->p.z;
                        h.poses.push_back(p);
                    }
                    else
                        drift = DriftOf(ObjectAccessor::GetUnit(*_bot, m.anchor.unit), from);
                }
                h.marginYd = _opt.safetyMarginYd + drift;
                h.driftYd = drift;
                h.timing = WindowTiming(m, from, to);
                h.synthetic = true;
                extra.push_back(std::move(h));
                AddTask(m, BotTaskRole::Avoider, from, to);
            }

            // ---- Scarlet Monastery F2 (EndBacksOff, TankNearSource) ----

            static bool BacksOff(ActiveMechanic const& m)
            {
                return m.endBackOffYd > 0.f && m.shape.type == ShapeType::Line && m.to && m.to->IsUnit();
            }

            bool SelfIsTank(ActiveMechanic const& m) const
            {
                return HasRole(_reg.RoleOf(m, _bot), Role::Tank);
            }

            // The `to` end's bot: a region of kBackOffSpotRadiusYd round its back-off spot (ViewRules::BackOffSpot:
            // where it stands once that is endBackOffYd from the source, else endBackOffYd out along the line) over
            // the judge window, and a Member task (it walks there by the window and holds; its reservation is the
            // planned end the claimers measure their region to).
            void BackOffEnd(ActiveMechanic const& m)
            {
                Milliseconds from{ 0 }, to{ 0 };
                PlayerWindow(m, _now, _opt.postResolveHold, from, to);
                Geo::Pose live;
                _reg.EffectiveShape(m, live);
                if (m.anchor.IsUnit())
                    NoteMoving(ObjectAccessor::GetUnit(*_bot, m.anchor.unit));
                Geo::Vec3 const spot = ViewRules::BackOffSpot({ live.x, live.y, live.z }, ToVec(_bot->GetPosition()),
                    live.o, m.endBackOffYd);
                Shape circle = Shape::Circle(ViewRules::kBackOffSpotRadiusYd);
                circle.zTolerance = m.shape.zTolerance;
                AddRegion(m, circle, { Geo::Pose{ spot.x, spot.y, spot.z, 0.f } }, from, to);
                AddTask(m, BotTaskRole::Member, from, to);
            }

            // A claimer's region. A backed-off line: from the source to its end's planned spot
            // (ViewRules::BeamRegionOf; the end walks back, so the live line is still short); TankNearSource: a tank
            // claimer gets the first tankNearYd of the line. Anything else: the shape at RegionPoses, as before.
            void ClaimRegion(ActiveMechanic const& m, Shape const& shape, Geo::Pose const& live, Milliseconds from,
                Milliseconds to)
            {
                bool const tank = m.tankNearYd > 0.f && SelfIsTank(m);
                if (!BacksOff(m) && !tank)
                {
                    AddRegion(m, shape, RegionPoses(m, shape, live, from), from, to);
                    return;
                }
                Geo::Vec3 const source{ live.x, live.y, live.z };
                Geo::Vec3 end{ live.x + std::cos(live.o) * shape.length, live.y + std::sin(live.o) * shape.length,
                    live.z };
                if (BacksOff(m))
                {
                    // The end's planned spot (its reservation: the back-off spot), else where it stands; it walks back
                    // to at least endBackOffYd, so measure to there at once.
                    if (std::optional<ViewRules::Spot> spot = SpotOf(m, m.to->unit))
                        end = spot->p;
                    NoteMoving(ObjectAccessor::GetUnit(*_bot, m.to->unit));
                    end = ViewRules::BackOffSpot(source, end, live.o, m.endBackOffYd);
                }
                if (m.anchor.IsUnit())
                    NoteMoving(ObjectAccessor::GetUnit(*_bot, m.anchor.unit));
                ViewRules::BeamRegion const r = ViewRules::BeamRegionOf(shape, source, end, live.o, tank, m.tankNearYd);
                AddRegion(m, r.shape, { r.pose }, from, to);
            }

            // A Soak's claimants: the eligible players on the map, with their stacks, eta and live claim.
            std::vector<Assign::Claimant> ClaimantsOf(ActiveMechanic const& m, std::vector<ObjectGuid> const& eligible,
                Shape const& shape, Geo::Pose const& live)
            {
                float const margin = ViewRules::RegionMarginYd(shape, _opt.safetyMarginYd);
                std::vector<Assign::Claimant> players;
                for (ObjectGuid const& g : eligible)
                {
                    Player const* p = ObjectAccessor::GetPlayer(_bot->GetMap(), g);
                    if (!p)
                        continue;
                    Assign::Claimant c;
                    c.guid = g.GetRawValue();
                    c.bot = IsBot(g);
                    for (Reservation const& r : m.reservations)
                        if (r.bot == g && r.claim && r.until > _now)
                            c.claimedSince = r.since.count();
                    // Zul'Farrak F14: a bot healer is not offered a soak past its tank's reach (the leash would pull
                    // it back off the claim).
                    if (c.bot && HealerHeldBack(m, g, shape, live, c.claimedSince != 0))
                        continue;
                    c.insideNow = _reg.ContainsPoint(m, p->GetPosition(), g);
                    c.stacks = m.ordering.auraSpell ? p->GetAuraCount(m.ordering.auraSpell) : 0;
                    // Blackfathom Deeps BM-B1 (F70): the Soak's own claim rules (ClaimAt, NoClaimDuring), bots only.
                    if (c.bot)
                        c.barred = ClaimBarred(m, p, c.insideNow);
                    c.healthPct = p->GetHealthPct();     // Razorfen Kraul BM-R1 (F46): read by the health key only
                    // Scarlet Monastery F7: a player of the rule's last role claims only what the others leave.
                    c.last = m.ordering.roleLast != Role::None && HasRole(m.ordering.roleLast, _reg.RoleOf(m, p));
                    // Dire Maul BM-D1 (F58): the middle tier (Kreeg's mugs: the tank after the DPS).
                    c.later = m.ordering.roleLater != Role::None
                        && HasRole(m.ordering.roleLater, _reg.RoleOf(m, p));
                    float const sd = Solver::SignedDistance(shape, live, ToVec(p->GetPosition()));
                    float const way = std::isfinite(sd) ? std::max(0.f, sd + margin) : 0.f;
                    c.etaMs = ViewRules::SoakEtaMs(_now, way, p->GetSpeed(MOVE_RUN), _opt.params.startDelay);
                    players.push_back(c);
                }
                return players;
            }

            // Blackfathom Deeps BM-B1 (F70): is the bot `p` kept off the Soak's claims now? ClaimAt's condition fails
            // for it (its role from the role provider, its own stacks), or a mechanic of the NoClaimDuring tag is live
            // and it does not stand inside (one inside keeps its claim).
            bool ClaimBarred(ActiveMechanic const& m, Player const* p, bool insideNow) const
            {
                if (m.claimAt.Set())
                {
                    Role const role = _reg.RoleOf(m, p);
                    bool const tank = HasRole(role, Role::Tank);
                    bool const healer = !tank && HasRole(role, Role::Healer);
                    if (!BotConditionHolds(m.claimAt, tank, healer, [p](uint32 aura) { return p->GetAuraCount(aura); }))
                        return true;
                }
                if (m.noClaimDuringTag && !insideNow)
                {
                    bool live = false;
                    _reg.ForEachActive(_now, [&](ActiveMechanic const& o)
                    {
                        live = live || (o.tag == m.noClaimDuringTag && o.id != m.id);
                    });
                    if (live)
                        return true;
                }
                return false;
            }

            // Zul'Farrak F14 (HealerWithinTankReach): is `g` a healer bot to leave out of this soak's claimants, its
            // nearest live tank standing farther than healer reach from the soak's shape (Assign::HealerSoakOutOfReach;
            // `claimed`: it holds a claim on it now)? Every bot gets the same answer: the hook reads `g`'s own role and
            // tank.
            bool HealerHeldBack(ActiveMechanic const& m, ObjectGuid const& g, Shape const& shape, Geo::Pose const& live,
                bool claimed) const
            {
                if (!m.healerTankReach || !_hooks || !_hooks->healerTank)
                    return false;
                std::optional<Geo::Vec3> const tank = _hooks->healerTank(g);
                if (!tank)
                    return false;
                float const sd = Solver::SignedDistance(shape, live, *tank);
                if (!std::isfinite(sd))
                    return false;
                return Assign::HealerSoakOutOfReach(std::max(0.f, sd), _hooks->healerReachYd, claimed);
            }

            Assign::SoakRule SoakRuleOf(ActiveMechanic const& m, Milliseconds from) const
            {
                Assign::SoakRule rule;
                // Blackfathom Deeps BM-B1 (F70): a closed Soak (ClaimRank <= 0, a dark pool) gives no claims.
                rule.count = m.claimRank > 0 ? m.soakCount : 0;
                rule.ordered = m.ordering.auraSpell != 0;
                rule.ascending = m.ordering.ascending;
                rule.capStacks = m.ordering.capStacks;
                rule.minStacks = m.ordering.minStacks;      // Gnomeregan BM-G (F41)
                rule.mostHealthBandPct = m.ordering.mostHealthBandPct;    // Razorfen Kraul BM-R1 (F46, F47)
                rule.deadlineMs = (from - _opt.params.marginMs).count();
                // A lasting soak whose window is open: a claimer trailing its moving circle keeps the claim
                // (STAGE-M3-R-REPORT m-5).
                rule.keepSticky = m.persist && _now >= from - _opt.params.marginMs;
                return rule;
            }

            // OneClaimPerBot: the claimers of `m` within its group (the live flagged Soaks of its tag, earliest resolve
            // first, then the lowest id; Assign::ExclusiveSoakClaimers). Every group member is ranked whether or not
            // this bot perceives it or is eligible for it, so every bot gets the same answer. Cached per pass.
            std::vector<uint64> GroupClaimers(ActiveMechanic const& m)
            {
                auto cached = _groupClaims.find(m.id);
                if (cached != _groupClaims.end())
                    return cached->second;
                std::vector<ActiveMechanic const*> group;
                _reg.ForEachActive(_now - _opt.postResolveHold, [&](ActiveMechanic const& s)
                {
                    if (s.kind == Kind::Soak && s.oneClaimPerBot && !s.decoy && s.tag == m.tag)
                        group.push_back(&s);
                });
                // Blackfathom Deeps BM-B1 (F70): the best claim rank first (all 1 by default: resolve, then id).
                {
                    std::vector<Assign::RankedSoak> ranks;
                    for (ActiveMechanic const* s : group)
                        ranks.push_back({ s->claimRank, s->resolveAt.count(), s->id });
                    std::vector<std::size_t> const order = Assign::ClaimOrder(ranks);
                    std::vector<ActiveMechanic const*> sorted;
                    for (std::size_t i : order)
                        sorted.push_back(group[i]);
                    group = std::move(sorted);
                }
                std::vector<Assign::SoakInput> inputs;
                std::vector<std::vector<ObjectGuid>> eligible;
                std::vector<Geo::Pose> poses;
                inputs.reserve(group.size());
                for (ActiveMechanic const* s : group)
                {
                    Milliseconds from{ 0 }, to{ 0 };
                    PlayerWindow(*s, _now, _opt.postResolveHold, from, to);
                    Geo::Pose live;
                    Shape const shape = _reg.EffectiveShape(*s, live);
                    eligible.push_back(_reg.EligiblePlayers(*s));
                    poses.push_back(live);
                    inputs.push_back({ ClaimantsOf(*s, eligible.back(), shape, live), SoakRuleOf(*s, from) });
                }
                std::vector<std::vector<uint64>> const lists = Assign::ExclusiveSoakClaimers(inputs);
                for (std::size_t i = 0; i < group.size(); ++i)
                    _groupClaims[group[i]->id] = lists[i];
                LogGroupClaims(group, inputs, eligible, poses, lists);
                return _groupClaims[m.id];
            }

            // Gnomeregan HEROIC-13 G (logging only): one line per change of an exclusive group's claims: each Soak
            // (registry id and where it lies) with its claimer, then every candidate player holding no claim in the
            // group and why (Assign::WhyNoClaim; an ineligible one names the rule: an excluded aura such as Locked
            // Out, a human-only carriers set, or "other" for role, scope or stacks). R14 B-1: debug only and dungeon
            // maps only (never a continent's world boss), the candidates read once per Soak, and no string is built
            // unless the claims or the reasons changed.
            void LogGroupClaims(std::vector<ActiveMechanic const*> const& group,
                std::vector<Assign::SoakInput> const& inputs, std::vector<std::vector<ObjectGuid>> const& eligible,
                std::vector<Geo::Pose> const& poses, std::vector<std::vector<uint64>> const& lists) const
            {
                if (!_opt.debug || group.empty() || !_bot || !_bot->IsInWorld())
                    return;
                Map const* map = _bot->GetMap();
                if (!map->IsDungeon())
                    return;

                // Every candidate of the group (one pass over the map per Soak), with the first Soak naming it.
                struct NoClaimEntry
                {
                    Player const* player = nullptr;
                    ActiveMechanic const* first = nullptr;
                    Assign::NoClaim why = Assign::NoClaim::Claimed;
                    uint32 detail = 0;      // an excluded aura's spell, kDetailHumanOnly or kDetailOther
                };
                constexpr uint32 kDetailHumanOnly = 1;
                constexpr uint32 kDetailOther = 2;
                std::vector<NoClaimEntry> candidates;
                for (ActiveMechanic const* s : group)
                    for (Player const* p : _reg.Candidates(*s))
                        if (std::none_of(candidates.begin(), candidates.end(),
                                [p](NoClaimEntry const& e) { return e.player == p; }))
                            candidates.push_back({ p, s });

                uint64 sig = 1469598103934665603ULL;
                for (std::size_t i = 0; i < group.size(); ++i)
                {
                    HashMix(sig, group[i]->id);
                    for (uint64 const g : lists[i])
                        HashMix(sig, g);
                    HashMix(sig, 0);
                }
                for (NoClaimEntry& e : candidates)
                {
                    uint64 const raw = e.player->GetGUID().GetRawValue();
                    bool claimed = false, eligibleAny = false, heldBackAll = true, slotLeft = false, last = false;
                    for (std::size_t i = 0; i < group.size(); ++i)
                    {
                        claimed = claimed || std::find(lists[i].begin(), lists[i].end(), raw) != lists[i].end();
                        if (!Has(eligible[i], e.player->GetGUID()))
                            continue;
                        eligibleAny = true;
                        for (Assign::Claimant const& c : inputs[i].players)
                            if (c.guid == raw)
                            {
                                heldBackAll = false;
                                last = last || c.last;
                            }
                        slotLeft = slotLeft || lists[i].size() < inputs[i].rule.count;
                    }
                    e.why = Assign::WhyNoClaim(claimed, eligibleAny, heldBackAll && eligibleAny,
                        IsBot(e.player->GetGUID()), last, slotLeft);
                    if (e.why == Assign::NoClaim::Ineligible)
                    {
                        Eligibility const& el = e.first->eligibility;
                        for (uint32 const spell : el.excludeAuras)
                            if (!e.detail && e.player->HasAura(spell))
                                e.detail = spell;
                        if (!e.detail && !el.carriers.empty() && !el.carriers.count(e.player->GetGUID()))
                            e.detail = kDetailHumanOnly;
                        if (!e.detail)
                            e.detail = kDetailOther;
                    }
                    if (e.why == Assign::NoClaim::Claimed)
                        continue;
                    HashMix(sig, raw);
                    HashMix(sig, static_cast<uint64>(e.why));
                    HashMix(sig, e.detail);
                }
                uint64 key = 1469598103934665603ULL;
                HashMix(key, map->GetId());
                HashMix(key, map->GetInstanceId());
                HashMix(key, group.front()->tag);
                HashMix(key, group.front()->owner.GetRawValue());
                if (!ClaimLineChanged(key, sig))
                    return;

                // Changed: format the line (poses printed, never in the signature: R14 S-1).
                auto nameOf = [map](uint64 raw) -> std::string
                {
                    Player const* p = ObjectAccessor::GetPlayer(map, ObjectGuid(raw));
                    return p ? p->GetName() : ObjectGuid(raw).ToString();
                };
                std::string line;
                for (std::size_t i = 0; i < group.size(); ++i)
                {
                    std::string who;
                    for (uint64 const g : lists[i])
                        who += (who.empty() ? "" : "+") + nameOf(g);
                    line += Acore::StringFormat("{}#{}@({:.1f},{:.1f})={}", line.empty() ? "" : " ", group[i]->id,
                        poses[i].x, poses[i].y, who.empty() ? "-" : who);
                }
                std::string none;
                for (NoClaimEntry const& e : candidates)
                {
                    if (e.why == Assign::NoClaim::Claimed)
                        continue;
                    std::string const detail = e.detail == 0 ? std::string()
                        : e.detail == kDetailHumanOnly ? std::string("(human-only)")
                        : e.detail == kDetailOther ? std::string("(other)")
                        : Acore::StringFormat("(aura {})", e.detail);
                    none += Acore::StringFormat("{}{}={}{}", none.empty() ? "" : " ", e.player->GetName(),
                        Assign::NoClaimName(e.why), detail);
                }
                Unit const* owner = ObjectAccessor::GetUnit(*_bot, group.front()->owner);
                LOG_INFO(kLog, "Claims tag {} ({}, map {} instance {}): {} | no claim: {}", group.front()->tag,
                    owner ? owner->GetName() : std::string("no owner"), map->GetId(), map->GetInstanceId(), line,
                    none.empty() ? "-" : none);
            }

            // Stack Cluster(n): a sticky leader (slot 0 claim on the board, else the medoid); the others gather
            // within r/2 of its planned spot (ViewRules::ClusterMemberRadius).
            void Cluster(ActiveMechanic const& m)
            {
                std::vector<ObjectGuid> const& eligible = Eligible(m);
                if (!Has(eligible, _self))
                    return;
                Milliseconds from{ 0 }, to{ 0 };
                PlayerWindow(m, _now, _opt.postResolveHold, from, to);
                std::vector<Assign::Point> points;
                for (ObjectGuid const& g : eligible)
                    if (Player const* p = ObjectAccessor::GetPlayer(_bot->GetMap(), g))
                        points.push_back({ g.GetRawValue(), p->GetPositionX(), p->GetPositionY() });
                uint64 sticky = 0;
                Milliseconds stickySince = Solver::kForever;
                for (Reservation const& r : m.reservations)
                    if (r.claim && r.slot == 0 && r.until > _now && r.since < stickySince && Has(eligible, r.bot))
                    {
                        sticky = r.bot.GetRawValue();
                        stickySince = r.since;
                    }
                uint64 const leader = Assign::ClusterLeader(points, sticky);
                if (!leader)
                    return;
                if (leader == _self.GetRawValue())
                {
                    AddTask(m, BotTaskRole::Leader, from, to, 0);
                    return;
                }
                ObjectGuid const leaderGuid(leader);
                std::optional<ViewRules::Spot> spot = SpotOf(m, leaderGuid);
                if (!spot)
                    return;
                Shape circle = Shape::Circle(ViewRules::ClusterMemberRadius(m.shape.radius));
                circle.zTolerance = m.shape.zTolerance;
                Geo::Pose const center{ spot->p.x, spot->p.y, spot->p.z, 0.f };
                std::vector<Geo::Pose> poses{ center };
                if (!spot->Planned())
                {
                    Unit const* u = ObjectAccessor::GetUnit(*_bot, leaderGuid);
                    NoteMoving(u);
                    poses = ViewRules::MovingPoses(center, u ? u->GetOrientation() : 0.f,
                        ViewRules::RegionDriftYd(circle, DriftOf(u, from)));
                }
                AddRegion(m, circle, std::move(poses), from, to);
                AddTask(m, BotTaskRole::Member, from, to, 1);
            }

            // ---- Bait ----

            void Bait(ActiveMechanic const& m, std::vector<Solver::Hazard>& extra)
            {
                std::vector<ObjectGuid> const& eligible = Eligible(m);
                if (!Has(eligible, _self))
                    return;
                Milliseconds from{ 0 }, to{ 0 };
                PlayerWindow(m, _now, _opt.postResolveHold, from, to);
                Solver::Timing const timing = WindowTiming(m, from, to);

                // The pick: a sticky claim on the board (the picker's), else the registry's live rule (§3.6).
                ObjectGuid pick;
                Milliseconds pickSince = Solver::kForever;
                for (Reservation const& r : m.reservations)
                    if (r.claim && r.until > _now && r.since < pickSince && Has(eligible, r.bot))
                    {
                        pick = r.bot;
                        pickSince = r.since;
                    }
                if (pick.IsEmpty())
                    pick = _reg.BaitPick(m);

                Unit const* owner = ObjectAccessor::GetUnit(*_bot, m.owner);
                Geo::Pose const op = owner ? Geo::Pose{ owner->GetPositionX(), owner->GetPositionY(),
                    owner->GetPositionZ(), owner->GetOrientation() } : m.lastPose;
                float const ownerDrift = DriftOf(owner, from);
                NoteMoving(owner);
                bool const pickOnly = Judge::BaitHitsPickOnly(m.shape.radius);
                float const hitR = Judge::BaitHitRadius(m.shape.radius);
                float const zTol = m.shape.zTolerance;

                if (pick == _self)
                {
                    // Run out past everyone: a circle on the owner beyond othersRange and every human, away from
                    // every other player's landing spot, as far as the solver can reach.
                    std::vector<float> humans;
                    for (ObjectGuid const& g : eligible)
                    {
                        if (g == _self || IsBot(g))
                            continue;
                        if (Unit const* u = ObjectAccessor::GetUnit(*_bot, g))
                            humans.push_back(Geo::Dist2d(op.x, op.y, u->GetPositionX(), u->GetPositionY())
                                + _opt.humanSlackYd);
                    }
                    ViewRules::Spot ownerSpot;
                    ownerSpot.p = { op.x, op.y, op.z };
                    ownerSpot.slackYd = ownerDrift;
                    extra.push_back(ViewRules::CarrierHazard(m.id, ViewRules::BaitPickerRadius(m.othersRange, humans),
                        zTol, ownerSpot, _opt.safetyMarginYd, timing));
                    if (!pickOnly)
                        for (ObjectGuid const& g : eligible)
                            if (g != _self)
                                if (std::optional<ViewRules::Spot> spot = SpotOf(m, g))
                                    extra.push_back(ViewRules::CarrierHazard(m.id, hitR, zTol, *spot,
                                        _opt.safetyMarginYd, timing));
                    _in.far.present = true;
                    _in.far.from = { op.x, op.y, op.z };
                    AddTask(m, BotTaskRole::Picker, from, to);
                    return;
                }

                // Everyone else: within othersRange of the owner, out of the picker's landing circle.
                if (m.othersRange > 0.f)
                {
                    Shape range = Shape::Circle(m.othersRange);
                    range.zTolerance = zTol;
                    AddRegion(m, range, ViewRules::MovingPoses(op, op.o, ViewRules::RegionDriftYd(range, ownerDrift)),
                        from, to);
                }
                if (!pickOnly && !pick.IsEmpty())
                {
                    std::optional<ViewRules::Spot> spot = SpotOf(m, pick);
                    if (spot && ViewRules::PlaceOtherCircle(*spot))
                        extra.push_back(ViewRules::CarrierHazard(m.id, hitR, zTol, *spot, _opt.safetyMarginYd,
                            timing));
                }
                AddTask(m, BotTaskRole::Member, from, to);
            }

            // ---- HoldStill, Spot ----

            void HoldStill(ActiveMechanic const& m)
            {
                bool const listed = m.targets.empty() ? Has(Eligible(m), _self) : m.targets.count(_self) > 0;
                if (!listed)
                    return;
                Milliseconds from{ 0 }, to{ 0 };
                PlayerWindow(m, _now, _opt.postResolveHold, from, to);
                Milliseconds const freezeFrom = from - _opt.params.marginMs;
                ViewRules::MergeFreeze(_in.freeze, freezeFrom, to, _opt.freezeSettle, _now);
                AddTask(m, BotTaskRole::Frozen, freezeFrom, to);
            }

            void SpotKind(ActiveMechanic const& m)
            {
                auto it = m.spots.find(_self);
                if (it == m.spots.end())
                    return;
                Milliseconds from{ 0 }, to{ 0 };
                PlayerWindow(m, _now, _opt.postResolveHold, from, to);
                Shape circle = Shape::Circle(m.shape.radius);
                circle.zTolerance = m.shape.zTolerance;
                Geo::Pose const pose{ it->second.GetPositionX(), it->second.GetPositionY(), it->second.GetPositionZ(),
                    0.f };
                if (_opt.debug)
                    _info.selfCheckMismatches += RegionSelfCheck(_reg, m, circle, pose, _self, true);
                AddRegion(m, circle, { pose }, from, to);
                AddTask(m, BotTaskRole::Member, from, to);
            }

            // ---- Zul'Gurub BM-Z2: Search and Screen (MechanicSearch.h, MechanicScreen.h) ----
            // A searcher gets a region of sweptYd round its route's next point (Searches::GoalOf reads the route and
            // the searched points only, never the hidden thing) over the search's window and a Member task: it walks
            // there; once it stands on the point the region moves on (the view rebuilds every 200 ms while not Idle);
            // with its route done it holds its last point. Not on the board: routes never collide.
            void SearchKind(ActiveMechanic const& m)
            {
                if (!m.search || !m.search->opened)
                    return;
                Searches::State const& s = *m.search;
                int32 const goal = Searches::GoalOf(s, _self.GetRawValue(), ToVec(_bot->GetPosition()));
                if (goal < 0 || static_cast<std::size_t>(goal) >= s.spec.points.size())
                    return;
                Geo::Vec3 const& p = s.spec.points[goal];
                Shape circle = Shape::Circle(s.spec.sweptYd);
                circle.zTolerance = s.spec.zToleranceYd;
                AddRegion(m, circle, { Geo::Pose{ p.x, p.y, p.z, 0.f } }, m.resolveAt, m.expireAt);
                AddTask(m, BotTaskRole::Member, m.resolveAt, m.expireAt);
            }

            // A holder of a screen slot gets a region of slotYd round its slot, a fixed bearing radiusYd from the
            // anchor (the Mark): on the Mark's planned spot when it is a bot with a plan, else its live pose and drift
            // poses (it moves: the brain rebuilds and tracks), and a Member task over the window.
            void ScreenKind(ActiveMechanic const& m)
            {
                if (!m.screen || !m.screen->opened || !m.anchor.IsUnit() || m.anchor.unit == _self)
                    return;
                Screens::State const& s = *m.screen;
                int32 const k = Screens::SlotOf(s, _self.GetRawValue());
                if (k < 0)
                    return;
                Shape circle = Shape::Circle(s.spec.slotYd);
                circle.zTolerance = m.shape.zTolerance;
                std::vector<Geo::Pose> poses = RegionPoses(m, circle, _reg.AnchorPose(m), m.resolveAt);
                float const dx = std::cos(s.slots[k].bearing) * s.spec.radiusYd;
                float const dy = std::sin(s.slots[k].bearing) * s.spec.radiusYd;
                for (Geo::Pose& p : poses)
                {
                    p.x += dx;
                    p.y += dy;
                }
                AddRegion(m, circle, std::move(poses), m.resolveAt, m.expireAt);
                AddTask(m, BotTaskRole::Member, m.resolveAt, m.expireAt, static_cast<uint8>(k));
            }

            // ---- Zul'Gurub BM-Z3: the pool ledger (MechanicPools.h) ----
            // Pools::PlanFor says what the bot does now: each pool near it is an Interval hazard (synthetic: rebuilt
            // before every solve, so the Soak window's open and close are seen at once; the registry bumps the
            // revision at both), except in the window, where a soaker's poisoned pools are free floor and its assigned
            // pool is a hard region with a Member task to the close, and a holder's own pool (its region until the
            // next drink it steps out for). A heroic carrier of the corruption, or a player the ledger does not make
            // eligible, keeps out of every pool. Not on the board: the registry assigns the pools.
            void PoolsKind(ActiveMechanic const& m, std::vector<Solver::Hazard>& extra)
            {
                if (!m.pools)
                    return;
                Pools::State const& s = *m.pools;
                Pools::Seen me;
                me.guid = _self.GetRawValue();
                me.x = _bot->GetPositionX();
                me.y = _bot->GetPositionY();
                me.z = _bot->GetPositionZ();
                me.eligible = Has(Eligible(m), _self);
                me.holder = s.spec.holderAura && _bot->HasAura(s.spec.holderAura);
                me.corrupt = s.spec.corruptAura && _bot->HasAura(s.spec.corruptAura);
                float const reachYd = _in.speed * std::chrono::duration<float>(_in.params.horizon).count()
                    + kReachSlackYd + _opt.safetyMarginYd;
                Pools::BotPlan const plan = Pools::PlanFor(s, me, _now, reachYd);
                for (Pools::BotHazard const& bh : plan.hazards)
                {
                    Pools::Pool const& p = s.pools[bh.pool];
                    Solver::Hazard h;
                    h.id = m.id;
                    h.shape = Shape::Circle(p.radius);
                    h.shape.zTolerance = s.spec.zTolerance;
                    h.poses.push_back({ p.x, p.y, p.z, 0.f });
                    h.marginYd = _opt.safetyMarginYd;
                    h.timing = Solver::MakeInterval(bh.from, bh.to >= Pools::kForever ? Solver::kForever : bh.to);
                    h.synthetic = true;
                    extra.push_back(std::move(h));
                }
                if (plan.region < 0)
                    return;     // hazards only: no task (a lasting task would keep every bot busy all fight)
                Pools::Pool const& p = s.pools[static_cast<std::size_t>(plan.region)];
                Shape circle = Shape::Circle(p.radius);
                circle.zTolerance = s.spec.zTolerance;
                Milliseconds const to = plan.regionTo >= Pools::kForever ? Solver::kForever : plan.regionTo;
                AddRegion(m, circle, { Geo::Pose{ p.x, p.y, p.z, 0.f } }, plan.regionFrom, to);
                AddTask(m, BotTaskRole::Member, plan.regionFrom, to);
            }

            // ---- Jump (Stratholme X3) ----
            // An eligible bot gets a Jumper task on the resolve: the brain hops so it is in the air then (StepJump,
            // MechanicJump.h), whether it stands inside now or not (it may walk in). No hazard (a bot that hops is
            // safe on that floor), no region, nothing on the board.
            void JumpKind(ActiveMechanic const& m)
            {
                if (m.resolved || !Has(Eligible(m), _self))
                    return;
                Milliseconds const at = m.detonateRequested ? std::min(_now, m.resolveAt) : m.resolveAt;
                AddTask(m, BotTaskRole::Jumper, at, at);
            }

            // ---- Hide (Blackrock Depths BD1, MechanicHide.h) ----
            // A bot the registry placed behind a blocker (Registry::PlaceHide: every eligible player in range, spread
            // across the blockers, each spot checked with a real ray) gets a region of spotRadiusYd round its spot over
            // the judge window and a Member task (it holds there). Every live blocker is a small hazard until then
            // (its footprint plus Hide::kBlockerMarginYd), so a bot on the source's side walks round the rock: its
            // straight way through is refused and the region route goes round. Not on the board: placed spots never
            // collide. No self-check: a Hide's ContainsPoint is "the source sees it", not the region.
            void HideKind(ActiveMechanic const& m, std::vector<Solver::Hazard>& extra)
            {
                if (m.resolved || !m.hide)
                    return;
                auto it = m.hide->spots.find(_self);
                if (it == m.hide->spots.end())
                    return;
                Milliseconds from{ 0 }, to{ 0 };
                PlayerWindow(m, _now, _opt.postResolveHold, from, to);
                Shape circle = Shape::Circle(m.hide->spec.spotRadiusYd);
                circle.zTolerance = m.shape.zTolerance;
                Geo::Pose const pose{ it->second.GetPositionX(), it->second.GetPositionY(), it->second.GetPositionZ(),
                    0.f };
                AddRegion(m, circle, { pose }, from, to);
                AddTask(m, BotTaskRole::Member, from, to);
                for (HideState::LiveBlocker const& b : m.hide->live)
                {
                    Solver::Hazard h;
                    h.id = m.id;
                    h.shape = Shape::Circle(b.radius);
                    h.shape.zTolerance = m.shape.zTolerance;
                    h.poses.push_back({ b.at.GetPositionX(), b.at.GetPositionY(), b.at.GetPositionZ(), 0.f });
                    h.marginYd = Hide::kBlockerMarginYd;
                    h.timing = Solver::MakeInterval(_now, to);
                    h.synthetic = true;
                    extra.push_back(std::move(h));
                }
            }

            // ---- Gaze (Scarlet Monastery F13, MechanicGaze.h) ----
            // An eligible bot within the range (+ Gaze::kReachSlackYd: it may walk in) owes a look-away over the look
            // window (Gaze::LookWindow): a duty for BotFacing::UpdateLookAway (the source's bearing kept out of its
            // front arc) and a Looker task, which holds its spot over that window (a walk turns the bot along its
            // path). No hazard, no region, nothing on the board.
            void GazeKind(ActiveMechanic const& m)
            {
                if (m.resolved || !m.gaze || !Has(Eligible(m), _self))
                    return;
                Geo::Pose const src = _reg.AnchorPose(m);
                float const dist = Geo::Dist2d(src.x, src.y, _bot->GetPositionX(), _bot->GetPositionY());
                if (!Gaze::InLookRange(dist, m.gaze->spec.rangeYd))
                    return;
                Milliseconds const resolveAt = m.detonateRequested ? std::min(_now, m.resolveAt) : m.resolveAt;
                Gaze::Window const w = Gaze::LookWindow(m.createdAt, resolveAt, m.gaze->spec.lead);
                GazeDuty d;
                d.mechanicId = m.id;
                d.source = m.anchor.IsUnit() ? m.anchor.unit : ObjectGuid::Empty;
                d.sourcePos = { src.x, src.y, src.z };
                d.arcDeg = m.gaze->spec.arcDeg;
                d.from = w.from;
                d.to = w.to;
                _info.gazes.push_back(d);
                AddTask(m, BotTaskRole::Looker, w.from, w.to);
                if (m.anchor.IsUnit())
                    NoteMoving(ObjectAccessor::GetUnit(*_bot, m.anchor.unit));
            }

            Registry const& _reg;
            Player const* _bot;
            ObjectGuid const _self;
            Milliseconds const _now;
            BotViewOptions const& _opt;
            BotViewHooks const* _hooks;
            Solver::Input& _in;
            BotViewInfo& _info;
            std::unordered_map<uint32, std::size_t> _baseHazards;   // registry hazard id -> index in _in.hazards
            uint32 _eligibleFor = 0;
            std::vector<ObjectGuid> _eligible;
            std::unordered_map<uint32, std::vector<uint64>> _groupClaims;   // OneClaimPerBot: mechanic id -> claimers
            std::vector<uint32> _dropEnterable;     // X2: the drop's enterable spots (their Zones' mechanic ids)
            std::vector<ActiveMechanic const*> _flees;  // Dire Maul BM-D2: the flee zones this bot runs from
            std::vector<ActiveMechanic const*> _throws; // Molten Core BM-MC1: the ClearBehind flights it is due
            std::vector<Solver::ClaimLift> _claimLifts;     // Maraudon BM-MA1 (F39): open claim windows' lifts
        };

        void RunPlayerPass(Registry const& reg, Player const* bot, Milliseconds now, BotViewOptions const& opt,
            BotViewHooks const* hooks, Solver::Input& in, BotViewInfo& info, PerceptionFilter const* perceive,
            bool countHidden)
        {
            Solver::UnliftClaims(in);   // Maraudon BM-MA1 (F39): the last pass's claim lifts undone
            std::erase_if(in.hazards, [](Solver::Hazard const& h) { return h.synthetic; });
            in.softHazards.clear();
            in.regions.clear();
            in.allies.clear();
            in.carried.clear();
            in.far = Solver::FarFrom();
            in.freeze = Solver::Freeze();
            in.drop = Solver::Drop();
            in.bounds.clear();
            in.throws.clear();
            in.slot = 0;
            in.slotCount = 0;
            info.tasks.clear();
            info.selfTriggerAuras.clear();
            info.tankFrontals.clear();
            info.parks.clear();
            info.gazes.clear();
            info.reservationRevision = reg.ReservationRevision();
            if (!bot)
                return;
            PlayerPass(reg, bot, now, opt, hooks, in, info).Run(perceive, countHidden);
        }
    }

    BotViewOptions BotViewOptions::FromConfig(BotConfig const& cfg)
    {
        BotViewOptions o;
        o.postResolveHold = Milliseconds(cfg.postResolveHoldMs);
        o.safetyMarginYd = cfg.safetyMarginYd;
        o.facingSlackDeg = cfg.facingSlackDeg;
        o.movingAnchorRecheck = Milliseconds(cfg.movingAnchorRecheckMs);
        o.debug = cfg.debug;
        o.humanSlackYd = cfg.humanSlackYd;
        o.lookAwayMarginDeg = cfg.lookAwayMarginDeg;
        o.zoneSetMaxCircles = cfg.zoneSetMaxCircles;
        o.freezeSettle = Milliseconds(cfg.freezeSettleMs);
        o.params.w.region = cfg.regionComfortWeight;
        o.params.w.spacing = cfg.spacingWeight;
        o.params.startDelay = Milliseconds(cfg.startDelayMs);
        o.params.marginMs = Milliseconds(cfg.safetyMarginMs);
        o.params.horizon = Milliseconds(cfg.horizonMs);
        o.params.graceMargin = Milliseconds(cfg.graceMarginMs);
        o.params.holdCap = Milliseconds(cfg.holdCapMs);
        o.params.gridStepYd = cfg.gridStepYd;
        o.params.maxCandidates = cfg.maxCandidates;
        o.params.maxPathChecks = cfg.maxPathChecks;
        o.params.dragClipMaxMs = Milliseconds(cfg.parkClipMaxMs);
        return o;
    }

    // F-2b (R-2-FW m-4): a live pet or guardian of the bot's in the world (a hunter's or warlock's pet, a Feral
    // Spirit, a summoned guardian); totems and charmed units do not follow it.
    namespace
    {
        bool HasFollowPet(Player const* bot)
        {
            for (Unit const* u : bot->m_Controlled)
                if (u && u->IsInWorld() && u->IsAlive() && (u->IsPet() || u->IsGuardian()) && !u->IsTotem())
                    return true;
            return false;
        }
    }

    BotViewInfo BuildInput(Registry const& reg, Player const* bot, Milliseconds now, BotViewOptions const& opt,
        Solver::Input& out, PerceptionFilter const* perceive, BotViewHooks const* hooks)
    {
        BotViewInfo info;
        info.revision = reg.Revision();
        out.hazards.clear();
        out.lanes.clear();
        out.now = now;
        out.params = opt.params;
        if (!bot)
        {
            RunPlayerPass(reg, bot, now, opt, hooks, out, info, perceive, true);
            return info;
        }

        out.bot = ToVec(bot->GetPosition());
        out.speed = bot->GetSpeed(MOVE_RUN);
        ObjectGuid const self = bot->GetGUID();
        float const reachYd = out.speed * std::chrono::duration<float>(opt.params.horizon).count() + kReachSlackYd;
        float const slackRad = Geo::DegToRad(opt.facingSlackDeg);

        std::unordered_set<uint32> kept;     // hazard ids in the view (lane rects are filtered by them)
        // F-2b (R-2-FW m-4): a bot with a pet or guardian beside it keeps lethal walls farther off (the kit strikes
        // pets too; F-3: not the ones that spare pets).
        bool const hasPet = HasFollowPet(bot);
        reg.ForEachActive(now - opt.postResolveHold, [&](ActiveMechanic const& m)
        {
            if (!m.IsShapeKind() || m.decoy)    // a decoy is empty floor to the bots (Judge::DecoyFits)
                return;
            if (AnchoredOn(m, self) || !reg.IsEligible(m, bot) || reg.IsTankExempted(m, bot))
                return;
            // Dire Maul BM-D2 (F60): the runner of a Flee zone runs the planner's legs (PlayerPass, BotFlee::Plan),
            // not out of the circle; a tank of a TankStays spec stands (no hazard either).
            if (m.flee)
                return;
            // Molten Core BM-MC1 (F17): nobody dodges a throw no one carries; the bots pick where they take it
            // (Input::throws).
            if (m.ClearBehindStands())
                return;

            // Zul'Gurub BM-Z1: a ZoneSet is one Interval circle hazard per circle near the bot (the nearest
            // ZoneSetMaxCircles whose edge lies within its reach), all with the set's id; one perception roll for the
            // set. Static circles: no drift.
            if (m.zoneSet)
            {
                std::size_t const before = out.hazards.size();
                // Zul'Gurub BR-VJ, bot-pool-crossing A: a set whose only cost is damage (or that the script made
                // Crossable: Jeklik's fire) is a standing zone a route may cross at a cost; never a lethal set.
                bool const crossable = ViewRules::CrossableByDefault(CrossFactsOf(m, false));
                ZoneSets::Hazards(*m.zoneSet, m.id, out.bot.x, out.bot.y, reachYd + opt.safetyMarginYd,
                    opt.zoneSetMaxCircles, opt.safetyMarginYd, now, out.hazards, crossable);
                if (out.hazards.size() == before)
                    return;                     // F-b (R-FW n2): no circle in reach, no roll (as the generic path)
                if (crossable)
                {
                    uint32 const tickDamage = CrossTickDamage(reg, m, bot);
                    for (std::size_t i = before; i < out.hazards.size(); ++i)
                    {
                        out.hazards[i].crossTickDamage = tickDamage;
                        out.hazards[i].crossTickMs = m.zoneSet->spec.tick;
                    }
                }
                if (perceive && *perceive && !m.lethal)
                {
                    Milliseconds until = Solver::kForever;
                    if (!(*perceive)(m.id, until))
                    {
                        out.hazards.resize(before);
                        ++info.hidden;
                        info.nextPerceptionAt = std::min(info.nextPerceptionAt, until);
                        return;
                    }
                }
                for (std::size_t i = before; i < out.hazards.size(); ++i)
                    out.hazards[i].lethal = m.lethal;
                kept.insert(m.id);
                return;
            }

            Geo::Pose pose;
            Shape const shape = reg.EffectiveShape(m, pose);

            bool unitAnchored = false;
            float const driftSpeed = AnchorDriftSpeed(bot, m, unitAnchored);
            Milliseconds firstAt{ 0 };
            Solver::Timing timing = TimingOf(m, now, opt.postResolveHold, firstAt);
            // Stratholme X4: a lethal wall is hot through its warning too (ViewRules::LethalTiming).
            if (m.lethal)
            {
                timing = ViewRules::LethalTiming(timing, now);
                firstAt = timing.from;
            }

            // Drift: a moving anchor may carry the shape this far before its first window; once the window is open
            // the view is refreshed every movingAnchorRecheck, so at least that much.
            float drift = 0.f;
            if (driftSpeed > 0.f)
            {
                Milliseconds const lead = std::clamp(firstAt - now, opt.movingAnchorRecheck,
                    std::max(kMaxDriftLead, opt.movingAnchorRecheck));
                drift = driftSpeed * std::chrono::duration<float>(lead).count();
            }
            // F-3: not on a lethal one that spares pets (players only, or SparesPets: Drakkisath's duel ring).
            if (m.lethal)
                drift += ViewRules::LethalPetExtraYd(opt.safetyMarginYd, hasPet,
                    !m.eligibility.playersOnly && !m.sparesPets);
            float const margin = opt.safetyMarginYd + drift;

            if (Geo::Dist2d(pose.x, pose.y, out.bot.x, out.bot.y) > Geo::Bounds(shape) + margin + reachYd)
                return;

            // X4: a lethal wall is seen at once (no fallibility roll: a misread wall is a dead bot, not a lesson).
            if (perceive && *perceive && !m.lethal)
            {
                Milliseconds until = Solver::kForever;
                if (!(*perceive)(m.id, until))
                {
                    ++info.hidden;
                    info.nextPerceptionAt = std::min(info.nextPerceptionAt, until);
                    return;
                }
            }

            Solver::Hazard h;
            h.id = m.id;
            h.shape = shape;
            h.marginYd = margin;
            h.driftYd = drift;
            h.timing = timing;
            h.lethal = m.lethal;
            h.front = m.front.has_value();      // WP-RF: Solve's front stages
            // Gnomeregan fallout fix E, bot-pool-crossing A: a standing ground zone whose only cost is damage
            // (ViewRules::CrossableByDefault: persistent, on a point, not a mine, a projectile, a front or a lethal
            // wall; registry damage, no Weakened or rider unless the script opted in with Crossable; never NoCross)
            // may be crossed at a cost by a region or melee-ring route and a drag-out clip; B: its tick prices the
            // crossing's health gate (Solver::CrossDamage).
            h.crossable = ViewRules::CrossableByDefault(CrossFactsOf(m, unitAnchored));
            if (h.crossable)
            {
                h.crossTickDamage = CrossTickDamage(reg, m, bot);
                h.crossTickMs = m.persist->tick;
            }
            // WP-SF: the ring orbit's turn to the next ring (clockwise degrees -> counterclockwise radians).
            if (m.front && m.front->type == FrontType::Cone)
                h.nextTurn = -Geo::DegToRad(m.front->nextTurnDeg);
            h.poses.push_back(pose);
            bool const turns = ViewRules::FansFacing(m.anchor.IsUnit(), m.anchor.followFacing, m.to.has_value(),
                m.exactFacing, slackRad, shape);
            if (turns)
            {
                Geo::Pose left = pose;
                left.o = Geo::WrapPi(pose.o - slackRad);
                Geo::Pose right = pose;
                right.o = Geo::WrapPi(pose.o + slackRad);
                h.poses.push_back(left);
                h.poses.push_back(right);
            }
            info.movingAnchors = info.movingAnchors || unitAnchored;

            kept.insert(h.id);
            if (m.front && m.front->type == FrontType::Line && !m.front->gaps.empty())
            {
                // WP-RF: a gapped wall is one Line hazard per segment between its gaps (same id, same projectile
                // timing: the segments share the wall's s), so the gaps are plain safe floor to the solver.
                for (Front::Segment const& seg : Front::Segments(shape, pose, m.front->gaps))
                {
                    Solver::Hazard part = h;
                    part.shape = seg.shape;
                    part.poses = { seg.pose };
                    if (opt.debug)
                        info.selfCheckMismatches += SelfCheck(reg, m, part, opt.postResolveHold);
                    out.hazards.push_back(std::move(part));
                }
                return;
            }
            if (opt.debug)
                info.selfCheckMismatches += SelfCheck(reg, m, h, opt.postResolveHold);
            out.hazards.push_back(std::move(h));
        });

        reg.ForEachLaneSet([&](LaneSet const& ls)
        {
            Frame const frame = ls.frame.ToFrame();
            if (DistToFrame(frame, out.bot.x, out.bot.y) > opt.laneFrameRangeYd)
                return;
            // Only the rects of lanes still in the view (WP-A: the analytic gap cells treat every rect as covered, so
            // the rect of a lane that resolved, or that the bot cannot see, would hide a real gap).
            Solver::LaneFrame lf;
            lf.frame = frame;
            for (std::size_t i = 0; i < ls.rects.size() && i < ls.lanes.size(); ++i)
                if (kept.count(ls.lanes[i]))
                    lf.rects.push_back(ls.rects[i]);
            lf.freeLanes = ls.freeLanes;
            out.lanes.push_back(std::move(lf));
        });

        RunPlayerPass(reg, bot, now, opt, hooks, out, info, perceive, true);
        return info;
    }

    void RefreshAllies(Registry const& reg, Player const* bot, Milliseconds now, BotViewOptions const& opt,
        BotViewHooks const* hooks, Solver::Input& input, BotViewInfo* info, PerceptionFilter const* perceive)
    {
        input.now = now;
        if (bot)
        {
            input.bot = ToVec(bot->GetPosition());
            input.speed = bot->GetSpeed(MOVE_RUN);
        }
        BotViewInfo scratch;
        RunPlayerPass(reg, bot, now, opt, hooks, input, info ? *info : scratch, perceive, false);
    }

    char const* BotTaskRoleName(BotTaskRole role)
    {
        switch (role)
        {
            case BotTaskRole::Carrier: return "carrier";
            case BotTaskRole::Avoider: return "avoider";
            case BotTaskRole::Claimer: return "claimer";
            case BotTaskRole::Leader: return "leader";
            case BotTaskRole::Picker: return "picker";
            case BotTaskRole::Member: return "member";
            case BotTaskRole::Frozen: return "frozen";
            case BotTaskRole::Tank: return "tank";
            case BotTaskRole::Parker: return "parker";
            case BotTaskRole::Jumper: return "jumper";
            case BotTaskRole::Looker: return "looker";
            case BotTaskRole::Runner: return "runner";
            case BotTaskRole::Thrown: return "thrown";
        }
        return "?";
    }

    void PublishReservations(Registry& reg, Player const* bot, BotViewInfo const& info, Solver::Plan const& plan,
        Milliseconds now)
    {
        if (!bot)
            return;
        ObjectGuid const self = bot->GetGUID();
        // The facing matters to the others only for a look-away facing or a shape that turns with the bot; anything
        // else publishes 0, so the bot's turning never bumps the board (STAGE-M3-R-REPORT n-15).
        bool turnsWithMe = plan.hasFacing;
        if (!turnsWithMe)
            reg.ForEachActive(now, [&](ActiveMechanic const& m)
            {
                turnsWithMe = turnsWithMe
                    || (!m.decoy && m.anchor.IsUnit() && m.anchor.unit == self && m.anchor.followFacing);
            });
        float const facing = plan.hasFacing ? plan.facing : (turnsWithMe ? bot->GetOrientation() : 0.f);
        std::unordered_set<uint32> published;
        for (BotTask const& t : info.tasks)
        {
            if (t.role == BotTaskRole::Tank || t.role == BotTaskRole::Parker || t.role == BotTaskRole::Frozen
                || t.role == BotTaskRole::Jumper || t.role == BotTaskRole::Looker || t.role == BotTaskRole::Thrown)
                continue;
            // A task ending now is pruned by this same update (STAGE-M3-R-REPORT n-13).
            if (t.to <= now || !reg.Find(t.mechanicId))
                continue;
            Reservation r;
            r.bot = self;
            r.point = Position(plan.target.x, plan.target.y, plan.target.z, facing);
            r.until = std::min(t.to, Registry::kForever);
            r.facing = facing;
            r.slot = t.slot;
            r.claim = t.role == BotTaskRole::Claimer || t.role == BotTaskRole::Picker || t.role == BotTaskRole::Leader;
            reg.Reserve(t.mechanicId, r);
            published.insert(t.mechanicId);
        }
        // Mechanics the bot left (no longer eligible, no longer a claimer, ...): off the board.
        std::vector<uint32> left;
        reg.ForEachActive(Milliseconds(0), [&](ActiveMechanic const& m)
        {
            if (published.count(m.id))
                return;
            for (Reservation const& r : m.reservations)
                if (r.bot == self)
                {
                    left.push_back(m.id);
                    return;
                }
        });
        for (uint32 id : left)
            reg.Unreserve(id, self);
    }

    void DropReservations(Registry& reg, ObjectGuid bot)
    {
        std::vector<uint32> held;
        reg.ForEachActive(Milliseconds(0), [&](ActiveMechanic const& m)
        {
            for (Reservation const& r : m.reservations)
                if (r.bot == bot)
                {
                    held.push_back(m.id);
                    return;
                }
        });
        for (uint32 id : held)
            reg.Unreserve(id, bot);
    }

    static_assert(Depth::kLiquidInWater == LIQUID_MAP_IN_WATER && Depth::kLiquidUnderWater == LIQUID_MAP_UNDER_WATER,
        "MechanicDepth.h mirrors the engine's liquid status bits");

    bool BotSwims(Unit const* unit)
    {
        if (!unit || !unit->IsInWorld())
            return false;
        LiquidData const& liquid = unit->GetLiquidData();
        return Depth::Swims(liquid.Status, liquid.Level, unit->GetPositionZ(), unit->GetCollisionHeight());
    }

    NavOracle::NavOracle(Unit const* bot, NavOracleStats* stats, uint32 maxSightChecks, Links::LinkMap const* links,
        bool depth)
        : _bot(bot), _stats(stats), _maxSightChecks(maxSightChecks), _links(links)
    {
        if (_links && bot)
            _botIsland = Links::IslandOf(*_links, ToVec(bot->GetPosition()));
        // BM-B2 (depth): a bot in the water of a depth volume plans on its floor (MechanicDepth.h). The floor under
        // the bot is read once (the filter flags below must be set first). In the water = the engine's liquid read
        // (BotSwims), never Player::IsInWater, the client's swim flag no playerbot sets (R-1-FW MJ-1).
        bool const inVolume = depth && bot && BotSwims(bot);
        // The polygon filter PathGenerator::CreateFilter gives a bot (a headless session): ground and water, no
        // lava, slime or steep slopes. Other players: everything walkable.
        Player const* player = bot ? bot->ToPlayer() : nullptr;
        if (player && player->GetSession() && player->GetSession()->IsHeadless())
        {
            _includeFlags = NAV_GROUND | NAV_WATER;
            _excludeFlags = NAV_MAGMA | NAV_SLIME | NAV_GROUND_STEEP;
        }
        else
            _includeFlags = NAV_GROUND | NAV_GROUND_STEEP | NAV_WATER | NAV_MAGMA;
        if (inVolume)
        {
            _botPos = ToVec(bot->GetPosition());
            _depth = Depth::SwimVolumeOf(bot->GetMapId(), _botPos, true);
            Geo::Vec3 floor;
            if (_depth && FloorUnder(_botPos.x, _botPos.y, floor))
                _botFloorZ = floor.z;
        }
    }

    bool NavOracle::Walkable(Geo::Vec3& p)
    {
        if (_stats)
            ++_stats->probes;
        if (!_bot || !_bot->IsInWorld())
            return true;    // Find decides (and fails)
        dtNavMeshQuery const* query = _bot->GetMap()->GetMapCollisionData().GetMMapData().GetNavMeshQuery();
        if (!query)
        {
            if (_stats)
                ++_stats->probeNoMesh;
            return true;
        }

        // BM-B2 (depth): under water, a spot is the floor under the candidate, whatever height it carries (the bot's
        // own, high in the column); the surface sheet over the floor and the walkway are no spots (rule 102).
        if (_depth)
        {
            Geo::Vec3 floor;
            if (_stats)
                ++_stats->depthProbes;
            if (!FloorUnder(p.x, p.y, floor) || Depth::RefuseSnap(*_depth, floor))
            {
                if (_stats)
                {
                    ++_stats->depthRefused;
                    ++_stats->probeOff;
                }
                return false;
            }
            if (_stats && (Geo::Dist2d(floor.x, floor.y, p.x, p.y) > kProbeMovedYd
                || std::fabs(floor.z - p.z) > kProbeMovedYd))
                ++_stats->probeSnapped;
            p = floor;
            return true;
        }

        dtQueryFilter filter;
        filter.setIncludeFlags(_includeFlags);
        filter.setExcludeFlags(_excludeFlags);
        // Detour works in (y, z, x).
        float const center[3] = { p.y, p.z, p.x };
        float const extents[3] = { kProbeSnapYd, kProbeUpYd, kProbeSnapYd };
        float nearest[3] = { 0.f, 0.f, 0.f };
        dtPolyRef ref = 0;
        if (dtStatusFailed(query->findNearestPoly(center, extents, &filter, &ref, nearest)) || !ref
            || Geo::Dist2d(nearest[2], nearest[0], p.x, p.y) > kProbeSnapYd)
        {
            if (_stats)
                ++_stats->probeOff;
            return false;
        }
        Geo::Vec3 const snapped{ nearest[2], nearest[0], nearest[1] };
        // BM-B1 (hop links): from an island, the water round it is no spot (the path would be refused anyway).
        if (_links && Links::RefuseProbe(*_links, _botIsland, snapped))
        {
            if (_stats)
                ++_stats->linkWater;
            return false;
        }

        if (_stats && (Geo::Dist2d(snapped.x, snapped.y, p.x, p.y) > kProbeMovedYd
            || std::fabs(snapped.z - p.z) > kProbeMovedYd))
            ++_stats->probeSnapped;
        p = snapped;
        return true;
    }

    bool NavOracle::Find(Geo::Vec3 const& from, Geo::Vec3 const& to, std::vector<Geo::Vec3>& out)
    {
        if (FindDirect(from, to, out))
            return true;
        // BM-B2 (depth): a bot above the floor swims straight down to a floor spot (the navmesh has no path from
        // there: PathGenerator's start is more than 7 yd off the mesh, a refused shortcut).
        if (_depth && SwimLeg(from, to))
        {
            out.clear();
            out.push_back(from);
            out.push_back(to);
            return true;
        }
        return _links && FindThroughLinks(from, to, out);
    }

    // BM-B2 (depth, F60): the floor polygon under (x, y): a Detour search from under the volume's lowest floor up to
    // just past its surface, so the nearest polygon is the lowest one (the floor; the surface sheet lies above it).
    bool NavOracle::FloorUnder(float x, float y, Geo::Vec3& floor) const
    {
        if (!_depth || !_bot || !_bot->IsInWorld())
            return false;
        dtNavMeshQuery const* query = _bot->GetMap()->GetMapCollisionData().GetMMapData().GetNavMeshQuery();
        if (!query)
            return false;
        dtQueryFilter filter;
        filter.setIncludeFlags(_includeFlags);
        filter.setExcludeFlags(_excludeFlags);
        // Detour works in (y, z, x).
        float const center[3] = { y, _depth->ProbeCenterZ(), x };
        float const extents[3] = { kProbeSnapYd, _depth->ProbeHalfHeightYd(), kProbeSnapYd };
        float nearest[3] = { 0.f, 0.f, 0.f };
        dtPolyRef ref = 0;
        if (dtStatusFailed(query->findNearestPoly(center, extents, &filter, &ref, nearest)) || !ref
            || Geo::Dist2d(nearest[2], nearest[0], x, y) > kProbeSnapYd)
            return false;
        floor = { nearest[2], nearest[0], nearest[1] };
        return true;
    }

    // BM-B2 (depth, F60): a straight swim leg from `from` (above the floor) down to the floor spot `to`: the pure
    // rule (Depth::JudgeSwimLeg: in the volume, `to` on the floor, `from` above the floor band, not too long), then
    // one vmap line of sight ray between them (a bot's spline goes straight through water, never round a rock).
    bool NavOracle::SwimLeg(Geo::Vec3 const& from, Geo::Vec3 const& to)
    {
        float fromFloorZ = Depth::kNoFloor;
        Geo::Vec3 floor;
        if (Depth::Dist3d(from, _botPos) <= Links::kSamePointYd)
            fromFloorZ = _botFloorZ;
        else if (FloorUnder(from.x, from.y, floor))
            fromFloorZ = floor.z;
        float const toFloorZ = FloorUnder(to.x, to.y, floor) ? floor.z : Depth::kNoFloor;
        if (Depth::JudgeSwimLeg(*_depth, from, fromFloorZ, to, toFloorZ) != Depth::SwimVerdict::Ok)
            return false;
        if (_swimRays >= Depth::kMaxSwimRays)
        {
            if (_stats)
                ++_stats->depthSwimBlocked;
            return false;
        }
        ++_swimRays;
        float const lift = _bot->GetCollisionHeight();
        if (!_bot->GetMap()->isInLineOfSight(from.x, from.y, from.z + lift, to.x, to.y, to.z + lift,
            _bot->GetPhaseMask(), LINEOFSIGHT_ALL_CHECKS, VMAP::ModelIgnoreFlags::Nothing))
        {
            if (_stats)
                ++_stats->depthSwimBlocked;
            return false;
        }
        if (_stats)
            ++_stats->depthSwims;
        return true;
    }

    // BM-B1 (F17): from one island to another through the links (MechanicLinks.h). Each walk on an island is a plain
    // path (FindDirect), the walks from the same point kept for the solve; a route needs every walk.
    bool NavOracle::FindThroughLinks(Geo::Vec3 const& from, Geo::Vec3 const& to, std::vector<Geo::Vec3>& out)
    {
        out.clear();
        std::vector<uint32> const route = Links::Route(*_links, Links::IslandOf(*_links, from),
            Links::IslandOf(*_links, to));
        if (route.empty())
            return false;

        auto walk = [this](Geo::Vec3 const& a, Geo::Vec3 const& b, std::vector<Geo::Vec3>& leg)
        {
            for (LinkLeg const& k : _linkLegs)
                if (Links::SamePoint(k.from, a) && Links::SamePoint(k.to, b))
                {
                    leg = k.path;
                    return k.ok;
                }
            LinkLeg k;
            k.from = a;
            k.to = b;
            k.ok = FindDirect(a, b, k.path);
            leg = k.path;
            _linkLegs.push_back(std::move(k));
            return _linkLegs.back().ok;
        };
        if (!Links::PathThrough(*_links, route, from, to, walk, out))
        {
            out.clear();
            return false;
        }
        if (_stats)
            ++_stats->linkRoutes;
        return true;
    }

    bool NavOracle::FindDirect(Geo::Vec3 const& from, Geo::Vec3 const& to, std::vector<Geo::Vec3>& out)
    {
        ++_calls;
        if (_stats)
            ++_stats->calls;
        out.clear();
        if (!_bot || !_bot->IsInWorld())
            return false;

        PathGenerator path(_bot);
        path.CalculatePath(from.x, from.y, from.z, to.x, to.y, to.z, false);
        uint32 const type = path.GetPathType();
        uint32* reject = nullptr;
        if (type & PATHFIND_NOPATH)
            reject = _stats ? &_stats->noPath : nullptr;
        else if (type & PATHFIND_NOT_USING_PATH)
            reject = _stats ? &_stats->notUsingPath : nullptr;
        else if (type & PATHFIND_SHORT)
            reject = _stats ? &_stats->tooLong : nullptr;
        else if (type & PATHFIND_SHORTCUT)
            reject = _stats ? &_stats->shortcut : nullptr;
        else if (type & PATHFIND_FARFROMPOLY_START)
            reject = _stats ? &_stats->farStart : nullptr;
        else if (!(type & (PATHFIND_NORMAL | PATHFIND_INCOMPLETE)))
            reject = _stats ? &_stats->otherType : nullptr;
        else
        {
            Movement::PointsArray const& points = path.GetPath();
            if (points.empty())
                reject = _stats ? &_stats->empty : nullptr;
            else if (Geo::Dist2d(points.back().x, points.back().y, to.x, to.y) > kMaxEndShiftYd)
                reject = _stats ? &_stats->endFar : nullptr;
            else
            {
                out.reserve(points.size() + 1);
                G3D::Vector3 const& first = points.front();
                if (Geo::Dist2d(first.x, first.y, from.x, from.y) > kPathStartToleranceYd)
                    out.push_back(from);
                for (G3D::Vector3 const& p : points)
                    out.push_back({ p.x, p.y, p.z });
                // Every hop no steeper than a slope, the last one along the mesh (MechanicBotView.h). Not the step
                // from `from` to the path's first point (a bot in the air).
                bool carried = true;
                for (std::size_t i = 1; i < points.size(); ++i)
                    carried = carried && std::fabs(points[i].z - points[i - 1].z) <= kHopDropYd
                        + kHopDropPerYd * Geo::Dist2d(points[i - 1].x, points[i - 1].y, points[i].x, points[i].y);
                Geo::Vec3 const before = out.size() > 1 ? out[out.size() - 2] : from;
                carried = carried && (MeshReaches(before, kHopStartYd, out.back(), kHopShortYd, kHopEndZYd)
                    || MeshUnder(before, out.back()));
                if (!carried)
                {
                    out.clear();
                    if (_stats)
                        ++_stats->badHop;
                    return false;
                }
                if (_stats)
                {
                    ++_stats->ok;
                    if (type & PATHFIND_INCOMPLETE)
                        ++_stats->okIncomplete;
                    if (type & PATHFIND_FARFROMPOLY_END)
                        ++_stats->farEnd;
                    if (Geo::Dist2d(points.back().x, points.back().y, to.x, to.y) > kShiftedYd)
                        ++_stats->okShifted;
                }
                return true;
            }
        }
        if (reject)
            ++*reject;
        return false;
    }

    bool NavOracle::MeshReaches(Geo::Vec3 const& from, float startYd, Geo::Vec3 const& to, float shortYd,
        float endZYd) const
    {
        dtNavMeshQuery const* query = _bot->GetMap()->GetMapCollisionData().GetMMapData().GetNavMeshQuery();
        if (!query)
            return false;
        dtQueryFilter filter;
        filter.setIncludeFlags(_includeFlags);
        filter.setExcludeFlags(_excludeFlags);
        // Detour works in (y, z, x).
        float const center[3] = { from.y, from.z, from.x };
        float const extents[3] = { startYd, kProbeUpYd, startYd };
        float const end[3] = { to.y, to.z, to.x };
        float start[3] = { 0.f, 0.f, 0.f };
        dtPolyRef ref = 0;
        if (dtStatusFailed(query->findNearestPoly(center, extents, &filter, &ref, start)) || !ref
            || std::fabs(start[1] - from.z) > kHopEndZYd)
            return false;
        float t = 0.f;
        float normal[3] = { 0.f, 0.f, 0.f };
        dtPolyRef polys[kLinePolys];
        int count = 0;
        dtStatus const status = query->raycast(ref, start, end, &filter, &t, normal, polys, &count, kLinePolys);
        // A ray cut off by the buffer proves nothing. t is FLT_MAX when the ray meets no border.
        if (dtStatusFailed(status) || dtStatusDetail(status, DT_BUFFER_TOO_SMALL) || count <= 0
            || (t < 1.f && (1.f - t) * Geo::Dist2d(start[2], start[0], to.x, to.y) > shortYd))
            return false;
        // The ray is flat: it may end on the layer under a bridge that `to` lies on.
        float closest[3] = { 0.f, 0.f, 0.f };
        return dtStatusSucceed(query->closestPointOnPoly(polys[count - 1], end, closest, nullptr))
            && to.z - closest[1] <= endZYd && closest[1] - to.z <= std::min(endZYd, kEndBelowYd);
    }

    bool NavOracle::MeshUnder(Geo::Vec3 const& from, Geo::Vec3 const& to) const
    {
        dtNavMeshQuery const* query = _bot->GetMap()->GetMapCollisionData().GetMMapData().GetNavMeshQuery();
        float const length = Geo::Dist2d(from.x, from.y, to.x, to.y);
        if (!query || length > kHopSampledYd)
            return false;
        dtQueryFilter filter;
        filter.setIncludeFlags(_includeFlags);
        filter.setExcludeFlags(_excludeFlags);
        float const extents[3] = { kHopSampleYd, kHopSampleUpYd, kHopSampleYd };
        int const steps = std::max(1, static_cast<int>(std::ceil(length / kHopSampleYd)));
        for (int k = 0; k <= steps; ++k)
        {
            float const u = static_cast<float>(k) / static_cast<float>(steps);
            float const center[3] = { from.y + (to.y - from.y) * u, from.z + (to.z - from.z) * u,
                from.x + (to.x - from.x) * u };
            float nearest[3] = { 0.f, 0.f, 0.f };
            dtPolyRef ref = 0;
            if (dtStatusFailed(query->findNearestPoly(center, extents, &filter, &ref, nearest)) || !ref
                || Geo::Dist2d(nearest[2], nearest[0], center[2], center[0]) > kHopSampleYd)
                return false;
        }
        return true;
    }

    bool NavOracle::Straight(Geo::Vec3 const& from, Geo::Vec3& to)
    {
        if (_stats)
            ++_stats->lines;
        bool const clear = _bot && _bot->IsInWorld() && Walkable(to)
            && (MeshReaches(from, kProbeSnapYd, to, kLineShortYd, kLineEndZYd) || (_depth && SwimLeg(from, to)));
        if (!clear && _stats)
            ++_stats->lineBlocked;
        return clear;
    }

    bool NavOracle::InSight(Geo::Vec3 const& from, Geo::Vec3 const& to)
    {
        if (!_bot || !_bot->IsInWorld())
            return true;
        if (_sightRays >= _maxSightChecks)
        {
            if (_stats)
                ++_stats->sightCapped;
            return true;
        }
        ++_sightRays;
        if (_stats)
            ++_stats->sightRays;
        float const lift = _bot->GetCollisionHeight();
        bool const clear = _bot->GetMap()->isInLineOfSight(from.x, from.y, from.z + lift, to.x, to.y, to.z + lift,
            _bot->GetPhaseMask(), LINEOFSIGHT_ALL_CHECKS, VMAP::ModelIgnoreFlags::Nothing);
        if (!clear && _stats)
            ++_stats->sightBlocked;
        return clear;
    }

    ClearBehind::Probe NavOracle::Fly(Geo::Vec3 const& from, Geo::Vec3 const& source, ClearBehind::Spec const& spec)
    {
        return FlightGround::Of(_bot, from, source, spec);
    }

    void NavOracleStats::Add(NavOracleStats const& o)
    {
        probes += o.probes;
        probeNoMesh += o.probeNoMesh;
        probeOff += o.probeOff;
        probeSnapped += o.probeSnapped;
        calls += o.calls;
        ok += o.ok;
        okIncomplete += o.okIncomplete;
        okShifted += o.okShifted;
        noPath += o.noPath;
        notUsingPath += o.notUsingPath;
        tooLong += o.tooLong;
        shortcut += o.shortcut;
        farStart += o.farStart;
        otherType += o.otherType;
        empty += o.empty;
        endFar += o.endFar;
        badHop += o.badHop;
        farEnd += o.farEnd;
        lines += o.lines;
        lineBlocked += o.lineBlocked;
        sightRays += o.sightRays;
        sightBlocked += o.sightBlocked;
        sightCapped += o.sightCapped;
        linkRoutes += o.linkRoutes;
        linkWater += o.linkWater;
        depthProbes += o.depthProbes;
        depthRefused += o.depthRefused;
        depthSwims += o.depthSwims;
        depthSwimBlocked += o.depthSwimBlocked;
    }

    std::string FormatNavStats(NavOracleStats const& s)
    {
        return Acore::StringFormat("probes {} (no mesh {}, off {}, snapped {}), paths {} (ok {}, incomplete {}, "
            "end moved {}, far end {}; no path {}, not using path {}, too long {}, shortcut {}, far start {}, "
            "other {}, empty {}, end > {} yd {}, off the mesh {}), lines {} (blocked {}), sight rays {} "
            "(blocked {}, capped {}), link routes {} (water probes refused {}), depth probes {} (refused {}), "
            "swim legs {} (blocked {})", s.probes, s.probeNoMesh,
            s.probeOff, s.probeSnapped, s.calls, s.ok, s.okIncomplete, s.okShifted, s.farEnd, s.noPath,
            s.notUsingPath, s.tooLong, s.shortcut, s.farStart, s.otherType, s.empty, kMaxEndShiftYd, s.endFar,
            s.badHop, s.lines, s.lineBlocked, s.sightRays, s.sightBlocked, s.sightCapped, s.linkRoutes, s.linkWater,
            s.depthProbes, s.depthRefused, s.depthSwims, s.depthSwimBlocked);
    }

    std::string FormatSolveStats(Solver::SolveStats const& s)
    {
        return Acore::StringFormat("kept {}, probes {} (off {}, snapped {}), no path {}, end unsafe {}, crosses start "
            "{} / other {}, budget stops {}, out of bounds {}, pocket {} point(s) {} path check(s), exits {} (refused "
            "{})", s.kept, s.probes,
            s.offMesh, s.snapped, s.noPath, s.endUnsafe, s.crossStart, s.crossOther, s.budgetStops, s.outOfBounds,
            s.pocketCandidates, s.pocketPathChecks, s.exitLines, s.exitRefused);
    }
}
