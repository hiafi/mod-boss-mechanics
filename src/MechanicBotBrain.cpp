/*
 * mod-boss-mechanics: the per-bot brain of the boss-mechanics strategy (STAGE-M2-HANDOFF §3.4, WP-C;
 * STAGE-M3-HANDOFF §3.7, §3.8, WP-C).
 *
 * M4 (STAGE-M4-HANDOFF §3.6, §3.7, WP-C): the cost counters (MechanicCost.h: every oracle call timed through
 * TimedOracle, solve, route and brain time, lane-frame candidates, path calls per mechanic, brain time per map
 * update), the Fallback split by exposure and the route-loop counter.
 */

#include "MechanicBotGuard.h"

#if BOSS_MECHANICS_WITH_BOTS

#include "MechanicBotBrain.h"
#include "AiObjectContext.h"
#include "BossMechanicsConfig.h"
#include "Creature.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "MechanicBotFacing.h"
#include "MechanicBotRole.h"
#include "MechanicBotView.h"
#include "MechanicFlightGround.h"
#include "MechanicLanding.h"
#include "MechanicLinks.h"
#include "MechanicLockRules.h"
#include "MechanicRegistry.h"
#include "MechanicRoute.h"
#include "MechanicViewRules.h"
#include "MotionMaster.h"
#include "MoveSpline.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "PlayerbotAIConfig.h"
#include "Playerbots.h"
#include "PullStrategy.h"
#include "SpellAuras.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace BossMechanics
{
    namespace
    {
        constexpr char const* kLog = "module.bossmechanics.bots";

        // Mode not Idle: the view is rebuilt at least this often (§3.4 step 2).
        constexpr Milliseconds kViewRefresh{ 200 };
        // Idle on a map whose registry holds mechanics: rebuild this often, so a hazard the view left out for distance
        // comes back as the bot walks towards it (the view culls at run speed x horizon).
        constexpr Milliseconds kIdleViewRefresh{ 1000 };
        constexpr Milliseconds kParkLogEvery{ 1000 };   // LogParks: one scan a second per bot
        // Escape: the target (and, on a route, each waypoint) counts as reached within this (§3.4 step 4).
        constexpr float kArriveYd = 0.6f;
        // Escape: a stuck re-solve that lands within this of the old target found nothing new (the move action's
        // "same target" tolerance too).
        constexpr float kSameTargetYd = 1.f;
        // Escape: the bot counts as stuck when it moved less than kStuckYd in kStuckAfter. The clock starts when the
        // escape begins and restarts on progress only, so re-sends and refused sends cannot hold it back.
        constexpr Milliseconds kStuckAfter{ 500 };
        constexpr float kStuckYd = 0.5f;
        // Escape ceilings: one escape is given up at 2 x its planned travel + kEscapeSlack; an unbroken run of escapes
        // (re-solve after re-solve, never arriving) at kEscapeChainCap. Then the bot is released for kReleaseFor.
        constexpr Milliseconds kEscapeSlack{ 1500 };
        constexpr Milliseconds kEscapeChainCap{ 10000 };
        constexpr Milliseconds kReleaseFor{ 1500 };
        // A bot held with no way out (NoPath to its own spot) casts again after this long (NowhereToGo).
        constexpr Milliseconds kNowhereCastAfter{ 2000 };
        // ...but nothing longer than this: no solve runs while it casts, and a way out may open.
        constexpr Milliseconds kNowhereCastMax{ 2500 };
        // A hold that stops foreign motion lasts at least this (then stock movement may try again).
        constexpr Milliseconds kMinMotionHold{ 250 };
        // Re-route of an unsafe foreign motion: role band [0, this] around the motion's end; the target must bring
        // the bot at least Solver::Params::rerouteGainYd (1 yd) closer to that end (the solver only offers such
        // targets), and the motion must still have kRerouteMinYd to go.
        constexpr float kRerouteBandYd = 3.f;
        constexpr float kRerouteMinYd = 2.f;
        // Relevance (STAGE-M2-REVIEW m6): a hazard matters to a bot that could reach its region (bounds + margin)
        // within the time to its first window plus kRelevanceLead, plus kRelevanceSlackYd. Open and endless hazards
        // thus keep only the bots near them in Watch, not every bot within the view's 75 yd cull.
        constexpr Milliseconds kRelevanceLead{ 2000 };
        constexpr float kRelevanceSlackYd = 3.f;
        // Solves per map update across all bots of a map (STAGE-M2-REVIEW m6); the rest wait one update, keeping
        // their solveBypass, and the lock treats them as escaping meanwhile. Role solves, region tracking, tank
        // re-facing searches and routes count too (M3 §3.8).
        constexpr uint32 kMaxSolvesPerMapUpdate = 8;
        // Tank facing: how often a tank between warnings checks whether a remembered source's cone holds the group.
        constexpr Milliseconds kTankCheckEvery{ 500 };
        // Healer line of sight to the tank: one ray this often (Watch, in combat); out of sight -> a role solve.
        constexpr Milliseconds kSightCheckEvery{ 1000 };
        // Stratholme X2: an enterable drop spot is re-tried this often from its opening until the bot stands in it.
        constexpr Milliseconds kDropRecheck{ 250 };
        // Dire Maul BM-D3 (F65): a clear-line carrier whose own line is crossed (or, KeepFarthest, that stands short of
        // the farthest member) solves again at most this often.
        constexpr Milliseconds kClearLineRecheck{ 1000 };
        // ...and after a role solve that stayed (nothing in sight worth the walk), no new one for this long.
        constexpr Milliseconds kSightBackoff{ 5000 };
        constexpr float kSightStayYd = 0.5f;  // a sight solve's move shorter than this (2D) is a stay
        // Parking / drag-out hold: renewed every step while the park input holds.
        constexpr Milliseconds kParkHold{ 500 };
        // Look-away: a new facing goes onto the reservation board when it moved more than this.
        constexpr float kRepublishFacingDeg = 5.f;
        // WP-F2 (STAGE-M4-R2-REPORT M-1): a melee bot out of reach whose chase the lock refuses gets a role solve
        // toward the melee band at most this often...
        constexpr Milliseconds kChaseSolveEvery{ 500 };
        // ...and after one that found nothing closer, no new one for this long.
        constexpr Milliseconds kChaseSolveBackoff{ 2000 };
        // Stratholme X3: a hop counts as in flight at most this long past its planned landing (spline rounding).
        constexpr Milliseconds kHopSlack{ 200 };
        // ...and covers another Jump whose resolve falls this much before its landing (the resolve tick's delay).
        constexpr Milliseconds kResolveTickSlack{ 100 };

        using CostClock = std::chrono::steady_clock;

        uint32 UsSince(CostClock::time_point t0)
        {
            return static_cast<uint32>(std::chrono::duration_cast<std::chrono::microseconds>(CostClock::now() - t0)
                .count());
        }

        // M4 cost (§3.6): times every oracle call into the bot's CostStats and counts the path calls (for the
        // per-mechanic attribution). Wraps the NavOracle of one solve, route or re-facing search.
        class TimedOracle : public Solver::PathOracle
        {
        public:
            TimedOracle(Solver::PathOracle& inner, CostStats& cost) : _inner(inner), _cost(cost) { }

            bool Find(Geo::Vec3 const& from, Geo::Vec3 const& to, std::vector<Geo::Vec3>& out) override
            {
                CostClock::time_point const t0 = CostClock::now();
                bool const found = _inner.Find(from, to, out);
                _cost.pathUs.Add(UsSince(t0));
                ++_calls;
                return found;
            }

            bool Walkable(Geo::Vec3& p) override
            {
                CostClock::time_point const t0 = CostClock::now();
                bool const walkable = _inner.Walkable(p);
                _cost.probeUs.Add(UsSince(t0));
                return walkable;
            }

            // A probe and a navmesh ray: timed as a probe.
            bool Straight(Geo::Vec3 const& from, Geo::Vec3& to) override
            {
                CostClock::time_point const t0 = CostClock::now();
                bool const clear = _inner.Straight(from, to);
                _cost.probeUs.Add(UsSince(t0));
                return clear;
            }

            bool InSight(Geo::Vec3 const& from, Geo::Vec3 const& to) override
            {
                CostClock::time_point const t0 = CostClock::now();
                bool const clear = _inner.InSight(from, to);
                _cost.sightUs.Add(UsSince(t0));
                return clear;
            }

            // Molten Core BM-MC1 (F20): a mesh or collision ray and polygon probes: timed as a probe.
            ClearBehind::Probe Fly(Geo::Vec3 const& from, Geo::Vec3 const& source,
                ClearBehind::Spec const& spec) override
            {
                CostClock::time_point const t0 = CostClock::now();
                ClearBehind::Probe const probe = _inner.Fly(from, source, spec);
                _cost.probeUs.Add(UsSince(t0));
                return probe;
            }

            uint32 Calls() const { return _calls; }

        private:
            Solver::PathOracle& _inner;
            CostStats& _cost;
            uint32 _calls = 0;
        };

        // The path calls of one solve or route go to every mechanic its plan answers (none: unattributed).
        void AttributePathCalls(CostStats& cost, std::vector<uint32> const& answers, uint32 calls)
        {
            if (!calls)
                return;
            if (answers.empty())
                cost.pathCallsUnattributed += calls;
            for (uint32 id : answers)
                cost.AddMechanicPathCalls(id, calls);
        }

        // Brain time of the bots on each map since the waker last took it (§3.6): bots run their brain on their map's
        // update thread, and the waker takes the sum right after the bots' updates (BotBrain::TakeMapBrainUs). Keyed
        // by (map id, instance id) only (STAGE-M4-R-REPORT m-2): a brain step that ran after the take, outside the
        // map update (a command, a sim step), goes to the next take instead of being reset by the next update's
        // first step. Per thread: a step on another thread is taken when that thread next updates the map.
        thread_local std::unordered_map<uint64, uint64> tMapBrainUs;

        uint64 MapBrainKey(uint32 mapId, uint32 instanceId)
        {
            return (static_cast<uint64>(mapId) << 32) | instanceId;
        }

        // Times one brain step (Update past its once-per-ms check, CastLeaveBy) into the bot's and its map's brain
        // time.
        class BrainTimer
        {
        public:
            BrainTimer(MechanicBotState& st, Player const* bot)
                : _st(st), _bot(bot), _t0(CostClock::now()) { }

            ~BrainTimer()
            {
                uint32 const us = UsSince(_t0);
                _st.cost.brainUs.Add(us);
                if (_bot)
                    tMapBrainUs[MapBrainKey(_bot->GetMapId(), _bot->GetInstanceId())] += us;
            }

            BrainTimer(BrainTimer const&) = delete;
            BrainTimer& operator=(BrainTimer const&) = delete;

        private:
            MechanicBotState& _st;
            Player const* _bot;
            CostClock::time_point _t0;
        };

        Geo::Vec3 PosOf(WorldObject const* o)
        {
            return { o->GetPositionX(), o->GetPositionY(), o->GetPositionZ() };
        }

        float Dist2d(Geo::Vec3 const& a, Geo::Vec3 const& b)
        {
            return Geo::Dist2d(a.x, a.y, b.x, b.y);
        }

        // WP-F2: the bot has a melee band (BotRole::RoleBandOf: melee and tanks in combat, [0, reach - 0.5] round the
        // victim), and is outside it.
        bool OutOfMeleeBand(Player const* bot, Solver::RoleBand const& role, Geo::Vec3 const& pos)
        {
            return bot->IsInCombat() && role.present && role.minYd <= 0.f && Dist2d(pos, role.anchor) > role.maxYd;
        }

        // M5 CD (C5): out of melee range of its target (the band + Landing::kMeleeBandSlackYd: a bot standing between
        // the band and its reach still hits), as the stranding clock measures it.
        bool OutOfMeleeRange(Player const* bot, Solver::RoleBand const& role, Geo::Vec3 const& pos)
        {
            return bot->IsInCombat() && role.present && role.minYd <= 0.f
                && Dist2d(pos, role.anchor) > role.maxYd + Landing::kMeleeBandSlackYd;
        }

        // Round 3 (HEROIC-3 fix 2): a ranged or healer bot (a band with a floor: its target, or its tank for a healer)
        // beyond the band by LockRules::kRangeStrandSlackYd: out of cast range of it.
        bool OutOfCastRange(Player const* bot, Solver::RoleBand const& role, Geo::Vec3 const& pos)
        {
            return bot->IsInCombat() && role.present && role.minYd > 0.f
                && LockRules::OutOfCastRange(Dist2d(pos, role.anchor), role.maxYd);
        }

        bool SameMap(Player const* a, Player const* b)
        {
            return a && b && a->IsInWorld() && b->IsInWorld() && a->GetMap() == b->GetMap();
        }

        Fallibility::Config FallibilityConfigOf(BotFallibilityConfig const& f)
        {
            Fallibility::Config c;
            c.enable = f.enable;
            c.reactionMs = f.reactionMs;
            c.jitterMs = f.jitterMs;
            c.lateChancePct = f.lateChancePct;
            c.lateExtraMs = f.lateExtraMs;
            c.wrongSideChancePct = f.wrongSideChancePct;
            c.realiseMs = f.realiseMs;
            c.scaleNormal = f.scaleNormal;
            c.scaleHeroic = f.scaleHeroic;
            c.seed = f.effectiveSeed;
            return c;
        }

        // Other group bots' targets while they escape or hold (§3.5 crowd). Same map, so same thread.
        // M5 CD (C3 B): `standing` gets every other living member: such a bot's plan target, else where the member
        // stands (a bot in Idle or Watch, a human), for the solver's spacing term (Weights::spacing).
        void FillCrowd(Player* bot, std::vector<Geo::Vec3>& out, std::vector<Geo::Vec3>& standing)
        {
            out.clear();
            standing.clear();
            Group* group = bot->GetGroup();
            if (!group)
                return;
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->GetSource();
                if (!member || member == bot || !SameMap(bot, member) || !member->IsAlive())
                    continue;
                PlayerbotAI* ai = GET_PLAYERBOT_AI(member);
                MechanicBotState const* other = ai ? BotBrain::StateOf(ai) : nullptr;
                if (other && (other->mode == MechanicBotMode::Escape || other->mode == MechanicBotMode::Hold
                    || other->mode == MechanicBotMode::Freeze))
                {
                    out.push_back(other->plan.target);
                    standing.push_back(other->plan.target);
                }
                else
                    standing.push_back(PosOf(member));
            }
        }

        // Stacks of the self-trigger auras the view listed: a change is a view change (§3.4 RunOut/Spread SelfTrigger;
        // a stack change does not bump the registry revision).
        uint64 AuraSignature(Player const* bot, std::vector<uint32> const& auras)
        {
            uint64 sig = 0;
            for (uint32 spell : auras)
            {
                uint32 stacks = 0;
                if (Aura const* aura = bot->GetAura(spell))
                    stacks = aura->GetStackAmount();
                sig = sig * 1000003ull + (static_cast<uint64>(spell) << 8) + stacks + 1;
            }
            return sig;
        }

        // What the view needs from the glue for one brain step: the cached options, the fallibility filter and the
        // planned-spot hooks. Built lazily (only a rebuild or a solve needs it); lives for one call.
        class ViewCtx
        {
        public:
            ViewCtx(Player* bot, MechanicBotState& st, Registry const& reg, Milliseconds now, BotConfig const& cfg)
                : _bot(bot), _st(st), _reg(reg), _now(now), _cfg(cfg) { }

            BotViewOptions const& Options()
            {
                Init();
                return *_opt;
            }

            // nullptr when fallibility is off (no roll is taken).
            PerceptionFilter const* Filter()
            {
                Init();
                return _useFilter ? &_filter : nullptr;
            }

            BotViewHooks const* Hooks()
            {
                Init();
                return &_hooks;
            }

        private:
            void Init()
            {
                if (_opt)
                    return;
                _opt = BotViewOptions::FromConfig(_cfg);
                Fallibility::Config const fc = FallibilityConfigOf(_cfg.fallibility);
                float const scale = Fallibility::ScaleFor(fc, _bot->GetMap()->IsHeroic());
                _useFilter = scale > 0.f;
                if (_useFilter)
                {
                    MechanicBotState& st = _st;
                    Registry const& reg = _reg;
                    Milliseconds const now = _now;
                    uint64 const botKey = _bot->GetGUID().GetRawValue();
                    _filter = [&st, &reg, now, fc, scale, botKey](uint32 id, Milliseconds& until)
                    {
                        auto it = st.perception.find(id);
                        if (it == st.perception.end())
                        {
                            ActiveMechanic const* m = reg.Find(id);
                            if (!m)
                                return true;
                            it = st.perception.emplace(id, Fallibility::Perceive(fc, scale, botKey, id, m->createdAt,
                                m->resolveAt)).first;
                        }
                        Milliseconds seenFrom{ 0 };
                        if (Fallibility::Sees(it->second, now, &seenFrom))
                            return true;
                        until = seenFrom;
                        return false;
                    };
                }
                else
                    _st.perception.clear();
                Player* bot = _bot;
                _hooks.selfMelee = PlayerbotAI::IsMelee(bot);   // WP-DS: SpotBounds::For's Melee / Ranged
                _hooks.plannedSpot = [bot](ObjectGuid guid, Geo::Vec3& spot, float& facing)
                {
                    Player const* member = ObjectAccessor::GetPlayer(*bot, guid);
                    return member && member != bot && BotRole::PlannedSpotOf(member, spot, facing);
                };
                // A bot the others may plan for: one that runs this brain now (the strategy in its current engine) and
                // is not released. Anything else stands where it stands, like a human (STAGE-M3-R-REPORT m-7).
                Milliseconds const now = _now;
                // Zul'Farrak F14: a healer member's leash anchor (its nearest live group tank), as
                // BotRole::HealerTankYd reads it for that member.
                _hooks.healerTank = [bot](ObjectGuid guid) -> std::optional<Geo::Vec3>
                {
                    Player* member = guid == bot->GetGUID() ? bot : ObjectAccessor::GetPlayer(*bot, guid);
                    if (!member || !member->IsInCombat() || !PlayerbotAI::IsHeal(member))
                        return std::nullopt;
                    Player const* tank = BotRole::NearestGroupTank(member);
                    if (!tank)
                        return std::nullopt;
                    return Geo::Vec3{ tank->GetPositionX(), tank->GetPositionY(), tank->GetPositionZ() };
                };
                _hooks.healerReachYd = BotRole::HealerReachYd();
                _hooks.isBot = [bot, now](ObjectGuid guid)
                {
                    if (guid == bot->GetGUID())
                        return true;
                    Player* member = ObjectAccessor::GetPlayer(*bot, guid);
                    if (!member || IsSelfBot(member))
                        return false;
                    PlayerbotAI* ai = GET_PLAYERBOT_AI(member);
                    if (!ai || !ai->HasStrategy("boss mechanics", ai->GetState()))
                        return false;
                    MechanicBotState const* other = BotBrain::StateOf(ai);
                    return other && now >= other->releaseUntil;
                };
            }

            Player* _bot;
            MechanicBotState& _st;
            Registry const& _reg;
            Milliseconds _now;
            BotConfig const& _cfg;
            std::optional<BotViewOptions> _opt;
            bool _useFilter = false;
            PerceptionFilter _filter;
            BotViewHooks _hooks;
        };

        // Rebuilds the view (§3.5) with the fallibility filter (§3.8) when it is enabled.
        void RebuildView(Player* bot, MechanicBotState& st, Registry const& reg, Milliseconds now, ViewCtx& ctx)
        {
            // M4 cost: mechanic ids are per registry, so another map's live mechanics are over for this bot.
            uint64 const registryKey = (static_cast<uint64>(bot->GetMapId()) << 32) | bot->GetInstanceId();
            if (registryKey != st.costRegistryKey)
            {
                st.cost.FoldGone([](uint32) { return true; });
                st.costRegistryKey = registryKey;
            }
            uint32 const revision = reg.Revision();
            if (revision != st.seenRevision || !st.viewValid)
            {
                // A new revision: drop what refers to mechanics that are gone, and let the next solve skip the rate
                // limit (§3.4 step 5).
                std::erase_if(st.perception, [&reg](auto const& kv) { return reg.Find(kv.first) == nullptr; });
                std::erase_if(st.loggedFallback, [&reg](uint32 id) { return reg.Find(id) == nullptr; });
                st.cost.FoldGone([&reg](uint32 id) { return reg.Find(id) == nullptr; });
                st.solveBypass = true;
            }
            if (now >= st.nextPerceptionAt)
                st.solveBypass = true;      // a hidden mechanic became visible: react at once

            BotViewInfo info = BuildInput(reg, bot, now, ctx.Options(), st.input, ctx.Filter(), ctx.Hooks());
            FillCrowd(bot, st.input.crowd, st.input.standing);

            uint64 const sig = AuraSignature(bot, info.selfTriggerAuras);
            if (sig != st.auraSignature)
                st.solveBypass = true;      // a self-trigger stack changed: a carrier now (or no longer)
            st.auraSignature = sig;
            st.seenRevision = info.revision;
            st.seenReservationRevision = info.reservationRevision;
            st.movingAnchors = info.movingAnchors;
            st.nextPerceptionAt = info.nextPerceptionAt;
            st.viewInfo = std::move(info);
            st.lastViewAt = now;
            st.viewValid = true;
            st.viewRebuilt = true;
        }

        // Keeps the view current: a rebuild when it is stale (§3.4 step 2), the player kinds alone when only the
        // reservation board changed (§3.6), else only the bot's own pose and the time.
        void RefreshView(Player* bot, MechanicBotState& st, Registry const& reg, Milliseconds now, BotConfig const& cfg,
            ViewCtx& ctx)
        {
            st.viewRebuilt = false;
            bool const idle = st.mode == MechanicBotMode::Idle;
            bool const auraChanged = !st.viewInfo.selfTriggerAuras.empty()
                && AuraSignature(bot, st.viewInfo.selfTriggerAuras) != st.auraSignature;
            bool const stale = !st.viewValid
                || reg.Revision() != st.seenRevision
                || now >= st.nextPerceptionAt
                || auraChanged
                || (!idle && now - st.lastViewAt >= kViewRefresh)
                || (st.movingAnchors && now - st.lastViewAt >= Milliseconds(cfg.movingAnchorRecheckMs))
                || (idle && reg.Size() && now - st.lastViewAt >= kIdleViewRefresh);
            if (stale)
            {
                RebuildView(bot, st, reg, now, ctx);
                return;
            }
            st.input.bot = PosOf(bot);
            st.input.speed = bot->GetSpeed(MOVE_RUN);
            st.input.now = now;
            if (!idle && reg.ReservationRevision() != st.seenReservationRevision)
            {
                // Another bot published or dropped a spot: allies, synthetic hazards and claims only.
                RefreshAllies(reg, bot, now, ctx.Options(), ctx.Hooks(), st.input, &st.viewInfo, ctx.Filter());
                st.seenReservationRevision = st.viewInfo.reservationRevision;
                st.viewRebuilt = true;
            }
        }

        // A hazard whose windows meet [now, now + horizon] and whose region the bot could reach before its first
        // window (+ kRelevanceLead, + kRelevanceSlackYd).
        bool AnyRelevant(Solver::Input const& in)
        {
            Milliseconds const end = in.now + in.params.horizon;
            float const speed = std::max(0.1f, in.speed);
            for (Solver::Hazard const& h : in.hazards)
            {
                if (h.timing.from > end || h.timing.to + in.params.marginMs < in.now)
                    continue;
                Milliseconds const lead = std::max(Milliseconds(0), h.timing.from - in.now) + kRelevanceLead;
                float const reach = Geo::Bounds(h.shape) + h.marginYd + kRelevanceSlackYd
                    + speed * static_cast<float>(lead.count()) / 1000.f;
                for (Geo::Pose const& pose : h.poses)
                    if (Geo::Dist2d(in.bot.x, in.bot.y, pose.x, pose.y) <= reach)
                        return true;
            }
            return false;
        }

        // A task of the view whose window has not ended (M3: player kinds make a bot relevant without a hazard).
        bool AnyTask(MechanicBotState const& st, Milliseconds now)
        {
            Milliseconds const margin = st.input.params.marginMs;
            for (BotTask const& t : st.viewInfo.tasks)
                if (t.to + margin >= now)
                    return true;
            return false;
        }

        // The bot holds its spot for its tasks until this (0 = no task hold): every live task but Avoider (it only
        // keeps out of other players' circles; Watch polices its motion), Frozen (the Freeze mode), Jumper (it hops
        // where it stands, StepJump) and one that never holds (a Contagion carrier, Sunken Temple CLEAR2: Watch
        // polices it as an Avoider's); a Looker (Scarlet Monastery F13) only inside its look window (a walk turns the
        // bot along its path); and the parking hold.
        Milliseconds TaskHoldUntil(MechanicBotState const& st, Milliseconds now, std::vector<uint32>* ids = nullptr)
        {
            Milliseconds const margin = st.input.params.marginMs;
            Milliseconds until{ 0 };
            for (BotTask const& t : st.viewInfo.tasks)
            {
                if (!t.holds || t.role == BotTaskRole::Avoider || t.role == BotTaskRole::Frozen
                    || t.role == BotTaskRole::Jumper || t.to + margin < now)
                    continue;
                if (t.role == BotTaskRole::Looker && !Gaze::LookOwedAt({ t.from, t.to }, now, margin))
                    continue;
                until = std::max(until, t.to + margin);
                if (ids)
                    ids->push_back(t.mechanicId);
            }
            if (st.parking)
                until = std::max(until, now + kParkHold);
            return until;
        }

        // Scarlet Monastery F-4a: the bot's own walk (a strand route, the route in past a refused chase) against the
        // look windows of its Looker tasks (Gaze::OwnWalkAt): one not started waits while a window is owed or near,
        // one walking stops once a window is owed.
        Gaze::OwnWalk OwnWalkVerdict(MechanicBotState const& st, Milliseconds now, bool walking)
        {
            std::vector<Gaze::Window> windows;
            for (BotTask const& t : st.viewInfo.tasks)
                if (t.role == BotTaskRole::Looker)
                    windows.push_back({ t.from, t.to });
            return Gaze::OwnWalkAt(windows, now, st.input.params.marginMs, walking);
        }

        bool HasRole(MechanicBotState const& st, BotTaskRole role, Milliseconds now)
        {
            Milliseconds const margin = st.input.params.marginMs;
            for (BotTask const& t : st.viewInfo.tasks)
                if (t.role == role && t.to + margin >= now)
                    return true;
            return false;
        }

        // §3.8: leaveBy stays hazard-based; an unmet hard region adds its latest start (from - marginMs - startDelay -
        // the straight travel in), so a heal in Hold may finish only when it ends in time.
        Milliseconds LeaveByAll(Solver::Input const& in)
        {
            Milliseconds best = Solver::LeaveBy(in, in.bot);
            float const speed = Solver::Detail::Speed(in);
            for (Solver::Region const& r : in.regions)
            {
                if (!r.hard || !Solver::Detail::RegionLive(in, r) || Solver::Detail::InsideRegion(r, in.bot))
                    continue;
                float const way = std::max(0.f, Solver::Detail::RegionSd(r.shape, r.poses, in.bot) + r.marginYd);
                best = std::min(best, r.from - in.params.marginMs - in.params.startDelay
                    - Solver::Detail::TravelMs(way + Solver::Detail::kExitPushYd, speed));
            }
            return best;
        }

        Solver::Hazard const* FindHazard(Solver::Input const& in, uint32 id)
        {
            for (Solver::Hazard const& h : in.hazards)
                if (h.id == id)
                    return &h;
            return nullptr;
        }

        // The first window start (not yet over) of the hazards holding p: an escape that arrives later is late.
        Milliseconds FirstThreatAt(Solver::Input const& in, Geo::Vec3 const& p)
        {
            Milliseconds first = Solver::kForever;
            for (Solver::Hazard const& h : in.hazards)
            {
                bool inside = false;
                for (Geo::Pose const& pose : h.poses)
                    inside = inside || Solver::SignedDistance(h.shape, pose, p) <= h.marginYd;
                if (!inside)
                    continue;
                for (HotWindow const& w : Solver::WindowsAt(h, p))
                    if (w.to >= in.now)
                        first = std::min(first, w.from);
            }
            return first;
        }

        // The bot stands in a hazard's exact hitbox (no margin) while one of its windows there is open.
        bool InsideHot(Solver::Input const& in, Geo::Vec3 const& p, Milliseconds now)
        {
            for (Solver::Hazard const& h : in.hazards)
            {
                bool inside = false;
                for (Geo::Pose const& pose : h.poses)
                    inside = inside || Solver::SignedDistance(h.shape, pose, p) <= 0.f;
                if (!inside)
                    continue;
                for (HotWindow const& w : Solver::WindowsAt(h, p))
                    if (w.from <= now && now <= w.to)
                        return true;
            }
            return false;
        }

        // The bot's spline still to walk: its position, then the spline points after the current segment.
        bool RemainingSpline(Player const* bot, std::vector<Geo::Vec3>& out)
        {
            out.clear();
            Movement::MoveSpline const* ms = bot->movespline;
            if (!ms || !ms->Initialized() || ms->Finalized() || ms->isCyclic())
                return false;
            auto const& spline = ms->_Spline();
            out.push_back(PosOf(bot));
            for (int32 i = ms->_currentSplineIdx() + 1; i <= spline.last(); ++i)
            {
                G3D::Vector3 const& p = spline.getPoint(i);
                out.push_back({ p.x, p.y, p.z });
            }
            return out.size() > 1;
        }

        // The rest of an escape path from where the bot is now: its position, then the corners after the segment
        // nearest to it.
        std::vector<Geo::Vec3> RemainingPath(std::vector<Geo::Vec3> const& path, Geo::Vec3 const& pos)
        {
            std::vector<Geo::Vec3> out{ pos };
            if (path.size() < 2)
            {
                if (!path.empty())
                    out.push_back(path.back());
                return out;
            }
            for (std::size_t i = Solver::NearestPathSegment(path, pos) + 1; i < path.size(); ++i)
                out.push_back(path[i]);
            return out;
        }

        // CheckPath for a motion already under way: no start delay.
        Solver::PathCheck CheckMotion(Solver::Input& in, std::vector<Geo::Vec3> const& path)
        {
            Milliseconds const startDelay = in.params.startDelay;
            in.params.startDelay = Milliseconds(0);
            Solver::PathCheck const pc = Solver::CheckPath(in, path, in.now, false);
            in.params.startDelay = startDelay;
            return pc;
        }

        // Per map update: how many solves the bots of this thread's map took. Bots solve on their map's update
        // thread and GameTime does not move during a map update, so (map id, instance id, now) identifies one
        // update. Ids, not a Map pointer, so nothing dangles across ticks.
        struct SolveBudget
        {
            uint32 mapId = 0;
            uint32 instanceId = 0;
            Milliseconds at{ -1 };
            uint32 used = 0;
        };
        thread_local SolveBudget tSolveBudget;

        // One unit of the per-map budget (a solve, a role solve, a re-facing search or a route). false = spent.
        bool TakeBudget(Player const* bot, Milliseconds now)
        {
            SolveBudget& b = tSolveBudget;
            uint32 const mapId = bot->GetMapId();
            uint32 const instanceId = bot->GetInstanceId();
            if (b.mapId != mapId || b.instanceId != instanceId || b.at != now)
            {
                b.mapId = mapId;
                b.instanceId = instanceId;
                b.at = now;
                b.used = 0;
            }
            if (b.used >= kMaxSolvesPerMapUpdate)
                return false;
            ++b.used;
            return true;
        }

        // May the bot solve now? Rate limit per bot (MinSolveIntervalMs, unless solveBypass), then the per-map budget,
        // which a true answer consumes (every true answer is followed by a solve).
        bool CanSolve(Player const* bot, MechanicBotState const& st, Milliseconds now, BotConfig const& cfg)
        {
            bool const rateOk = st.solveBypass || st.lastSolveAt == Milliseconds(0)
                || now - st.lastSolveAt >= Milliseconds(cfg.minSolveIntervalMs);
            return rateOk && TakeBudget(bot, now);
        }

        char const* OutcomeName(Solver::Outcome o)
        {
            switch (o)
            {
                case Solver::Outcome::Safe:
                    return "safe";
                case Solver::Outcome::Move:
                    return "move";
                case Solver::Outcome::GraceMove:
                    return "grace-move";
                case Solver::Outcome::Fallback:
                    return "fallback";
                case Solver::Outcome::NoPath:
                    return "no-path";
            }
            return "?";
        }

        char const* PassName(uint8 pass)
        {
            switch (pass)
            {
                case 1:
                    return "clean";
                case 2:
                    return "reduced margin";
                case 3:
                    return "grace";
                case 4:
                    return "pocket";
                case 5:
                    return "drag wide";
                case 6:
                    return "drag clip";
                default:
                    return "-";
            }
        }

        std::string IdList(std::vector<uint32> const& ids)
        {
            std::string s;
            for (uint32 id : ids)
                s += (s.empty() ? "" : ",") + std::to_string(id);
            return s.empty() ? "-" : s;
        }

        // Gnomeregan HEROIC-13 G (logging only): one line when the bot's exclusive Soak claims (OneClaimPerBot: the
        // Thermaplugg plates) change, or whether its plan reaches one changes: each claim (registry id) "reached" when
        // the plan's spot lies inside the claim's region, else "not-reached", with the solve's outcome and the bot's
        // other tasks (a carrier, a Stack member, an avoider ...), so a claimer that never touches its plate shows
        // what held it. "dropped" when the claims end. R14 N-1: only with BossMechanics.Bots.Debug, as the per-solve
        // line (nothing is built otherwise).
        void LogClaimService(Registry const& reg, Player const* bot, MechanicBotState& st, Solver::Plan const& plan,
            Milliseconds now, bool debug)
        {
            if (!debug)
                return;
            Solver::Input const& in = st.input;
            std::string claims;
            for (BotTask const& t : st.viewInfo.tasks)
            {
                if (t.role != BotTaskRole::Claimer || t.kind != Kind::Soak || t.to + in.params.marginMs < now)
                    continue;
                ActiveMechanic const* m = reg.Find(t.mechanicId);
                if (!m || !m->oneClaimPerBot)
                    continue;
                bool region = false;
                bool reached = false;
                for (Solver::Region const& r : in.regions)
                    if (r.id == t.mechanicId)
                    {
                        region = true;
                        reached = reached || Solver::Detail::InsideRegion(r, plan.target);
                    }
                claims += (claims.empty() ? "" : " ") + std::to_string(t.mechanicId) + ":tag" + std::to_string(m->tag)
                    + ":" + (!region ? "no-region" : reached ? "reached" : "not-reached");
            }
            if (claims == st.claimLog)
                return;
            st.claimLog = claims;
            std::string others;
            uint32 listed = 0;
            for (BotTask const& t : st.viewInfo.tasks)
            {
                if ((t.role == BotTaskRole::Claimer && t.kind == Kind::Soak) || t.to + in.params.marginMs < now)
                    continue;
                if (++listed > 8)
                {
                    others += " ...";
                    break;
                }
                others += (others.empty() ? "" : " ") + std::string(BotTaskRoleName(t.role)) + ":" + KindName(t.kind)
                    + "#" + std::to_string(t.mechanicId);
            }
            LOG_INFO(kLog, "Bot {}: exclusive soak claims {} ({}, to ({:.1f}, {:.1f}), {:.1f} yd, broken {}; "
                "other tasks {})", bot->GetName(), claims.empty() ? "dropped" : claims, OutcomeName(plan.outcome),
                plan.target.x, plan.target.y, Dist2d(in.bot, plan.target), plan.violated,
                others.empty() ? "none" : others);
        }

        // The bot leaves every player kind it took part in (released, idle, dead): its reservations go.
        void DropBoard(Registry* reg, Player const* bot, MechanicBotState& st)
        {
            if (!st.reserved)
                return;
            st.reserved = false;
            st.lookPublished = false;
            if (reg && bot)
                DropReservations(*reg, bot->GetGUID());
        }

        void ToIdle(MechanicBotState& st)
        {
            st.mode = MechanicBotMode::Idle;
            st.pullEndChecked = false;
            st.plan = Solver::Plan();
            st.planFor.clear();
            st.leaveBy = Solver::kForever;
            st.outOfRoleSince = Milliseconds(0);
            st.escapeIssuedAt = Milliseconds(0);
            st.pendingEscape = false;
            st.routePending = false;
            st.waypointIdx = 0;
            st.freezeUntil = Milliseconds(0);
            st.freezeTo = Milliseconds(0);
            st.lookOwed = false;
            st.lookWindow = false;
            st.faceOwed = false;
            st.parking = false;
            st.tankWarning = false;
            st.refacing = false;
            st.regionRoutePending = false;
            st.regionRouteGoal = 0;
            st.regionRoute = false;
            LockRules::ChaseInReach(st.chase);
            st.bandBlockedUntil = Milliseconds(0);
            st.bandBlockedBy = 0;
            st.walkInUntil = Milliseconds(0);
            st.lastInRangeAt = Milliseconds(0);
            st.lastInReachAt = Milliseconds(0);
            st.nextHopAt = Solver::kForever;    // X3: no Jump left (a hop in flight still lands, BotBrain::Hopping)
            st.reachWalk = false;
        }

        // Gives the bot back to the stock AI for `duration` (STAGE-M2-REVIEW M1): mode Watch, no plan, nothing
        // locked, no cast break; an unsafe spot is not solved again until releaseUntil (or, forRoot, until the bot can
        // move again). Its reservations go (M3): the others plan against where it really stands. The chase valve is
        // not a release since M5 CD: it starts a walk-in (StepChaseValve).
        void Release(Registry* reg, Player const* bot, MechanicBotState& st, Milliseconds now, BotConfig const& cfg,
            bool forRoot, char const* why, Milliseconds duration = kReleaseFor)
        {
            st.mode = MechanicBotMode::Watch;
            st.plan = Solver::Plan();
            st.planFor.clear();
            st.outOfRoleSince = Milliseconds(0);
            st.escapeIssuedAt = Milliseconds(0);
            st.pendingEscape = false;
            st.routePending = false;
            st.waypointIdx = 0;
            st.refacing = false;
            st.regionRoutePending = false;
            st.regionRouteGoal = 0;
            st.regionRoute = false;
            st.releaseUntil = now + duration;
            st.releaseForRoot = forRoot;
            ++st.counters.releases;
            DropBoard(reg, bot, st);
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: escape released ({}) for {} ms", bot->GetName(), why, duration.count());
        }

        // Hold where the bot stands (its foreign motion was unsafe): until the hazard it would have crossed is over,
        // at least kMinMotionHold, at most HoldCapMs.
        // shortOnly: only kMinMotionHold (a re-route was merely deferred by the solve rate limit or budget).
        void HoldHere(MechanicBotState& st, Milliseconds now, BotConfig const& cfg, uint32 hazardId,
            bool shortOnly = false)
        {
            Solver::Input const& in = st.input;
            Milliseconds until = now + Milliseconds(cfg.holdCapMs);
            if (Solver::Hazard const* h = FindHazard(in, hazardId))
                if (h->timing.to < Solver::kForever)
                    until = std::min(until, std::max(now + kMinMotionHold, h->timing.to + in.params.marginMs));
            if (shortOnly)
                until = std::min(until, now + kMinMotionHold);
            st.plan = Solver::Plan();
            st.plan.target = in.bot;
            st.plan.path = { in.bot };
            st.plan.arriveAt = now;
            st.plan.holdUntil = until;
            if (hazardId)
                st.plan.answers = { hazardId };
            st.planFor = st.plan.answers;
            st.mode = MechanicBotMode::Hold;
            st.outOfRoleSince = Milliseconds(0);
            ++st.counters.motionStops;
        }

        // Hold the current (safe) spot for the bot's tasks (§3.4: a Stack leader, a claimer in place, a carrier whose
        // ring is clear, the tank during a Frontal warning, parking): no stock wander until `until`.
        void HoldForTasks(MechanicBotState& st, Milliseconds now, Milliseconds until, std::vector<uint32>&& ids)
        {
            Solver::Input const& in = st.input;
            st.plan = Solver::Plan();
            st.plan.target = in.bot;
            st.plan.path = { in.bot };
            st.plan.arriveAt = now;
            st.plan.holdUntil = until;
            st.plan.hasFacing = st.lookOwed;
            st.plan.facing = st.lookFacing;
            st.plan.answers = std::move(ids);
            st.planFor = st.plan.answers;
            st.mode = MechanicBotMode::Hold;
            st.outOfRoleSince = Milliseconds(0);
        }

        Links::LinkMap const* LinksFor(Player const* bot, MechanicBotState const& st);  // defined with the escapes

        // bot-pool-crossing B: the tick damage a crossing may cost the bot now (its health above
        // Route.CrossMinHealthPct; Solver::CrossSpareHealth).
        int64 CrossSpare(Player const* bot, BotConfig const& cfg)
        {
            return Solver::CrossSpareHealth(bot->GetHealth(), bot->GetMaxHealth(), cfg.routeCrossMinHealthPct);
        }

        // Solve (§3.9) with the telemetry and the once-per-mechanic Fallback log. M3: allies, synthetic hazards and
        // claims are refreshed right before the solve, and the plan goes onto the reservation board right after it,
        // so the next bot solving on this map thread sees it (§3.6). A re-route plan is never published.
        // `extraBounds` (the band walk's keep-out, F-2): one more bounds set for this solve only, added after the
        // allies' refresh (which rebuilds the view's bounds) and removed after the solve.
        Solver::Plan RunSolve(Registry& reg, Player* bot, MechanicBotState& st, Milliseconds now, BotConfig const& cfg,
            ViewCtx& ctx, bool roleSolve = false, Solver::Bounds const* extraBounds = nullptr)
        {
            Solver::Input& in = st.input;
            // M5 C4: the allies' refresh is timed apart from the solve (refreshUs*), so solveUs is the solver alone.
            if (!in.reroute)
            {
                CostClock::time_point const refreshT0 = CostClock::now();
                RefreshAllies(reg, bot, now, ctx.Options(), ctx.Hooks(), in, &st.viewInfo, ctx.Filter());
                uint32 const refreshUs = UsSince(refreshT0);
                MechanicBotCounters& rc = st.counters;
                ++rc.solveRefreshes;
                rc.refreshUsLast = refreshUs;
                rc.refreshUsMax = std::max(rc.refreshUsMax, refreshUs);
                rc.refreshUsTotal += refreshUs;
            }
            st.seenReservationRevision = st.viewInfo.reservationRevision;
            in.roleSolve = roleSolve;
            // M5 CD (C3 B): where the others stand and go now, for the crowd and spacing terms (the view's copy is
            // up to kViewRefresh old; a group loop, about 5 members).
            FillCrowd(bot, in.crowd, in.standing);

            // Debug = 1 only: the oracle counts why its probes and path calls failed (nothing is counted otherwise).
            NavOracleStats nav;
            // BM-B1: a solve may route through the map's hop links (MechanicLinks.h); routes and other searches
            // never do (their legs are walked with plain moves).
            NavOracle navOracle(bot, cfg.debug ? &nav : nullptr, cfg.healerMaxSightChecks, LinksFor(bot, st),
                cfg.depthEnable);
            TimedOracle oracle(navOracle, st.cost);
            if (extraBounds)
                in.bounds.push_back(*extraBounds);
            // bot-pool-crossing B: the drag-out clip never takes the tank under its health floor.
            in.params.dragClipHealthGate = true;
            in.params.dragClipSpareHealth = CrossSpare(bot, cfg);
            CostClock::time_point const t0 = CostClock::now();
            Solver::Plan plan = Solver::Solve(in, oracle);
            uint32 const us = UsSince(t0);
            in.roleSolve = false;
            if (extraBounds)
                in.bounds.pop_back();

            // M4 cost (§3.6) and the Fallback split (§3.7).
            CostStats& cost = st.cost;
            cost.solveUs.Add(us);
            if (!in.lanes.empty())
            {
                ++cost.laneSolves;
                cost.laneCandidates += plan.stats.laneCandidates;
                cost.lanePathCalls += plan.stats.lanePathChecks;
            }
            AttributePathCalls(cost, plan.answers, oracle.Calls());

            MechanicBotCounters& c = st.counters;
            if (plan.outcome == Solver::Outcome::Fallback)
                ++(plan.exposure > Milliseconds(0) ? c.fallbackHot : c.fallbackClear);
            ++c.solves;
            c.pathChecks += plan.pathChecks;
            ++c.outcomes[static_cast<std::size_t>(plan.outcome)];
            if (plan.outcome == Solver::Outcome::Move && plan.stats.pass == 2)
                ++c.tightMoves;
            if (plan.outcome == Solver::Outcome::Move && plan.stats.pass == 4)
                ++c.pocketMoves;
            c.pocketPathChecks += plan.stats.pocketPathChecks;
            c.solveUsLast = us;
            c.solveUsMax = std::max(c.solveUsMax, us);
            c.solveUsTotal += us;
            c.sightRays += plan.sightChecks;
            if (roleSolve)
                ++c.roleSolves;
            if (!in.reroute)
            {
                if (HasRole(st, BotTaskRole::Carrier, now))
                    ++c.carrierSolves;
                if (HasRole(st, BotTaskRole::Claimer, now))
                    ++c.claimSolves;
                if (HasRole(st, BotTaskRole::Picker, now))
                    ++c.pickSolves;
            }
            if (!in.reroute)
                LogClaimService(reg, bot, st, plan, now, cfg.debug);
            st.lastSolveAt = now;
            st.solveBypass = false;
            if (in.drop.present && !in.reroute)
            {
                st.dropSolvedFor = in.drop.id;
                st.lastDropSolveAt = now;
            }
            // M4 WP-Q (G2): a Fallback that breaks a hard region asks for a route round the hazards into it
            // (StepRegionRoute, on a later brain step).
            if (!in.reroute && !roleSolve && cfg.routeEnable && plan.violated > 0
                && (plan.outcome == Solver::Outcome::Fallback || plan.outcome == Solver::Outcome::NoPath))
            {
                st.regionRoutePending = true;
                st.regionRouteAskedAt = now;
                st.regionRouteGoal = 0;
                st.softDetour = false;
            }
            // Stratholme X1: a Move into a hard region whose path crosses a walking carrier's circle (a soft blocker:
            // Barthilas's healthy bot crossing to the Well Ward past the sick) asks for the same region route, which
            // goes round the carriers; it is taken only when it crosses none (RunRegionRoute).
            else if (!in.reroute && !roleSolve && cfg.routeEnable && !in.softHazards.empty() && !in.regions.empty()
                && plan.violated == 0
                && (plan.outcome == Solver::Outcome::Move || plan.outcome == Solver::Outcome::GraceMove)
                && Solver::SoftCrossed(in, plan.path, in.now))
            {
                st.regionRoutePending = true;
                st.regionRouteAskedAt = now;
                st.regionRouteGoal = 0;
                st.softDetour = true;
            }

            Geo::Vec3 const from = in.bot;
            if (cfg.debug)
            {
                c.debugSolve.Add(plan.stats);
                c.debugNav.Add(nav);
                LOG_INFO(kLog, "Bot {}: {} -> {} at ({:.1f}, {:.1f}, {:.1f}), {:.1f} yd, answers {}, {} candidates, "
                    "{} path checks, {} us; pass {}, {}; nav {}", bot->GetName(), in.reroute ? "reroute"
                    : (roleSolve ? "role solve" : "solve"), OutcomeName(plan.outcome), plan.target.x, plan.target.y,
                    plan.target.z, Dist2d(from, plan.target), IdList(plan.answers), plan.candidates, plan.pathChecks,
                    us, PassName(plan.stats.pass), FormatSolveStats(plan.stats), FormatNavStats(nav));
                // bot-pool-crossing B: drag-out clips the tank's health refused.
                if (plan.stats.dragClipHealthRefused)
                    LOG_INFO(kLog, "Bot {}: drag-out clip refused {} candidate(s) for health ({} spare)",
                        bot->GetName(), plan.stats.dragClipHealthRefused, in.params.dragClipSpareHealth);
            }
            if (plan.violated > 0)
            {
                // Decision §7.2: a Zone outranks the player kinds; the plan knowingly breaks this many of them.
                ++c.violatedPlans;
                if (cfg.debug)
                    LOG_INFO(kLog, "Bot {}: {} breaks {} player kind(s) for a Zone (tasks {})", bot->GetName(),
                        OutcomeName(plan.outcome), plan.violated, st.viewInfo.tasks.size());
                else
                    LOG_DEBUG(kLog, "Bot {}: {} breaks {} player kind(s) for a Zone (tasks {})", bot->GetName(),
                        OutcomeName(plan.outcome), plan.violated, st.viewInfo.tasks.size());
            }
            if (plan.outcome == Solver::Outcome::Fallback || plan.outcome == Solver::Outcome::NoPath)
            {
                // Once per bot and mechanic (PLAN §7 navmesh gaps). Debug level: a recurring infeasible mechanic
                // (a boss-anchored zone on the chased tank) would otherwise warn per bot per cast; `.mech bots` counts
                // them, and Debug = 1 logs them at INFO.
                uint32 first = 0;
                Solver::PointSafe(in, from, now, now + in.params.horizon, &first);
                if (first && st.loggedFallback.insert(first).second)
                {
                    if (cfg.debug)
                        LOG_INFO(kLog, "Bot {} on map {}: no clean escape from mechanic {} at ({:.1f}, {:.1f}, "
                            "{:.1f}): {} to ({:.1f}, {:.1f}, {:.1f})", bot->GetName(), bot->GetMapId(), first, from.x,
                            from.y, from.z, OutcomeName(plan.outcome), plan.target.x, plan.target.y, plan.target.z);
                    else
                        LOG_DEBUG(kLog, "Bot {} on map {}: no clean escape from mechanic {} at ({:.1f}, {:.1f}, "
                            "{:.1f}): {} to ({:.1f}, {:.1f}, {:.1f})", bot->GetName(), bot->GetMapId(), first, from.x,
                            from.y, from.z, OutcomeName(plan.outcome), plan.target.x, plan.target.y, plan.target.z);
                }
            }

            // The reservation board (§3.6): the target (Safe: the bot's spot) of every task; also clears the
            // mechanics the bot left.
            if (!in.reroute && (st.reserved || !st.viewInfo.tasks.empty()))
            {
                PublishReservations(reg, bot, st.viewInfo, plan, now);
                st.reserved = !st.viewInfo.tasks.empty();
                st.lookPublished = plan.hasFacing;
                st.lookPublishedFacing = plan.facing;
            }
            return plan;
        }

        // Takes a moving plan: mode Escape, a fresh stuck clock and the two ceilings.
        // ---- Blackfathom Deeps BM-B1: hop links (MechanicLinks.h) -------------------------------------------------
        // The stages of one link jump: walking to the run-up's start, running to the take-off, in the air.
        constexpr uint8 kLinkApproach = 0;
        constexpr uint8 kLinkRunUp = 1;
        constexpr uint8 kLinkAir = 2;
        // The run-up starts once the bot is this near its approach (or already on the run-up, behind the take-off).
        constexpr float kLinkApproachYd = 1.5f;
        // A jump counts as in the air at most this long past its planned landing (spline rounding).
        constexpr Milliseconds kLinkSlack{ 500 };

        void ClearLinkHops(MechanicBotState& st)
        {
            st.linkHops.clear();
            st.linkIdx = 0;
            st.linkStage = kLinkApproach;
            st.linkSplineId = 0;
            st.linkUntil = Milliseconds(0);
        }

        // The link jump the escape walks toward or flies now (nullptr: none left, or the bot does not escape).
        Links::HopLink const* PendingLink(MechanicBotState const& st)
        {
            if (st.mode != MechanicBotMode::Escape || !st.linkMap || st.linkIdx >= st.linkHops.size())
                return nullptr;
            return st.linkMap->Link(st.linkHops[st.linkIdx]);
        }

        // The links a solve's oracle may route through (MechanicBotView.h NavOracle): the map's, unless they are off
        // (BossMechanics.Bots.Links.Enable), or the bot could take none now: swimming (the engine's liquid read,
        // BotSwims; never Player::IsInWater, the client flag no bot sets) or flying (Spat Back's job), rooted or
        // stunned, or slowed below the run speed the jumps need (Links::kMinRunRate).
        Links::LinkMap const* LinksFor(Player const* bot, MechanicBotState const& st)
        {
            if (!st.linkMap || !bot || BotSwims(bot) || bot->IsFlying()
                || bot->HasUnitState(UNIT_STATE_ROOT | UNIT_STATE_STUNNED)
                || bot->GetSpeedRate(MOVE_RUN) < Links::kMinRunRate)
                return nullptr;
            return st.linkMap;
        }

        void BeginEscape(MechanicBotState& st, Solver::Plan&& plan, Milliseconds now)
        {
            Geo::Vec3 const from = st.input.bot;
            // Dire Maul BM-D2 (F60): a runner's legs are a chain of escapes by design (a 30 s chase); each leg
            // starts a fresh chain, so the chain cap does not release it mid-chase (its own ceiling still holds).
            if (st.mode != MechanicBotMode::Escape || HasRole(st, BotTaskRole::Runner, now))
                st.escapeChainSince = now;
            Milliseconds const travel = std::max(Milliseconds(0), plan.arriveAt - now);
            st.escapeCeilingAt = now + 2 * travel + kEscapeSlack;
            st.escapeDeadline = FirstThreatAt(st.input, from);
            st.lateCounted = false;
            st.planReduced = plan.stats.pass == 2;
            st.planCrossing = plan.crossMs > Milliseconds(0);
            st.crossSpent = Milliseconds(0);
            st.crossSampledAt = now;
            st.plan = std::move(plan);
            st.planFor = st.plan.answers;
            st.mode = MechanicBotMode::Escape;
            st.escapeIssuedAt = Milliseconds(0);
            st.escapeSentAt = Milliseconds(0);
            st.waypointIdx = 0;
            st.stuckRef = from;
            st.stuckSince = now;
            st.outOfRoleSince = Milliseconds(0);
            st.pendingEscape = false;
            st.routePending = false;
            st.refacing = false;
            st.regionRoute = false;
            st.reachWalk = false;
            st.ownWalk = false;
            // BM-B1: the plan's jumps, in path order (only a solve's oracle routes through links).
            ClearLinkHops(st);
            st.linkReSolve = false;
            if (st.linkMap)
                for (Links::HopLeg const& leg : Links::HopLegs(*st.linkMap, st.plan.path))
                    st.linkHops.push_back(leg.link);
        }

        // A NoPath to the bot's own spot (no ground leads out): hold it, with no move to send and no escape to time.
        // The hold action stops whatever motion is under way; StepHold solves again at the solve rate limit.
        bool TakeNoWayOut(MechanicBotState& st, Solver::Plan& plan, Milliseconds now)
        {
            if (!Solver::IsNoWayOut(plan, st.input.bot))
                return false;
            st.plan = std::move(plan);
            st.planFor = st.plan.answers;
            st.mode = MechanicBotMode::Hold;
            st.waypointIdx = 0;
            st.outOfRoleSince = Milliseconds(0);
            st.pendingEscape = false;
            st.routePending = false;
            st.refacing = false;
            st.regionRoute = false;
            st.reachWalk = false;
            st.ownWalk = false;
            if (st.noWayOutSince == Milliseconds(0))
                st.noWayOutSince = now;
            return true;
        }

        // A bot that has had no way out for a while casts where it stands: it has nothing to leave for, and the lock's
        // leaveBy (past, its spot is unsafe) would keep a healer silent until a lasting zone ends.
        bool NowhereToGo(MechanicBotState const& st, Milliseconds now)
        {
            return st.mode == MechanicBotMode::Hold && st.noWayOutSince != Milliseconds(0)
                && now - st.noWayOutSince >= kNowhereCastAfter
                && !Solver::TargetOk(st.input, st.input.bot, now, now + st.input.params.horizon);
        }

        // Solve and take the plan: Move/GraceMove/Fallback/NoPath -> Escape (a NoPath that stays -> Hold); Safe ->
        // Watch.
        void SolveAndApply(Registry& reg, Player* bot, MechanicBotState& st, Milliseconds now, BotConfig const& cfg,
            ViewCtx& ctx)
        {
            Solver::Plan plan = RunSolve(reg, bot, st, now, cfg, ctx);
            if (plan.outcome == Solver::Outcome::Safe)
            {
                st.mode = MechanicBotMode::Watch;
                st.pendingEscape = false;
                return;
            }
            if (st.parking && (plan.outcome == Solver::Outcome::Move || plan.outcome == Solver::Outcome::GraceMove))
                ++st.counters.parks;
            if (!TakeNoWayOut(st, plan, now))
                BeginEscape(st, std::move(plan), now);
        }

        // The bot's foreign motion crosses a hazard (STAGE-M2-REVIEW m2): walk around it towards the motion's end,
        // by a validated path, when that end is safe and the solver finds a clean target closer to it. The bot then
        // holds nothing (holdUntil = arrival): Watch takes the stock motion back, and re-routes again if it still
        // crosses. Returns false when the caller should hold instead (deferred is set when only the solve rate limit
        // or budget said no).
        // `endUnsafe` (WP-Q2): the motion's end itself fails. A bot beyond its band (the melee chase round a puddle at
        // the boss's reach) re-routes toward the band, anywhere in it. WP-F2 (STAGE-M4-R2-REPORT M-2): only beyond
        // its maxYd, where closer to the anchor is toward the band. A ranged bot too close to its target (a Hunter's
        // flee ending in a puddle) went toward the boss, and a healer (`healer`, whose band is the tank's) toward the
        // tank instead of its patient: both re-route toward the motion's end instead, which then need not be safe
        // (the solver offers safe targets only). Any other unsafe end holds, as before WP-Q2 (an end-anchored
        // re-route for every bot raised the barrage crowd's hits by half, tests/crowd_test.cpp).
        bool TryReroute(Registry& reg, Player* bot, MechanicBotState& st, Milliseconds now, BotConfig const& cfg,
            ViewCtx& ctx, std::vector<Geo::Vec3> const& motion, bool& deferred, bool endUnsafe, bool healer)
        {
            deferred = false;
            Solver::Input& in = st.input;
            Geo::Vec3 const end = motion.back();
            float const toGo = Dist2d(in.bot, end);
            Solver::RoleBand const role = in.role;
            float const fromAnchor = role.present ? Dist2d(in.bot, role.anchor) : 0.f;
            bool const toBand = endUnsafe && !healer && role.present && fromAnchor > role.maxYd;
            bool const toUnsafeEnd = endUnsafe && (healer || (role.present && fromAnchor < role.minYd));
            Geo::Vec3 const anchor = toBand ? role.anchor : end;
            float const away = toBand ? fromAnchor : toGo;
            if (!toBand && (toGo < kRerouteMinYd || (endUnsafe && !toUnsafeEnd)
                || (!endUnsafe && !Solver::PointSafe(in, end, now, now + in.params.horizon))))
                return false;
            if (!CanSolve(bot, st, now, cfg))
            {
                deferred = true;
                return false;
            }
            if (!toBand)
            {
                in.role.present = true;
                in.role.anchor = end;
                in.role.minYd = 0.f;
                in.role.maxYd = kRerouteBandYd;
            }
            in.reroute = true;
            Solver::Plan plan = RunSolve(reg, bot, st, now, cfg, ctx);
            in.role = role;
            in.reroute = false;
            bool const moving = plan.outcome == Solver::Outcome::Move || plan.outcome == Solver::Outcome::GraceMove;
            // The solver offered only targets that close in on the anchor; its real path end (a navmesh snap) may not.
            if (!moving || Dist2d(plan.target, anchor) > away - in.params.rerouteGainYd)
                return false;
            plan.holdUntil = plan.arriveAt;
            BeginEscape(st, std::move(plan), now);
            ++st.counters.motionStops;
            ++st.counters.reroutes;
            return true;
        }

        // A route ends where stock follow can take over (§3.8): RouteHandoff's waypoint (the first one whose straight
        // line to the goal is clean, STAGE-M3-R-REPORT m-9). Arrival and holdUntil are re-timed to it; the answers
        // keep hazards only (a route is for following, not for a region or a carried shape, WP-A note).
        void TrimRoute(Solver::Input const& in, Solver::Plan& plan, Geo::Vec3 const& goal)
        {
            Solver::TrimToHandoff(in, plan, goal);
            std::erase_if(plan.answers, [&in](uint32 id) { return !FindHazard(in, id); });
        }

        // Round 3 (HEROIC-3 fix 1): a job route (region, melee ring, cast range) that has found nothing for
        // Route.CrossStrandedAfterMs may cross for up to Route.CrossStrandedMs (Solver::CrossCapFor).
        constexpr Milliseconds kJobRouteForget{ 3000 };

        uint32 JobCrossCap(MechanicBotState const& st, Milliseconds now, BotConfig const& cfg)
        {
            return Solver::CrossCapFor(st.jobRouteFailSince, st.jobRouteFailAt, now, cfg.routeCrossLastingMs,
                cfg.routeCrossStrandedMs, Milliseconds(cfg.routeCrossStrandedAfterMs), kJobRouteForget);
        }

        // Fix E: the crossing search's part of a route log line. B: a crossing the health gate refused says so, with
        // its tick damage against the spare health.
        std::string CrossNote(Solver::RouteStats const& rs, int64 spare)
        {
            if (!rs.crossTried)
                return {};
            if (rs.crossMs)
                return ", crossing " + std::to_string(rs.crossMs) + " ms in standing zones (" + std::to_string(
                    rs.crossDamage) + " damage)";
            if (rs.crossRefusedMs)
                return ", crossing refused (" + std::to_string(rs.crossRefusedMs) + " ms in standing zones)";
            if (rs.crossRefusedDamage)
                return ", crossing refused by health (" + std::to_string(rs.crossRefusedDamage) + " damage, "
                    + std::to_string(spare) + " spare)";
            return ", crossing none";
        }

        // §3.8 route search: on a brain step after a failed, non-deferred re-route, at most once per Route.RetryMs, one
        // unit of the per-map budget. A found route becomes an Escape that walks its waypoints. false = no route
        // (the bot keeps holding, as before).
        bool RunRoute(Player* bot, MechanicBotState& st, Milliseconds now, BotConfig const& cfg, bool own)
        {
            Solver::Input& in = st.input;
            Geo::Vec3 const goal = st.routeGoal;
            st.lastRouteAt = now;
            // §3.7: routed again for the goal a route just handed off to stock follow (the follow re-crossed).
            if (Solver::IsRouteLoop(st.routeHandoffAt, st.routeHandoffGoal, now, goal))
            {
                ++st.counters.routeLoops;
                if (cfg.debug)
                    LOG_INFO(kLog, "Bot {}: route loop, routed again {} ms after a handoff for ({:.1f}, {:.1f})",
                        bot->GetName(), (now - st.routeHandoffAt).count(), goal.x, goal.y);
            }
            Solver::RouteParams rp;
            rp.padYd = cfg.routePadYd;
            rp.cellYd = cfg.routeCellYd;
            rp.maxCells = cfg.routeMaxCells;
            rp.maxExpansions = cfg.routeMaxExpansions;
            rp.maxLegs = cfg.routeMaxLegs;
            // Fix E: the bot's own walk to the melee ring may cross a standing ground zone at a cost; a follow
            // re-route never does. B: never under its health floor.
            rp.crossLastingMs = own ? JobCrossCap(st, now, cfg) : 0;
            rp.crossHealthGate = true;
            rp.crossSpareHealth = CrossSpare(bot, cfg);
            NavOracleStats nav;
            NavOracle navOracle(bot, cfg.debug ? &nav : nullptr, 0, nullptr, cfg.depthEnable);
            TimedOracle oracle(navOracle, st.cost);
            Solver::RouteStats rs;
            auto const t0 = std::chrono::steady_clock::now();
            Solver::Plan plan = Solver::Route(in, goal, oracle, rp, &rs);
            if (own)
                Solver::NoteJobRoute(st.jobRouteFailSince, st.jobRouteFailAt, now,
                    rs.found && plan.outcome == Solver::Outcome::Move && !plan.waypoints.empty(), kJobRouteForget);
            auto const us = static_cast<uint32>(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - t0).count());
            st.cost.routeUs.Add(us);
            AttributePathCalls(st.cost, plan.answers, oracle.Calls());
            MechanicBotCounters& c = st.counters;
            c.routeUsLast = us;
            c.routeUsMax = std::max(c.routeUsMax, us);
            if (cfg.debug)
            {
                c.debugNav.Add(nav);
                LOG_INFO(kLog, "Bot {}: route to ({:.1f}, {:.1f}) {}: {} cells ({:.2f} yd{}), {} blocked, {} "
                    "expansions, {} legs, {} oracle calls, {} retries, pass {}, {} us{}", bot->GetName(), goal.x,
                    goal.y, rs.found ? "found" : "none", rs.cells, rs.cellYd, rs.grown ? ", box grown" : "",
                    rs.blocked, rs.expansions, rs.legs, rs.oracleCalls, rs.retries, PassName(plan.stats.pass), us,
                    CrossNote(rs, rp.crossSpareHealth));
            }
            if (!rs.found || plan.outcome != Solver::Outcome::Move || plan.waypoints.empty())
            {
                ++c.routesFailed;
                return false;
            }
            ++c.routesFound;
            TrimRoute(in, plan, goal);
            BeginEscape(st, std::move(plan), now);
            return true;
        }

        // M4 WP-Q (G2): Solver::RegionRoute after a Fallback that broke a hard region (the Alexei Assembly member whose
        // way to the cluster crosses the Out of bounds circle). A found route becomes an Escape that walks its
        // waypoints to a spot passing TargetOk (st.regionRoute: the re-check holds its end to TargetOk) and goes onto
        // the reservation board like a solve's plan. false = none (the Fallback stands).
        bool RunRegionRoute(Registry& reg, Player* bot, MechanicBotState& st, Milliseconds now, BotConfig const& cfg)
        {
            Solver::Input& in = st.input;
            st.lastRegionRouteAt = now;
            ++st.counters.regionRoutes;
            Solver::RouteParams rp;
            rp.padYd = cfg.routePadYd;
            rp.cellYd = cfg.routeCellYd;
            rp.maxCells = cfg.routeMaxCells;
            rp.maxExpansions = cfg.routeMaxExpansions;
            rp.maxLegs = cfg.routeMaxLegs;
            // Fix E: a Stack past a pool may be reached through it; B: never under the bot's health floor.
            rp.crossLastingMs = JobCrossCap(st, now, cfg);
            rp.crossHealthGate = true;
            rp.crossSpareHealth = CrossSpare(bot, cfg);
            NavOracleStats nav;
            NavOracle navOracle(bot, cfg.debug ? &nav : nullptr, 0, nullptr, cfg.depthEnable);
            TimedOracle oracle(navOracle, st.cost);
            Solver::RouteStats rs;
            auto const t0 = std::chrono::steady_clock::now();
            uint32 const goal = st.regionRouteGoal;
            st.regionRouteGoal = 0;
            Solver::Plan plan = Solver::RegionRoute(in, oracle, rp, &rs, goal);
            auto const us = static_cast<uint32>(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - t0).count());
            st.cost.routeUs.Add(us);
            AttributePathCalls(st.cost, plan.answers, oracle.Calls());
            MechanicBotCounters& c = st.counters;
            c.routeUsLast = us;
            c.routeUsMax = std::max(c.routeUsMax, us);
            if (cfg.debug)
            {
                c.debugNav.Add(nav);
                LOG_INFO(kLog, "Bot {}: region route {}: {} cells ({:.2f} yd{}), {} expansions, {} legs, {} oracle "
                    "calls, {} us{}", bot->GetName(), rs.found ? "found" : "none", rs.cells, rs.cellYd,
                    rs.grown ? ", box grown" : "", rs.expansions, rs.legs, rs.oracleCalls, us,
                    CrossNote(rs, rp.crossSpareHealth));
            }
            // Stratholme X1: a soft detour keeps the straight Move unless the route crosses no walking carrier.
            bool const softRejected = st.softDetour && plan.outcome == Solver::Outcome::Move
                && Solver::SoftCrossed(in, plan.path, in.now);
            // Round 3 (review R2-m7): a soft-detour rejection is no verdict on the job route; it leaves the clock.
            if (!softRejected)
                Solver::NoteJobRoute(st.jobRouteFailSince, st.jobRouteFailAt, now,
                    plan.outcome == Solver::Outcome::Move, kJobRouteForget);
            if (cfg.debug && st.softDetour && plan.outcome == Solver::Outcome::Move)
                LOG_INFO(kLog, "Bot {}: soft detour {} ({} soft cells, {} entered)", bot->GetName(),
                    softRejected ? "kept the straight move" : "taken", rs.softCells, rs.softCrossed);
            if (plan.outcome != Solver::Outcome::Move || softRejected)
            {
                // STAGE-M4-R-REPORT m-10: one goal per budget unit; the next goal goes on the next step (no retry
                // wait: it continues this search).
                if (rs.moreGoals)
                {
                    st.regionRoutePending = true;
                    st.regionRouteAskedAt = now;
                    st.regionRouteGoal = rs.nextGoal;
                }
                return false;
            }
            ++c.regionRoutesFound;
            if (st.reserved || !st.viewInfo.tasks.empty())
            {
                PublishReservations(reg, bot, st.viewInfo, plan, now);
                st.reserved = !st.viewInfo.tasks.empty();
            }
            BeginEscape(st, std::move(plan), now);
            st.regionRoute = true;
            return true;
        }

        // Scarlet Monastery F6: any remembered source held now (a re-facing walk in progress stops).
        bool RefacingHeld(Registry const& reg, MechanicBotState const& st, Milliseconds now)
        {
            for (MechanicBotState::FrontalSource const& f : st.frontalSources)
                if (reg.TankFacingHeld(f.source, now))
                    return true;
            return false;
        }

        // Tank facing between warnings (§3.7, decision §7.5): once a source has cast a tank-exempt Frontal this fight,
        // a cone that would now hold a group member makes the tank walk round the source to a clear ring point.
        // Scarlet Monastery F6: a source held by a facing hold (Registry::TankFacingHeld) is never walked round.
        bool StepTankFacing(Registry const& reg, Player* bot, MechanicBotState& st, Milliseconds now,
            BotConfig const& cfg)
        {
            if (!cfg.tankFacingEnable || st.frontalSources.empty() || st.tankWarning)
                return false;
            if (now - st.lastTankCheckAt < kTankCheckEvery)
                return false;
            st.lastTankCheckAt = now;
            for (MechanicBotState::FrontalSource const& f : st.frontalSources)
            {
                if (!ViewRules::RefaceAllowed(st.tankWarning, reg.TankFacingHeld(f.source, now)))
                {
                    ++st.counters.tankFacingHeld;
                    continue;
                }
                Creature const* source = ObjectAccessor::GetCreature(*bot, f.source);
                if (!source)
                    continue;
                // Stormwind Stockade BM-S (F51): the descriptor's protected friendly units count too (soft: the
                // group first, then the least protected weight, ViewRules::RefaceOrder).
                std::vector<ViewRules::ProtectedUnit> const protects = BotRole::ProtectedUnits(bot, reg, st, source, f,
                    now);
                // Wailing Caverns BM-W1 (F25): the descriptor's aimed units (most aimed weight, never a member).
                std::vector<ViewRules::ProtectedUnit> const aims = BotRole::AimedUnits(bot, reg, st, source, f, now);
                float aimTotal = 0.f;
                for (ViewRules::ProtectedUnit const& a : aims)
                    aimTotal += a.weight;
                ViewRules::FrontalScore const score = BotRole::FrontalScoreAt(bot, source, f, st.input.bot,
                    cfg.facingSlackDeg, protects, aims);
                if (!ViewRules::RefaceWanted(score, aimTotal))
                    continue;
                if (!TakeBudget(bot, now))
                    return false;
                NavOracle navOracle(bot, nullptr, 0, nullptr, cfg.depthEnable);
                TimedOracle oracle(navOracle, st.cost);
                Solver::Plan plan;
                bool const found = BotRole::TankRefacePlan(bot, source, f, st.input, cfg.facingSlackDeg, oracle, plan,
                    protects, score, aims);
                st.cost.pathCallsUnattributed += oracle.Calls();
                if (!found)
                {
                    if (cfg.debug)
                        LOG_INFO(kLog, "Bot {}: no clear ring point to turn {} away from the group (protected weight "
                            "{:.1f})", bot->GetName(), source->GetName(), score.weight);
                    return false;
                }
                ++st.counters.tankRefacings;
                if (cfg.debug)
                    LOG_INFO(kLog, "Bot {}: turns {} away from the group, to ({:.1f}, {:.1f})", bot->GetName(),
                        source->GetName(), plan.target.x, plan.target.y);
                BeginEscape(st, std::move(plan), now);
                st.refacing = true;
                return true;
            }
            return false;
        }

        // Healer line of sight (§3.8 role band v2): a ray to the tank now and then; out of sight -> a role solve
        // (Input::roleSolve) that lets the Sight score move it. Soft (decision §7.11): a Safe answer means stay.
        // STAGE-HEALER-RANGE (user ruling 2026-11-19): the tank past reach (LockRules::HealerOutOfReach) is a trigger
        // too, with or without a mechanic live (Update keeps the step relevant); the Reach and role band scores pull
        // the healer in, the solver's hazard checks keep it out of every live mechanic, and a walk that does not end
        // LockRules::kHealerReachGainYd nearer the tank backs off.
        // Maraudon CLEAR2: a ranged DPS whose current target is out of sight takes the same step (FillSightReach gives
        // it a sight point at that target and no Reach). Nothing else was allowed to walk it into sight: the lock
        // refuses DC's walk while BM escapes or holds it, and the focus sight walk covers focus picks only.
        bool StepHealerSight(Registry& reg, Player* bot, MechanicBotState& st, Milliseconds now, BotConfig const& cfg,
            ViewCtx& ctx)
        {
            Solver::Input& in = st.input;
            bool const sightOn = !in.sight.points.empty();
            bool const reachOn = in.reach.maxYd > 0.f && !in.reach.points.empty();
            if ((!sightOn && !reachOn) || now - st.lastSightAt < kSightCheckEvery || now < st.nextSightAt)
                return false;
            st.lastSightAt = now;
            bool const healer = PlayerbotAI::IsHeal(bot);
            Player* tank = healer ? BotRole::NearestGroupTank(bot) : nullptr;
            Unit* seeWho = healer ? tank : BotRole::RangedSightTargetOf(bot);
            if (!seeWho)
                return false;
            float const away = healer ? bot->GetExactDist2d(tank) : 0.f;
            bool const outOfReach = healer && reachOn && LockRules::HealerOutOfReach(away, in.reach.maxYd);
            if (!outOfReach && (!sightOn || bot->IsWithinLOSInMap(seeWho)))
                return false;
            if (!CanSolve(bot, st, now, cfg))
                return false;
            Solver::Plan plan = RunSolve(reg, bot, st, now, cfg, ctx, true);
            bool moving = plan.outcome == Solver::Outcome::Move || plan.outcome == Solver::Outcome::GraceMove;
            if (moving && outOfReach)
                moving = LockRules::HealerReachWalkGains(away, Dist2d(plan.target, PosOf(tank)));
            // A "move" that ends where the bot stands is a stay: back off, never an escape (an escape refuses cast-time
            // heals; Maraudon CLEAR1 logged 44 of 50 healer sight solves as 0.0 yd moves, one escape per second).
            if (moving && Dist2d(plan.target, PosOf(bot)) < kSightStayYd)
                moving = false;
            if (!moving)
            {
                // Nothing in sight worth the walk: do not pay a solve every second for the same answer.
                st.nextSightAt = now + kSightBackoff;
                return false;
            }
            if (cfg.debug && outOfReach)
                LOG_INFO(kLog, "Bot {}: {:.1f} yd from tank {} (reach {:.1f}), walks back in to ({:.1f}, {:.1f})",
                    bot->GetName(), away, tank->GetName(), in.reach.maxYd, plan.target.x, plan.target.y);
            BeginEscape(st, std::move(plan), now);
            st.reachWalk = outOfReach;
            return true;
        }

        // A claim role (Cluster leader, Soak claimer, Bait picker) whose spot already passes holds without a solve, so
        // nothing would put its claim on the board: publish the spot it holds (STAGE-M3-R-REPORT m-3), or every other
        // bot recomputes the Cluster leader (and the claims) from moving positions. Only when the claim is missing.
        void PublishHeldClaims(Registry& reg, Player* bot, MechanicBotState& st, Milliseconds now)
        {
            ObjectGuid const self = bot->GetGUID();
            Milliseconds const margin = st.input.params.marginMs;
            bool missing = false;
            for (BotTask const& t : st.viewInfo.tasks)
            {
                if (t.to + margin < now || (t.role != BotTaskRole::Leader && t.role != BotTaskRole::Claimer
                    && t.role != BotTaskRole::Picker))
                    continue;
                ActiveMechanic const* m = reg.Find(t.mechanicId);
                if (!m)
                    continue;
                bool held = false;
                for (Reservation const& r : m->reservations)
                    held = held || (r.bot == self && r.claim && r.until > now);
                missing = missing || !held;
            }
            if (!missing)
                return;
            Solver::Plan p;
            p.outcome = Solver::Outcome::Safe;
            p.target = st.input.bot;
            p.hasFacing = st.lookOwed;
            p.facing = st.lookFacing;
            PublishReservations(reg, bot, st.viewInfo, p, now);
            st.reserved = true;
        }

        // WP-F2 (STAGE-M4-R2-REPORT m-6): a motion's end failed on hazard `hazardId` and no re-route was found: until
        // that hazard ends (+ marginMs; HoldCapMs when it is endless or unknown, as an end that fails only on a player
        // kind), Hold keeps the spot past the role release, Watch holds again without a new re-route, and the lock
        // refuses the melee chase. The ring hazard over the melee band no longer creeps the bot in a brain step at a
        // time, or costs a solve per cycle.
        void BlockBand(MechanicBotState& st, Milliseconds now, BotConfig const& cfg, uint32 hazardId)
        {
            Solver::Input const& in = st.input;
            Milliseconds until = now + Milliseconds(cfg.holdCapMs);
            if (Solver::Hazard const* h = FindHazard(in, hazardId))
                if (h->timing.to < Solver::kForever)
                    until = std::max(until, h->timing.to + in.params.marginMs);
            st.bandBlockedUntil = until;
            st.bandBlockedBy = hazardId;
        }

        // M5 CD: the view's horizon for this step: capped while a walk-in runs, the full one otherwise. Set on every
        // step, since RefreshView rebuilds the params only on a rebuild.
        void ApplyWalkInHorizon(MechanicBotState& st, Milliseconds now, BotConfig const& cfg)
        {
            st.input.params.horizon = Milliseconds(LockRules::WalkInHorizonMs(st.walkInUntil.count(), now.count(),
                cfg.horizonMs));
        }

        // WP-F2 (R2 M-1 fix 4): the chase valve. A melee bot or tank out of reach whose chase has been refused for
        // ChaseReleaseMs (a tank half of it; LockRules::ChaseValveDue) walks in for that long, so it reaches melee and
        // fights there. Only while some point of the melee ring stays clear for the walk in, the stay and the walk
        // out (LockRules::ChaseValveWindowMs): the refusal looked a whole horizon ahead. Once it walks in, the run
        // starts again.
        // M5 CD (C3 A): the walk-in is not a release. Until walkInUntil the bot is in Watch with its horizon capped to
        // the window the valve checked (LockRules::WalkInHorizonMs, Update): its spot, its stock chase and the lock's
        // ring test are judged on that short horizon, so a hazard registered meanwhile (a barrage donut on it, a mine
        // on its chase line) is answered at once; the lasting hazard that refused the chase is not seen until the
        // walk-in ends. The WP-F2 release was blind for its whole length.
        bool StepChaseValve(Registry& reg, Player* bot, MechanicBotState& st, Milliseconds now, BotConfig const& cfg)
        {
            Solver::Input const& in = st.input;
            if (!OutOfMeleeBand(bot, in.role, in.bot))
                return false;
            int64 const release = LockRules::ChaseReleaseMsFor(cfg.chaseReleaseMs, PlayerbotAI::IsTank(bot));
            if (!LockRules::ChaseValveDue(st.chase, now.count(), release, LockRules::ChaseRunStaleMs(cfg.holdCapMs)))
                return false;
            Milliseconds const window(LockRules::ChaseValveWindowMs(release));
            if (!Landing::RingSafe(in, in.role.anchor, in.bot, in.role.maxYd, now, now + window))
                return false;
            LockRules::ChaseInReach(st.chase);
            st.bandBlockedUntil = Milliseconds(0);
            st.bandBlockedBy = 0;
            ++st.counters.chaseReleases;
            st.walkInUntil = now + Milliseconds(release);
            st.mode = MechanicBotMode::Watch;
            st.plan = Solver::Plan();
            st.planFor.clear();
            st.outOfRoleSince = Milliseconds(0);
            st.escapeIssuedAt = Milliseconds(0);
            st.pendingEscape = false;
            st.routePending = false;
            st.waypointIdx = 0;
            st.refacing = false;
            st.regionRoutePending = false;
            st.regionRouteGoal = 0;
            st.regionRoute = false;
            // As a release did: the others plan against where it really stands.
            DropBoard(&reg, bot, st);
            ApplyWalkInHorizon(st, now, cfg);
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: walk-in (chase valve) for {} ms", bot->GetName(), release);
            return true;
        }

        // WP-F2 (R2 M-1 fix 3): the lock refused the melee chase (no safe point of the melee ring, or the band is
        // blocked): a role solve now and then, so a safe spot nearer the band is taken instead of standing where the
        // bot was pushed. Backed off like the healer's sight solve when it finds nothing closer.
        bool StepChaseRecovery(Registry& reg, Player* bot, MechanicBotState& st, Milliseconds now, BotConfig const& cfg,
            ViewCtx& ctx)
        {
            Solver::Input& in = st.input;
            if (!LockRules::ChaseRefusedNow(st.chase, now.count()) || !OutOfMeleeBand(bot, in.role, in.bot)
                || now < st.nextChaseSolveAt || now - st.lastChaseSolveAt < kChaseSolveEvery)
                return false;
            if (!CanSolve(bot, st, now, cfg))
                return false;
            st.lastChaseSolveAt = now;
            ++st.counters.chaseSolves;
            float const away = Dist2d(in.bot, in.role.anchor);
            Solver::Plan plan = RunSolve(reg, bot, st, now, cfg, ctx, true);
            bool const moving = plan.outcome == Solver::Outcome::Move || plan.outcome == Solver::Outcome::GraceMove;
            if (!moving || Dist2d(plan.target, in.role.anchor) > away - in.params.rerouteGainYd)
            {
                st.nextChaseSolveAt = now + kChaseSolveBackoff;
                return false;
            }
            BeginEscape(st, std::move(plan), now);
            return true;
        }

        // M4 WP-Q3 (m4-q3/q4 Hit Spread/3): once the brain walks, holds or freezes the bot, a mover aura still running
        // (LockRules::kMoverAuras: Killing Spree, cast in Watch before the mechanic was warned) is cancelled. Each of
        // its hits teleported the rogue back next to the boss, into the other melee's Spread circle, so the escape
        // never got anywhere. Run at the end of every brain step that reached the mode logic.
        void BreakMoverAuras(Player* bot, MechanicBotState& st, BotConfig const& cfg)
        {
            if (!LockRules::MoverAuraBreaks(st.mode == MechanicBotMode::Escape, st.mode == MechanicBotMode::Hold,
                st.mode == MechanicBotMode::Freeze))
                return;
            for (uint32 const id : LockRules::kMoverAuras)
            {
                if (!bot->HasAura(id))
                    continue;
                bot->RemoveAurasDueToSpell(id);
                ++st.counters.moverBreaks;
                if (cfg.debug)
                    LOG_INFO(kLog, "Bot {}: mover aura {} cancelled ({})", bot->GetName(), id, ModeName(st.mode));
            }
        }

        // ---- Gnomeregan BM-G (HANDOFF §7 #12 A, F19, F20): the move cost and the preferred band ----

        // Reads the active descriptor's MoveCostEntry and RangeBandEntry lists for the bot, once per brain step:
        // st.moveCost (a move cost holds: Static above its threshold) and st.rangeBand (the preferred band round the
        // encounter owner, in combat, for a bot whose role band is a ranged one). Both off with no descriptor, no
        // entries or no live owner, so every other encounter reads nothing here but a revision compare.
        void ReadMoveCost(Registry const& reg, Player* bot, MechanicBotState& st)
        {
            st.moveCost = false;
            st.rangeBand = Solver::RoleBand();
            st.rangeBandKeepOut.clear();
            RefreshDescriptorView(&reg, bot, st.descriptor);
            DescriptorView const& v = st.descriptor;
            if (!v.Active())
                return;
            Descriptor const& d = v.descriptor;
            if (!d.moveCosts.empty())
                st.moveCost = Desc::MoveCostly(d.moveCosts, [bot](uint32 aura) { return bot->GetAuraCount(aura); });
            if (d.rangeBands.empty() || !bot->IsInCombat())
                return;
            Desc::BotFacts facts;
            facts.tank = PlayerbotAI::IsTank(bot);
            facts.healer = PlayerbotAI::IsHeal(bot);
            facts.melee = PlayerbotAI::IsMelee(bot);
            facts.mainTank = facts.tank && PlayerbotAI::IsMainTank(bot);
            // Dire Maul BM-D1: Who::Weapon / Who::Spell. A Hero bot answers as its profile class (Classless HC10).
            facts.hunter = PlayerbotAI::BotClass(bot) == CLASS_HUNTER;
            facts.guid = bot->GetGUID().GetRawValue();
            // BotRole::RoleBandOf's own test for a ranged band.
            bool const rangedRole = facts.healer || (PlayerbotAI::IsRanged(bot) && !facts.tank);
            RangeBandEntry const* e = Desc::RangeBandFor(d.rangeBands, facts, rangedRole);
            if (!e)
                return;
            Unit const* owner = ObjectAccessor::GetUnit(*bot, v.owner);
            if (!owner || !owner->IsInWorld() || !owner->IsAlive() || owner->GetMap() != bot->GetMap())
                return;
            st.rangeBand.present = true;
            st.rangeBand.anchor = PosOf(owner);
            st.rangeBand.minYd = e->minYd;
            st.rangeBand.maxYd = e->maxYd;
            st.rangeBandKeepOut = e->keepOut;
        }

        // Under a move cost, the spot passing TargetOk: an Escape stops where it stands (the first safe spot is the
        // shortest way out), a foreign motion (stock chase, follow, a walk begun before the cost) is stopped by a short
        // hold, unless it is a stock dodge (st.moveCostDodgeUntil). true = the step is done (the bot holds).
        bool StepMoveCost(PlayerbotAI* botAI, Player* bot, MechanicBotState& st, Milliseconds now, BotConfig const& cfg)
        {
            if (!st.moveCost || st.mode == MechanicBotMode::Hold || st.mode == MechanicBotMode::Freeze)
                return false;
            Solver::Input const& in = st.input;
            bool const escaping = st.mode == MechanicBotMode::Escape;
            bool const released = BotBrain::Released(botAI, st, now);
            bool const spotSafe = !released && Solver::TargetOk(in, in.bot, now, now + in.params.horizon);
            // A stock dodge the lock let through (`avoid aoe`) walks on (LockRules::kMoveCostDodgeMs).
            bool const foreign = BotBrain::HasForeignMotion(bot) && now >= st.moveCostDodgeUntil;
            LockRules::MoveCostStep const step = LockRules::MoveCostStepOf(st.moveCost, released, spotSafe, escaping,
                foreign);
            if (step != LockRules::MoveCostStep::StopEscape && step != LockRules::MoveCostStep::StopMotion)
                return false;
            // A task hold keeps its spot as long as it would (a region, a carried shape), the move cost at least
            // kMoveCostHoldMs; renewed by the next step while the cost holds.
            std::vector<uint32> ids;
            Milliseconds const until = std::max(TaskHoldUntil(st, now, &ids),
                now + Milliseconds(LockRules::kMoveCostHoldMs));
            HoldForTasks(st, now, until, std::move(ids));
            st.refacing = false;
            st.ownWalk = false;
            st.reachWalk = false;
            st.regionRoute = false;
            if (step == LockRules::MoveCostStep::StopEscape)
                ++st.counters.moveCostEscapeStops;
            else
                ++st.counters.moveCostMotionStops;
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: move cost, {} stops on the safe spot it stands on", bot->GetName(),
                    step == LockRules::MoveCostStep::StopEscape ? "its escape" : "a foreign motion");
            return true;
        }

        // The preferred band (Desc::RangeBandEntry): out of it for LockRules::kBandSlackMs, a role solve now and then
        // (the band is the role band, so its score pulls the bot in; the hazards keep it out of every live mechanic).
        // Soft like the healer's sight solve: a walk that does not end in the band or kBandGainYd nearer it backs off.
        // Never under a move cost or a release. true = an Escape began.
        bool StepRangeBand(Registry& reg, Player* bot, MechanicBotState& st, Milliseconds now, BotConfig const& cfg,
            ViewCtx& ctx, bool released)
        {
            Solver::RoleBand const band = st.rangeBand;
            // F-2 (RF-1 Minor-4): a spot inside the band's keep-out is out of the band by its depth there.
            auto const gapAt = [&band, &st](Geo::Vec3 const& p)
            {
                return std::max(LockRules::BandGapYd(Dist2d(p, band.anchor), band.minYd, band.maxYd),
                    Desc::RangeBandKeepOutYd(st.rangeBandKeepOut, p.x, p.y));
            };
            float const gap = band.present ? gapAt(st.input.bot) : 0.f;
            if (gap <= 0.f)
            {
                st.outOfBandSince = Milliseconds(0);
                return false;
            }
            if (st.outOfBandSince == Milliseconds(0))
                st.outOfBandSince = now;
            if (st.moveCost || released
                || !LockRules::BandWalkDue(now.count(), st.outOfBandSince.count(), st.lastBandAt.count(),
                    st.nextBandAt.count())
                || !CanSolve(bot, st, now, cfg))
                return false;
            st.lastBandAt = now;
            // The keep-out binds the walk's end (strict: the bot's own spot inside one is no answer either).
            Solver::Bounds keepOut;
            keepOut.strict = true;
            for (RangeBandEntry::KeepOutCircle const& k : st.rangeBandKeepOut)
                if (std::isfinite(k.radiusYd) && k.radiusYd > 0.f)
                    keepOut.keepOut.push_back({ Geo::Vec3{ k.x, k.y, band.anchor.z }, k.radiusYd, false });
            Solver::Plan plan = RunSolve(reg, bot, st, now, cfg, ctx, true,
                keepOut.keepOut.empty() ? nullptr : &keepOut);
            bool moving = plan.outcome == Solver::Outcome::Move || plan.outcome == Solver::Outcome::GraceMove;
            if (moving)
                moving = LockRules::BandWalkGains(gap, gapAt(plan.target));
            if (!moving)
            {
                st.nextBandAt = now + Milliseconds(LockRules::kBandBackoffMs);
                return false;
            }
            ++st.counters.bandWalks;
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: {:.1f} yd outside its band ({:.1f}-{:.1f} yd), walks in to ({:.1f}, {:.1f})",
                    bot->GetName(), gap, band.minYd, band.maxYd, plan.target.x, plan.target.y);
            BeginEscape(st, std::move(plan), now);
            return true;
        }

        // Idle/Watch (§3.4 step 4): solve when the spot fails TargetOk; hold for live tasks; re-route or hold when
        // only the current motion is unsafe; then the tank and healer tasks.
        void StepWatch(Registry& reg, PlayerbotAI* botAI, Player* bot, MechanicBotState& st, Milliseconds now,
            BotConfig const& cfg, ViewCtx& ctx)
        {
            Solver::Input& in = st.input;
            Milliseconds const horizonEnd = now + in.params.horizon;
            if (!Solver::TargetOk(in, in.bot, now, horizonEnd))
            {
                st.mode = MechanicBotMode::Watch;
                st.pendingEscape = false;
                if (BotBrain::Released(botAI, st, now))
                    return;
                if (!botAI->CanMove())
                {
                    // Rooted, stunned, polymorphed: no escape can start. Let it cast (heal) until it can move.
                    Release(&reg, bot, st, now, cfg, true, "cannot move");
                    return;
                }
                if (CanSolve(bot, st, now, cfg))
                    SolveAndApply(reg, bot, st, now, cfg, ctx);
                else
                    st.pendingEscape = true;
                return;
            }
            st.pendingEscape = false;
            if (!BotBrain::Released(botAI, st, now))
            {
                std::vector<uint32> ids;
                Milliseconds const until = TaskHoldUntil(st, now, &ids);
                if (until > now)
                {
                    PublishHeldClaims(reg, bot, st, now);
                    HoldForTasks(st, now, until, std::move(ids));
                    return;
                }
            }
            bool const released = BotBrain::Released(botAI, st, now);
            // Gnomeregan BM-G: under a move cost no optional move (no valve, re-route, re-facing walk, recovery,
            // band or sight solve); a foreign motion is stopped (StepMoveCost) and the spot kept.
            if (st.moveCost && !released)
            {
                st.mode = MechanicBotMode::Watch;
                return;
            }
            // M5 CD: during a walk-in no valve and no recovery solve; its stock chase is policed like any motion, on
            // the short horizon.
            bool const walkIn = now < st.walkInUntil;
            if (!released && !walkIn && StepChaseValve(reg, bot, st, now, cfg))
                return;
            std::vector<Geo::Vec3> motion;
            if (RemainingSpline(bot, motion))
            {
                Solver::PathCheck const pc = CheckMotion(in, motion);
                // WP-Q2 (m4-s2 Zone/5): the spot the motion ends on must pass TargetOk from its arrival as well. The
                // path check alone let the stock chase walk a melee bot back into a warned zone whose window opens
                // after the walk ends (alexei's Out of bounds on the group, at the boss); the bot then stood in it,
                // solved, left, and was walked back in by the next chase.
                // Judged whatever the path check says, so a path that fails into a failing end re-routes toward the
                // role band (TryReroute's endUnsafe), not toward that end. A failed check's arriveAt is its start: the
                // arrival comes from the motion's length.
                Milliseconds const arrival = now + Solver::Detail::TravelMs(Solver::Detail::PathLength(motion),
                    Solver::Detail::Speed(in));
                Milliseconds const endTo = std::max(arrival, horizonEnd);
                // endHit: the hazard the end fails on, for the hold's length. 0 when the end fails only on what
                // PointSafe does not see (a player kind: a region, a carried shape, a due HoldStill): the hold then
                // runs the full HoldCapMs instead of to a hazard's end (STAGE-M4-R2-REPORT nit 2; acceptable).
                uint32 endHit = 0;
                bool const endOk = Solver::TargetOk(in, motion.back(), arrival, endTo);
                if (!endOk)
                {
                    Solver::PointSafe(in, motion.back(), arrival, endTo, &endHit);
                    if (pc.ok)
                        ++st.counters.motionEndStops;
                }
                if (!pc.ok || !endOk)
                {
                    bool deferred = false;
                    // WP-F2 (m-6): the band is blocked by the hazard this end still fails on: hold, no new re-route.
                    bool const blocked = !endOk && now < st.bandBlockedUntil && endHit == st.bandBlockedBy;
                    if (!blocked && TryReroute(reg, bot, st, now, cfg, ctx, motion, deferred, !endOk,
                        PlayerbotAI::IsHeal(bot)))
                        return;
                    HoldHere(st, now, cfg, pc.ok ? endHit : pc.firstHit, deferred);
                    // A melee bot or tank out of reach whose chase ends in the hazard: the band is blocked, and the
                    // hold counts toward the chase valve, as a refusal by the lock (other bots have no melee band).
                    if (!endOk && !deferred && OutOfMeleeBand(bot, in.role, in.bot))
                    {
                        if (!blocked)
                            BlockBand(st, now, cfg, endHit);
                        LockRules::NoteChaseRefusal(st.chase, now.count(), LockRules::ChaseRunStaleMs(cfg.holdCapMs));
                    }
                    // M3 §3.8: the greedy hop found nothing; a route search runs on a later brain step (not for an
                    // end that fails: a route there ends on the same spot).
                    if (!pc.ok && !deferred && cfg.routeEnable
                        && Solver::PointSafe(in, motion.back(), now, now + in.params.horizon))
                    {
                        st.routePending = true;
                        st.routeGoal = motion.back();
                        st.routeAskedAt = now;
                    }
                    return;
                }
            }
            st.mode = MechanicBotMode::Watch;
            if (StepTankFacing(reg, bot, st, now, cfg))
                return;
            if (!released && !walkIn && StepChaseRecovery(reg, bot, st, now, cfg, ctx))
                return;
            if (StepRangeBand(reg, bot, st, now, cfg, ctx, released))
                return;
            StepHealerSight(reg, bot, st, now, cfg, ctx);
        }

        bool SplineInFlight(Player const* bot)
        {
            Movement::MoveSpline const* ms = bot->movespline;
            return ms && ms->Initialized() && !ms->Finalized();
        }

        // Scarlet Monastery F-5: a hazard's escape inside a gaze's look window (Gaze::EscapeStopAt). The spline turns
        // the bot along its path, so one heading into a source's arc stops and holds (the hold faces away) once the
        // spot it has reached passes the hold's own test (TargetOk to the horizon); it walks on after.
        bool EscapeLookStopWanted(Player const* bot, MechanicBotState const& st, Milliseconds now,
            Milliseconds until, BotConfig const& cfg)
        {
            if (st.viewInfo.gazes.empty())
                return false;
            Solver::Input const& in = st.input;
            Milliseconds const margin = in.params.marginMs;
            std::vector<Gaze::Window> windows;
            for (BotTask const& t : st.viewInfo.tasks)
                if (t.role == BotTaskRole::Looker)
                    windows.push_back({ t.from, t.to });
            Geo::Vec3 const here{ bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ() };
            std::vector<Gaze::Duty> duties;
            for (GazeDuty const& g : st.viewInfo.gazes)
            {
                if (now > g.to + margin)
                    continue;
                Geo::Vec3 source = g.sourcePos;
                if (!g.source.IsEmpty())
                    if (Unit const* u = ObjectAccessor::GetUnit(*bot, g.source); u && u->IsInWorld())
                        source = { u->GetPositionX(), u->GetPositionY(), u->GetPositionZ() };
                duties.push_back({ Gaze::Bearing(here, source), g.arcDeg });
            }
            float walkFacing = bot->GetOrientation();
            if (!SplineInFlight(bot))
            {
                Geo::Vec3 const target = BotBrain::MoveTarget(st);
                if (Dist2d(here, target) > kArriveYd)
                    walkFacing = Gaze::Bearing(here, target);
            }
            // The hold's own test (StepHold re-solves a spot that fails TargetOk), so the stop never flips back to an
            // escape on the next step; it covers the hazards up to the horizon, past the hold's end.
            bool const spotSafe = until > now && Solver::TargetOk(in, in.bot, now, now + in.params.horizon);
            return Gaze::EscapeStopAt(windows, now, margin, walkFacing, duties, cfg.lookAwayMarginDeg, spotSafe);
        }

        void StepEscape(Registry& reg, PlayerbotAI* botAI, Player* bot, MechanicBotState& st, Milliseconds now,
            BotConfig const& cfg, ViewCtx& ctx)
        {
            Solver::Input& in = st.input;
            Geo::Vec3 const pos = in.bot;
            Milliseconds const horizonEnd = now + in.params.horizon;
            bool const spline = SplineInFlight(bot);
            // Route (waypoint mode, §3.8): the next leg once the bot is within kArriveYd of this waypoint, or our move
            // to it ended (short, a partial path); in both cases only when the straight line from where the bot
            // stands to the next waypoint passes the route's own margin (Solver::RouteAdvanceOk): the move action
            // paths from here, not from the waypoint the leg was validated from (STAGE-M3-R-REPORT M-4). Otherwise
            // it walks on to the waypoint (a resend), or the stuck clock re-solves.
            // Review R2-m3: the time a crossing plan has spent inside crossable zones so far (CrossRestOk's budget).
            if (st.planCrossing)
            {
                Milliseconds const dt = std::min(now - st.crossSampledAt, Milliseconds(1000));
                if (dt > Milliseconds(0) && Solver::Detail::InCrossable(in, pos))
                    st.crossSpent += dt;
                st.crossSampledAt = now;
            }
            bool const lastLeg = st.plan.waypoints.empty() || st.waypointIdx + 1 >= st.plan.waypoints.size();
            if (!lastLeg)
            {
                Geo::Vec3 const& wp = st.plan.waypoints[st.waypointIdx];
                bool const sentHere = st.escapeIssuedAt != Milliseconds(0) && Dist2d(st.issuedTarget, wp) <= 0.1f;
                if (Dist2d(pos, wp) <= kArriveYd || (sentHere && !spline))
                {
                    Geo::Vec3 const& next = st.plan.waypoints[st.waypointIdx + 1];
                    bool ok = false;
                    // Fix E: a crossing route's legs walk through the crossable zones on purpose.
                    Solver::Input const base = st.planCrossing ? Solver::WithoutCrossable(in, now, true) : in;
                    if (st.planReduced)
                        ok = Solver::RouteAdvanceOk(Solver::ReducedMargins(base), pos, next, now);
                    else
                        ok = Solver::RouteAdvanceOk(base, pos, next, now);
                    if (ok)
                    {
                        ++st.waypointIdx;
                        st.escapeIssuedAt = Milliseconds(0);
                    }
                }
            }
            // Arrived: at the target, or the move we sent has ended short (SearchForBestPath may move the end, a
            // partial path stops early) at a spot that is safe anyway. Within kArriveYd of the target while our
            // spline still runs, the spot must be safe too: an exit point lies only 0.5 yd beyond the margin, so a
            // bot stopped 0.6 yd short stands inside it, re-solves to the same point and is stopped again by the
            // hold, a creep of 0.1 yd per solve that ends in a Fallback once the window is near (M2 playtest).
            bool const onLastLeg = st.plan.waypoints.empty() || st.waypointIdx + 1 >= st.plan.waypoints.size();
            bool const spotSafe = Solver::TargetOk(in, pos, now, horizonEnd);
            // BM-B1: never while a link jump is still ahead (the walk to its approach ends on the take-off rock).
            bool const arrived = !PendingLink(st)
                && ((Dist2d(pos, st.plan.target) <= kArriveYd && (spotSafe || !spline))
                || (onLastLeg && st.escapeIssuedAt != Milliseconds(0) && !spline && spotSafe));
            // Late: still inside a hazard's exact hitbox once one of its windows there has started. Reaching the
            // target after the window opened is not late on its own: the target often lies well past the edge.
            if (!st.lateCounted && !st.planCrossing && now >= st.escapeDeadline && InsideHot(in, pos, now))
            {
                st.lateCounted = true;
                ++st.counters.lateArrivals;
                if (st.plan.outcome == Solver::Outcome::Fallback || st.plan.outcome == Solver::Outcome::NoPath)
                    ++st.counters.lateFallbacks;
            }
            if (arrived)
            {
                // A route's escape ends where stock follow takes over (§3.8): the route-loop counter's handoff (§3.7).
                if (!st.plan.waypoints.empty() && !st.regionRoute)
                {
                    st.routeHandoffAt = now;
                    st.routeHandoffGoal = st.routeGoal;
                }
                st.mode = MechanicBotMode::Hold;
                st.outOfRoleSince = Milliseconds(0);
                st.ownWalk = false;
                // Scarlet Monastery F-4a: standing inside a look window, face away now (the walk faced along its
                // path), not on the face action's next turn.
                BotFacing::UpdateLookAway(bot, st, now);
                if (st.faceOwed && !SplineInFlight(bot) && BotFacing::FacingOff(bot, st.faceAngle))
                {
                    BotFacing::Apply(bot, st.faceAngle);
                    Leaks::OwnFacing(st.leak, st.faceAngle);
                    ++st.counters.facingsApplied;
                }
                return;
            }

            // Hard ceilings: never block heals and following for good.
            if (now >= st.escapeCeilingAt || now - st.escapeChainSince >= kEscapeChainCap)
            {
                Release(&reg, bot, st, now, cfg, false, "ceiling");
                return;
            }

            bool resolve = false;
            // The view changed (new revision, moving anchors, perception, the board): is the rest of the way still
            // clean? A plan from the reduced-margin pass (or a route leg that needed it) is checked at those margins.
            if (st.viewRebuilt)
            {
                Solver::Input reduced;
                if (st.planReduced && !st.planCrossing)
                    reduced = Solver::ReducedMargins(in);
                std::vector<Geo::Vec3> const rest = RemainingPath(st.plan.path, pos);
                Solver::PathCheck pc;
                // Fix E / A (review R m-1): a crossing plan's rest passes every other hazard, and its time inside the
                // crossable zones, those that turned hot since included, stays within its budget.
                bool const clip = st.planCrossing && st.plan.waypoints.empty();
                if (st.planCrossing)
                {
                    Milliseconds const cap(clip ? cfg.parkClipMaxMs : cfg.routeCrossLastingMs);
                    bool const timeOk = Solver::CrossRestOk(in, rest, st.plan.crossMs, cap, st.planReduced, &pc,
                        st.crossSpent);
                    // bot-pool-crossing B (review m1): the rest's ticks must leave the bot at or above its floor, or
                    // cost less than turning back (never a killing rest; Solver::CrossRestHealthOk).
                    bool healthOk = true;
                    if (timeOk)
                    {
                        uint64 const restDamage = Solver::CrossRestDamage(in, rest);
                        uint64 const backDamage = restDamage
                            ? Solver::CrossRestDamage(in, Solver::BackPath(st.plan.path, pos)) : 0;
                        int64 const floorHp = static_cast<int64>(Solver::CrossHealthFloor(bot->GetMaxHealth(),
                            cfg.routeCrossMinHealthPct));
                        healthOk = Solver::CrossRestHealthOk(restDamage, backDamage, bot->GetHealth(), floorHp);
                        if (cfg.debug && !healthOk)
                            LOG_INFO(kLog, "Bot {}: crossing re-check failed on health: rest {} damage, back {}, "
                                "health {} (floor {})", bot->GetName(), restDamage, backDamage, bot->GetHealth(),
                                floorHp);
                    }
                    pc.ok = timeOk && healthOk;
                }
                else
                    pc = CheckMotion(st.planReduced ? reduced : in, rest);
                // A route's end only has to be hazard-safe (stock follow takes over there); a solve's target, and a
                // region route's end, must pass TargetOk. A drag-out clip's end (review R m-2): hazard-safe, since its
                // boss stop may graze the depth band ParkOk asks for.
                bool const endOk = (st.plan.waypoints.empty() && !clip) || st.regionRoute
                    ? Solver::TargetOk(in, st.plan.target, pc.arriveAt, std::max(pc.arriveAt, horizonEnd))
                    : Solver::PointSafe(in, st.plan.target, pc.arriveAt, std::max(pc.arriveAt, horizonEnd));
                resolve = !pc.ok || !endOk;
                // M4 §3.7: a clear Fallback never passed the margins, so it failed this check on every rebuild and
                // was solved again, nearly always to another Fallback, and the turn-arounds cost hits (the barrage
                // crowd, STAGE-M4-P-REPORT §3). It walks on while the rest of its way stays out of the exact
                // hitboxes and its end stays clear; a hot one is still solved again.
                if (resolve && Solver::FallbackHolds(in, st.plan, rest, horizonEnd, true))
                {
                    resolve = false;
                    ++st.counters.fallbackKept;
                }
                if (!resolve)
                    st.solveBypass = false;
            }
            // Stuck, rooted or every send refused: no progress for kStuckAfter since the escape began or the bot last
            // moved kStuckYd. Sends do not restart this clock.
            bool stuck = false;
            if (Dist2d(pos, st.stuckRef) >= kStuckYd)
            {
                st.stuckRef = pos;
                st.stuckSince = now;
            }
            else if (now - st.stuckSince >= kStuckAfter)
                stuck = true;
            if (stuck && !botAI->CanMove())
            {
                Release(&reg, bot, st, now, cfg, true, "cannot move");
                return;
            }
            if (stuck)
            {
                resolve = true;
                st.solveBypass = true;
            }
            // BM-B1: a refused or missed link jump (RefuseLinkHop) solves again at once.
            if (st.linkReSolve)
            {
                resolve = true;
                st.solveBypass = true;
            }
            if (!resolve || !CanSolve(bot, st, now, cfg))
                return;     // a stuck re-solve stays due (stuckSince unchanged) until the budget allows it

            if (stuck)
                ++st.counters.stuckResolves;
            st.linkReSolve = false;
            Geo::Vec3 const oldTarget = st.plan.target;
            Milliseconds const holdUntil = st.plan.holdUntil;
            Solver::Plan plan = RunSolve(reg, bot, st, now, cfg, ctx);
            if (plan.outcome == Solver::Outcome::Safe)
            {
                // The spot the bot reached is safe: hold it for what the old plan answered.
                st.plan.target = pos;
                st.plan.path = { pos };
                st.plan.waypoints.clear();
                st.plan.hasFacing = plan.hasFacing;
                st.plan.facing = plan.facing;
                st.plan.holdUntil = std::max(now, holdUntil);
                st.mode = MechanicBotMode::Hold;
                st.outOfRoleSince = Milliseconds(0);
                st.pendingEscape = false;
                return;
            }
            // Wailing Caverns CLEAR6: a fresh fallback far from the one under way and no better than it is not
            // taken (Solver::FallbackKeeps); the board gets the kept target back. A stuck bot always takes the fresh.
            if (!stuck && Solver::FallbackKeeps(in, st.plan, RemainingPath(st.plan.path, pos), plan, horizonEnd))
            {
                ++st.counters.fallbackFlipsKept;
                if (st.reserved || !st.viewInfo.tasks.empty())
                    PublishReservations(reg, bot, st.viewInfo, st.plan, now);
                return;
            }
            if (TakeNoWayOut(st, plan, now))
                return;
            if (stuck && Dist2d(plan.target, oldTarget) <= kSameTargetYd)
            {
                // The same target again (off the navmesh, a partial path): nothing new to try. Give the bot back.
                Release(&reg, bot, st, now, cfg, false, "stuck on the same target");
                return;
            }
            BeginEscape(st, std::move(plan), now);
        }

        // Region tracking (§3.8): a hard region on a moving anchor, the bot within TrackSlackYd of its inner edge ->
        // a role solve (the spot competes; the region comfort score pulls the bot back in), at most once per
        // MovingAnchorRecheckMs.
        bool NeedsTracking(MechanicBotState const& st, Milliseconds now, BotConfig const& cfg)
        {
            Solver::Input const& in = st.input;
            if (!st.movingAnchors || now - st.lastTrackAt < Milliseconds(cfg.movingAnchorRecheckMs))
                return false;
            for (Solver::Region const& r : in.regions)
            {
                if (!r.hard || !Solver::Detail::RegionLive(in, r))
                    continue;
                if (Solver::Detail::RegionSd(r.shape, r.poses, in.bot) > -(r.marginYd + cfg.trackSlackYd))
                    return true;
            }
            return false;
        }

        // Stratholme X2: a carrier with a drop rule solves with its spot competing (the rule's score picks where it
        // takes the shape: a carrier whose spot is clear would otherwise only hold), once per carried shape, and
        // again every kDropRecheck from the opening of an enterable preferred spot until it stands in one. Never in
        // the last marginMs before the landing.
        bool NeedsDropSolve(MechanicBotState const& st, Milliseconds now)
        {
            Solver::Input const& in = st.input;
            Solver::Drop const& d = in.drop;
            if (!d.present || now + in.params.marginMs >= d.landAt || !Solver::Detail::DropCarried(in))
                return false;
            if (st.dropSolvedFor != d.id)
                return true;
            // Dire Maul BM-D3 (F65): the web grew across the line, or another member walked out past the carrier.
            if ((d.clearLine || d.farLeadYd > 0.f) && now - st.lastDropSolveAt >= kClearLineRecheck
                && ((d.clearLine && Solver::Detail::ClearLineScore(in, in.bot) > 0.f)
                    || (d.farLeadYd > 0.f && Solver::Detail::FarScore(in, in.bot) > 0.f)))
                return true;
            return DropSpot::HasEnterable(d) && now >= d.enterAt && !DropSpot::InsidePrefer(d, in.bot)
                && now - st.lastDropSolveAt >= kDropRecheck;
        }

        // Molten Core BM-MC1 (F17): a bot due a ClearBehind flight solves with its spot competing: once per flight when
        // its own flight costs anything (a pool behind it, lava at its end), again when that cost rose, it moved or
        // ClearBehind::kKeepMs passed. It looks (one FlightGround::Of per flight) every ClearBehind::kRecheckMs. Not in
        // the last stretch before the flight: a walk could not end in time. A true answer needs `NoteThrowSolve` after
        // the solve.
        bool NeedsThrowSolve(Player const* bot, MechanicBotState& st, Milliseconds now)
        {
            Solver::Input const& in = st.input;
            if (in.throws.empty())
                return false;
            Milliseconds const last = now + in.params.marginMs + in.params.startDelay;
            Solver::Throw const* next = nullptr;
            for (Solver::Throw const& t : in.throws)
                if (!next && t.landAt > last)
                    next = &t;
            if (!next)
                return false;
            bool const fresh = st.throwSolvedFor != next->id;
            if (!fresh && now - st.throwLookAt < ClearBehind::kRecheckMs)
                return false;
            st.throwLookAt = now;
            float cost = 0.f;
            for (Solver::Throw const& t : in.throws)
            {
                if (t.landAt <= last || !Solver::Detail::ThrowTakes(t, in.bot))
                    continue;
                ClearBehind::Probe const probe = FlightGround::Of(bot, in.bot, t.source, t.spec);
                cost += ClearBehind::Cost(Solver::Detail::ThrowMeets(t, in.bot, std::min(probe.yards, t.spec.yards)))
                    + ClearBehind::GroundCost(probe.ground);
            }
            bool const wanted = cost > 0.f && (fresh || cost > st.throwKeptCost + ClearBehind::kRiseCost
                || Dist2d(in.bot, st.throwKeptAt) > ClearBehind::kMovedYd
                || now - st.lastThrowSolveAt >= ClearBehind::kKeepMs);
            if (!wanted)
                st.throwSolvedFor = next->id;
            st.throwKeptCost = cost;
            st.throwKeptAt = in.bot;
            return wanted;
        }

        void NoteThrowSolve(MechanicBotState& st, Milliseconds now)
        {
            st.lastThrowSolveAt = now;
            for (Solver::Throw const& t : st.input.throws)
                if (t.landAt > now + st.input.params.marginMs + st.input.params.startDelay)
                {
                    st.throwSolvedFor = t.id;
                    return;
                }
        }

        // M4 WP-Q (G5): the out-of-band clock, sampled once per brain step with the mode the bot is in now (the
        // waker's mode clocks' rule; a gap over 2 s is not counted). M5 CD (C5): `stranded` (StrandedNow) feeds
        // msChaseStranded, and a hold on a blocked band counts as refused, as the lock refuses the chase then.
        void TickBandClock(Player const* bot, MechanicBotState& st, Milliseconds now, bool stranded)
        {
            Milliseconds const last = st.bandClockAt;
            st.bandClockAt = now;
            if (last == Milliseconds(0) || now <= last || now - last > Milliseconds(2000))
                return;
            bool const locked = st.mode == MechanicBotMode::Escape || st.mode == MechanicBotMode::Hold
                || st.mode == MechanicBotMode::Freeze;
            Solver::RoleBand const& role = st.input.role;
            if (!role.present)
                return;
            float const d = Dist2d(st.input.bot, role.anchor);
            if (d >= role.minYd && d <= role.maxYd)
                return;
            uint32 const ms = static_cast<uint32>((now - last).count());
            // M5 CD (S2): a hold on a blocked band refuses the chase as well (its refusals feed the valve), and was
            // never counted. M5 WP-F (R m-12): that time is refused, not also stranded (the two clocks are disjoint;
            // the strand route still runs).
            bool const refusedHold = bot && st.mode == MechanicBotMode::Hold && now < st.bandBlockedUntil
                && OutOfMeleeBand(bot, role, st.input.bot) && !(now < st.releaseUntil);
            if (stranded && !refusedHold)
                st.counters.msChaseStranded += ms;
            // WP-F2 (R2 m-3): Idle or Watch out of the melee band with the chase refused (not released): what the
            // lock's chase refusal costs a melee bot, which msOutOfBand does not see.
            if (!locked)
            {
                if (bot && LockRules::ChaseRefusedNow(st.chase, now.count()) && OutOfMeleeBand(bot, role, st.input.bot)
                    && !(now < st.releaseUntil))
                    st.counters.msChaseRefused += ms;
                return;
            }
            if (refusedHold)
                st.counters.msChaseRefused += ms;
            st.counters.msOutOfBand += ms;
            if (TaskHoldUntil(st, now) > now)
                st.counters.msOutOfBandTask += ms;
        }

        // M5 CD (C5 source 3): stranded this step. A melee bot or tank out of melee range for ChaseReleaseMs
        // (LockRules::StrandedFor; tanks too, not half) while some point of the melee ring is clear over the valve's
        // window: its stock chase line runs into a lasting hazard on its side, so it solves out, holds and chases
        // again without ever reaching melee, and the lock never refuses it. Not in Escape or Freeze, nor under a task
        // hold, a walk-in, a release or a standing refusal (msChaseRefused counts that time). A whole-ring block
        // (alexei's Out of bounds, a mine on the boss) is never counted: no ring point is clear. ChaseReleaseMs 0
        // turns it off with the valve.
        bool StrandedNow(PlayerbotAI* botAI, Player const* bot, MechanicBotState& st, Milliseconds now,
            BotConfig const& cfg)
        {
            Solver::Input const& in = st.input;
            if (cfg.chaseReleaseMs == 0 || !OutOfMeleeRange(bot, in.role, in.bot))
                return false;
            int64 const release = cfg.chaseReleaseMs;
            if (!LockRules::StrandedFor(st.lastInRangeAt.count(), now.count(), release)
                || st.mode == MechanicBotMode::Escape || st.mode == MechanicBotMode::Freeze || now < st.walkInUntil
                || LockRules::ChaseRefusedNow(st.chase, now.count()) || TaskHoldUntil(st, now) > now
                || BotBrain::Released(botAI, st, now))
                return false;
            return Landing::RingSafe(in, in.role.anchor, in.bot, in.role.maxYd, now,
                now + Milliseconds(LockRules::ChaseValveWindowMs(release)));
        }

        // Asks the route search (this same step) for `goal`, the bot's own walk; held kMinMotionHold meanwhile.
        void AskOwnRoute(MechanicBotState& st, Geo::Vec3 const& goal, Milliseconds now)
        {
            Solver::Input const& in = st.input;
            st.routeGoal = goal;
            st.routePending = true;
            st.ownRouteAsked = true;
            st.routeAskedAt = now - Milliseconds(1);
            st.plan = Solver::Plan();
            st.plan.target = in.bot;
            st.plan.path = { in.bot };
            st.plan.arriveAt = now;
            st.plan.holdUntil = now + kMinMotionHold;
            st.planFor.clear();
            st.mode = MechanicBotMode::Hold;
            st.pendingEscape = false;
            st.outOfRoleSince = Milliseconds(0);
        }

        // M5 CD (C5): a stranded bot routes to the first point of the melee ring (the bot's side first) that is safe
        // over the horizon, LockRules::kStrandRingInsetYd inside the band: the M3 route search (RunRoute, in this
        // same step from Update) walks round the hazard, and the escape ends where the stock chase takes over. Held
        // kMinMotionHold meanwhile. Route.RetryMs apart, like every route search.
        void StepStrandRoute(Player const* bot, MechanicBotState& st, Milliseconds now, BotConfig const& cfg)
        {
            Solver::Input const& in = st.input;
            Milliseconds const horizonEnd = now + in.params.horizon;
            for (uint32 k = 0; k < Landing::kRingPoints; ++k)
            {
                float const radius = in.role.maxYd - LockRules::kStrandRingInsetYd;
                Geo::Vec3 const q = Landing::RingPoint(in.role.anchor, in.bot, radius, k);
                // Review R2-m1: never a point the fight's bounds or a keep-out refuse.
                if (!Solver::PointSafe(in, q, now, horizonEnd) || !DropSpot::InBounds(in.bounds, q)
                    || DropSpot::StrictBreaks(in.bounds, q))
                    continue;
                AskOwnRoute(st, q, now);
                ++st.counters.strandRoutes;
                if (cfg.debug)
                    LOG_INFO(kLog, "Bot {}: stranded {} ms out of melee range, route to ring point {} ({:.1f}, {:.1f})",
                        bot->GetName(), (now - st.lastInRangeAt).count(), k, q.x, q.y);
                return;
            }
        }

        // Round 3 (HEROIC-3 fix 2, Haron 50-93 yd off for 150 s, `reach spell` locked 1,016 times): a ranged or
        // healer bot out of cast range of its band's anchor for BossMechanics.Bots.RangeStrandMs, not under a task
        // hold, an escape, a freeze, a release or a move cost, and not on a descriptor's preferred band (that one has
        // its own walk). Its own walk is only wanted where the brain is in its way: it is held (Hold: the lock refuses
        // the stock `reach spell` walk), or hazards lie on the straight way in (Watch would stop that walk). Returns
        // the point to route to: the first point of the band's outer ring (the bot's side first) safe over the
        // horizon, LockRules::kStrandRingInsetYd inside it.
        bool RangeStrandGoal(PlayerbotAI* botAI, Player const* bot, MechanicBotState& st, Milliseconds now,
            BotConfig const& cfg, Geo::Vec3& goal)
        {
            Solver::Input const& in = st.input;
            if (cfg.rangeStrandMs == 0 || st.rangeBand.present || st.moveCost || !OutOfCastRange(bot, in.role, in.bot)
                || !LockRules::StrandedFor(st.lastInReachAt.count(), now.count(), cfg.rangeStrandMs)
                || st.mode == MechanicBotMode::Escape || st.mode == MechanicBotMode::Freeze
                || TaskHoldUntil(st, now) > now || BotBrain::Released(botAI, st, now))
                return false;
            Milliseconds const horizonEnd = now + in.params.horizon;
            float const radius = std::max(in.role.minYd, in.role.maxYd - LockRules::kStrandRingInsetYd);
            for (uint32 k = 0; k < Landing::kRingPoints; ++k)
            {
                Geo::Vec3 const q = Landing::RingPoint(in.role.anchor, in.bot, radius, k);
                // Review R2-m1: never a point the fight's bounds or a keep-out refuse.
                if (!Solver::PointSafe(in, q, now, horizonEnd) || !DropSpot::InBounds(in.bounds, q)
                    || DropSpot::StrictBreaks(in.bounds, q))
                    continue;
                if (st.mode != MechanicBotMode::Hold && Solver::CheckPath(in, { in.bot, q }, now, false).ok)
                    return false;   // nothing of ours in its way: the stock reach walk goes
                goal = q;
                return true;
            }
            return false;
        }

        void StepRangeRoute(Player const* bot, MechanicBotState& st, Geo::Vec3 const& q, Milliseconds now,
            BotConfig const& cfg)
        {
            Solver::Input const& in = st.input;
            AskOwnRoute(st, q, now);
            ++st.counters.rangeRoutes;
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: {} ms out of cast range ({:.1f} yd from its anchor, band {:.1f}-{:.1f}), route "
                    "into range to ({:.1f}, {:.1f})", bot->GetName(), (now - st.lastInReachAt).count(),
                    Dist2d(in.bot, in.role.anchor), in.role.minYd, in.role.maxYd, q.x, q.y);
        }

        // SM HEROIC-1 fix 3 (the Library's books behind the tables): the focus action's ask for a walk into sight of
        // its unseen pick while held (MechanicBotFocusAction, TargetRules::SightWalkFor). Taken while it is fresh, in
        // Hold, not under a task hold, a release or a move cost (TargetRules::SightRouteWanted), to a goal safe over
        // the horizon and inside the fight's bounds; the route search walks it round the hazards as the bot's own
        // walk, which the hold does not stop (its raw MoveTo was stopped as a foreign motion: "lock leak in hold").
        // An ask is used once either way; the focus action asks again (kSightRetry) while the pick stays unseen.
        bool SightGoal(PlayerbotAI* botAI, MechanicBotState& st, Milliseconds now, Geo::Vec3& goal)
        {
            if (st.sightAskAt == Milliseconds(0))
                return false;
            Solver::Input const& in = st.input;
            Milliseconds const askAt = st.sightAskAt;
            st.sightAskAt = Milliseconds(0);
            if (now - askAt > Milliseconds(TargetRules::kSightAskFreshMs))
                return false;       // stale: not counted (the bot left Hold before its brain stepped, or died)
            bool const wanted = TargetRules::SightRouteWanted(st.mode == MechanicBotMode::Hold, askAt.count(),
                now.count(), TaskHoldUntil(st, now) > now, BotBrain::Released(botAI, st, now), st.moveCost);
            if (!wanted || !Solver::PointSafe(in, st.sightGoal, now, now + in.params.horizon)
                || !DropSpot::InBounds(in.bounds, st.sightGoal) || DropSpot::StrictBreaks(in.bounds, st.sightGoal))
            {
                ++st.counters.sightRoutesRefused;
                return false;
            }
            goal = st.sightGoal;
            return true;
        }

        void StepSightRoute(Player const* bot, MechanicBotState& st, Geo::Vec3 const& q, Milliseconds now,
            BotConfig const& cfg)
        {
            Solver::Input const& in = st.input;
            AskOwnRoute(st, q, now);
            ++st.counters.sightRoutes;
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: held with its focus out of sight, route into sight to ({:.1f}, {:.1f}), {:.1f} "
                    "yd", bot->GetName(), q.x, q.y, Dist2d(in.bot, q));
        }

        // Scarlet Monastery F-4a (Halden's Close Ranks, Zone/27 on tanks): the chase is refused (by the lock or
        // Watch's end check) because no point of the melee ring is safe, while a point nearer the target is (a band
        // whose inner edge lies inside the ring). The stock chase stops on the ring, so the bot routes to that point
        // instead (Landing::ReachSafe), as a strand route does; the boss keeps its band (ruling §7 #30 A). Same gates
        // as StrandedNow, with the refusal in place of the stranding clock.
        bool ChaseInnerWanted(PlayerbotAI* botAI, Player const* bot, MechanicBotState& st, Milliseconds now)
        {
            Solver::Input const& in = st.input;
            return LockRules::ChaseRefusedNow(st.chase, now.count()) && OutOfMeleeRange(bot, in.role, in.bot)
                && st.mode != MechanicBotMode::Escape && st.mode != MechanicBotMode::Freeze && now >= st.walkInUntil
                && TaskHoldUntil(st, now) <= now && !BotBrain::Released(botAI, st, now);
        }

        // The point to route in to: none while the ring itself is clear (the strand route's job) or nothing within
        // reach is.
        bool ChaseInnerGoal(MechanicBotState const& st, Milliseconds now, Geo::Vec3& q)
        {
            Solver::Input const& in = st.input;
            Milliseconds const horizonEnd = now + in.params.horizon;
            float const radius = in.role.maxYd - LockRules::kStrandRingInsetYd;
            return !Landing::RingSafe(in, in.role.anchor, in.bot, radius, now, horizonEnd)
                && Landing::ReachSafe(in, in.role.anchor, in.bot, radius, now, horizonEnd, &q);
        }

        void StepChaseInnerRoute(Player const* bot, MechanicBotState& st, Geo::Vec3 const& q, Milliseconds now,
            BotConfig const& cfg)
        {
            Solver::Input const& in = st.input;
            AskOwnRoute(st, q, now);
            ++st.counters.chaseInnerRoutes;
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: chase refused with the melee ring unsafe, route in to ({:.1f}, {:.1f}), "
                    "{:.1f} yd from the target", bot->GetName(), q.x, q.y, Dist2d(q, in.role.anchor));
        }

        void StepHold(Registry& reg, PlayerbotAI* botAI, Player* bot, MechanicBotState& st, Milliseconds now,
            BotConfig const& cfg, ViewCtx& ctx)
        {
            Solver::Input& in = st.input;
            if (now >= st.plan.holdUntil)
            {
                st.plan = Solver::Plan();
                st.planFor.clear();
                st.outOfRoleSince = Milliseconds(0);
                StepWatch(reg, botAI, bot, st, now, cfg, ctx);
                return;
            }
            if (!Solver::TargetOk(in, in.bot, now, now + in.params.horizon))
            {
                if (CanSolve(bot, st, now, cfg))
                    SolveAndApply(reg, bot, st, now, cfg, ctx);
                return;
            }
            if (NeedsTracking(st, now, cfg) && TakeBudget(bot, now))
            {
                st.lastTrackAt = now;
                Solver::Plan plan = RunSolve(reg, bot, st, now, cfg, ctx, true);
                if (plan.outcome == Solver::Outcome::Move || plan.outcome == Solver::Outcome::GraceMove)
                {
                    plan.holdUntil = std::max(plan.holdUntil, st.plan.holdUntil);
                    BeginEscape(st, std::move(plan), now);
                    return;
                }
            }
            // Gnomeregan BM-G: under a move cost the hold keeps its spot to its end (no drop walk, no valve, no
            // release for the role band); tracking a region on a moving anchor above still goes.
            if (st.moveCost)
            {
                st.outOfRoleSince = Milliseconds(0);
                return;
            }
            if (NeedsDropSolve(st, now) && TakeBudget(bot, now))
            {
                Solver::Plan plan = RunSolve(reg, bot, st, now, cfg, ctx, true);
                if (plan.outcome == Solver::Outcome::Move || plan.outcome == Solver::Outcome::GraceMove)
                {
                    plan.holdUntil = std::max(plan.holdUntil, st.plan.holdUntil);
                    BeginEscape(st, std::move(plan), now);
                    return;
                }
            }
            // Molten Core BM-MC1 (F17): the ground behind the bot is not clean. No budget now: asked again next step.
            if (NeedsThrowSolve(bot, st, now))
            {
                if (TakeBudget(bot, now))
                {
                    NoteThrowSolve(st, now);
                    Solver::Plan plan = RunSolve(reg, bot, st, now, cfg, ctx, true);
                    if (plan.outcome == Solver::Outcome::Move || plan.outcome == Solver::Outcome::GraceMove)
                    {
                        plan.holdUntil = std::max(plan.holdUntil, st.plan.holdUntil);
                        BeginEscape(st, std::move(plan), now);
                        return;
                    }
                }
                else
                    st.throwSolvedFor = 0;
            }
            // A task hold never gives the spot back for the role band: a region the bot must stay in, a carrier's
            // clear spot, the tank during a warning (§3.8 tracking: "Hold never clears a region the bot must stay in").
            if (TaskHoldUntil(st, now) > now)
            {
                st.outOfRoleSince = Milliseconds(0);
                return;
            }
            // WP-F2: a hold on a blocked band (m-6) ends early when the chase valve is due.
            if (now < st.bandBlockedUntil && now >= st.walkInUntil && !BotBrain::Released(botAI, st, now)
                && StepChaseValve(reg, bot, st, now, cfg))
                return;
            // Out of the role band for RoleSlackMs: give the spot back to stock movement (Watch polices its path).
            // Solve would only answer Safe here (the spot is safe), so the hold is released instead of re-solved.
            Solver::RoleBand const& role = in.role;
            if (!role.present)
            {
                st.outOfRoleSince = Milliseconds(0);
                return;
            }
            float const d = Dist2d(in.bot, role.anchor);
            // WP-F2 (m-6): no release while the band is blocked (Watch would walk the bot a step into it again).
            if ((d >= role.minYd && d <= role.maxYd) || now < st.bandBlockedUntil)
            {
                st.outOfRoleSince = Milliseconds(0);
                return;
            }
            if (st.outOfRoleSince == Milliseconds(0))
                st.outOfRoleSince = now;
            else if (now - st.outOfRoleSince >= Milliseconds(cfg.roleSlackMs))
            {
                st.plan = Solver::Plan();
                st.planFor.clear();
                st.outOfRoleSince = Milliseconds(0);
                st.mode = MechanicBotMode::Watch;
            }
        }

        // HoldStill (§3.8, decision §7.4): from freeze.from - settle to freeze.to + SafetyMarginMs the bot does not
        // move at all; Solve is not even asked. Released bots are never frozen. true = the bot is (still) frozen.
        // The latch (freezeUntil) covers only the natural margin after the window: before the window's own end the
        // HoldStill must still be there (`.mech clear`, the boss died, a map change: STAGE-M3-R-REPORT m-1).
        bool StepFreeze(Registry const& reg, PlayerbotAI* botAI, Player* bot, MechanicBotState& st, Milliseconds now,
            BotConfig const& cfg)
        {
            Solver::Input const& in = st.input;
            bool const window = in.freeze.present && now >= in.freeze.from - in.freeze.settle && now <= in.freeze.to;
            bool const released = BotBrain::Released(botAI, st, now);
            if (window && !released)
            {
                st.freezeUntil = std::max(st.freezeUntil, in.freeze.to + in.params.marginMs);
                st.freezeTo = std::max(st.freezeTo, in.freeze.to);
            }
            if (st.mode == MechanicBotMode::Freeze)
            {
                bool listed = false;
                for (uint32 id : st.planFor)
                    listed = listed || reg.Find(id) != nullptr;
                bool const cleared = now < st.freezeTo && (!in.freeze.present || !listed);
                if (now <= st.freezeUntil && !released && !cleared)
                {
                    st.plan.holdUntil = st.freezeUntil;
                    return true;
                }
                if (cleared && cfg.debug)
                    LOG_INFO(kLog, "Bot {}: unfrozen, its HoldStill is gone", bot->GetName());
                st.mode = MechanicBotMode::Watch;
                st.plan = Solver::Plan();
                st.planFor.clear();
                st.freezeUntil = Milliseconds(0);
                st.freezeTo = Milliseconds(0);
                return false;
            }
            if (!window || released)
                return false;
            st.mode = MechanicBotMode::Freeze;
            st.plan = Solver::Plan();
            st.plan.target = in.bot;
            st.plan.path = { in.bot };
            st.plan.arriveAt = now;
            st.plan.holdUntil = st.freezeUntil;
            st.planFor.clear();
            for (BotTask const& t : st.viewInfo.tasks)
                if (t.role == BotTaskRole::Frozen)
                    st.planFor.push_back(t.mechanicId);
            st.plan.answers = st.planFor;
            st.pendingEscape = false;
            st.routePending = false;
            st.waypointIdx = 0;
            st.outOfRoleSince = Milliseconds(0);
            ++st.counters.freezes;
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: frozen until {} ms from now (HoldStill {})", bot->GetName(),
                    (st.freezeUntil - now).count(), IdList(st.planFor));
            return true;
        }

        // ---- Stratholme X3: the Jump kind (MechanicJump.h) ----

        Jump::HopParams HopParamsOf(BotConfig const& cfg)
        {
            Jump::HopParams p;
            p.hop = Milliseconds(cfg.jumpHopMs);
            p.landAfter = Milliseconds(cfg.jumpLandAfterMs);
            return p;
        }

        bool HopDone(MechanicBotState const& st, uint32 id)
        {
            return std::find(st.hopDoneFor.begin(), st.hopDoneFor.end(), id) != st.hopDoneFor.end();
        }

        // Can the bot be inside Jump `id`'s sweep by `resolveAt` (it stands inside, or walks in by then)? A bot that
        // cannot is never tripped by it, so it does not hop for it.
        bool HopInReach(Registry const& reg, Player const* bot, uint32 id, Milliseconds resolveAt, Milliseconds now)
        {
            ActiveMechanic const* m = reg.Find(id);
            if (!m)
                return false;
            Geo::Pose pose;
            Shape const shape = reg.EffectiveShape(*m, pose);
            float const reach = bot->GetSpeed(MOVE_RUN)
                * static_cast<float>(std::max(Milliseconds(0), resolveAt - now).count()) / 1000.f + 1.f;
            return Solver::SignedDistance(shape, pose, PosOf(bot)) <= reach;
        }

        // The planned start of the bot's next hop (Solver::kForever: none): its Jumper tasks not hopped for yet whose
        // resolve is still ahead and whose sweep it can be inside by then (HopInReach, StepJump's own test: F-2b,
        // R-2-FW N-3). The lock keeps cast-time spells that would end after it out, and the waker breaks a cast that
        // would (leaveBy): a hop moves the bot, which stops a cast.
        Milliseconds NextHopAt(Registry const& reg, Player const* bot, MechanicBotState const& st, Milliseconds now,
            BotConfig const& cfg)
        {
            Milliseconds best = Solver::kForever;
            if (!cfg.jumpEnable)
                return best;
            Jump::HopParams const p = HopParamsOf(cfg);
            for (BotTask const& t : st.viewInfo.tasks)
                if (t.role == BotTaskRole::Jumper && t.from > now && !HopDone(st, t.mechanicId)
                    && Jump::HopAt(t.from, p) < best && HopInReach(reg, bot, t.mechanicId, t.from, now))
                    best = Jump::HopAt(t.from, p);
            return best;
        }

        // Why the bot cannot hop now (nullptr: it can). A rooted, stunned or feared player cannot jump either.
        char const* HopBlocker(PlayerbotAI* botAI, Player const* bot, MechanicBotState const& st, Milliseconds now)
        {
            Solver::Input const& in = st.input;
            if (st.mode == MechanicBotMode::Freeze
                || (in.freeze.present && now >= in.freeze.from - in.freeze.settle && now <= in.freeze.to))
                return "a HoldStill freezes it";
            if (!botAI->CanMove())
                return "it cannot move";
            if (bot->GetVehicle() || bot->GetTransport() || bot->IsInFlight())
                return "it rides a vehicle, a transport or a taxi";
            // X3 keeps the client flag here (Player::IsInWater: never true for a bot, so a swimming bot still hops);
            // BotSwims would change Jump hops on every map, a call for a later sweep (STAGE-F-1b report, R-1-FW MN-1).
            if (bot->IsInWater() || bot->IsFlying())    // client flag (X3)
                return "it swims or flies";
            if (bot->Unit::IsFalling())
                return "it is falling";
            return nullptr;
        }

        struct HopAim
        {
            Jump::Speeds speeds;
            float x = 0.f, y = 0.f, z = 0.f;
            bool along = false;
        };

        // F-2b (R-2-FW m-2): where the hop goes. A bot on a live walk spline hops along it toward the walk's next
        // corner (Jump::SpeedsAlong), unless that line enters a lethal hazard (X4: the walk may be a stock follow
        // that Watch has not re-routed yet); otherwise in place, a step along its facing (Jump::SpeedsFor).
        HopAim AimHop(Player const* bot, Solver::Input const& in, Jump::Decision const& d, float speed,
            Milliseconds now)
        {
            HopAim a;
            a.speeds = Jump::SpeedsFor(d.duration);
            float const o = bot->GetOrientation();
            a.z = bot->GetPositionZ();
            Movement::MoveSpline const* ms = bot->movespline;
            if (ms && ms->Initialized() && !ms->Finalized())
            {
                G3D::Vector3 const c = ms->CurrentDestination();
                float const dx = c.x - bot->GetPositionX();
                float const dy = c.y - bot->GetPositionY();
                float const dist = std::sqrt(dx * dx + dy * dy);
                Jump::Speeds const along = Jump::SpeedsAlong(d.duration, speed, dist);
                if (along.stepYd > a.speeds.stepYd && dist > 0.f)
                {
                    float const z = a.z + (c.z - a.z) * along.stepYd / dist;
                    Geo::Vec3 const to{ bot->GetPositionX() + dx / dist * along.stepYd,
                        bot->GetPositionY() + dy / dist * along.stepYd, z };
                    bool const lethal = Solver::Detail::AnyLethal(in) && Solver::Detail::CrossesLethal(
                        Solver::Detail::LethalOnly(in), { PosOf(bot), to }, now, d.landAt);
                    if (!lethal)
                    {
                        a.speeds = along;
                        a.x = to.x;
                        a.y = to.y;
                        a.z = to.z;
                        a.along = true;
                        return a;
                    }
                }
            }
            a.x = bot->GetPositionX() + std::cos(o) * a.speeds.stepYd;
            a.y = bot->GetPositionY() + std::sin(o) * a.speeds.stepYd;
            return a;
        }

        // Stratholme X3 (handoff §7 #6, ST ruling 17): the bot hops in place for its earliest Jump not hopped for
        // yet, timed to land Jump.LandAfterMs after the resolve (Jump::Decide), and notes the hop on every Jump the hop
        // covers (Registry::NoteHop: the resolve counts the bot in the air while that spline flies; the
        // Jump.CountPlanned fallback counts the note itself). The hop is a parabolic MoveJump a step along the bot's
        // facing (the facing stays) in the motion master's controlled slot: the walk, follow or chase under it
        // resumes when it lands. true while the hop is in flight: the brain step ends there and the lock lets
        // nothing run (BotBrain::Hopping). A bot outside the swept shape and too far to walk in by the resolve does
        // not hop.
        bool StepJump(Registry& reg, PlayerbotAI* botAI, Player* bot, MechanicBotState& st, Milliseconds now,
            BotConfig const& cfg)
        {
            std::erase_if(st.hopDoneFor, [&st](uint32 id)
            {
                return std::none_of(st.viewInfo.tasks.begin(), st.viewInfo.tasks.end(), [id](BotTask const& t)
                {
                    return t.role == BotTaskRole::Jumper && t.mechanicId == id;
                });
            });
            if (st.hopFor)
            {
                if (BotBrain::Hopping(bot, st, now))
                {
                    st.nextHopAt = NextHopAt(reg, bot, st, now, cfg);
                    return true;
                }
                st.hopFor = 0;
                st.hopSplineId = 0;
            }
            st.nextHopAt = NextHopAt(reg, bot, st, now, cfg);
            if (!cfg.jumpEnable)
                return false;
            BotTask const* due = nullptr;
            for (BotTask const& t : st.viewInfo.tasks)
                if (t.role == BotTaskRole::Jumper && !HopDone(st, t.mechanicId) && (!due || t.from < due->from))
                    due = &t;
            if (!due)
                return false;
            Jump::HopParams const p = HopParamsOf(cfg);
            Jump::Decision const d = Jump::Decide(now, due->from, p);
            if (d.step == Jump::Step::Wait)
                return false;
            uint32 const id = due->mechanicId;
            Milliseconds const resolveAt = due->from;
            st.hopDoneFor.push_back(id);
            st.nextHopAt = NextHopAt(reg, bot, st, now, cfg);
            if (d.step == Jump::Step::Late)
            {
                ++st.counters.hopsLate;
                if (cfg.debug)
                    LOG_INFO(kLog, "Bot {}: Jump {} resolved before its hop ({} ms late)", bot->GetName(), id,
                        (now - Jump::HopAt(resolveAt, p)).count());
                return false;
            }
            if (!HopInReach(reg, bot, id, resolveAt, now))
                return false;   // gone, or outside the sweep and it cannot be inside by then
            if (char const* why = HopBlocker(botAI, bot, st, now))
            {
                ++st.counters.hopsBlocked;
                if (cfg.debug)
                    LOG_INFO(kLog, "Bot {}: no hop for Jump {}: {}", bot->GetName(), id, why);
                return false;
            }

            Movement::MoveSpline const* ms = bot->movespline;
            float const speed = bot->GetSpeed(bot->IsWalking() ? MOVE_WALK : MOVE_RUN);
            HopAim const aim = AimHop(bot, st.input, d, speed, now);
            Jump::Speeds const& s = aim.speeds;
            float const x = aim.x;
            float const y = aim.y;
            uint32 const before = ms && ms->Initialized() ? ms->GetId() : 0;
            bot->GetMotionMaster()->MoveJump(x, y, aim.z, s.xy, s.z);
            bool const launched = ms && ms->Initialized() && !ms->Finalized() && ms->GetId() != before
                && bot->GetMotionMaster()->GetMotionSlotType(MOTION_SLOT_CONTROLLED) == EFFECT_MOTION_TYPE;
            HopNote note;
            note.splineId = launched ? ms->GetId() : 0;
            note.from = now;
            note.to = d.landAt;
            // Every Jump the hop covers: its own, and any other still ahead whose resolve tick comes before it lands
            // (two Jumps resolving together).
            std::vector<uint32> covered;
            for (BotTask const& t : st.viewInfo.tasks)
                if (t.role == BotTaskRole::Jumper && (t.mechanicId == id
                    || (t.from > now && t.from + kResolveTickSlack < d.landAt && !HopDone(st, t.mechanicId))))
                    covered.push_back(t.mechanicId);
            for (uint32 c : covered)
            {
                reg.NoteHop(c, bot->GetGUID(), note);
                if (!HopDone(st, c))
                    st.hopDoneFor.push_back(c);
            }
            st.nextHopAt = NextHopAt(reg, bot, st, now, cfg);
            if (!launched)
            {
                ++st.counters.hopsRefused;
                if (cfg.debug)
                    LOG_INFO(kLog, "Bot {}: the hop for Jump {} was refused (no spline)", bot->GetName(), id);
                return false;
            }
            ++st.counters.hops;
            st.hopFor = id;
            st.hopSplineId = note.splineId;
            st.hopUntil = d.landAt;
            Leaks::OwnSpline(st.leak, note.splineId, x, y);
            // An escape waits the hop out: its stuck clock and its ceiling move past the landing (the walk resumes
            // under the hop when it lands, or the move action sends it again).
            // F-2b (R-2-FW m-2): a hop along the walk gives up only the ground the corner clips off it.
            if (st.mode == MechanicBotMode::Escape)
            {
                st.stuckRef = PosOf(bot);
                st.stuckSince = std::max(st.stuckSince, d.landAt);
                if (st.escapeCeilingAt < Solver::kForever)
                    st.escapeCeilingAt += Jump::HopLostMs(d.duration, s.stepYd, speed);
            }
            if (aim.along)
                ++st.counters.hopsAlong;
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: hop for Jump {} ({}): {} ms, {:.1f} yd {}, apex {:.1f} yd, lands {} ms after "
                    "the resolve", bot->GetName(), id, IdList(covered), d.duration.count(), s.stepYd,
                    aim.along ? "along its walk" : "in place", s.apexYd, (d.landAt - resolveAt).count());
            return true;
        }

        // BM-B1 (hop links, MechanicLinks.h): a jump the escape cannot take. The plan's jumps go, and the escape solves
        // again at once (StepEscape): while the bot stays slowed, rooted or wet, its oracle offers it no links.
        void RefuseLinkHop(Player const* bot, MechanicBotState& st, Links::HopLink const& link, char const* why,
            BotConfig const& cfg)
        {
            ++st.counters.linkRefused;
            ClearLinkHops(st);
            st.linkReSolve = true;
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: no jump on link {}: {}", bot->GetName(), link.id, why);
        }

        // BM-B1 (hop links): the escape's jumps between rocks. On the take-off's rock the bot walks to the link's
        // approach (BotBrain::MoveTarget), runs the run-up to the take-off and jumps there at run speed (a MoveJump to
        // the landing in the controlled slot; its pets beside it jump too); true while the jump flies (the step ends,
        // like StepJump's hop, and BotBrain::Hopping keeps the move action off it). Landed on the link's rock: the
        // next jump, or the walk on to the target. A bot that cannot jump at the take-off (HopBlocker, slowed below
        // Links::SpeedOk, in the water) or that ends its jump off the landing rock solves again (RefuseLinkHop).
        bool StepLinkHop(PlayerbotAI* botAI, Player* bot, MechanicBotState& st, Milliseconds now,
            BotConfig const& cfg)
        {
            if (st.linkStage == kLinkAir)
            {
                Movement::MoveSpline const* ms = bot->movespline;
                bool const flying = st.linkSplineId && ms && ms->Initialized() && !ms->Finalized()
                    && ms->GetId() == st.linkSplineId && now <= st.linkUntil + kLinkSlack;
                if (flying)
                {
                    st.stuckRef = PosOf(bot);
                    st.stuckSince = now;
                    return true;
                }
                Links::HopLink const* link = PendingLink(st);
                Geo::Vec3 const pos = PosOf(bot);
                st.linkStage = kLinkApproach;
                st.linkSplineId = 0;
                st.escapeIssuedAt = Milliseconds(0);    // the move action sends the next leg at once
                st.escapeSentAt = Milliseconds(0);
                st.stuckRef = pos;
                st.stuckSince = now;
                if (link && Links::IslandOf(*st.linkMap, pos) == link->to)
                {
                    ++st.counters.linkLanded;
                    ++st.linkIdx;
                    if (cfg.debug)
                        LOG_INFO(kLog, "Bot {}: landed link {}", bot->GetName(), link->id);
                    return false;
                }
                if (link)
                    RefuseLinkHop(bot, st, *link, "it missed the landing", cfg);
                else
                    ClearLinkHops(st);
                return false;
            }
            Links::HopLink const* link = PendingLink(st);
            if (!link)
            {
                if (!st.linkHops.empty() && st.mode != MechanicBotMode::Escape)
                    ClearLinkHops(st);
                return false;
            }
            if (BotBrain::Hopping(bot, st, now))
                return false;   // a Jump's hop flies (StepJump): the run-up goes on once it lands
            if (BotSwims(bot))
            {
                RefuseLinkHop(bot, st, *link, "it is in the water", cfg);
                return false;
            }
            Geo::Vec3 const pos = PosOf(bot);
            if (st.linkStage == kLinkApproach)
            {
                if (Dist2d(pos, link->Approach()) > kLinkApproachYd && !Links::OnRunUp(*link, pos, kLinkApproachYd))
                    return false;
                st.linkStage = kLinkRunUp;
                st.escapeIssuedAt = Milliseconds(0);
                st.escapeSentAt = Milliseconds(0);
            }
            if (Dist2d(pos, link->takeoff) > Links::kTakeoffYd)
                return false;
            char const* why = HopBlocker(botAI, bot, st, now);
            if (!why && !Links::SpeedOk(*link, bot->GetSpeedRate(MOVE_RUN)))
                why = "it is slowed below run speed";
            if (!why && Links::IslandOf(*st.linkMap, pos) != link->from)
                why = "it is not on the take-off rock";
            if (why)
            {
                RefuseLinkHop(bot, st, *link, why, cfg);
                return false;
            }

            Links::JumpSpeeds const s = Links::SpeedsFor(*link, pos, bot->GetSpeed(MOVE_RUN));
            Movement::MoveSpline const* ms = bot->movespline;
            uint32 const before = ms && ms->Initialized() ? ms->GetId() : 0;
            bot->GetMotionMaster()->MoveJump(link->landing.x, link->landing.y, link->landing.z, s.xy, s.z);
            bool const launched = ms && ms->Initialized() && !ms->Finalized() && ms->GetId() != before
                && bot->GetMotionMaster()->GetMotionSlotType(MOTION_SLOT_CONTROLLED) == EFFECT_MOTION_TYPE;
            if (!launched)
            {
                RefuseLinkHop(bot, st, *link, "the jump was refused (no spline)", cfg);
                return false;
            }
            ++st.counters.linkHops;
            st.linkStage = kLinkAir;
            st.linkSplineId = ms->GetId();
            st.linkUntil = now + Milliseconds(s.flightMs);
            Leaks::OwnSpline(st.leak, st.linkSplineId, link->landing.x, link->landing.y);
            st.stuckRef = pos;
            st.stuckSince = st.linkUntil;
            if (st.escapeCeilingAt < Solver::kForever)
                st.escapeCeilingAt += Milliseconds(s.flightMs);
            // Its pets and guardians beside it on the take-off rock jump with it (a pet left behind would swim).
            for (Unit* u : bot->m_Controlled)
            {
                if (!u || !u->IsInWorld() || !u->IsAlive() || u->IsTotem() || u->IsInWater()
                    || u->HasUnitState(UNIT_STATE_ROOT | UNIT_STATE_STUNNED)
                    || u->GetMotionMaster()->GetMotionSlotType(MOTION_SLOT_CONTROLLED) != NULL_MOTION_TYPE
                    || Links::IslandOf(*st.linkMap, PosOf(u)) != link->from)
                    continue;
                Links::JumpSpeeds const ps = Links::SpeedsFor(*link, PosOf(u), u->GetSpeed(MOVE_RUN));
                u->GetMotionMaster()->MoveJump(link->landing.x, link->landing.y, link->landing.z, ps.xy, ps.z);
            }
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: jumps link {} ({:.1f} yd at {:.1f} yd/s, {} ms)", bot->GetName(), link->id,
                    link->JumpYd(), s.xy, s.flightMs);
            return true;
        }

        // Look-away: a facing that moved goes onto the board (allies plan against the cone at the reserved facing).
        void PublishLookAway(Registry& reg, Player* bot, MechanicBotState& st, Milliseconds now)
        {
            if (!st.lookOwed)
            {
                st.lookPublished = false;
                return;
            }
            if (st.viewInfo.tasks.empty())
                return;
            if (st.lookPublished && std::fabs(Geo::WrapPi(st.lookFacing - st.lookPublishedFacing))
                <= Geo::DegToRad(kRepublishFacingDeg))
                return;
            bool const planned = st.mode == MechanicBotMode::Escape || st.mode == MechanicBotMode::Hold
                || st.mode == MechanicBotMode::Freeze;
            Solver::Plan p;
            p.outcome = Solver::Outcome::Safe;
            p.target = planned ? st.plan.target : st.input.bot;
            p.hasFacing = true;
            p.facing = st.lookFacing;
            PublishReservations(reg, bot, st.viewInfo, p, now);
            st.reserved = true;
            st.lookPublished = true;
            st.lookPublishedFacing = st.lookFacing;
        }
    }

    char const* ModeName(MechanicBotMode mode)
    {
        switch (mode)
        {
            case MechanicBotMode::Idle:
                return "idle";
            case MechanicBotMode::Watch:
                return "watch";
            case MechanicBotMode::Escape:
                return "escape";
            case MechanicBotMode::Hold:
                return "hold";
            case MechanicBotMode::Freeze:
                return "freeze";
        }
        return "?";
    }

    void MechanicBotState::Reset()
    {
        MechanicBotCounters keptCounters = std::move(counters);
        CostStats keptCost = std::move(cost);
        bool const keptAvoidAoe = avoidAoeByGate;
        *this = MechanicBotState();
        counters = std::move(keptCounters);
        cost = std::move(keptCost);
        avoidAoeByGate = keptAvoidAoe;
    }

    MechanicBotState* BotBrain::StateOf(PlayerbotAI* botAI)
    {
        if (!botAI)
            return nullptr;
        AiObjectContext* context = botAI->GetAiObjectContext();
        if (!context)
            return nullptr;
        Value<MechanicBotState&>* value = context->GetValue<MechanicBotState&>("boss mechanic state");
        return value ? &value->RefGet() : nullptr;
    }

    void BotBrain::Update(PlayerbotAI* botAI, MechanicBotState& st, Milliseconds now)
    {
        if (st.brainRan && st.lastBrainAt == now)
            return;
        st.brainRan = true;
        st.lastBrainAt = now;
        // WP-F2 (R2 m-2): the delay from the waker's wake to this step, for the fast tick's lead.
        if (st.wakeAt > Milliseconds(0) && now > st.wakeAt)
        {
            st.wakeLeadMs = LockRules::NextWakeLead(st.wakeLeadMs, (now - st.wakeAt).count());
            st.wakeAt = Milliseconds(0);
        }

        Player* bot = botAI ? botAI->GetBot() : nullptr;
        if (!bot || !bot->IsInWorld() || !bot->GetMap())
        {
            ToIdle(st);
            return;
        }
        BrainTimer const timer(st, bot);
        // No negative cache (STAGE-M2-REVIEW m4): Get is one DataMap look-up, and a cached "no registry" delayed
        // the first mechanic of every map by up to its lifetime.
        Registry* reg = Registry::Get(bot->GetMap());
        if (!bot->IsAlive())
        {
            DropBoard(reg, bot, st);
            ToIdle(st);
            return;
        }
        if (!reg)
        {
            st.viewValid = false;
            st.reserved = false;
            ToIdle(st);
            return;
        }

        BotConfig const& cfg = GetConfig().bots;
        // BM-B1: the map's hop links (a static table; none when BossMechanics.Bots.Links.Enable is 0).
        st.linkMap = cfg.linksEnable ? Links::ForMap(bot->GetMapId()) : nullptr;
        ViewCtx ctx(bot, st, *reg, now, cfg);
        RefreshView(bot, st, *reg, now, cfg, ctx);
        Solver::Input& in = st.input;
        // M5 CD: relevance is judged on the full horizon (a bot walking in stays in Watch, its walk-in kept); the
        // walk-in's cap is applied after it (ApplyWalkInHorizon below).
        in.params.horizon = Milliseconds(cfg.horizonMs);
        if (st.reserved && st.viewInfo.tasks.empty())
            DropBoard(reg, bot, st);
        BotRole::UpdateFrontalSources(bot, *reg, st, cfg, now);
        // Gnomeregan BM-G: the move cost (Static) and the preferred band, from the active descriptor.
        ReadMoveCost(*reg, bot, st);
        // Blackrock Depths WP-DS: strict bounds bind the bot (its owner fights it): Watch keeps its spot and its stock
        // motions inside them.
        // STAGE-HEALER-RANGE: a healer whose tank is past reach (or who walks back in) is relevant with no mechanic
        // live; the walk-back flag ends with its Escape (arrived: Hold; released: Watch).
        if (st.mode != MechanicBotMode::Escape)
            st.reachWalk = false;
        bool const relevant = AnyRelevant(in) || AnyTask(st, now) || now <= st.freezeUntil
            || (cfg.tankFacingEnable && !st.frontalSources.empty()) || DropSpot::AnyStrict(in.bounds)
            || LockRules::HealerReachRelevant(BotRole::HealerTankYd(bot), BotRole::HealerReachYd(), st.reachWalk)
            || st.moveCost || st.rangeBand.present;
        if (!relevant)
        {
            DropBoard(reg, bot, st);
            ToIdle(st);
            return;
        }
        in.role = BotRole::RoleBandOf(botAI, bot, cfg);
        // Gnomeregan BM-G: the preferred band replaces a ranged bot's role band; a move cost scores the shortest way
        // out (Solver::Input::moveCost).
        if (st.rangeBand.present)
            in.role = st.rangeBand;
        in.moveCost = st.moveCost;
        ApplyWalkInHorizon(st, now, cfg);
        // M5 CD (C5): the stranding clock's reference, then this step's verdict (the clock, the strand route below).
        if (!OutOfMeleeRange(bot, in.role, in.bot) || st.lastInRangeAt == Milliseconds(0))
            st.lastInRangeAt = now;
        // Round 3 (HEROIC-3 fix 2): the ranged and healer clock (a descriptor's preferred band has its own walk).
        if (st.rangeBand.present || !OutOfCastRange(bot, in.role, in.bot) || st.lastInReachAt == Milliseconds(0))
            st.lastInReachAt = now;
        bool const stranded = StrandedNow(botAI, bot, st, now, cfg);
        TickBandClock(bot, st, now, stranded);
        // WP-F2: in reach of its target (or with no melee band) ends a run of chase refusals and a blocked band.
        if (!OutOfMeleeBand(bot, in.role, in.bot))
        {
            LockRules::ChaseInReach(st.chase);
            st.bandBlockedUntil = Milliseconds(0);
            st.bandBlockedBy = 0;
        }
        BotRole::FillSightReach(bot, cfg, in);
        BotRole::FillPark(bot, *reg, st, cfg, now, in);
        st.tankWarning = HasRole(st, BotTaskRole::Tank, now);
        // BM-B1: an escape's link jump launches here (before a Jump's hop, which would cut it); while it flies the
        // step ends the same way.
        if (StepLinkHop(botAI, bot, st, now, cfg))
        {
            st.leaveBy = now;
            return;
        }
        // Stratholme X3: a due hop launches here; while it flies the step ends (nothing may cut it, the lock lets
        // nothing run) and the mode stays as it was.
        if (StepJump(*reg, botAI, bot, st, now, cfg))
        {
            st.leaveBy = now;
            return;
        }
        if (StepFreeze(*reg, botAI, bot, st, now, cfg))
        {
            st.leaveBy = Solver::kForever;     // frozen: nothing to leave for (decision §7.4)
            BotFacing::UpdateLookAway(bot, st, now);
            PublishLookAway(*reg, bot, st, now);
            BreakMoverAuras(bot, st, cfg);
            return;
        }
        // A hop moves the bot, which stops a cast: a cast must end before the next one starts (X3).
        st.leaveBy = std::min(LeaveByAll(in), st.nextHopAt);
        if (st.mode != MechanicBotMode::Hold || st.plan.outcome != Solver::Outcome::NoPath)
            st.noWayOutSince = Milliseconds(0);
        else if (NowhereToGo(st, now))
            st.leaveBy = std::min(now + kNowhereCastMax, st.nextHopAt);

        // Scarlet Monastery F6: a facing hold that starts while the tank walks round its source stops the walk too.
        if (st.refacing && st.mode == MechanicBotMode::Escape && !st.tankWarning && RefacingHeld(*reg, st, now))
        {
            std::vector<uint32> ids;
            Milliseconds const until = std::max(TaskHoldUntil(st, now, &ids), now + kMinMotionHold);
            HoldForTasks(st, now, until, std::move(ids));
            st.refacing = false;
            ++st.counters.refacingStops;
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: a facing hold started, the re-facing walk stops here", bot->GetName());
            BotFacing::UpdateLookAway(bot, st, now);
            PublishLookAway(*reg, bot, st, now);
            BreakMoverAuras(bot, st, cfg);
            return;
        }
        // Decision §7.5 (STAGE-M3-R-REPORT M-2): a Frontal warning started while the tank walks round its source to
        // turn it: stop on the spot and hold, so the boss does not turn during the warning. The hold action stops the
        // spline. A Zone the tank is not exempt from still makes it move (the hold re-checks its spot).
        if (st.tankWarning && st.refacing && st.mode == MechanicBotMode::Escape)
        {
            std::vector<uint32> ids;
            Milliseconds const until = std::max(TaskHoldUntil(st, now, &ids), now + kMinMotionHold);
            HoldForTasks(st, now, until, std::move(ids));
            st.refacing = false;
            ++st.counters.refacingStops;
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: a Frontal warning started, the re-facing walk stops here", bot->GetName());
            BotFacing::UpdateLookAway(bot, st, now);
            PublishLookAway(*reg, bot, st, now);
            BreakMoverAuras(bot, st, cfg);
            return;
        }

        // Scarlet Monastery F-4a (Ironspine's Glare, Gaze/9 on melee): the bot's own walk stops once a look window is
        // owed and holds for it (the hold faces away); a spline turns the bot along its path, into the source.
        if (st.ownWalk && st.mode == MechanicBotMode::Escape
            && OwnWalkVerdict(st, now, true) == Gaze::OwnWalk::Stop)
        {
            std::vector<uint32> ids;
            Milliseconds const until = std::max(TaskHoldUntil(st, now, &ids), now + kMinMotionHold);
            HoldForTasks(st, now, until, std::move(ids));
            st.ownWalk = false;
            ++st.counters.lookWalkStops;
            if (cfg.debug)
                LOG_INFO(kLog, "Bot {}: a look window opened, its own walk stops here", bot->GetName());
            BotFacing::UpdateLookAway(bot, st, now);
            PublishLookAway(*reg, bot, st, now);
            BreakMoverAuras(bot, st, cfg);
            return;
        }

        // Scarlet Monastery F-5 (Gaze/9 at the 72 s glare, whose window holds the rot's growth): a hazard's escape
        // heading into a gaze's arc inside the window stops once its spot is safe until the hold ends, and holds
        // facing away; the hold re-checks the spot, and the brain solves on from there after the window.
        if (st.mode == MechanicBotMode::Escape && !st.ownWalk && !st.refacing && !st.viewInfo.gazes.empty())
        {
            std::vector<uint32> ids;
            Milliseconds const until = std::max(TaskHoldUntil(st, now, &ids), now + kMinMotionHold);
            if (EscapeLookStopWanted(bot, st, now, until, cfg))
            {
                HoldForTasks(st, now, until, std::move(ids));
                ++st.counters.lookEscapeStops;
                if (cfg.debug)
                    LOG_INFO(kLog, "Bot {}: a look window is owed and its spot is safe, the escape stops here",
                        bot->GetName());
                BotFacing::UpdateLookAway(bot, st, now);
                PublishLookAway(*reg, bot, st, now);
                BreakMoverAuras(bot, st, cfg);
                return;
            }
        }

        // M5 CD (C5): a stranded bot asks the route search for a clear ring point (it runs just below). F-4a: a bot
        // refused its chase with only points inside the ring clear routes in to one; neither starts while a look
        // window is owed or near (Gaze::OwnWalkAt).
        bool const ownRouteFree = !st.moveCost && cfg.routeEnable && !st.routePending
            && st.mode != MechanicBotMode::Escape
            && now - st.lastRouteAt >= Milliseconds(cfg.routeRetryMs);
        Geo::Vec3 innerGoal;
        bool const innerChase = !stranded && ownRouteFree && ChaseInnerWanted(botAI, bot, st, now)
            && ChaseInnerGoal(st, now, innerGoal);
        // Round 3 (HEROIC-3 fix 2): a ranged or healer bot out of cast range routes back into it.
        Geo::Vec3 rangeGoal;
        bool const rangeStrand = !stranded && !innerChase && ownRouteFree
            && RangeStrandGoal(botAI, bot, st, now, cfg, rangeGoal);
        // SM HEROIC-1 fix 3: a held bot walks into sight of its unseen focus pick (the focus action's ask).
        Geo::Vec3 sightGoal;
        bool const sightWalk = !stranded && !innerChase && !rangeStrand && ownRouteFree
            && SightGoal(botAI, st, now, sightGoal);
        if (!ownRouteFree)
            st.sightAskAt = Milliseconds(0);    // asked while a route ran or was due: dropped, the action asks again
        if ((stranded || innerChase || rangeStrand || sightWalk) && ownRouteFree)
        {
            bool const deferred = OwnWalkVerdict(st, now, false) != Gaze::OwnWalk::Go;
            if (deferred && !st.ownWalkDeferred)
            {
                ++st.counters.lookWalkStops;
                if (cfg.debug)
                    LOG_INFO(kLog, "Bot {}: a look window is owed or near, its own walk waits", bot->GetName());
            }
            st.ownWalkDeferred = deferred;
            if (!deferred && stranded)
                StepStrandRoute(bot, st, now, cfg);
            else if (!deferred && innerChase)
                StepChaseInnerRoute(bot, st, innerGoal, now, cfg);
            else if (!deferred && rangeStrand)
                StepRangeRoute(bot, st, rangeGoal, now, cfg);
            else if (!deferred)
                StepSightRoute(bot, st, sightGoal, now, cfg);
        }
        else
            st.ownWalkDeferred = false;

        // §3.8 route search: a brain step after the failed re-route, never the same one. A route that was due and
        // took its budget unit ends the step whatever it found (never a route and a solve in one step,
        // STAGE-M3-R-REPORT m-2).
        if (st.routePending && now > st.routeAskedAt)
        {
            st.routePending = false;
            bool const own = st.ownRouteAsked;
            st.ownRouteAsked = false;
            // Gnomeregan BM-G: a route back to a stock motion is an optional walk.
            bool const due = !st.moveCost && st.mode == MechanicBotMode::Hold && cfg.routeEnable
                && now - st.lastRouteAt >= Milliseconds(cfg.routeRetryMs)
                && !BotBrain::Released(botAI, st, now)
                && Solver::PointSafe(in, st.routeGoal, now, now + in.params.horizon);
            if (due && TakeBudget(bot, now))
            {
                if (RunRoute(bot, st, now, cfg, own))
                    st.ownWalk = own;
                BotFacing::UpdateLookAway(bot, st, now);
                PublishLookAway(*reg, bot, st, now);
                BreakMoverAuras(bot, st, cfg);
                return;
            }
        }

        // M4 WP-Q (G2): the region route a Fallback asked for, on a later step, Route.RetryMs apart, one budget unit,
        // while the bot still walks or holds that Fallback; like the route search, never with a solve in one step.
        // The request stays pending while the Fallback still breaks its region and only the retry clock or the
        // budget is not there yet (STAGE-M4-R-REPORT m-4: it used to be dropped then, with no retry).
        if (st.regionRoutePending && now > st.regionRouteAskedAt)
        {
            bool const fallback = st.plan.outcome == Solver::Outcome::Fallback
                || st.plan.outcome == Solver::Outcome::NoPath;
            // Stratholme X1: a soft detour while the bot still walks the Move that crossed (not a region route yet).
            bool const softMove = st.softDetour && !st.regionRoute && st.mode == MechanicBotMode::Escape
                && (st.plan.outcome == Solver::Outcome::Move || st.plan.outcome == Solver::Outcome::GraceMove);
            bool const wanted = cfg.routeEnable && ((fallback && st.plan.violated > 0) || softMove)
                && (st.mode == MechanicBotMode::Escape || st.mode == MechanicBotMode::Hold)
                && !BotBrain::Released(botAI, st, now);
            // A continuation (the next goal of the last search) waits for no retry clock.
            bool const due = st.regionRouteGoal > 0 || now - st.lastRegionRouteAt >= Milliseconds(cfg.routeRetryMs);
            if (!wanted)
            {
                st.regionRoutePending = false;
                st.regionRouteGoal = 0;
            }
            else if (due && TakeBudget(bot, now))
            {
                st.regionRoutePending = false;
                RunRegionRoute(*reg, bot, st, now, cfg);
                BotFacing::UpdateLookAway(bot, st, now);
                PublishLookAway(*reg, bot, st, now);
                BreakMoverAuras(bot, st, cfg);
                return;
            }
        }

        // Gnomeregan BM-G: under a move cost an escape stops at the first safe spot, and a foreign motion stops.
        if (StepMoveCost(botAI, bot, st, now, cfg))
        {
            BotFacing::UpdateLookAway(bot, st, now);
            PublishLookAway(*reg, bot, st, now);
            BreakMoverAuras(bot, st, cfg);
            return;
        }

        switch (st.mode)
        {
            case MechanicBotMode::Idle:
            case MechanicBotMode::Watch:
            case MechanicBotMode::Freeze:
                StepWatch(*reg, botAI, bot, st, now, cfg, ctx);
                break;
            case MechanicBotMode::Escape:
                StepEscape(*reg, botAI, bot, st, now, cfg, ctx);
                break;
            case MechanicBotMode::Hold:
                StepHold(*reg, botAI, bot, st, now, cfg, ctx);
                break;
        }
        BotFacing::UpdateLookAway(bot, st, now);
        PublishLookAway(*reg, bot, st, now);
        BreakMoverAuras(bot, st, cfg);
    }

    bool BotBrain::EndPullOnWake(PlayerbotAI* botAI, MechanicBotState& st)
    {
        if (st.mode == MechanicBotMode::Idle || st.pullEndChecked || !botAI)
            return false;
        st.pullEndChecked = true;
        // PullMultiplier's own test: it zeroes our actions only while the pull has a target and is pending or begun.
        PullStrategy const* pull = PullStrategy::Get(botAI);
        if (!pull || !pull->HasTarget() || (!pull->IsPullPendingToStart() && !pull->HasPullStarted()))
            return false;
        // `pull end` is on PullMultiplier's allow list, restores the pet's react state and clears the pull position.
        if (!botAI->DoSpecificAction("pull end", Event(), true))
            return false;
        ++st.counters.pullsEnded;
        if (GetConfig().bots.debug)
            if (Player const* bot = botAI->GetBot())
                LOG_INFO(kLog, "Bot {}: a mechanic began during its pull; the pull ended", bot->GetName());
        return true;
    }

    Milliseconds BotBrain::CastLeaveBy(PlayerbotAI* botAI, MechanicBotState& st, Registry const& reg,
        Milliseconds now)
    {
        Player* bot = botAI ? botAI->GetBot() : nullptr;
        if (!bot || !bot->IsInWorld() || !bot->IsAlive())
            return Solver::kForever;
        // Idle and nothing changed: the bot was not threatened before the cast and still is not.
        bool const idleUnchanged = st.mode == MechanicBotMode::Idle && st.viewValid
            && reg.Revision() == st.seenRevision && now < st.nextPerceptionAt
            && now - st.lastViewAt < kIdleViewRefresh;
        if (idleUnchanged)
            return Solver::kForever;

        BrainTimer const timer(st, bot);
        BotConfig const& cfg = GetConfig().bots;
        ViewCtx ctx(bot, st, reg, now, cfg);
        RefreshView(bot, st, reg, now, cfg, ctx);
        ApplyWalkInHorizon(st, now, cfg);
        BotFacing::UpdateLookAway(bot, st, now);
        if (!AnyRelevant(st.input) && !AnyTask(st, now))
            return Solver::kForever;
        // Frozen (or about to be): the bot cannot leave anyway, and casting is what it may do (decision §7.4).
        Solver::Input const& in = st.input;
        bool const frozen = st.mode == MechanicBotMode::Freeze
            || (in.freeze.present && now >= in.freeze.from - in.freeze.settle && now <= in.freeze.to);
        // X3: a cast must end before the next hop starts (the hop would stop it; a frozen bot does not hop).
        st.leaveBy = frozen ? Solver::kForever : std::min(NowhereToGo(st, now) ? Solver::kForever
            : LeaveByAll(st.input), NextHopAt(reg, bot, st, now, cfg));
        // Something matters now: keep the waker's fast tick going once the cast ends.
        if (st.mode == MechanicBotMode::Idle)
            st.mode = MechanicBotMode::Watch;
        return st.leaveBy;
    }

    void BotBrain::LogParks(Player* bot, MechanicBotState& st, Registry const& reg, Milliseconds now,
        uint32 castSpell)
    {
        BotConfig const& cfg = GetConfig().bots;
        if (!cfg.debug || !bot || now - st.parkLogAt < kParkLogEvery)
            return;
        st.parkLogAt = now;
        Geo::Vec3 const at = PosOf(bot);
        reg.ForEachActive(now, [&](ActiveMechanic const& m)
        {
            if (!m.park)
                return;
            Unit const* parked = ObjectAccessor::GetUnit(*bot, m.ParkedUnit());
            if (!parked || !parked->IsAlive())
                return;
            // The parker is whoever the unit is on (FillPark), the eligibility only says who sees the circle as ground
            // to avoid: an off tank's Park for Role::Tank does not take him, since that role is the owner's victim.
            if (!(bot->GetVictim() == parked && parked->GetVictim() == bot) && !reg.IsEligible(m, bot))
                return;
            Geo::Pose pose;
            Shape const shape = reg.EffectiveShape(m, pose);
            Geo::Vec3 const boss = PosOf(parked);
            float const edge = Solver::SignedDistance(shape, pose, boss);
            if (edge <= -cfg.parkDepthYd)
                return;     // met: the parked unit stands in the zone
            char const* why = "ok";
            if (bot->GetVictim() != parked)
                why = "bot-victim";     // the bot fights something else: the Park is not in its view
            else if (parked->GetVictim() != bot)
                why = "boss-victim";
            else if (auto it = st.parkSince.find(m.id);
                it != st.parkSince.end() && now - it->second > Milliseconds(cfg.parkHoldCapMs))
                why = "capped";
            bool const filled = st.parking && st.input.park.present && st.input.park.zone.id == m.id;
            LOG_INFO(kLog, "Bot {}: park {} unmet: filled {} ({}), boss {:.1f} yd from its center (edge {:.1f}), "
                "bot {:.1f} yd, cast {}, mode {}{}, last {} {:.1f} yd {} ms ago", bot->GetName(), m.id,
                filled ? 1 : 0, why, Geo::Dist2d(boss.x, boss.y, pose.x, pose.y), edge,
                Geo::Dist2d(at.x, at.y, pose.x, pose.y), castSpell, ModeName(st.mode),
                now < st.releaseUntil ? " (released)" : "", OutcomeName(st.plan.outcome),
                Geo::Dist2d(at.x, at.y, st.plan.target.x, st.plan.target.y),
                st.lastSolveAt > Milliseconds(0) ? (now - st.lastSolveAt).count() : -1);
        });
    }

    bool BotBrain::Released(PlayerbotAI* botAI, MechanicBotState& st, Milliseconds now)
    {
        if (now >= st.releaseUntil)
            return false;
        if (st.releaseForRoot && botAI && botAI->CanMove())
        {
            st.releaseUntil = Milliseconds(0);
            st.releaseForRoot = false;
            return false;
        }
        return true;
    }

    uint32 BotBrain::TakeMapBrainUs(uint32 mapId, uint32 instanceId)
    {
        auto it = tMapBrainUs.find(MapBrainKey(mapId, instanceId));
        if (it == tMapBrainUs.end())
            return 0;
        uint64 const us = it->second;
        tMapBrainUs.erase(it);
        return static_cast<uint32>(std::min<uint64>(us, std::numeric_limits<uint32>::max()));
    }

    bool BotBrain::TankOwned(MechanicBotState const& st)
    {
        return GetConfig().bots.tankFacingEnable && !st.frontalSources.empty();
    }

    bool BotBrain::HasForeignMotion(Player const* bot)
    {
        if (!bot)
            return false;
        if (bot->movespline && bot->movespline->Initialized() && !bot->movespline->Finalized())
            return true;
        return bot->GetMotionMaster()->GetMotionSlotType(MOTION_SLOT_ACTIVE) != NULL_MOTION_TYPE;
    }

    bool BotBrain::Hopping(Player const* bot, MechanicBotState const& st, Milliseconds now)
    {
        if (!bot)
            return false;
        Movement::MoveSpline const* ms = bot->movespline;
        if (!ms || !ms->Initialized() || ms->Finalized())
            return false;
        // A Jump's hop (StepJump), or BM-B1 a link jump (StepLinkHop).
        if (st.hopFor && st.hopSplineId && now <= st.hopUntil + kHopSlack && ms->GetId() == st.hopSplineId)
            return true;
        return st.linkStage == kLinkAir && st.linkSplineId && now <= st.linkUntil + kLinkSlack
            && ms->GetId() == st.linkSplineId;
    }

    Unit* BotBrain::FacingTarget(Player* bot)
    {
        if (!bot || !bot->IsInCombat())
            return nullptr;
        Unit* victim = bot->GetVictim();
        return victim && victim->IsInWorld() && victim->GetMap() == bot->GetMap() ? victim : nullptr;
    }

    Geo::Vec3 BotBrain::MoveTarget(MechanicBotState const& st)
    {
        // BM-B1: a link jump ahead: its approach, then (on the run-up) its take-off.
        if (Links::HopLink const* link = PendingLink(st))
            return st.linkStage == kLinkApproach ? link->Approach() : link->takeoff;
        if (st.plan.waypoints.empty())
            return st.plan.target;
        return st.plan.waypoints[std::min(st.waypointIdx, st.plan.waypoints.size() - 1)];
    }
}

#endif
