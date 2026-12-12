/*
 * mod-boss-mechanics: the per-map registry, scheduler and ledger (STAGE-M1-HANDOFF §3.3-3.6).
 *
 * Reentrancy: Tick runs callbacks (onHit, onResolve, onFailure) and spell casts while iterating the mechanics. A
 * callback may Add (std::map insertion keeps iterators valid), Cancel/Detonate (flags only) or EndEncounter (deferred
 * to the end of the tick while _ticking). Only Tick and FinishEncounter erase, and never inside the iteration.
 */

#include "MechanicRegistry.h"
#include "BossMechanicsConfig.h"
#include "Containers.h"
#include "Creature.h"
#include "EngineBridge.h"
#include "GameObject.h"
#include "GameTime.h"
#include "InstanceScript.h"
#include "Log.h"
#include "Map.h"
#include "MechanicProviders.h"
#include "MechanicTauntSwap.h"
#include "MoveSpline.h"
#include "ObjectAccessor.h"
#include "Pet.h"
#include "Player.h"
#include "TemporarySummon.h"
#include "Unit.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

namespace BossMechanics
{
    namespace
    {
        EngineBridge* sBridge = nullptr;
        std::atomic<bool> sWarnedNoBridge{ false };
        std::atomic<FailureSinkFn> sFailureSink{ nullptr };     // M4: set once by the sim, read on the map threads

        Geo::Vec3 ToVec(Position const& p)
        {
            return { p.GetPositionX(), p.GetPositionY(), p.GetPositionZ() };
        }

        Geo::Pose ToPose(Position const& p)
        {
            return { p.GetPositionX(), p.GetPositionY(), p.GetPositionZ(), p.GetOrientation() };
        }

        ResolveResult BaseResult(ActiveMechanic const& m, uint32 pass)
        {
            ResolveResult r;
            r.mechanicId = m.id;
            r.tag = m.tag;
            r.kind = m.kind;
            r.pass = pass;
            return r;
        }

        void WarnNoBridge()
        {
            if (!sWarnedNoBridge.exchange(true))
                LOG_ERROR("module.bossmechanics", "mod-boss-mechanics: no engine bridge installed; markers and "
                    "resolve casts are skipped");
        }

        // A lasting mechanic's next pass (Judge::TakePass on its Persist state): true and `pass` when one is due now.
        bool TakePersistPass(ActiveMechanic& m, Milliseconds now, uint32& pass)
        {
            Persist& p = *m.persist;
            Judge::PassClock clock{ p.nextTick, p.until, p.tick, p.ticks };
            bool const due = Judge::TakePass(clock, now, m.detonateRequested, m.resolved, Registry::kForever, pass);
            p.nextTick = clock.nextTick;
            p.ticks = clock.ticks;
            return due;
        }

        // Reservation fields other bots plan against (B10): a re-reserve that changes none of them only moves `until`.
        bool SameReservation(Reservation const& a, Reservation const& b)
        {
            constexpr float kPointEpsYd = 0.1f;
            constexpr float kFacingEpsRad = 0.02f;
            return a.point.GetExactDist2d(b.point) <= kPointEpsYd
                && std::fabs(Geo::WrapPi(a.facing - b.facing)) <= kFacingEpsRad && a.slot == b.slot
                && a.claim == b.claim;
        }
    }

    ProjectileParams ProjectileParamsOf(ActiveMechanic const& m)
    {
        ProjectileParams p;
        if (!m.projectile)
            return p;
        p.length = m.shape.length;
        p.speed = m.projectile->speed;
        p.halfLength = m.projectile->halfLength > 0.f ? m.projectile->halfLength : m.shape.width * 0.5f;
        p.outAndBack = m.projectile->outAndBack;
        p.pause = m.projectile->returnPause;
        p.start = m.projectile->start;
        return p;
    }

    void SetEngineBridge(EngineBridge* bridge)
    {
        sBridge = bridge;
    }

    void SetFailureSink(FailureSinkFn fn)
    {
        sFailureSink.store(fn, std::memory_order_release);
    }

    EngineBridge* GetEngineBridge()
    {
        return sBridge;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Names
    // ----------------------------------------------------------------------------------------------------------------
    Family FamilyOf(Kind kind)
    {
        switch (kind)
        {
            case Kind::Stack:
            case Kind::Soak:
            case Kind::Spot:
                return Family::GetIn;
            default:
                return Family::GetOut;
        }
    }

    char const* KindName(Kind kind)
    {
        switch (kind)
        {
            case Kind::Zone: return "Zone";
            case Kind::Frontal: return "Frontal";
            case Kind::Spread: return "Spread";
            case Kind::RunOut: return "RunOut";
            case Kind::Stack: return "Stack";
            case Kind::Soak: return "Soak";
            case Kind::Bait: return "Bait";
            case Kind::HoldStill: return "HoldStill";
            case Kind::Spot: return "Spot";
            case Kind::Jump: return "Jump";
            case Kind::Hide: return "Hide";
            case Kind::Gaze: return "Gaze";
            case Kind::Quiet: return "Quiet";
            case Kind::Search: return "Search";
            case Kind::Screen: return "Screen";
            case Kind::Pools: return "Pools";
        }
        return "?";
    }

    char const* ShapeName(ShapeType type)
    {
        switch (type)
        {
            case ShapeType::Circle: return "circle";
            case ShapeType::Donut: return "donut";
            case ShapeType::Cone: return "cone";
            case ShapeType::Line: return "line";
        }
        return "?";
    }

    char const* ColorName(Color color)
    {
        switch (color)
        {
            case Color::Red: return "red";
            case Color::Yellow: return "yellow";
            case Color::Blue: return "blue";
            case Color::Purple: return "purple";
            case Color::Orange: return "orange";
            case Color::Green: return "green";
            case Color::Teal: return "teal";
            case Color::White: return "white";
            case Color::Black: return "black";
        }
        return "?";
    }

    char const* FailureTypeName(FailureEvent::Type type)
    {
        switch (type)
        {
            case FailureEvent::Type::Hit: return "Hit";
            case FailureEvent::Type::MissedSoak: return "MissedSoak";
            case FailureEvent::Type::MissedStack: return "MissedStack";
            case FailureEvent::Type::MissedBait: return "MissedBait";
            case FailureEvent::Type::Moved: return "Moved";
            case FailureEvent::Type::OffSpot: return "OffSpot";
            case FailureEvent::Type::Acted: return "Acted";
            case FailureEvent::Type::NotFound: return "NotFound";
        }
        return "?";
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Small types
    // ----------------------------------------------------------------------------------------------------------------
    Anchor::Anchor(Position const& p) : type(Type::Point), point(p) { }

    Anchor::Anchor(::Unit const* u)
    {
        if (!u)
            return;
        type = Type::Unit;
        unit = u->GetGUID();
        point = u->GetPosition();
    }

    float ResolveContext::SearchRadius(float casterX, float casterY, float casterZ) const
    {
        return ResolveSearchRadius(shape, pose, casterX, casterY, casterZ);
    }

    Frame RoomFrame::ToFrame() const
    {
        Frame f;
        f.x = origin.GetPositionX();
        f.y = origin.GetPositionY();
        f.z = origin.GetPositionZ();
        f.angle = angle;
        f.sizeX = sizeX;
        f.sizeY = sizeY;
        return f;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Registry: storage
    // ----------------------------------------------------------------------------------------------------------------
    Registry* Registry::Get(Map const* map)
    {
        // DataMap looks up by std::string: build the key once, not per call (bots read this every tick).
        static std::string const key(kKey);
        return map ? map->CustomData.Get<Registry>(key) : nullptr;
    }

    Registry& Registry::GetOrCreate(Map* map)
    {
        if (Registry* r = Get(map))
            return *r;
        Registry* r = new Registry(map);
        map->CustomData.Set(kKey, r);
        return *r;
    }

    ActiveMechanic const* Registry::Find(uint32 id) const
    {
        auto it = _mechanics.find(id);
        return it != _mechanics.end() ? &it->second : nullptr;
    }

    ActiveMechanic* Registry::FindMutable(uint32 id)
    {
        auto it = _mechanics.find(id);
        return it != _mechanics.end() ? &it->second : nullptr;
    }

    LaneSet const* Registry::FindLaneSet(uint32 id) const
    {
        auto it = _laneSets.find(id);
        return it != _laneSets.end() ? &it->second : nullptr;
    }

    LaneSet* Registry::FindLaneSetMutable(uint32 id)
    {
        auto it = _laneSets.find(id);
        return it != _laneSets.end() ? &it->second : nullptr;
    }

    Encounter const* Registry::FindEncounter(ObjectGuid owner) const
    {
        auto it = _encounters.find(owner);
        return it != _encounters.end() ? &it->second : nullptr;
    }

    Encounter* Registry::FindEncounterMutable(ObjectGuid owner)
    {
        auto it = _encounters.find(owner);
        return it != _encounters.end() ? &it->second : nullptr;
    }

    LaneSet& Registry::AddLaneSet(ObjectGuid owner, RoomFrame const& frame)
    {
        uint32 const id = _nextLaneSetId++;
        LaneSet& ls = _laneSets[id];
        ls.id = id;
        ls.owner = owner;
        ls.frame = frame;
        BumpRevision();
        return ls;
    }

    Color Registry::DefaultColor(Encounter const& e, Family f) const
    {
        return f == Family::GetIn ? e.getIn : e.getOut;
    }

    Encounter& Registry::BeginEncounter(ObjectGuid owner, EncounterOptions const* opt)
    {
        auto [it, inserted] = _encounters.try_emplace(owner);
        Encounter& e = it->second;
        if (inserted)
        {
            e.owner = owner;
            e.traceBeginMs = GameTime::GetGameTimeMS().count();
            uint32 const traceS = HealthTraceIntervalS();
            e.traceNextMs = HpTrace::FirstDue(e.traceBeginMs, (traceS ? traceS : HpTrace::kDefaultIntervalS) * 1000);
            BumpRevision();
            if (traceS && TraceableOwner(FindUnit(owner)))
            {
                e.traceBegun = true;
                TraceHealth(e, HpTrace::Event::Begin, e.traceBeginMs);
            }
        }
        if (opt)
        {
            e.getOut = opt->getOut;
            e.getIn = opt->getIn;
            e.crossLanes = opt->crossLanes;
            e.cells = opt->cells;
            if (opt->bossStateId)
            {
                e.bossStateId = *opt->bossStateId;
                e.hasBossStateId = true;
            }
        }
        return e;
    }

    ActiveMechanic* Registry::Add(ActiveMechanic m)
    {
        ModuleConfig const& cfg = GetConfig();
        if (!cfg.enable)
            return nullptr;
        if (_mechanics.size() >= cfg.maxActivePerMap)
        {
            LOG_WARN("module.bossmechanics", "Map {} instance {}: {} mechanics active (BossMechanics.MaxActivePerMap); "
                "refusing a {} from {}", _map->GetId(), _map->GetInstanceId(), _mechanics.size(), KindName(m.kind),
                m.owner.ToString());
            return nullptr;
        }
        Encounter& e = BeginEncounter(m.owner);
        if (e.ending)
            return nullptr;

        m.id = _nextId++;
        m.family = FamilyOf(m.kind);
        m.color = DefaultColor(e, m.family);
        m.lastPose = ToPose(m.anchor.point);
        m.lastPose = AnchorPose(m);
        uint32 const id = m.id;
        BumpRevision();
        return &_mechanics.emplace(id, std::move(m)).first->second;
    }

    void Registry::FinalizeTiming(ActiveMechanic& m)
    {
        BumpRevision();
        if (m.mine)
        {
            m.mine->armAt = m.resolveAt;
            m.expireAt = m.mine->lifetime > Milliseconds(0) ? m.resolveAt + m.mine->lifetime : kForever;
        }
        else if (m.projectile)
            m.expireAt = m.resolveAt + ProjectileDuration(ProjectileParamsOf(m));
        else if (m.persist)
        {
            m.persist->until = m.resolveAt + m.persist->duration;
            if (!m.resolved)
                m.persist->nextTick = m.resolveAt;
            m.expireAt = m.persist->until;
        }
        else if (m.zoneSet || m.pools)
            m.expireAt = kForever;      // Zul'Gurub BM-Z1, BM-Z3: a set or a ledger ends with Cancel or its encounter
        else if (m.kind == Kind::HoldStill || m.kind == Kind::Quiet || m.kind == Kind::Search
            || m.kind == Kind::Screen)      // Zul'Gurub BM-Z2: a Search's or Screen's window
            m.expireAt = m.resolveAt + m.holdWindow;
        else
            m.expireAt = m.resolveAt;
    }

    void Registry::Commit(uint32 id)
    {
        ActiveMechanic* m = FindMutable(id);
        if (!m || m->cancelled || m->finished)
            return;
        FinalizeTiming(*m);
        if (m->committed)
            return;
        m->committed = true;
        PickTargets(*m);
        EnforceCap(*m);
        if (m->hide)
            PlaceHide(*m, true);
        if (!m->telegraph)
            return;
        if (EngineBridge* bridge = GetEngineBridge())
            bridge->SpawnMarkers(_map, *m);
        else
            WarnNoBridge();
    }

    void Registry::PickTargets(ActiveMechanic& m)
    {
        // Zul'Gurub BM-Z1: a Quiet with Count(n) lists n random eligible players too (the Gaze's 1 per 10).
        if ((m.kind != Kind::Spread && m.kind != Kind::RunOut && m.kind != Kind::Quiet) || !m.targets.empty()
            || m.count == 0 || m.selfTrigger.auraSpell)
            return;
        std::vector<ObjectGuid> pool;
        for (Player* p : CandidatePlayers(m))
            if (IsEligible(m, p))
                pool.push_back(p->GetGUID());
        Acore::Containers::RandomShuffle(pool);
        if (pool.size() > m.count)
            pool.resize(m.count);
        m.targets.insert(pool.begin(), pool.end());
    }

    void Registry::EnforceCap(ActiveMechanic& m)
    {
        if (!m.mine || m.mine->cap == 0)
            return;
        std::vector<std::pair<Milliseconds, uint32>> live;
        for (auto const& [id, other] : _mechanics)
            if (other.mine && other.owner == m.owner && other.mine->capGroup == m.mine->capGroup && !other.cancelled
                && !other.finished && !other.mine->spent)
                live.emplace_back(other.createdAt, id);
        for (uint32 id : CapOverflow(live, m.mine->cap))
        {
            ActiveMechanic* old = FindMutable(id);
            if (!old)
                continue;
            old->fizzled = true;
            old->finished = true;
            BumpRevision();
        }
    }

    void Registry::Cancel(uint32 id)
    {
        if (ActiveMechanic* m = FindMutable(id))
        {
            m->cancelled = true;
            BumpRevision();
        }
    }

    void Registry::Detonate(uint32 id)
    {
        if (ActiveMechanic* m = FindMutable(id))
        {
            m->detonateRequested = true;
            BumpRevision();
        }
    }

    void Registry::Reserve(uint32 id, Reservation r)
    {
        ActiveMechanic* m = FindMutable(id);
        if (!m || r.bot.IsEmpty())
            return;
        if (Judge::UpsertReservation(m->reservations, r, GameTime::GetGameTimeMS(), SameReservation))
            BumpReservationRevision();
    }

    void Registry::Unreserve(uint32 id, ObjectGuid bot)
    {
        ActiveMechanic* m = FindMutable(id);
        if (m && Judge::EraseReservation(m->reservations, bot))
            BumpReservationRevision();
    }

    void Registry::NoteHop(uint32 id, ObjectGuid bot, HopNote note)
    {
        ActiveMechanic* m = FindMutable(id);
        if (m && m->kind == Kind::Jump && !bot.IsEmpty() && !m->resolved)
            m->hops[bot] = note;
    }

    // F-2b (R-2-FW m-1): every map update until the Jump resolves, what each noted hop's spline shows
    // (Jump::SampleHop): a late resolve tick then still knows the hop flew over the resolve although it has landed
    // since and the walk under it launched a new spline.
    void Registry::SampleHops(ActiveMechanic& m, Milliseconds now)
    {
        if (m.hops.empty())
            return;
        for (Player* p : CandidatePlayers(m))
        {
            auto it = m.hops.find(p->GetGUID());
            if (it == m.hops.end() || !it->second.splineId)
                continue;
            HopNote& h = it->second;
            Movement::MoveSpline const* ms = p->movespline;
            bool const same = ms && ms->Initialized() && ms->GetId() == h.splineId;
            bool const cut = !p->IsAlive()
                || p->HasUnitState(UNIT_STATE_STUNNED | UNIT_STATE_ROOT | UNIT_STATE_CONFUSED | UNIT_STATE_FLEEING)
                || p->GetMotionMaster()->GetMotionSlotType(MOTION_SLOT_CONTROLLED) != NULL_MOTION_TYPE
                || p->Unit::IsFalling();
            Jump::SampleHop(h.track, h.from, h.to, same, same && ms->Finalized(),
                Milliseconds(same ? std::max(0, ms->timePassed()) : 0), cut, now, Jump::kSampleSlack);
        }
    }

    Jump::ClearBy Registry::JumpClearBy(ActiveMechanic const& m, Unit const* who, Milliseconds at,
        bool countPlanned) const
    {
        if (!who)
            return Jump::ClearBy::None;
        Jump::Air a;
        // The movement flag test (a client's jump sets MOVEMENTFLAG_FALLING from take-off to landing), never
        // Player::IsFalling, which compares Z with the last fall start and is false on the way up.
        a.falling = who->Unit::IsFalling();
        auto it = m.hops.find(who->GetGUID());
        if (it != m.hops.end())
        {
            HopNote const& h = it->second;
            a.hopNoted = true;
            a.hopFrom = h.from;
            a.hopTo = h.to;
            a.hopAirTo = h.track.airTo;
            Movement::MoveSpline const* ms = who->movespline;
            a.hopSplineLive = h.splineId != 0 && ms && ms->Initialized() && !ms->Finalized()
                && ms->GetId() == h.splineId;
        }
        return Jump::Clear(a, at, countPlanned);
    }

    void Registry::EndEncounter(ObjectGuid owner)
    {
        if (_ticking)
        {
            for (auto& [id, m] : _mechanics)
            {
                if (m.owner != owner)
                    continue;
                m.cancelled = true;
                m.onHit = nullptr;
                m.onResolve = nullptr;
            }
            if (Encounter* e = FindEncounterMutable(owner))
            {
                e->ending = true;
                e->onFailure = nullptr;
            }
            _pendingEnds.push_back(owner);
            BumpRevision();
            return;
        }
        FinishEncounter(owner);
    }

    void Registry::FinishEncounter(ObjectGuid owner)
    {
        std::vector<uint32> ids;
        for (auto const& [id, m] : _mechanics)
            if (m.owner == owner)
                ids.push_back(id);
        bool const hadEncounter = _encounters.count(owner) != 0;
        if (!hadEncounter && ids.empty())
            return;
        BumpRevision();

        EngineBridge* bridge = GetEngineBridge();
        for (uint32 id : ids)
        {
            auto it = _mechanics.find(id);
            if (it == _mechanics.end())
                continue;
            if (!it->second.reservations.empty())
                BumpReservationRevision();
            if (bridge)
                bridge->DespawnMarkers(_map, it->second);
            _mechanics.erase(it);
        }
        for (auto it = _laneSets.begin(); it != _laneSets.end();)
        {
            if (it->second.owner == owner)
                it = _laneSets.erase(it);
            else
                ++it;
        }
        // Weakened: only the players this encounter stacked, and not one another encounter on the map also stacked
        // (an add's or a test owner's end must not reset the boss fight's penalty).
        GuidSet weakened;
        GuidSet marked;
        // The pending tasks are destroyed at the return, outside _encounters and after the loops (see CancelScheduled).
        std::vector<Encounter::Task> dropped;
        if (auto it = _encounters.find(owner); it != _encounters.end())
        {
            dropped.swap(it->second.tasks);
            if (HealthTraceIntervalS() && it->second.traceBegun)
            {
                Unit const* unit = FindUnit(owner);
                HpTrace::Event const event = !unit ? HpTrace::Event::End
                    : unit->IsAlive() ? HpTrace::Event::Wipe : HpTrace::Event::Kill;
                TraceHealth(it->second, event, GameTime::GetGameTimeMS().count());
            }
            weakened.swap(it->second.weakenedPlayers);
            marked.swap(it->second.markedPlayers);
            EndDescriptor(it->second);
        }
        _encounters.erase(owner);
        // Marked (drill), the drills' selector aura (M4 WP-F): the same rule as Weakened below.
        for (ObjectGuid const& g : marked)
        {
            bool const heldElsewhere = std::any_of(_encounters.begin(), _encounters.end(), [&g](auto const& kv)
            {
                return kv.second.markedPlayers.count(g) != 0;
            });
            if (heldElsewhere)
                continue;
            if (Player* player = ObjectAccessor::GetPlayer(_map, g))
                player->RemoveAurasDueToSpell(Ids::SPELL_MARKED_DRILL);
        }
        if (!bridge)
            return;
        for (ObjectGuid const& g : weakened)
        {
            bool const heldElsewhere = std::any_of(_encounters.begin(), _encounters.end(), [&g](auto const& kv)
            {
                return kv.second.weakenedPlayers.count(g) != 0;
            });
            if (heldElsewhere)
                continue;
            if (Player* player = ObjectAccessor::GetPlayer(_map, g))
                bridge->ClearWeakened(_map, player);
        }
    }

    void Registry::EndEncountersForBossState(uint32 bossStateId)
    {
        std::vector<ObjectGuid> owners;
        for (auto const& [owner, e] : _encounters)
            if (e.hasBossStateId && e.bossStateId == bossStateId)
                owners.push_back(owner);
        for (ObjectGuid const& owner : owners)
            EndEncounter(owner);
    }

    void Registry::DeferEndEncountersForBossState(uint32 bossStateId)
    {
        bool const bound = std::any_of(_encounters.begin(), _encounters.end(), [bossStateId](auto const& kv)
        {
            return kv.second.hasBossStateId && kv.second.bossStateId == bossStateId;
        });
        if (bound && std::find(_deferredBossStates.begin(), _deferredBossStates.end(), bossStateId)
            == _deferredBossStates.end())
            _deferredBossStates.push_back(bossStateId);
    }

    void Registry::DeferEndEncounter(ObjectGuid owner)
    {
        if (!_encounters.count(owner))
            return;
        if (std::find(_deferredEnds.begin(), _deferredEnds.end(), owner) == _deferredEnds.end())
            _deferredEnds.push_back(owner);
    }

    Encounter& Registry::AddScopePlayer(ObjectGuid owner, ObjectGuid player)
    {
        Encounter& e = BeginEncounter(owner);
        if (!player.IsEmpty())
        {
            e.testGms.insert(player);
            e.scopeFed = true;
        }
        e.wantsBots = true;
        return e;
    }

    Encounter& Registry::SetScopePlayers(ObjectGuid owner, GuidSet players)
    {
        Encounter& e = BeginEncounter(owner);
        e.testGms = std::move(players);
        e.scopeFed = e.scopeFed || !e.testGms.empty();
        e.wantsBots = true;
        return e;
    }

    void Registry::NoteProgramError(ObjectGuid owner, std::string error)
    {
        Encounter* e = FindEncounterMutable(owner);
        if (!e)
            return;
        ++e->programErrorCount;
        if (e->programErrors.size() < kMaxProgramErrors)
            e->programErrors.push_back(std::move(error));
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Registry: the boss descriptor (M5, STAGE-M5-HANDOFF §3.2, WP-D)
    // ----------------------------------------------------------------------------------------------------------------
    void Registry::Describe(ObjectGuid owner, Descriptor d)
    {
        Encounter& e = BeginEncounter(owner);
        // F-b (R-FW m3): a pending taunt-swap event outlives a re-describe inside its window.
        TauntSwap::CarryEvents(d.tauntSwapEvents, e.descriptor.tauntSwapEvents, GameTime::GetGameTimeMS());
        e.descriptor = std::move(d);
        e.described = true;
        BumpDescriptorRevision();
        e.descriptorStamp = _descriptorRevision;
    }

    void Registry::EditDescriptor(ObjectGuid owner, std::function<void(Descriptor&)> const& fn)
    {
        if (!fn)
            return;
        Encounter& e = BeginEncounter(owner);
        fn(e.descriptor);
        e.described = true;
        BumpDescriptorRevision();
        e.descriptorStamp = _descriptorRevision;
    }

    void Registry::SetPhase(ObjectGuid owner, uint32 phase)
    {
        Encounter& e = BeginEncounter(owner);
        if (e.described && e.descriptor.phase == phase)
            return;
        e.descriptor.phase = phase;
        e.described = true;
        BumpDescriptorRevision();
        e.descriptorStamp = _descriptorRevision;
    }

    void Registry::NoteNextCast(ObjectGuid caster, uint32 casterEntry, uint32 spellId, Milliseconds at)
    {
        if (caster.IsEmpty() || !spellId)
            return;
        _castNotes.NoteNext(caster.GetRawValue(), casterEntry, spellId, at);
        BumpDescriptorRevision();
    }

    void Registry::NoteCastStarted(ObjectGuid caster, uint32 casterEntry, uint32 spellId, Milliseconds start)
    {
        if (caster.IsEmpty() || !spellId)
            return;
        if (_castNotes.NoteStart(caster.GetRawValue(), casterEntry, spellId, start))
            BumpDescriptorRevision();
    }

    bool Registry::ClaimCast(Desc::CastKey const& cast, ObjectGuid bot, Milliseconds expires)
    {
        if (bot.IsEmpty())
            return false;
        return _claims.Take(cast, bot.GetRawValue(), expires, GameTime::GetGameTimeMS());
    }

    ObjectGuid Registry::CastClaimHolder(Desc::CastKey const& cast) const
    {
        Desc::Key const holder = _claims.Holder(cast, GameTime::GetGameTimeMS());
        return holder ? ObjectGuid(holder) : ObjectGuid::Empty;
    }

    void Registry::ReleaseCast(Desc::CastKey const& cast, ObjectGuid bot)
    {
        _claims.Release(cast, bot.GetRawValue());
    }

    bool Registry::ReleaseResistedCast(Desc::CastKey const& cast, ObjectGuid bot, Milliseconds expires)
    {
        return _claims.ReleaseResisted(cast, bot.GetRawValue(), expires);
    }

    void Registry::TrackUnit(ObjectGuid owner, ObjectGuid unit, uint32 entry, bool despawnAtEnd)
    {
        if (unit.IsEmpty() || unit == owner)
            return;
        Encounter& e = BeginEncounter(owner);
        if (e.ending)
            return;
        for (EncounterUnit const& u : e.units)
            if (u.guid == unit)
                return;
        e.units.push_back({ unit, entry, despawnAtEnd });
        BumpDescriptorRevision();
    }

    void Registry::NoteHeld(ObjectGuid owner, ObjectGuid prison, ObjectGuid player, uint32 aura)
    {
        Encounter* e = FindEncounterMutable(owner);
        if (!e || e->ending || prison.IsEmpty() || player.IsEmpty())
            return;
        e->held.push_back({ prison, player, aura });
        BumpDescriptorRevision();
    }

    Encounter const* Registry::FindEncounterOfUnit(ObjectGuid unit) const
    {
        if (Encounter const* e = FindEncounter(unit))
            return e->ending ? nullptr : e;
        for (auto const& [owner, e] : _encounters)
        {
            if (e.ending)
                continue;
            for (EncounterUnit const& u : e.units)
                if (u.guid == unit)
                    return &e;
        }
        return nullptr;
    }

    void Registry::StepDescriptors(Milliseconds now)
    {
        bool changed = _castNotes.Prune(now);
        _claims.Prune(now);
        for (auto& [owner, e] : _encounters)
        {
            if (e.ending || (e.units.empty() && e.held.empty()))
                continue;
            for (auto it = e.held.begin(); it != e.held.end();)
            {
                Unit const* prison = FindUnit(it->prison);
                if (prison && prison->IsAlive())
                {
                    ++it;
                    continue;
                }
                if (it->aura)
                    if (Player* player = ObjectAccessor::GetPlayer(_map, it->player))
                        player->RemoveAurasDueToSpell(it->aura, it->prison);
                it = e.held.erase(it);
                changed = true;
            }
            std::size_t const before = e.units.size();
            e.units.erase(std::remove_if(e.units.begin(), e.units.end(), [this](EncounterUnit const& u)
            {
                return !FindUnit(u.guid);
            }), e.units.end());
            changed = changed || e.units.size() != before;
        }
        if (changed)
            BumpDescriptorRevision();
    }

    void Registry::EndDescriptor(Encounter& e)
    {
        for (HeldPlayer const& h : e.held)
            if (h.aura)
                if (Player* player = ObjectAccessor::GetPlayer(_map, h.player))
                    player->RemoveAurasDueToSpell(h.aura, h.prison);
        _castNotes.DropCaster(e.owner.GetRawValue());
        _claims.DropCaster(e.owner.GetRawValue());
        for (EncounterUnit const& u : e.units)
        {
            _castNotes.DropCaster(u.guid.GetRawValue());
            _claims.DropCaster(u.guid.GetRawValue());
            if (!u.despawnAtEnd)
                continue;
            if (Creature* c = _map->GetCreature(u.guid))
                c->DespawnOrUnsummon();
        }
        e.held.clear();
        e.units.clear();
        BumpDescriptorRevision();
    }

    void Registry::Schedule(ObjectGuid owner, Milliseconds at, std::function<void(Creature* owner)> fn)
    {
        if (!fn)
            return;
        Encounter& e = BeginEncounter(owner);
        if (e.ending)
            return;
        e.tasks.push_back({ at, _nextTaskSeq++, std::move(fn) });
    }

    void Registry::CancelScheduled(ObjectGuid owner)
    {
        // Destroyed outside the encounter: a dropped task's captures may run code as they go (a drill `dream` step's
        // DreamDropSweep wakes its dreamers, Drill::DreamDropSweep), which must not meet a half-cleared list.
        std::vector<Encounter::Task> dropped;
        if (Encounter* e = FindEncounterMutable(owner))
            dropped.swap(e->tasks);
    }

    std::size_t Registry::ScheduledCount(ObjectGuid owner) const
    {
        Encounter const* e = FindEncounter(owner);
        return e ? e->tasks.size() : 0;
    }

    void Registry::RunTasks(Milliseconds now)
    {
        // Move the due tasks out first: a task may begin or end encounters (rehashing _encounters) or schedule more.
        struct Due
        {
            ObjectGuid owner;
            Encounter::Task task;
        };
        std::vector<Due> due;
        for (auto& [owner, e] : _encounters)
        {
            if (e.tasks.empty() || e.ending)
                continue;
            auto const split = std::stable_partition(e.tasks.begin(), e.tasks.end(), [now](Encounter::Task const& t)
            {
                return t.at > now;
            });
            for (auto it = split; it != e.tasks.end(); ++it)
                due.push_back({ owner, std::move(*it) });
            e.tasks.erase(split, e.tasks.end());
        }
        if (due.empty())
            return;
        std::sort(due.begin(), due.end(), [](Due const& a, Due const& b)
        {
            return a.task.at != b.task.at ? a.task.at < b.task.at : a.task.seq < b.task.seq;
        });
        for (Due& d : due)
        {
            // An earlier task may have ended the encounter (StopProgram): its remaining steps go with it.
            Encounter const* e = FindEncounter(d.owner);
            if (!e || e->ending)
                continue;
            Creature* owner = d.owner.IsCreatureOrVehicle() ? _map->GetCreature(d.owner) : nullptr;
            if (!owner || !owner->IsInWorld() || !owner->IsAlive())
                continue;
            d.task.fn(owner);
        }
    }

    void Registry::ClearAll()
    {
        GuidSet owners;
        for (auto const& [owner, e] : _encounters)
            owners.insert(owner);
        for (auto const& [id, m] : _mechanics)
            owners.insert(m.owner);
        for (ObjectGuid const& owner : owners)
            EndEncounter(owner);
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Registry: failures
    // ----------------------------------------------------------------------------------------------------------------
    void Registry::PostFailure(FailureEvent const& e)
    {
        Encounter* enc = FindEncounterMutable(e.encounter);
        if (!enc)
            return;
        if (!e.player.IsEmpty())
        {
            PlayerLedger& l = enc->ledger[e.player];
            ++l.total;
            ++l.byTag[e.tag];
        }
        else
            ++enc->groupFailures;

        enc->events.push_back(e);
        if (enc->events.size() > Rules::kMaxEventsPerEncounter)
            enc->events.erase(enc->events.begin());

        if (GetConfig().debug)
            LOG_INFO("module.bossmechanics", "Failure {} mechanic {} (tag {}, {}) player {} damage {}",
                FailureTypeName(e.type), e.mechanicId, e.tag, KindName(e.kind), e.player.ToString(), e.damage);

        FailureSinkFn const sink = sFailureSink.load(std::memory_order_acquire);
        if (enc->onFailure && FindUnit(e.encounter))
        {
            auto const fn = enc->onFailure;     // the callback may end the encounter
            if (sink)
            {
                FailureEvent const copy = e;    // `e` may live in the encounter the callback ends
                fn(copy);
                sink(_map, copy);
                return;
            }
            fn(e);
        }
        if (sink)
            sink(_map, e);
    }

    void Registry::PlayerFailure(ActiveMechanic& m, ObjectGuid player, FailureEvent::Type type, uint32 damage)
    {
        FailureEvent e;
        e.encounter = m.owner;
        e.mechanicId = m.id;
        e.tag = m.tag;
        e.kind = m.kind;
        e.player = player;
        e.type = type;
        e.damage = damage;
        e.at = GameTime::GetGameTimeMS();
        PostFailure(e);
        if (Rules::kWeakenedOnNonHitFailures && type != FailureEvent::Type::Hit && m.weakened)
            if (Player* p = ObjectAccessor::GetPlayer(_map, player))
                ApplyWeakened(m, p);
    }

    void Registry::ApplyWeakened(ActiveMechanic& m, Player* player)
    {
        if (!m.weakened || !player || m.kind == Kind::Soak)
            return;
        if (m.weakenedOncePerPlayer && !m.weakenedApplied.insert(player->GetGUID()).second)
            return;
        if (!m.weakenedOncePerPlayer)
            m.weakenedApplied.insert(player->GetGUID());
        if (Encounter* e = FindEncounterMutable(m.owner))
            e->weakenedPlayers.insert(player->GetGUID());
        if (EngineBridge* bridge = GetEngineBridge())
            bridge->AddWeakenedStack(player);
        else
            WarnNoBridge();
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Registry: evaluation
    // ----------------------------------------------------------------------------------------------------------------
    Unit* Registry::FindUnit(ObjectGuid guid) const
    {
        if (guid.IsEmpty())
            return nullptr;
        if (guid.IsPlayer())
            return ObjectAccessor::GetPlayer(_map, guid);
        if (guid.IsPet())
            return _map->GetPet(guid);
        if (guid.IsCreatureOrVehicle())
            return _map->GetCreature(guid);
        return nullptr;
    }

    bool Registry::OwnerPresent(ActiveMechanic const& m) const
    {
        return FindUnit(m.owner) != nullptr;
    }

    std::vector<Player*> Registry::CandidatePlayers(ActiveMechanic const& m) const
    {
        // Outside instances the map is a whole continent: only players near the owner (the anchor's last pose when
        // the owner is gone) take part, so an open-world mechanic or `.mech test` never reaches the whole continent.
        float const radius = _map->Instanceable() ? 0.f : GetConfig().openWorldCandidateRadius;
        Geo::Pose centre = m.lastPose;
        if (radius > 0.f)
            if (Unit const* owner = FindUnit(m.owner))
                centre = ToPose(owner->GetPosition());

        ScopeView const scope = ResolveScope(m);
        std::vector<Player*> out;
        if (scope.nobody)
            return out;
        for (MapReference const& ref : _map->GetPlayers())
        {
            Player* player = ref.GetSource();
            if (!player || !player->IsInWorld() || !player->IsAlive() || player->IsGameMaster())
                continue;
            if (radius > 0.f && player->GetExactDist2d(centre.x, centre.y) > radius)
                continue;
            if (!InScope(scope, player))
                continue;
            out.push_back(player);
        }
        return out;
    }

    Registry::ScopeView Registry::ResolveScope(ActiveMechanic const& m) const
    {
        // Test owner and training dummy mechanics touch only their scope players' groups, never bystanders. T1 world
        // bosses BM-W2 (rule 27): on a non-instanceable map an owner whose encounter has a scope set (the world-boss
        // frame feeds its threat list every second) is limited the same way, and a stalker or add it summoned reads
        // the summoner's scope (TempSummon chain, at most Judge::kMaxScopeChain links). Dungeons: unchanged.
        bool const testOwner = m.owner.IsCreature()
            && (m.owner.GetEntry() == Ids::NPC_MECHANIC_TEST_OWNER || m.owner.GetEntry() == Ids::NPC_MECHANIC_DUMMY);
        bool const instanceable = _map->Instanceable();
        std::vector<Judge::ScopeLink> chain;
        std::vector<Encounter const*> encounters;
        if (testOwner || !instanceable)
        {
            ObjectGuid link = m.owner;
            while (!link.IsEmpty() && chain.size() < Judge::kMaxScopeChain)
            {
                Encounter const* e = FindEncounter(link);
                encounters.push_back(e);
                chain.push_back({ e != nullptr, e ? e->testGms.size() : 0, e && e->scopeFed });
                if (testOwner || !link.IsCreatureOrVehicle())
                    break;
                Creature const* creature = _map->GetCreature(link);
                TempSummon const* summon = creature ? creature->ToTempSummon() : nullptr;
                link = summon ? summon->GetSummonerGUID() : ObjectGuid::Empty;
                if (link == m.owner)
                    break;
            }
        }
        Judge::ScopeSource const source = Judge::FindScopeSource(testOwner, instanceable, chain);
        ScopeView view;
        view.nobody = source.rule == Judge::ScopeRule::Nobody;
        if (source.rule == Judge::ScopeRule::Scope)
            view.encounter = encounters[source.link];
        return view;
    }

    bool Registry::InScope(ScopeView const& scope, Player const* player) const
    {
        if (scope.nobody)
            return false;
        if (!scope.encounter)
            return true;
        return Judge::InScopeSet(scope.encounter->testGms, player->GetGUID(), [this, player](ObjectGuid const& g)
        {
            Player const* member = ObjectAccessor::GetPlayer(_map, g);
            return member && member->IsInSameRaidWith(player);
        });
    }

    bool Registry::IsCandidate(ActiveMechanic const& m, Player const* player) const
    {
        if (!player)
            return false;
        std::vector<Player*> const candidates = CandidatePlayers(m);
        return std::find(candidates.begin(), candidates.end(), player) != candidates.end();
    }

    bool Registry::IsInTestScope(ActiveMechanic const& m, Player const* player) const
    {
        return InScope(ResolveScope(m), player);
    }

    Geo::Pose Registry::AnchorPose(ActiveMechanic const& m) const
    {
        if (!m.anchor.IsUnit())
            return ToPose(m.anchor.point);
        Unit const* u = FindUnit(m.anchor.unit);
        if (!u)
            return m.lastPose;
        Geo::Pose p = ToPose(u->GetPosition());
        if (!m.anchor.followFacing)
            p.o = m.anchor.point.GetOrientation();
        return p;
    }

    ObjectGuid Registry::ShapeExclude(ActiveMechanic const& m) const
    {
        if (m.anchor.IsUnit() && Judge::SparesAnchor(m.kind, m.anchor.unit.IsPlayer()))
            return m.anchor.unit;
        return ObjectGuid::Empty;
    }

    Shape Registry::EffectiveShape(ActiveMechanic const& m, Geo::Pose& pose) const
    {
        pose = AnchorPose(m);
        if (m.to)
        {
            Geo::Pose to = ToPose(m.to->point);
            if (m.to->IsUnit())
                if (Unit const* u = FindUnit(m.to->unit))
                    to = ToPose(u->GetPosition());
            if (Geo::Dist2d(pose.x, pose.y, to.x, to.y) > 0.01f)
                pose.o = std::atan2(to.y - pose.y, to.x - pose.x);
            // Blackfathom Deeps BM-B1 (F33, LiveLength): the line spans the live gap.
            if (m.liveLength && m.shape.type == ShapeType::Line)
            {
                Shape shape = m.shape;
                shape.length = Geo::LiveLineLength(Geo::Dist2d(pose.x, pose.y, to.x, to.y));
                return shape;
            }
        }
        return m.shape;
    }

    bool Registry::SetClaimRank(uint32 id, int32 rank)
    {
        ActiveMechanic* m = FindMutable(id);
        if (!m || m->kind != Kind::Soak || m->cancelled || m->finished)
            return false;
        if (m->claimRank != rank)
        {
            m->claimRank = rank;
            BumpRevision();
        }
        return true;
    }

    std::vector<ObjectGuid> Registry::Carriers(ActiveMechanic const& m) const
    {
        std::vector<ObjectGuid> out;
        if (m.selfTrigger.auraSpell)
        {
            for (Player* p : CandidatePlayers(m))
                if (IsEligible(m, p) && p->GetAuraCount(m.selfTrigger.auraSpell) >= m.selfTrigger.minStacks)
                    out.push_back(p->GetGUID());
            return out;
        }
        if (!m.targets.empty())
            return { m.targets.begin(), m.targets.end() };
        if (m.kind == Kind::Spread && m.count == 0)
            return EligiblePlayers(m);
        return out;
    }

    float Registry::SpreadRadiusOf(ActiveMechanic const& m, Unit const* player) const
    {
        if (!PerPlayerRadius(m))
            return m.shape.radius;
        uint32 const stacks = player ? player->GetAuraCount(m.radiusByAura.auraSpell) : 0;
        return SpreadRange::RadiusFor(m.shape.radius, m.radiusByAura, stacks);
    }

    float Registry::SpreadPairRange(ActiveMechanic const& m, Unit const* a, Unit const* b) const
    {
        return SpreadRange::PairRange(SpreadRadiusOf(m, a), SpreadRadiusOf(m, b));
    }

    std::vector<ObjectGuid> Registry::EligiblePlayers(ActiveMechanic const& m) const
    {
        std::vector<ObjectGuid> out;
        for (Player* p : CandidatePlayers(m))
            if (IsEligible(m, p))
                out.push_back(p->GetGUID());
        return out;
    }

    bool Registry::ContainsPoint(ActiveMechanic const& m, Position const& p, ObjectGuid who) const
    {
        Geo::Vec3 const v = ToVec(p);
        switch (m.kind)
        {
            case Kind::Zone:
            case Kind::Frontal:
            {
                // Zul'Gurub BM-Z1: a ZoneSet holds the point when a live circle does.
                if (m.zoneSet)
                    return ZoneSets::ContainsLive(*m.zoneSet, v.x, v.y, v.z, GameTime::GetGameTimeMS());
                if (!who.IsEmpty() && who == ShapeExclude(m))
                    return false;
                Geo::Pose pose;
                Shape const shape = EffectiveShape(m, pose);
                if (m.front)
                    return Front::Contains(shape, pose, m.front->gaps, v);    // WP-RF: a line front's gaps
                return Geo::Contains(shape, pose, v);
            }
            case Kind::Stack:
            case Kind::Soak:
            {
                if (m.IsCluster())
                {
                    Shape circle = Shape::Circle(m.shape.radius);
                    circle.zTolerance = m.shape.zTolerance;
                    std::vector<Geo::Vec3> others;
                    for (Player* p : CandidatePlayers(m))
                        if (p->GetGUID() != who && IsEligible(m, p))
                            others.push_back(ToVec(p->GetPosition()));
                    return Judge::ClusterCount(circle, v, others) >= m.clusterMinOthers;
                }
                Geo::Pose pose;
                Shape const shape = EffectiveShape(m, pose);
                return Geo::Contains(shape, pose, v);
            }
            case Kind::Spread:
            case Kind::RunOut:
            {
                Shape circle = Shape::Circle(m.shape.radius);
                circle.zTolerance = m.shape.zTolerance;
                if (m.kind == Kind::RunOut && m.measuredFrom == MeasuredFrom::Owner)
                {
                    Unit const* owner = FindUnit(m.owner);
                    return owner && Geo::Contains(circle, ToPose(owner->GetPosition()), v);
                }
                // Stormwind Stockade BM-S (F33): per player, each carrier's circle at the pair range with `who`
                // (no `who`: the carrier's own radius).
                bool const perPlayer = PerPlayerRadius(m);
                Unit const* whoUnit = perPlayer && !who.IsEmpty() ? FindUnit(who) : nullptr;
                for (ObjectGuid const& c : Carriers(m))
                {
                    if (c == who)
                        continue;
                    if (Unit const* cu = FindUnit(c))
                    {
                        if (perPlayer)
                            circle.radius = whoUnit ? SpreadPairRange(m, cu, whoUnit) : SpreadRadiusOf(m, cu);
                        if (Geo::Contains(circle, ToPose(cu->GetPosition()), v))
                            return true;
                    }
                }
                return false;
            }
            case Kind::Spot:
            {
                auto it = m.spots.find(who);
                if (it == m.spots.end())
                    return false;
                Shape circle = Shape::Circle(m.shape.radius);
                circle.zTolerance = m.shape.zTolerance;
                return Geo::Contains(circle, ToPose(it->second), v);
            }
            case Kind::Jump:
            {
                Geo::Pose pose;
                Shape const shape = EffectiveShape(m, pose);
                return Geo::Contains(shape, pose, v);
            }
            case Kind::Hide:
            {
                if (!m.hide || !Geo::Contains(m.shape, AnchorPose(m), v))
                    return false;   // out of range: never judged
                Unit const* u = who.IsEmpty() ? nullptr : FindUnit(who);
                return HideSees(m, p, u && u->GetExactDist(&p) < 0.1f ? u : nullptr);
            }
            case Kind::Gaze:
            {
                // In range, and (when `who` stands at p) facing the source; a bare point has no facing: in range.
                if (!m.gaze || !Geo::Contains(m.shape, AnchorPose(m), v))
                    return false;
                Unit const* u = who.IsEmpty() ? nullptr : FindUnit(who);
                if (!u || u->GetExactDist(&p) >= 0.1f)
                    return true;
                return GazeFaces(m, p, u->GetOrientation());
            }
            case Kind::Bait:
            case Kind::HoldStill:
            case Kind::Quiet:
            case Kind::Search:      // Zul'Gurub BM-Z2: no hitbox
            case Kind::Screen:
                return false;
            case Kind::Pools:       // Zul'Gurub BM-Z3: inside a live pool (poisoned or spoiled)
                return m.pools && Pools::PoolAt(*m.pools, v.x, v.y, v.z, GameTime::GetGameTimeMS()) != nullptr;
        }
        return false;
    }

    bool Registry::ContainsUnit(ActiveMechanic const& m, Unit const* who) const
    {
        return who && ContainsPoint(m, who->GetPosition(), who->GetGUID());
    }

    std::vector<HotWindow> Registry::HotWindows(ActiveMechanic const& m, Position const& p) const
    {
        std::vector<HotWindow> out;
        // Zul'Gurub BM-Z1: a ZoneSet's windows are its circles' (those not over that hold the point).
        if (m.zoneSet)
        {
            Geo::Vec3 const v = ToVec(p);
            for (ZoneSets::Window const& w : ZoneSets::WindowsAt(*m.zoneSet, v.x, v.y, v.z, GameTime::GetGameTimeMS()))
                out.push_back({ w.from, w.to, 0, false });
            return out;
        }
        if ((m.IsShapeKind() || m.kind == Kind::Jump) && !ContainsPoint(m, p))
            return out;
        if (m.kind == Kind::Search || m.kind == Kind::Screen || m.kind == Kind::Pools)
            return out;     // Zul'Gurub BM-Z2, BM-Z3: the floor is never hot (the ledger's pools are per bot)
        if (m.projectile)
        {
            Geo::Pose pose;
            Shape const shape = EffectiveShape(m, pose);
            float const s = ProjectileS(shape, pose, ToVec(p));     // WP-RF: a cone front's s is radial
            out = ProjectileHotWindows(ProjectileParamsOf(m), s);
            for (HotWindow& w : out)
            {
                w.from += m.resolveAt;
                w.to += m.resolveAt;
            }
            return out;
        }
        if (m.mine)
        {
            if (m.mine->armed)
                out.push_back({ m.mine->armAt, m.expireAt, 0, true });
            else
                out.push_back({ m.mine->armAt, m.mine->armAt, 0, false });
            return out;
        }
        if (m.persist)
        {
            out.push_back({ m.resolveAt, m.persist->until, 0, false });
            return out;
        }
        if (m.kind == Kind::HoldStill || m.kind == Kind::Quiet)
        {
            out.push_back({ m.resolveAt, m.expireAt, 0, false });
            return out;
        }
        out.push_back({ m.resolveAt, m.resolveAt, 0, false });
        return out;
    }

    Role Registry::RoleOf(ActiveMechanic const& m, Player const* player) const
    {
        return GetRoleProvider().Get(FindUnit(m.owner), player);
    }

    bool Registry::IsEligible(ActiveMechanic const& m, Unit const* who) const
    {
        if (!who)
            return false;
        Player const* p = who->GetCharmerOrOwnerPlayerOrPlayerItself();     // pets follow their owner
        if (!p || !IsInTestScope(m, p))
            return false;
        // Wailing Caverns BM-W1 (F18): a unit in another world than the mechanic's phase mask (the unit's own mask: a
        // pet is phased with its owner). Unset: no filter.
        if (!Judge::InPhase(m.phaseMask, who->GetPhaseMask()))
            return false;
        Eligibility const& e = m.eligibility;
        if (e.playersOnly && p != who)
            return false;       // ... unless the mechanic is players only
        if (e.roles != Role::Any)
        {
            // Uldaman BM-U (F41): Melee / Ranged split the damage dealers (asked only when the set needs it).
            uint8 const set = static_cast<uint8>(e.roles);
            uint8 const role = static_cast<uint8>(RoleOf(m, p));
            bool const melee = RoleRules::RoleNeedsMelee(set, role) && IsMeleeDamageDealer(p);
            if (!RoleRules::RoleFits(set, role, melee))
                return false;
        }
        if (!e.carriers.empty() && !e.carriers.count(p->GetGUID()))
            return false;
        if (e.auraSpell)
        {
            if (!Judge::StacksEligible(p->GetAuraCount(e.auraSpell), e.minStacks, e.maxStacks))
                return false;
        }
        if (Judge::ExcludedByAura(e.excludeAuras, [p](uint32 spell) { return p->HasAura(spell); }))
            return false;
        return true;
    }

    ObjectGuid Registry::ExemptVictim(ActiveMechanic const& m) const
    {
        if (!m.tankExempt)
            return ObjectGuid::Empty;
        bool const creature = m.anchor.IsUnit() && m.anchor.unit.IsCreatureOrVehicle();
        Unit const* anchor = creature ? FindUnit(m.anchor.unit) : nullptr;
        Unit const* source = Judge::TankExemptSource(creature, anchor != nullptr) == Judge::ExemptFrom::Anchor
            ? anchor : FindUnit(m.owner);
        Unit const* victim = source ? source->GetVictim() : nullptr;
        return victim ? victim->GetGUID() : ObjectGuid::Empty;
    }

    bool Registry::IsTankExempted(ActiveMechanic const& m, Unit const* who) const
    {
        if (!m.tankExempt || !who)
            return false;
        ObjectGuid const victim = ExemptVictim(m);
        return !victim.IsEmpty() && victim == who->GetGUID();
    }

    ObjectGuid Registry::BaitPick(ActiveMechanic const& m) const
    {
        Unit const* owner = FindUnit(m.owner);
        Geo::Pose const from = owner ? ToPose(owner->GetPosition()) : m.lastPose;
        ObjectGuid best;
        float bestDist = -1.f;
        uint32 bestStacks = std::numeric_limits<uint32>::max();
        for (Player* p : CandidatePlayers(m))
        {
            if (!IsEligible(m, p))
                continue;
            ObjectGuid const g = p->GetGUID();
            if (m.bait.type == BaitRule::Type::Farthest)
            {
                float const d = Geo::Dist2d(from.x, from.y, p->GetPositionX(), p->GetPositionY());
                if (d > bestDist || (d == bestDist && g < best))
                {
                    bestDist = d;
                    best = g;
                }
                continue;
            }
            if (RoleOf(m, p) == Role::Tank)
                continue;
            uint32 const stacks = m.bait.auraSpell ? p->GetAuraCount(m.bait.auraSpell) : 0;
            if (best.IsEmpty() || stacks < bestStacks || (stacks == bestStacks && g < best))
            {
                bestStacks = stacks;
                best = g;
            }
        }
        return best;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Registry: resolve spell callbacks
    // ----------------------------------------------------------------------------------------------------------------
    bool Registry::InsideCtx(ActiveMechanic const& m, Unit const* u) const
    {
        ResolveContext const& ctx = m.ctx;
        ObjectGuid const g = u->GetGUID();
        if (!ctx.only.IsEmpty() && g != ctx.only)
            return false;
        if (!ctx.exclude.IsEmpty() && g == ctx.exclude)
            return false;
        Geo::Vec3 const p = ToVec(u->GetPosition());
        // Zul'Gurub BM-Z1: a ZoneSet's pass keeps whoever stands in a live circle at the time it judges.
        if (m.zoneSet)
            return ZoneSets::ContainsLive(*m.zoneSet, p.x, p.y, p.z, m.zoneSet->judgeAt);
        if (!Geo::Contains(ctx.shape, ctx.pose, p))
            return false;
        // Stormwind Stockade BM-S (F33): a per-player Spread judges each unit at the pair range (§7 #22 A).
        if (ctx.pairCarrierYd > 0.f)
        {
            Shape pair = Shape::Circle(SpreadRange::PairRange(ctx.pairCarrierYd, SpreadRadiusOf(m, u)));
            pair.zTolerance = ctx.shape.zTolerance;
            return Geo::Contains(pair, ctx.pose, p);
        }
        if (m.front && !Front::Contains(ctx.shape, ctx.pose, m.front->gaps, p))
            return false;       // WP-RF: inside a line front's gap
        if (ctx.swept)
        {
            float const s = ProjectileS(ctx.shape, ctx.pose, p);   // WP-RF: radial for a cone front
            return s >= ctx.sweepLo && s <= ctx.sweepHi;
        }
        return true;
    }

    void Registry::FilterResolveTargets(uint32 id, std::list<WorldObject*>& targets)
    {
        ActiveMechanic* m = FindMutable(id);
        if (!m || !m->ctx.active || m->cancelled)
        {
            targets.clear();
            return;
        }
        GuidSet& done = m->hitPerPass[m->ctx.pass];
        targets.remove_if([&](WorldObject* obj)
        {
            Unit* u = obj ? obj->ToUnit() : nullptr;
            if (!u)
                return true;
            // Player-controlled units only (players, pets, guardians; players only for Spread, RunOut and Bait).
            Judge::Candidate c;
            c.alive = u->IsAlive();
            c.playerControlled = u->GetCharmerOrOwnerPlayerOrPlayerItself() != nullptr;
            Player const* pl = u->ToPlayer();
            c.player = pl != nullptr;
            c.gameMaster = pl && pl->IsGameMaster();
            c.playersOnly = m->eligibility.playersOnly;
            if (!c.alive || !c.playerControlled || c.gameMaster
                || ((Judge::PlayersOnly(m->kind) || c.playersOnly) && !c.player))
                return true;    // cheap rejections first
            c.inside = InsideCtx(*m, u);
            c.eligible = c.inside && IsEligible(*m, u);
            c.tankExempted = c.eligible && IsTankExempted(*m, u);
            c.hitThisPass = done.count(u->GetGUID()) != 0;
            c.decoy = m->decoy;
            c.airborne = m->jumpCleared.count(u->GetGUID()) != 0;    // Jump: judged by StepJump before the cast
            c.hidden = m->hide && m->hide->hidden.count(u->GetGUID()) != 0;  // Hide: judged by StepHide before it
            c.lookedAway = m->gaze && m->gaze->away.count(u->GetGUID()) != 0;  // Gaze: judged by StepGaze before it
            if (!Judge::KeepResolveTarget(m->kind, c))
                return true;
            done.insert(u->GetGUID());
            m->ctx.selected.push_back(u->GetGUID());
            return false;
        });
    }

    int32 Registry::ResolveDamageFor(uint32 id, Unit const* target) const
    {
        ActiveMechanic const* m = Find(id);
        if (!m || !target)
            return 0;
        Unit const* owner = FindUnit(m->owner);
        ContentKey const key = GetContentKeyProvider().Get(_map, owner);
        ReferenceHealth const ref = GetReferenceHealthProvider().Get(key);
        bool isTank = false;
        if (Player const* p = target->ToPlayer())
            isTank = RoleOf(*m, p) == Role::Tank;
        return FlatDamageFor(m->damage, ref, isTank);
    }

    void Registry::OnResolveHit(uint32 id, Unit* target, uint32 damage)
    {
        ActiveMechanic* m = FindMutable(id);
        // Player-controlled units only (the filter's contract): a hit on anything else (a reflected copy landing on
        // the marker, or any future path past the filter) never reaches the ledger, Weakened or onHit.
        if (!m || !target || !target->GetCharmerOrOwnerPlayerOrPlayerItself())
            return;
        if (Player* p = target->ToPlayer())
        {
            // The job (the Bait's chosen player taking the landing) is neither a failure nor a Weakened stack.
            if (!Judge::HitIsJob(m->kind, p->GetGUID() == m->baitTarget))
            {
                PlayerFailure(*m, p->GetGUID(), FailureEvent::Type::Hit, damage);
                ApplyWeakened(*m, p);
            }
        }
        if (m->onHit && OwnerPresent(*m))
        {
            auto const fn = m->onHit;   // the callback may end the encounter (clears m->onHit)
            fn(target);
        }
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Registry: scheduler
    // ----------------------------------------------------------------------------------------------------------------
    bool Registry::CastsSpell(ActiveMechanic const& m) const
    {
        // A decoy never casts: its telegraph-only pass keeps nobody (Judge::KeepResolveTarget), so onResolve gets no
        // hits and nothing reaches the ledger, Weakened, a rider or onHit.
        if (m.decoy)
            return false;
        return m.damage.HasDamage() || m.damage.riderSpell || m.weakened || m.onHit;
    }

    std::vector<ObjectGuid> Registry::ResolvePass(ActiveMechanic& m, uint32 pass, Geo::Pose const& pose,
        Shape const& shape, ObjectGuid exclude, ObjectGuid only, std::optional<SweepBand> band, float pairCarrierYd)
    {
        uint32 const id = m.id;
        m.ctx = ResolveContext();
        m.ctx.active = true;
        m.ctx.pairCarrierYd = pairCarrierYd;
        m.ctx.pass = pass;
        m.ctx.pose = pose;
        m.ctx.shape = shape;
        m.ctx.exclude = exclude;
        m.ctx.only = only;
        m.ctx.carrier = exclude.IsEmpty() ? only : exclude;
        if (band)
        {
            m.ctx.swept = true;
            m.ctx.sweepLo = band->lo;
            m.ctx.sweepHi = band->hi;
        }

        std::vector<ObjectGuid> hits;
        if (CastsSpell(m))
        {
            if (EngineBridge* bridge = GetEngineBridge())
                bridge->CastResolve(_map, m, pass);
            else
                WarnNoBridge();
            // The cast may have run callbacks that added mechanics; `m` stays valid (std::map), re-find anyway.
            if (ActiveMechanic* again = FindMutable(id))
                hits = std::move(again->ctx.selected);
        }
        else
        {
            // Telegraph-only (no damage, rider, Weakened or onHit): nobody is hit and nothing reaches the ledger;
            // the result still lists who stood inside (a decoy lists nobody).
            GuidSet& done = m.hitPerPass[pass];
            for (Player* p : CandidatePlayers(m))
            {
                Judge::Candidate c;     // candidates are alive non-GM players
                c.inside = InsideCtx(m, p);
                if (!c.inside)
                    continue;           // never kept: skip the eligibility and exemption look-ups
                c.eligible = IsEligible(m, p);
                c.tankExempted = IsTankExempted(m, p);
                c.hitThisPass = done.count(p->GetGUID()) != 0;
                c.decoy = m.decoy;
                c.airborne = m.jumpCleared.count(p->GetGUID()) != 0;
                c.hidden = m.hide && m.hide->hidden.count(p->GetGUID()) != 0;
                c.lookedAway = m.gaze && m.gaze->away.count(p->GetGUID()) != 0;
                if (!Judge::KeepResolveTarget(m.kind, c))
                    continue;
                done.insert(p->GetGUID());
                hits.push_back(p->GetGUID());
            }
        }

        if (ActiveMechanic* again = FindMutable(id))
            again->ctx = ResolveContext();

        if (GetConfig().debug)
            LOG_INFO("module.bossmechanics", "Resolve mechanic {} ({} {}) pass {}: {} hit", id, KindName(m.kind),
                ShapeName(shape.type), pass, hits.size());
        return hits;
    }

    void Registry::Report(ActiveMechanic& m, ResolveResult const& r)
    {
        if (!m.onResolve || !OwnerPresent(m))
            return;
        auto const fn = m.onResolve;    // the callback may end the encounter (clears m.onResolve)
        fn(r);
    }

    void Registry::Tick(Milliseconds now)
    {
        if (_ticking)
            return;

        if (!_deferredEnds.empty())
        {
            std::vector<ObjectGuid> owners;
            owners.swap(_deferredEnds);
            for (ObjectGuid const& owner : owners)
                FinishEncounter(owner);
        }

        if (!_deferredBossStates.empty())
        {
            std::vector<uint32> states;
            states.swap(_deferredBossStates);
            InstanceMap* instance = _map->ToInstanceMap();
            InstanceScript const* script = instance ? instance->GetInstanceScript() : nullptr;
            for (uint32 bossStateId : states)
            {
                // The hook runs before the state is committed and the instance may refuse it (DONE while a minion
                // lives): only end when the state really is NOT_STARTED / DONE / FAIL now.
                EncounterState const state = script ? script->GetBossState(bossStateId) : DONE;
                if (state == NOT_STARTED || state == DONE || state == FAIL)
                    EndEncountersForBossState(bossStateId);
                else if (GetConfig().debug)
                    LOG_INFO("module.bossmechanics", "Boss state {} change refused (now {}); encounters kept",
                        bossStateId, static_cast<uint32>(state));
            }
        }

        RunTasks(now);
        StepDescriptors(now);

        _ticking = true;
        EngineBridge* bridge = GetEngineBridge();

        for (auto& [id, m] : _mechanics)
        {
            if (m.cancelled || m.finished)
                continue;
            if (!m.committed)
                Commit(id);
            if (m.cancelled || m.finished)
                continue;
            m.lastPose = AnchorPose(m);
            Step(m, now);
            if (!m.cancelled && !m.finished && bridge)
                bridge->UpdateMarkers(_map, m, now);
        }

        std::vector<uint32> dead;
        for (auto const& [id, m] : _mechanics)
        {
            if (!m.cancelled && !m.finished)
                continue;
            dead.push_back(id);
            if (!m.reservations.empty())
                BumpReservationRevision();
        }
        if (!dead.empty())
            BumpRevision();
        for (uint32 id : dead)
        {
            auto it = _mechanics.find(id);
            if (it == _mechanics.end())
                continue;
            Remove(it->second);
            _mechanics.erase(id);
        }

        for (auto& [id, m] : _mechanics)
            if (Judge::PruneReservations(m.reservations, now))
                BumpReservationRevision();

        for (auto it = _laneSets.begin(); it != _laneSets.end();)
        {
            LaneSet const& ls = it->second;
            bool const alive = std::any_of(ls.lanes.begin(), ls.lanes.end(), [this](uint32 id)
            {
                return _mechanics.count(id) != 0;
            }) || std::any_of(ls.cells.begin(), ls.cells.end(), [this](uint32 id)
            {
                return _mechanics.count(id) != 0;
            });
            if (alive)
                ++it;
            else
            {
                it = _laneSets.erase(it);
                BumpRevision();
            }
        }

        _ticking = false;
        while (!_pendingEnds.empty())
        {
            std::vector<ObjectGuid> owners;
            owners.swap(_pendingEnds);
            for (ObjectGuid const& owner : owners)
                FinishEncounter(owner);
        }

        if (HealthTraceIntervalS())
            TraceHealthTick(now.count());
    }

    void Registry::TraceHealthTick(int64 nowMs)
    {
        uint32 const intervalMs = HealthTraceIntervalS() * 1000;
        for (auto& [owner, e] : _encounters)
        {
            if (e.ending || !HpTrace::Due(e.traceNextMs, nowMs, intervalMs))
                continue;
            if (!e.traceBegun)
            {
                // A late begin (the trace turned on mid-fight, or the owner was not on the map yet).
                if (!TraceableOwner(FindUnit(owner)))
                    continue;
                e.traceBegun = true;
                TraceHealth(e, HpTrace::Event::Begin, nowMs);
                continue;
            }
            TraceHealth(e, HpTrace::Event::Tick, nowMs);
        }
    }

    // A boss worth a trace line: a creature on the map that is no trigger and can be selected. Mechanic owners such as
    // Alzzin's tendril stalkers (CLEAR5: 44 of 123 lines) are not.
    bool Registry::TraceableOwner(Unit const* unit)
    {
        if (!unit || !unit->IsCreature())
            return false;
        Creature const* creature = unit->ToCreature();
        return !creature->IsTrigger() && !creature->HasUnitFlag(UNIT_FLAG_NOT_SELECTABLE);
    }

    void Registry::TraceHealth(Encounter const& e, HpTrace::Event event, int64 nowMs) const
    {
        HpTrace::Sample s;
        s.mapId = _map->GetId();
        s.instanceId = _map->GetInstanceId();
        s.sinceBeginMs = nowMs - e.traceBeginMs;
        s.event = event;
        if (Unit const* unit = FindUnit(e.owner))
        {
            s.entry = unit->GetEntry();
            s.name = unit->GetName();
            s.hpPct = unit->IsAlive() ? unit->GetHealthPct() : 0.f;
        }
        else
        {
            s.entry = e.owner.GetEntry();
            s.name = "?";
        }
        for (EncounterUnit const& u : e.units)
            if (Unit const* add = FindUnit(u.guid); add && add->IsAlive())
                s.adds.emplace_back(add->GetEntry(), add->GetHealthPct());
        LOG_INFO("module.bossmechanics", "{}", HpTrace::FormatLine(s));
    }

    void Registry::Remove(ActiveMechanic& m)
    {
        if (EngineBridge* bridge = GetEngineBridge())
            bridge->DespawnMarkers(_map, m);
        if (m.fizzled && !m.cancelled)
        {
            ResolveResult r = BaseResult(m, 0);
            r.fizzled = true;
            Report(m, r);
        }
    }

    void Registry::Step(ActiveMechanic& m, Milliseconds now)
    {
        switch (m.kind)
        {
            case Kind::Zone:
            case Kind::Frontal:
                if (m.zoneSet)
                    StepZoneSet(m, now);    // Zul'Gurub BM-Z1
                else
                    StepShape(m, now);
                break;
            case Kind::Spread:
            case Kind::RunOut:
                StepCarriers(m, now);
                break;
            case Kind::Stack:
            case Kind::Soak:
                StepStackSoak(m, now);
                break;
            case Kind::Bait:
                StepBait(m, now);
                break;
            case Kind::HoldStill:
                StepHoldStill(m, now);
                break;
            case Kind::Spot:
                StepSpot(m, now);
                break;
            case Kind::Jump:
                StepJump(m, now);
                break;
            case Kind::Hide:
                StepHide(m, now);
                break;
            case Kind::Gaze:
                StepGaze(m, now);
                break;
            case Kind::Quiet:
                StepQuiet(m, now);      // Zul'Gurub BM-Z1
                break;
            case Kind::Search:
                StepSearch(m, now);     // Zul'Gurub BM-Z2
                break;
            case Kind::Screen:
                StepScreen(m, now);     // Zul'Gurub BM-Z2
                break;
            case Kind::Pools:
                StepPools(m, now);      // Zul'Gurub BM-Z3
                break;
        }
    }

    void Registry::StepShape(ActiveMechanic& m, Milliseconds now)
    {
        if (m.mine)
            return StepMine(m, now);
        if (m.projectile)
            return StepProjectile(m, now);
        if (m.persist)
            return StepPersistent(m, now);
        if (now < m.resolveAt && !m.detonateRequested)
            return;
        m.detonateRequested = false;
        Geo::Pose pose;
        Shape const shape = EffectiveShape(m, pose);
        ResolveResult r = BaseResult(m, 0);
        r.hits = ResolvePass(m, 0, pose, shape, ShapeExclude(m));
        r.count = r.hits.size();
        m.resolved = true;
        m.finished = true;
        Report(m, r);
    }

    void Registry::StepPersistent(ActiveMechanic& m, Milliseconds now)
    {
        uint32 pass = 0;
        if (TakePersistPass(m, now, pass))
        {
            m.resolved = true;
            Geo::Pose pose;
            Shape const shape = EffectiveShape(m, pose);
            ResolveResult r = BaseResult(m, pass);
            r.hits = ResolvePass(m, pass, pose, shape, ShapeExclude(m));
            r.count = r.hits.size();
            Report(m, r);
        }
        if (m.resolved && now >= m.persist->until)
            m.finished = true;
    }

    void Registry::StepProjectile(ActiveMechanic& m, Milliseconds now)
    {
        if (m.detonateRequested)
        {
            m.detonateRequested = false;
            LOG_WARN("module.bossmechanics", "Detonate on projectile mechanic {} ignored", m.id);
        }
        if (now < m.resolveAt)
            return;

        Projectile& pr = *m.projectile;
        ProjectileParams const params = ProjectileParamsOf(m);
        Milliseconds const elapsed = now - m.resolveAt;
        Geo::Pose pose;
        Shape const shape = EffectiveShape(m, pose);
        std::vector<SweepBand> bands;
        bool done = false;
        uint32 passesDone = 0;

        if (!pr.unit.IsEmpty())
        {
            if (Unit const* u = FindUnit(pr.unit))
            {
                float const s = Geo::ToLineCoords(shape, pose, ToVec(u->GetPosition())).s;
                if (!pr.trackedStarted)
                {
                    pr.lastTrackedS = s;
                    pr.trackedStarted = true;
                }
                bands = TrackedSweep(pr.lastTrackedS, s, params.halfLength, params.outAndBack, pr.trackedPass);
                pr.lastTrackedS = s;
            }
            else
                done = true;
            if (now >= m.expireAt)
                done = true;
            passesDone = pr.trackedPass;
        }
        else
        {
            bands = SweptBands(params, pr.lastElapsed, elapsed);
            pr.lastElapsed = elapsed;
            Milliseconds const duration = ProjectileDuration(params);
            if (params.outAndBack && elapsed >= MsOf(ProjectileReturnStart(params)))
                passesDone = 1;
            if (elapsed >= duration)
                done = true;
        }

        ObjectGuid const exclude = ShapeExclude(m);
        for (SweepBand const& band : bands)
            ResolvePass(m, band.pass, pose, shape, exclude, ObjectGuid::Empty, band);
        m.resolved = true;

        uint32 const passesTotal = params.outAndBack ? 2 : 1;
        if (done)
            passesDone = passesTotal;
        while (pr.passesReported < passesDone)
        {
            uint32 const pass = pr.passesReported++;
            ResolveResult r = BaseResult(m, pass);
            GuidSet const& hit = m.hitPerPass[pass];
            r.hits.assign(hit.begin(), hit.end());
            r.count = r.hits.size();
            Report(m, r);
        }
        if (done)
            m.finished = true;
    }

    void Registry::StepMine(ActiveMechanic& m, Milliseconds now)
    {
        MineState& mine = *m.mine;
        if (now >= m.expireAt)
        {
            m.fizzled = true;
            m.finished = true;
            return;
        }
        Geo::Pose pose;
        Shape const shape = EffectiveShape(m, pose);
        bool detonate = false;
        if (m.detonateRequested)
        {
            m.detonateRequested = false;
            mine.armed = true;
            mine.spent = true;
            detonate = true;
        }
        else if (now >= mine.armAt)
        {
            std::vector<ObjectGuid> inside;
            for (Player* p : CandidatePlayers(m))
                if (IsEligible(m, p) && Geo::Contains(shape, pose, ToVec(p->GetPosition())))
                    inside.push_back(p->GetGUID());
            bool const wasArmed = mine.armed;
            detonate = mine.Update(now, inside) == MineState::Step::Detonate;
            if (!wasArmed && mine.armed)
                BumpRevision();     // bots: hot at the arming moment only -> hot until it expires
        }
        if (!detonate)
            return;
        ResolveResult r = BaseResult(m, 0);
        r.hits = ResolvePass(m, 0, pose, shape);
        r.count = r.hits.size();
        m.resolved = true;
        m.finished = true;
        Report(m, r);
    }

    void Registry::StepCarriers(ActiveMechanic& m, Milliseconds now)
    {
        // Scarlet Monastery F15: a lasting Spread or RunOut (Persistent) judges every carrier's circle at every tick
        // from its resolve to `until` (tick 0: once, then the rings linger); each tick is one onResolve.
        uint32 tick = 0;
        if (m.persist)
        {
            if (!TakePersistPass(m, now, tick))
            {
                if (m.resolved && now >= m.persist->until)
                    m.finished = true;
                return;
            }
        }
        else
        {
            if (now < m.resolveAt && !m.detonateRequested)
                return;
            m.detonateRequested = false;
        }
        ResolveResult r = BaseResult(m, tick);
        Unit const* owner = FindUnit(m.owner);
        Shape circle = Shape::Circle(m.shape.radius);
        circle.zTolerance = m.shape.zTolerance;
        uint32 carrier = 0;
        for (ObjectGuid const& c : Carriers(m))
        {
            uint32 const thisPass = m.persist ? Judge::CarrierPass(tick, carrier) : carrier;
            ++carrier;
            Unit const* cu = FindUnit(c);
            if (!cu || !cu->IsAlive())
                continue;
            Geo::Pose const cp = ToPose(cu->GetPosition());
            std::vector<ObjectGuid> hits;
            if (m.kind == Kind::RunOut && m.measuredFrom == MeasuredFrom::Owner)
            {
                // L15: the carrier fails (is hit) when it is closer than r to the owner.
                if (owner && Geo::Contains(circle, ToPose(owner->GetPosition()), ToVec(cu->GetPosition())))
                    hits = ResolvePass(m, thisPass, cp, circle, ObjectGuid::Empty, c);
            }
            else if (PerPlayerRadius(m))
            {
                // Stormwind Stockade BM-S (F33): the search circle covers the widest radius among the candidates;
                // InsideCtx judges each at the pair range with this carrier (§7 #22 A).
                float const mine = SpreadRadiusOf(m, cu);
                std::vector<float> others;
                for (Player* p : CandidatePlayers(m))
                    if (p->GetGUID() != c)
                        others.push_back(SpreadRadiusOf(m, p));
                Shape wide = Shape::Circle(SpreadRange::PassRadius(mine, others));
                wide.zTolerance = m.shape.zTolerance;
                hits = ResolvePass(m, thisPass, cp, wide, c, ObjectGuid::Empty, std::nullopt, mine);
            }
            else
                hits = ResolvePass(m, thisPass, cp, circle, c);
            r.hits.insert(r.hits.end(), hits.begin(), hits.end());
        }
        r.count = r.hits.size();
        m.resolved = true;
        if (!m.persist || now >= m.persist->until)
            m.finished = true;
        Report(m, r);
    }

    void Registry::StepStackSoak(ActiveMechanic& m, Milliseconds now)
    {
        if (m.persist)
        {
            // Lasting (B2): judged at every pass from resolveAt (tick 0: once, then it lingers for Contains).
            uint32 pass = 0;
            if (TakePersistPass(m, now, pass))
            {
                m.resolved = true;
                JudgeStackSoak(m, pass, now);
            }
            if (m.resolved && now >= m.persist->until)
                m.finished = true;
            return;
        }
        if (now < m.resolveAt && !m.detonateRequested)
            return;
        m.detonateRequested = false;
        m.resolved = true;
        m.finished = true;
        JudgeStackSoak(m, 0, now);
    }

    void Registry::JudgeStackSoak(ActiveMechanic& m, uint32 pass, Milliseconds now)
    {
        ResolveResult r = BaseResult(m, pass);
        std::vector<ObjectGuid> missed;
        if (m.IsCluster())
        {
            // B3: no anchor; each eligible player needs clusterMinOthers eligible players within the radius.
            Shape circle = Shape::Circle(m.shape.radius);
            circle.zTolerance = m.shape.zTolerance;
            std::vector<ObjectGuid> guids;
            std::vector<Geo::Vec3> points;
            for (Player* p : CandidatePlayers(m))
            {
                if (!IsEligible(m, p))
                    continue;
                guids.push_back(p->GetGUID());
                points.push_back(ToVec(p->GetPosition()));
            }
            std::vector<bool> miss(guids.size(), false);
            for (std::size_t i : Judge::ClusterMisses(circle, points, m.clusterMinOthers))
                miss[i] = true;
            for (std::size_t i = 0; i < guids.size(); ++i)
                (miss[i] ? missed : r.hits).push_back(guids[i]);
        }
        else
        {
            Geo::Pose pose;
            Shape const shape = EffectiveShape(m, pose);
            for (Player* p : CandidatePlayers(m))
            {
                if (!IsEligible(m, p))
                    continue;
                if (Geo::Contains(shape, pose, ToVec(p->GetPosition())))
                    r.hits.push_back(p->GetGUID());
                else if (m.kind == Kind::Stack)
                    missed.push_back(p->GetGUID());
            }
        }
        r.count = r.hits.size();
        // MissedStack at most once per player per mechanic (a lasting Stack judges every pass).
        for (ObjectGuid const& g : missed)
            if (m.failedPlayers.insert(g).second)
                PlayerFailure(m, g, FailureEvent::Type::MissedStack);
        if (m.kind == Kind::Soak
            && Judge::PostMissedSoak(m.missedSoak, Judge::SoakShort(r.count, m.soakCount), m.soakWasShort))
        {
            FailureEvent e;
            e.encounter = m.owner;
            e.mechanicId = m.id;
            e.tag = m.tag;
            e.kind = m.kind;
            e.type = FailureEvent::Type::MissedSoak;
            e.at = now;
            PostFailure(e);
        }
        Report(m, r);
    }

    void Registry::StepBait(ActiveMechanic& m, Milliseconds now)
    {
        if (now < m.resolveAt && !m.detonateRequested)
            return;
        m.detonateRequested = false;
        Unit const* owner = FindUnit(m.owner);
        Geo::Pose const from = owner ? ToPose(owner->GetPosition()) : m.lastPose;
        ObjectGuid const pick = BaitPick(m);

        Player* farthest = nullptr;
        float farDist = -1.f;
        std::vector<std::pair<ObjectGuid, float>> dists;
        for (Player* p : CandidatePlayers(m))
        {
            if (!IsEligible(m, p))
                continue;
            float const d = Geo::Dist2d(from.x, from.y, p->GetPositionX(), p->GetPositionY());
            dists.emplace_back(p->GetGUID(), d);
            if (d > farDist || (d == farDist && farthest && p->GetGUID() < farthest->GetGUID()))
            {
                farDist = d;
                farthest = p;
            }
        }

        ResolveResult r = BaseResult(m, 0);
        m.resolved = true;
        m.finished = true;
        if (farthest)
        {
            ObjectGuid const target = farthest->GetGUID();
            r.picked = target;
            m.baitTarget = target;
            Geo::Pose const tp = ToPose(farthest->GetPosition());
            Shape circle = Shape::Circle(Judge::BaitHitRadius(m.shape.radius));     // B4: Radius(yd)
            circle.zTolerance = m.shape.zTolerance;
            r.hits = ResolvePass(m, 0, tp, circle, ObjectGuid::Empty,
                Judge::BaitHitsPickOnly(m.shape.radius) ? target : ObjectGuid::Empty);
            for (auto const& [g, d] : dists)
                if (g != target && d > m.othersRange)
                    PlayerFailure(m, g, FailureEvent::Type::MissedBait);
            if (!pick.IsEmpty() && pick != target)
                PlayerFailure(m, target, FailureEvent::Type::MissedBait);
        }
        r.count = r.hits.size();
        Report(m, r);
    }

    void Registry::StepHoldStill(ActiveMechanic& m, Milliseconds now)
    {
        if (now < m.resolveAt)
            return;
        if (!m.resolved)
        {
            m.resolved = true;
            if (m.targets.empty())
            {
                for (Player* p : CandidatePlayers(m))
                    if (IsEligible(m, p))
                        m.holdStart[p->GetGUID()] = p->GetPosition();
            }
            else
            {
                for (ObjectGuid const& g : m.targets)
                    if (Unit const* u = FindUnit(g))
                        m.holdStart[g] = u->GetPosition();
            }
        }
        for (auto const& [g, start] : m.holdStart)
        {
            if (m.failedPlayers.count(g))
                continue;
            Unit const* u = FindUnit(g);
            if (!u || !u->IsAlive())
                continue;
            if (Judge::HoldStillMoved(u->GetExactDist2d(start), m.holdTolerance))
            {
                m.failedPlayers.insert(g);
                PlayerFailure(m, g, FailureEvent::Type::Moved);
            }
        }
        if (m.holdStrict)
            StepStrictHold(m);     // Razorfen Kraul BM-R1 (F52): acting counts too, in the same ledger
        if (now < m.expireAt)
            return;
        m.finished = true;
        ResolveResult r = BaseResult(m, 0);
        r.hits.assign(m.failedPlayers.begin(), m.failedPlayers.end());
        r.count = r.hits.size();
        Report(m, r);
    }

    // Razorfen Kraul BM-R1 (F52): the strict HoldStill's act judge, after the move judge of the same tick (a player
    // who moved already failed: one failure per player). Polled: casting a non-melee spell, swinging or shooting, a pet
    // or guardian (not a totem) attacking or casting; noted by the spell hook: any cast completed in the window
    // (strictActs, instants included). Each posts `Acted` once.
    void Registry::StepStrictHold(ActiveMechanic& m)
    {
        KeepStrictHoldGateOpen(m.expireAt + Milliseconds(1000));
        for (auto const& [g, start] : m.holdStart)
        {
            if (m.failedPlayers.count(g))
                continue;
            Unit* u = FindUnit(g);
            Player* p = u ? u->ToPlayer() : nullptr;
            bool acted = m.strictActs.count(g) != 0;
            if (!acted && p && p->IsInWorld() && p->IsAlive())
            {
                bool const casting = p->IsNonMeleeSpellCast(false, false, true);
                bool const swinging = (p->GetVictim() && p->HasUnitState(UNIT_STATE_MELEE_ATTACKING))
                    || p->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL) != nullptr;
                bool petActing = false;
                for (Unit const* pet : p->m_Controlled)
                    if (pet && pet->IsInWorld() && pet->IsAlive() && !pet->IsTotem()
                        && ((pet->GetVictim() && pet->HasUnitState(UNIT_STATE_MELEE_ATTACKING))
                            || pet->IsNonMeleeSpellCast(false, false, true)))
                        petActing = true;
                acted = Quiet::StrictActed(casting, swinging, petActing);
            }
            if (acted && u && u->IsAlive())
            {
                m.failedPlayers.insert(g);
                PlayerFailure(m, g, FailureEvent::Type::Acted);
            }
        }
        m.strictActs.clear();
    }

    void Registry::StepSpot(ActiveMechanic& m, Milliseconds now)
    {
        if (now < m.resolveAt && !m.detonateRequested)
            return;
        m.detonateRequested = false;
        m.resolved = true;
        m.finished = true;
        ResolveResult r = BaseResult(m, 0);
        Shape circle = Shape::Circle(m.shape.radius);
        circle.zTolerance = m.shape.zTolerance;
        std::vector<ObjectGuid> off;
        for (auto const& [g, spot] : m.spots)
        {
            Unit const* u = FindUnit(g);
            if (!u || !u->IsAlive())
                continue;
            if (Geo::Contains(circle, ToPose(spot), ToVec(u->GetPosition())))
                r.hits.push_back(g);
            else
                off.push_back(g);
        }
        for (ObjectGuid const& g : off)
            PlayerFailure(m, g, FailureEvent::Type::OffSpot);
        r.count = r.hits.size();
        Report(m, r);
    }

    // Jump (Stratholme X3): at the resolve, every eligible player inside who is in the air (JumpClearBy) is spared;
    // the resolve spell (damage, Weakened, rider) hits the rest. Who is in the air is judged once, before the cast, so
    // the filter, the result and the log agree.
    void Registry::StepJump(ActiveMechanic& m, Milliseconds now)
    {
        SampleHops(m, now);
        if (now < m.resolveAt && !m.detonateRequested)
            return;
        // F-2b (R-2-FW m-1): the sweep passes at the resolve, not at the (possibly late) map update that judges it;
        // an early detonation passes now.
        Milliseconds const at = std::min(now, m.resolveAt);
        m.detonateRequested = false;
        Geo::Pose pose;
        Shape const shape = EffectiveShape(m, pose);
        bool const countPlanned = GetConfig().bots.jumpCountPlanned;
        uint32 by[Jump::kClearByCount] = {};
        m.jumpCleared.clear();
        for (Player* p : CandidatePlayers(m))
        {
            if (!IsEligible(m, p) || !Geo::Contains(shape, pose, ToVec(p->GetPosition())))
                continue;
            Jump::ClearBy const c = JumpClearBy(m, p, at, countPlanned);
            ++by[static_cast<uint8>(c)];
            if (c != Jump::ClearBy::None)
                m.jumpCleared.insert(p->GetGUID());
        }
        ResolveResult r = BaseResult(m, 0);
        r.hits = ResolvePass(m, 0, pose, shape);
        r.count = r.hits.size();
        r.cleared.assign(m.jumpCleared.begin(), m.jumpCleared.end());
        m.resolved = true;
        m.finished = true;
        if (GetConfig().debug || GetConfig().bots.debug)
            LOG_INFO("module.bossmechanics", "Jump {} (tag {}): {} in the air ({} falling, {} hop, {} planned), {} on "
                "the ground, {} hit; {} hop(s) noted", m.id, m.tag, r.cleared.size(),
                by[static_cast<uint8>(Jump::ClearBy::Falling)], by[static_cast<uint8>(Jump::ClearBy::Hop)],
                by[static_cast<uint8>(Jump::ClearBy::Planned)], by[static_cast<uint8>(Jump::ClearBy::None)],
                r.hits.size(), m.hops.size());
        Report(m, r);
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Hide (Blackrock Depths BD1; MechanicHide.h)
    // ----------------------------------------------------------------------------------------------------------------
    Position Registry::HideSource(ActiveMechanic const& m) const
    {
        Geo::Pose const pose = AnchorPose(m);
        return Position(pose.x, pose.y, pose.z, pose.o);
    }

    bool Registry::HideSees(ActiveMechanic const& m, Position const& p, Unit const* who) const
    {
        if (!m.hide)
            return false;
        HideSpec const& spec = m.hide->spec;
        // Dire Maul BM-D3 (F56): a Geometric() Hide judges by the live blockers' plane shadow, not by a ray.
        if (spec.geometric)
            return !Hide::InAnyShadow2d(ToVec(HideSource(m)), HideLiveBlockers(m), ToVec(p));
        Unit const* src = m.anchor.IsUnit() ? FindUnit(m.anchor.unit) : nullptr;
        if (src && !src->IsInWorld())
            src = nullptr;
        // A unit in the map: the core's own check (both ends lifted by their collision heights, the source's by
        // eyeHeight when set, the ray starting reachYd toward the target).
        if (src && who && who->IsInWorld() && who->GetMap() == _map)
            return src->IsWithinLOSInMap(who, VMAP::ModelIgnoreFlags::Nothing, LINEOFSIGHT_ALL_CHECKS, spec.eyeHeight,
                spec.reachYd);
        // A bare point (or the source is gone): one ray from the source's eye to the point at chest height.
        Position const from = HideSource(m);
        float const eye = spec.eyeHeight ? *spec.eyeHeight : (src ? src->GetCollisionHeight() : Hide::kTargetHeightYd);
        float sx = from.GetPositionX();
        float sy = from.GetPositionY();
        float const sz = from.GetPositionZ() + eye;
        float const dist = Geo::Dist2d(sx, sy, p.GetPositionX(), p.GetPositionY());
        if (spec.reachYd > 0.f && dist > 0.01f)
        {
            float const step = std::min(spec.reachYd, dist) / dist;
            sx += (p.GetPositionX() - sx) * step;
            sy += (p.GetPositionY() - sy) * step;
        }
        uint32 const phase = src ? src->GetPhaseMask() : (who ? who->GetPhaseMask() : uint32(PHASEMASK_NORMAL));
        return _map->isInLineOfSight(sx, sy, sz, p.GetPositionX(), p.GetPositionY(),
            p.GetPositionZ() + Hide::kTargetHeightYd, phase, LINEOFSIGHT_ALL_CHECKS, VMAP::ModelIgnoreFlags::Nothing);
    }

    std::vector<Hide::Blocker> Registry::HideLiveBlockers(ActiveMechanic const& m) const
    {
        std::vector<Hide::Blocker> out;
        if (!m.hide)
            return out;
        for (HideBlocker const& b : m.hide->spec.blockers)
        {
            if (b.go.IsEmpty())
            {
                out.push_back({ ToVec(b.point), b.radius });
                continue;
            }
            GameObject const* go = _map->GetGameObject(b.go);
            if (go && go->IsInWorld() && go->isSpawned())
                out.push_back({ ToVec(go->GetPosition()), b.radius });
        }
        return out;
    }

    void Registry::PlaceHide(ActiveMechanic& m, bool force)
    {
        if (!m.hide)
            return;
        HideState& h = *m.hide;

        // The blockers alive now: a game object while it is spawned in this map, a point always.
        std::vector<HideState::LiveBlocker> live;
        for (HideBlocker const& b : h.spec.blockers)
        {
            if (b.go.IsEmpty())
            {
                live.push_back({ b.point, b.radius });
                continue;
            }
            GameObject const* go = _map->GetGameObject(b.go);
            if (go && go->IsInWorld() && go->isSpawned())
            {
                live.push_back({ go->GetPosition(), b.radius });
                // A display with no entry in GameObjectModels.dtree has no collision model: it never blocks the ray,
                // so every spot reads Seen (R-1-FW MIN-6). Once per Hide, whatever the debug switches.
                if (!go->m_model && !h.warnedNoModel && !h.spec.geometric)
                {
                    h.warnedNoModel = true;
                    LOG_WARN("module.bossmechanics", "Hide {} (tag {}): blocker {} (entry {}, display {}) has no "
                        "collision model: it blocks no line of sight", m.id, m.tag, go->GetGUID().ToString(),
                        go->GetEntry(), go->GetDisplayId());
                }
            }
        }

        // A lasting zone at `at`: a mine, or a persistent zone that outlasts the resolve (a crack the bot would stand
        // in; a storm on a moving unit). WatchZones (Uldaman BM-U, F33): anywhere in the spot's region round `at`.
        auto onLastingZone = [this, &m, &h](Position const& at)
        {
            float const r = h.spec.watchZones ? h.spec.spotRadiusYd : 0.f;
            for (Geo::Vec3 const& v : Hide::SpotSamples(ToVec(at), r))
            {
                Position const q(v.x, v.y, v.z);
                for (auto const& [oid, other] : _mechanics)
                {
                    if (oid == m.id || other.cancelled || other.finished || other.decoy || !other.IsShapeKind())
                        continue;
                    bool const lasting = other.mine || (other.persist && other.persist->until > m.resolveAt);
                    if (lasting && ContainsPoint(other, q))
                        return true;
                }
            }
            return false;
        };

        // The players judged: eligible and in range of the source now.
        Position const src = HideSource(m);
        Geo::Pose const srcPose = ToPose(src);
        std::vector<Hide::Seeker> seekers;
        std::vector<ObjectGuid> guids;
        GuidSet judged;
        for (Player* p : CandidatePlayers(m))
        {
            if (!IsEligible(m, p) || !Geo::Contains(m.shape, srcPose, ToVec(p->GetPosition())))
                continue;
            seekers.push_back({ p->GetGUID().GetRawValue(), ToVec(p->GetPosition()) });
            guids.push_back(p->GetGUID());
            judged.insert(p->GetGUID());
        }

        // Uldaman BM-U (F34): an InTurn Hide costs each player's walk from their spot behind the owner's latest
        // earlier InTurn Hide still pending (Hide::ChainOrigin), so the gales' lees chain. A change there places
        // this one again; an earlier Hide that resolved changes nothing (the player walks on from that spot).
        std::unordered_map<ObjectGuid, Position> chained;
        if (m.inTurn)
        {
            std::unordered_map<ObjectGuid, std::vector<Hide::PriorSpot>> prior;
            for (auto const& [oid, other] : _mechanics)
            {
                if (oid == m.id || !other.inTurn || !other.hide || other.owner != m.owner || other.cancelled
                    || other.finished || other.resolved)
                    continue;
                for (ObjectGuid const& g : guids)
                {
                    auto const it = other.hide->spots.find(g);
                    if (it != other.hide->spots.end())
                        prior[g].push_back({ static_cast<int64>(other.resolveAt.count()), ToVec(it->second) });
                }
            }
            for (std::size_t i = 0; i < guids.size(); ++i)
            {
                auto const it = prior.find(guids[i]);
                Geo::Vec3 o;
                if (it == prior.end() || !Hide::ChainOrigin(it->second, static_cast<int64>(m.resolveAt.count()), o))
                    continue;
                seekers[i].p = o;
                chained[guids[i]] = Position(o.x, o.y, o.z);
            }
        }
        bool chainMoved = false;
        for (auto const& [g, at] : chained)
        {
            auto const it = h.chainedFrom.find(g);
            if (it == h.chainedFrom.end() || it->second.GetExactDist(&at) > Hide::kChainMovedYd)
            {
                chainMoved = true;
                break;
            }
        }
        // Uldaman BM-U (F33): WatchZones places again once a lasting zone reaches a spot that was good.
        bool zoneReached = false;
        if (h.spec.watchZones && h.placed)
        {
            for (ObjectGuid const& g : h.goodSpots)
            {
                auto const it = h.spots.find(g);
                if (it != h.spots.end() && onLastingZone(it->second))
                {
                    zoneReached = true;
                    break;
                }
            }
        }
        if (!force && h.placed && !Hide::NeedsReplace(h.live.size(), live.size(), judged != h.placedFor,
            src.GetExactDist(&h.placedFrom), chainMoved, zoneReached))
            return;

        // Each candidate spot on the floor (as `.mech minefield` places its mines), then judged: no floor, seen by
        // the source (one real ray), on a lasting zone (a crack the bot would stand in), else good.
        Unit const* srcUnit = m.anchor.IsUnit() ? FindUnit(m.anchor.unit) : nullptr;
        uint32 const phase = srcUnit ? srcUnit->GetPhaseMask() : uint32(PHASEMASK_NORMAL);
        auto ground = [this, phase](Geo::Vec3 const& c, float& z)
        {
            float const g = _map->GetHeight(phase, c.x, c.y, c.z + 2.f, true, 10.f);
            if (g <= INVALID_HEIGHT || std::fabs(g - c.z) > 5.f)
                return false;
            z = g;
            return true;
        };
        auto badness = [&](Geo::Vec3 const& c)
        {
            float z = c.z;
            if (!ground(c, z))
                return Hide::SpotBadness::OffFloor;
            Position const at(c.x, c.y, z);
            if (HideSees(m, at))
                return Hide::SpotBadness::Seen;
            if (onLastingZone(at))
                return Hide::SpotBadness::OnLastingZone;
            return Hide::SpotBadness::Good;
        };

        std::vector<Hide::Blocker> blockers;
        blockers.reserve(live.size());
        for (HideState::LiveBlocker const& b : live)
            blockers.push_back({ ToVec(b.at), b.radius });
        Hide::Params params;
        params.behindYd = h.spec.behindYd;
        params.share = h.spec.share;
        std::vector<Hide::Placement> const placed = Hide::Assign(ToVec(src), blockers, seekers, params, badness);

        std::unordered_map<ObjectGuid, Position> spots;
        std::unordered_map<ObjectGuid, uint32> blockerOf;
        GuidSet good;
        uint32 bad = 0;
        for (std::size_t i = 0; i < placed.size(); ++i)
        {
            Hide::Placement const& pl = placed[i];
            if (pl.blocker == Hide::kNoBlocker)
                continue;
            float z = pl.spot.z;
            ground(pl.spot, z);
            spots[guids[i]] = Position(pl.spot.x, pl.spot.y, z);
            blockerOf[guids[i]] = pl.blocker;
            if (pl.badness != Hide::SpotBadness::Good)
                ++bad;
            else
                good.insert(guids[i]);
        }

        bool changed = spots.size() != h.spots.size() || live.size() != h.live.size();
        for (auto const& [g, at] : spots)
        {
            auto it = h.spots.find(g);
            if (changed || it == h.spots.end() || it->second.GetExactDist(&at) > 0.1f)
            {
                changed = true;
                break;
            }
        }
        h.live = std::move(live);
        h.spots = std::move(spots);
        h.blockerOf = std::move(blockerOf);
        h.goodSpots = std::move(good);
        h.chainedFrom = std::move(chained);
        h.placedFor = std::move(judged);
        h.placedFrom = src;
        h.placed = true;
        h.badSpots = bad;
        ++h.placements;
        if (!h.spots.empty() && bad == h.spots.size() && !h.warnedAllBad)
        {
            h.warnedAllBad = true;
            LOG_WARN("module.bossmechanics", "Hide {} (tag {}): none of the {} spot(s) behind {} blocker(s) is good "
                "(seen by the source, off the floor or on a lasting zone)", m.id, m.tag, h.spots.size(), h.live.size());
        }
        if (changed)
            BumpRevision();
        if (GetConfig().debug || GetConfig().bots.debug)
            LOG_INFO("module.bossmechanics", "Hide {} (tag {}): placement {}: {} player(s) behind {} blocker(s), {} "
                "spot(s) not good{}", m.id, m.tag, h.placements, h.spots.size(), h.live.size(), bad,
                changed ? "" : " (unchanged)");
    }

    // Hide (Blackrock Depths BD1): before the resolve the spots follow the blockers, the players in range and the
    // source (PlaceHide, only on a change); at the resolve every eligible player in range is judged once with real
    // line of sight from the source (HideSees), so the filter, the result and the log agree, and the resolve spell
    // (damage, Weakened, rider) hits the ones the source sees.
    void Registry::StepHide(ActiveMechanic& m, Milliseconds now)
    {
        if (!m.hide)
        {
            m.finished = true;
            return;
        }
        if (now < m.resolveAt && !m.detonateRequested)
        {
            PlaceHide(m, false);
            return;
        }
        m.detonateRequested = false;
        HideState& h = *m.hide;
        Geo::Pose const pose = AnchorPose(m);
        h.hidden.clear();
        uint32 judged = 0;
        for (Player* p : CandidatePlayers(m))
        {
            if (!IsEligible(m, p) || !Geo::Contains(m.shape, pose, ToVec(p->GetPosition())))
                continue;
            ++judged;
            if (!HideSees(m, p->GetPosition(), p))
                h.hidden.insert(p->GetGUID());
        }
        ResolveResult r = BaseResult(m, 0);
        r.hits = ResolvePass(m, 0, pose, m.shape);
        r.count = r.hits.size();
        r.cleared.assign(h.hidden.begin(), h.hidden.end());
        m.resolved = true;
        m.finished = true;
        if (GetConfig().debug || GetConfig().bots.debug)
            LOG_INFO("module.bossmechanics", "Hide {} (tag {}): {} judged, {} hidden, {} hit; {} blocker(s) live at "
                "the last of {} placement(s)", m.id, m.tag, judged, h.hidden.size(), r.hits.size(), h.live.size(),
                h.placements);
        Report(m, r);
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Gaze (Scarlet Monastery F13; MechanicGaze.h)
    // ----------------------------------------------------------------------------------------------------------------
    Position Registry::GazeSource(ActiveMechanic const& m) const
    {
        Geo::Pose const pose = AnchorPose(m);
        return Position(pose.x, pose.y, pose.z, pose.o);
    }

    bool Registry::GazeFaces(ActiveMechanic const& m, Position const& p, float facing) const
    {
        if (!m.gaze)
            return false;
        return Gaze::Faces(ToVec(p), facing, ToVec(GazeSource(m)), m.gaze->spec.arcDeg);
    }

    // At the resolve every eligible player in range is judged once by its facing then (the server's orientation:
    // a human's last facing update, a bot's look-away turn); the ones facing away are spared, the rest are hit with
    // the Zone options (damage, rider, Weakened, onHit). onResolve's `cleared` lists who looked away.
    void Registry::StepGaze(ActiveMechanic& m, Milliseconds now)
    {
        if (!m.gaze)
        {
            m.finished = true;
            return;
        }
        if (now < m.resolveAt && !m.detonateRequested)
            return;
        m.detonateRequested = false;
        GazeState& g = *m.gaze;
        Geo::Pose const pose = AnchorPose(m);
        g.away.clear();
        uint32 judged = 0;
        for (Player* p : CandidatePlayers(m))
        {
            if (!IsEligible(m, p) || !Geo::Contains(m.shape, pose, ToVec(p->GetPosition())))
                continue;
            ++judged;
            if (!GazeFaces(m, p->GetPosition(), p->GetOrientation()))
                g.away.insert(p->GetGUID());
        }
        ResolveResult r = BaseResult(m, 0);
        r.hits = ResolvePass(m, 0, pose, m.shape);
        r.count = r.hits.size();
        r.cleared.assign(g.away.begin(), g.away.end());
        m.resolved = true;
        m.finished = true;
        if (GetConfig().debug || GetConfig().bots.debug)
            LOG_INFO("module.bossmechanics", "Gaze {} (tag {}): {} judged, {} looked away, {} hit", m.id, m.tag, judged,
                g.away.size(), r.hits.size());
        Report(m, r);
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Tank facing holds (Scarlet Monastery F6)
    // ----------------------------------------------------------------------------------------------------------------
    void Registry::HoldTankFacing(ObjectGuid owner, ObjectGuid source, Milliseconds until)
    {
        if (source.IsEmpty())
            return;
        Encounter& e = BeginEncounter(owner);
        e.facingHolds[source] = until;
        BumpRevision();
    }

    void Registry::ReleaseTankFacing(ObjectGuid owner, ObjectGuid source)
    {
        Encounter* e = FindEncounterMutable(owner);
        if (e && e->facingHolds.erase(source))
            BumpRevision();
    }

    bool Registry::TankFacingHeld(ObjectGuid source, Milliseconds now) const
    {
        if (source.IsEmpty())
            return false;
        for (auto const& [owner, e] : _encounters)
        {
            auto it = e.facingHolds.find(source);
            if (it != e.facingHolds.end() && now < it->second)
                return true;
        }
        for (auto const& [id, m] : _mechanics)
            if (m.holdTankFacing && m.IsActive(now) && !m.decoy
                && (m.holdFacingSource.IsEmpty() ? m.owner : m.holdFacingSource) == source)
                return true;
        return false;
    }
}
