/*
 * mod-boss-mechanics: the Zul'Gurub raid additions (BM-Z1, HANDOFF §3.2.4): the Quiet kind, ZoneSet and its ring
 * budget, the event taunt swap and the three-way kill together. The script API (Mechanic::Quiet, ZoneSet, ZoneSetAdd,
 * ZoneSetRemove, ZoneSetRead, TauntSwapNow, AddKillTogether; MechanicRef::NoAttack, AllowMove) and the registry's
 * steps for them (StepQuiet, StepZoneSet and the rings). The pure rules: MechanicQuiet.h, MechanicZoneSet.h,
 * MechanicTogether.h; the bots: MechanicBotRaid.cpp; README "Zul'Gurub additions (BM-Z1)".
 *
 * Razorfen Kraul BM-R1 (F52) adds the strict HoldStill here, as it reuses the Quiet rules (MechanicQuiet.h):
 * MechanicRef::Strict, Registry::HoldStillLists and NoteStrictCast, and the spell hook's gate; the judge itself is
 * Registry::StepHoldStill (MechanicRegistry.cpp); README "Razorfen Kraul additions (BM-R1)".
 */

#include "BossMechanics.h"
#include "BossMechanicsConfig.h"
#include "Creature.h"
#include "EngineBridge.h"
#include "GameTime.h"
#include "Log.h"
#include "Map.h"
#include "MechanicTauntSwap.h"
#include "MechanicTelegraph.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Spell.h"
#include "Unit.h"
#include <algorithm>
#include <atomic>
#include <cmath>

using namespace BossMechanics;

namespace
{
    constexpr char const* kLog = "module.bossmechanics";
    // A set's tick is at least this long (one resolve pass over the whole set).
    constexpr Milliseconds kMinZoneSetTick{ 100 };
    // Razorfen Kraul BM-R1 (F52): the strict HoldStill spell hook's gate (game time ms; -1: never opened) and how long
    // past a window's end it stays open.
    std::atomic<int64> sStrictHoldGateUntil{ -1 };
    constexpr Milliseconds kStrictGateSlack{ 1000 };
    // A set keeps the hit lists of this many recent passes (Weakened once per player reads its own set; older passes
    // are dropped so a set that ticks for the whole fight does not grow).
    constexpr uint32 kZoneSetPassesKept = 4;

    Map* MapOf(Unit const* owner, char const* what)
    {
        if (!owner || !owner->IsInWorld())
        {
            LOG_WARN(kLog, "Mechanic::{}: owner is null or not in world; ignored", what);
            return nullptr;
        }
        return owner->GetMap();
    }

    ActiveMechanic* SetOf(Unit const* owner, MechanicHandle set, char const* what)
    {
        Map* map = MapOf(owner, what);
        Registry* reg = map ? Registry::Get(map) : nullptr;
        ActiveMechanic* m = reg ? reg->FindMutable(set.id) : nullptr;
        if (!m || !m->zoneSet || m->cancelled || m->finished || m->owner != owner->GetGUID())
            return nullptr;
        return m;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// MechanicRef options
// ---------------------------------------------------------------------------------------------------------------------

MechanicRef& MechanicRef::NoAttack()
{
    ActiveMechanic const* cur = Get();
    bool const fits = cur && cur->kind == Kind::Quiet && cur->quiet && !cur->quiet->opened;
    if (ActiveMechanic* m = Edit("NoAttack", fits))
        m->quiet->spec.noAttack = true;
    return *this;
}

MechanicRef& MechanicRef::AllowMove()
{
    ActiveMechanic const* cur = Get();
    bool const fits = cur && cur->kind == Kind::Quiet && cur->quiet && !cur->quiet->opened;
    if (ActiveMechanic* m = Edit("AllowMove", fits))
        m->quiet->spec.allowMove = true;
    return *this;
}

// Razorfen Kraul BM-R1 (F52): the strict HoldStill. Set in the registering statement, before its window opens.
MechanicRef& MechanicRef::Strict()
{
    ActiveMechanic const* cur = Get();
    bool const fits = cur && cur->kind == Kind::HoldStill && !cur->resolved;
    if (ActiveMechanic* m = Edit("Strict", fits))
    {
        m->holdStrict = true;
        BossMechanics::KeepStrictHoldGateOpen(std::max(m->expireAt, m->resolveAt + m->holdWindow) + kStrictGateSlack);
    }
    return *this;
}

// ---------------------------------------------------------------------------------------------------------------------
// Razorfen Kraul BM-R1 (F52): the strict HoldStill's lists and spell hook
// ---------------------------------------------------------------------------------------------------------------------

void BossMechanics::KeepStrictHoldGateOpen(Milliseconds until)
{
    int64 const want = until.count();
    int64 cur = sStrictHoldGateUntil.load(std::memory_order_relaxed);
    while (cur < want && !sStrictHoldGateUntil.compare_exchange_weak(cur, want, std::memory_order_relaxed))
    {
    }
}

bool BossMechanics::StrictHoldGateOpen(Milliseconds now)
{
    return now.count() <= sStrictHoldGateUntil.load(std::memory_order_relaxed);
}

bool Registry::HoldStillLists(ActiveMechanic const& m, Player const* player) const
{
    if (m.kind != Kind::HoldStill || !player)
        return false;
    if (m.resolved)
        return m.holdStart.count(player->GetGUID()) != 0;
    if (!m.targets.empty())
        return m.targets.count(player->GetGUID()) != 0;
    return IsCandidate(m, player) && IsEligible(m, player);
}

void Registry::NoteStrictCast(Unit const* caster, bool triggered, Milliseconds now)
{
    if (!caster)
        return;
    Player const* player = caster->GetCharmerOrOwnerPlayerOrPlayerItself();
    bool const controlled = caster->IsPlayer() || caster->IsControlledByPlayer();
    if (!Quiet::CastIsNoise(triggered, caster->IsTotem(), player && controlled))
        return;
    ObjectGuid const g = player->GetGUID();
    for (auto& [id, m] : _mechanics)
    {
        if (m.kind != Kind::HoldStill || !m.holdStrict || m.cancelled || m.finished)
            continue;
        if (!Quiet::InWindow(m.resolveAt, m.expireAt, now) || m.failedPlayers.count(g))
            continue;
        if (HoldStillLists(m, player))
            m.strictActs.insert(g);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Registry: Quiet
// ---------------------------------------------------------------------------------------------------------------------

void Registry::StepQuiet(ActiveMechanic& m, Milliseconds now)
{
    if (!m.quiet)
    {
        m.finished = true;
        return;
    }
    if (now < m.resolveAt)
        return;
    QuietState& q = *m.quiet;
    if (!q.opened)
    {
        q.opened = true;
        m.resolved = true;
        if (m.targets.empty())
        {
            for (Player* p : CandidatePlayers(m))
                if (IsEligible(m, p))
                    q.listed.insert(p->GetGUID());
        }
        else
            q.listed = m.targets;
    }
    for (ObjectGuid const& g : q.listed)
    {
        if (m.failedPlayers.count(g))
            continue;
        Unit* u = FindUnit(g);
        Player* p = u ? u->ToPlayer() : nullptr;
        if (!p || !p->IsInWorld() || !p->IsAlive())
            continue;
        bool const casting = p->IsNonMeleeSpellCast(false, false, true);
        bool const swinging = (p->GetVictim() && p->HasUnitState(UNIT_STATE_MELEE_ATTACKING))
            || p->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL) != nullptr;
        if (Quiet::Acted(q.spec, casting, swinging))
        {
            m.failedPlayers.insert(g);
            PlayerFailure(m, g, FailureEvent::Type::Acted);
        }
    }
    if (now < m.expireAt)
        return;
    m.finished = true;
    ResolveResult r;
    r.mechanicId = m.id;
    r.tag = m.tag;
    r.kind = m.kind;
    r.hits.assign(m.failedPlayers.begin(), m.failedPlayers.end());
    r.count = static_cast<uint32>(r.hits.size());
    Report(m, r);
}

// ---------------------------------------------------------------------------------------------------------------------
// Registry: ZoneSet
// ---------------------------------------------------------------------------------------------------------------------

void Registry::StepZoneSet(ActiveMechanic& m, Milliseconds now)
{
    ZoneSets::State& s = *m.zoneSet;
    std::vector<uint64> gone;
    if (ZoneSets::Prune(s, now, gone))
    {
        DespawnZoneSetRings(m, gone);
        BumpRevision();
    }
    if (now < s.nextTick)
        return;
    s.nextTick = now + std::max(s.spec.tick, kMinZoneSetTick);
    ZoneSets::Bound const b = ZoneSets::LiveBound(s, now);
    if (!b.any)
        return;
    m.resolved = true;
    uint32 const pass = s.passes++;
    s.judgeAt = now;
    Geo::Pose const pose{ b.x, b.y, b.z, 0.f };
    Shape search = Shape::Circle(std::max(b.radius, ZoneSets::kMinRadiusYd));
    search.zTolerance = s.spec.zTolerance + b.zSpan;
    ResolveResult r;
    r.mechanicId = m.id;
    r.tag = m.tag;
    r.kind = m.kind;
    r.pass = pass;
    r.hits = ResolvePass(m, pass, pose, search);
    r.count = static_cast<uint32>(r.hits.size());
    if (ActiveMechanic* again = FindMutable(r.mechanicId))
        if (pass >= kZoneSetPassesKept)
            again->hitPerPass.erase(pass - kZoneSetPassesKept);
    Report(m, r);
}

void Registry::DespawnZoneSetRings(ActiveMechanic& /*m*/, std::vector<uint64> const& rings)
{
    for (uint64 raw : rings)
        if (Creature* c = _map->GetCreature(ObjectGuid(raw)))
            if (c->IsInWorld())
                c->DespawnOrUnsummon();
}

std::size_t Registry::ZoneSetRingCount() const
{
    std::size_t n = 0;
    for (auto const& [id, other] : _mechanics)
        if (other.zoneSet && !other.cancelled && !other.finished)
            for (ZoneSets::Circle const& c : other.zoneSet->circles)
                if (c.ring)
                    ++n;
    return n;
}

void Registry::DrawZoneSetRings(ActiveMechanic& m)
{
    ZoneSets::State& s = *m.zoneSet;
    if (!s.spec.rings)
        return;
    std::vector<std::size_t> wanted;
    for (std::size_t i = 0; i < s.circles.size(); ++i)
        if (!s.circles[i].ring && !s.circles[i].ringDropped)
            wanted.push_back(i);
    if (wanted.empty())
        return;
    std::size_t const budget = GetConfig().ZoneSetMarkerBudgetFor(_map->GetId());
    // The map's drawn rings (every live set), the oldest dropped first so the new ones fit.
    std::vector<ZoneSets::RingRef> drawn;
    for (auto const& [id, other] : _mechanics)
        if (other.zoneSet && !other.cancelled && !other.finished)
            for (ZoneSets::Circle const& c : other.zoneSet->circles)
                if (c.ring)
                    drawn.push_back({ id, c.id, c.addedAt });
    for (ZoneSets::RingRef const& drop : ZoneSets::RingsToDrop(drawn, budget, wanted.size()))
    {
        ActiveMechanic* other = FindMutable(drop.mechanicId);
        ZoneSets::Circle* c = other && other->zoneSet ? ZoneSets::Find(*other->zoneSet, drop.circleId) : nullptr;
        if (!c || !c->ring)
            continue;
        DespawnZoneSetRings(*other, { c->ring });
        c->ring = 0;
        c->ringDropped = true;
        ++other->zoneSet->ringsDropped;
    }
    // More new rings than the whole budget: only the newest budget's worth are drawn.
    std::size_t const skip = wanted.size() > budget ? wanted.size() - budget : 0;
    for (std::size_t k = 0; k < skip; ++k)
    {
        s.circles[wanted[k]].ringDropped = true;
        ++s.ringsDropped;
    }
    Unit const* owner = FindUnit(m.owner);
    uint32 const display = Ids::MarkerDisplay(static_cast<uint8>(m.color), Ids::MarkerShape::Ring);
    float const lift = GetConfig().lift;
    for (std::size_t k = skip; k < wanted.size(); ++k)
    {
        ZoneSets::Circle& c = s.circles[wanted[k]];
        Position const at(c.x, c.y, c.z + lift, 0.f);
        if (Creature* ring = Telegraph::SummonMarker(_map, at, owner, display, c.radius, m.markerInvisibility,
            m.phaseMask))
            c.ring = ring->GetGUID().GetRawValue();
    }
}

uint32 Registry::AddZoneSetCircle(uint32 id, Position const& at, float radius, Milliseconds from, Milliseconds until)
{
    ActiveMechanic* m = FindMutable(id);
    if (!m || !m->zoneSet || m->cancelled || m->finished)
        return 0;
    Milliseconds const now = GameTime::GetGameTimeMS();
    uint32 const circle = ZoneSets::Add(*m->zoneSet, at.GetPositionX(), at.GetPositionY(), at.GetPositionZ(), radius,
        now, from, until);
    if (!circle)
        return 0;
    BumpRevision();
    DrawZoneSetRings(*m);
    if (GetConfig().debug)
        LOG_INFO(kLog, "ZoneSet {} (tag {}): circle {} r={:.1f} at ({:.1f}, {:.1f}), {} live, {} ring(s) on the map",
            id, m->tag, circle, radius, at.GetPositionX(), at.GetPositionY(), ZoneSets::LiveCount(*m->zoneSet, now),
            ZoneSetRingCount());
    return circle;
}

bool Registry::RemoveZoneSetCircle(uint32 id, uint32 circleId)
{
    ActiveMechanic* m = FindMutable(id);
    if (!m || !m->zoneSet)
        return false;
    ZoneSets::State& s = *m->zoneSet;
    auto it = std::find_if(s.circles.begin(), s.circles.end(), [circleId](ZoneSets::Circle const& c)
    {
        return c.id == circleId;
    });
    if (it == s.circles.end())
        return false;
    if (it->ring)
        DespawnZoneSetRings(*m, { it->ring });
    s.circles.erase(it);
    ++s.removed;
    BumpRevision();
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Script API
// ---------------------------------------------------------------------------------------------------------------------

namespace Mechanic
{
    MechanicRef Quiet(Unit* owner, GuidSet const& players, Milliseconds window, Milliseconds warn)
    {
        Map* map = MapOf(owner, "Quiet");
        if (!map)
            return MechanicRef();
        Milliseconds const now = GameTime::GetGameTimeMS();
        ActiveMechanic m;
        m.owner = owner->GetGUID();
        m.kind = Kind::Quiet;
        m.anchor = Anchor(owner);
        m.shape = Shape::Circle(0.f);
        m.createdAt = now;
        m.resolveAt = now + std::max(warn, Milliseconds(0));
        m.targets = players;
        m.holdWindow = std::max(window, Milliseconds(0));
        m.telegraph = false;
        m.quiet = QuietState();
        Registry& reg = Registry::GetOrCreate(map);
        ActiveMechanic* added = reg.Add(std::move(m));
        if (!added)
            return MechanicRef();
        reg.FinalizeTiming(*added);
        return MechanicRef(map, added->id);
    }

    MechanicRef ZoneSet(Unit* owner, ZoneSets::Spec const& spec)
    {
        Map* map = MapOf(owner, "ZoneSet");
        if (!map)
            return MechanicRef();
        Milliseconds const now = GameTime::GetGameTimeMS();
        ActiveMechanic m;
        m.owner = owner->GetGUID();
        m.kind = Kind::Zone;
        // A zero circle at the registration point: readers that do not know sets see nothing.
        m.anchor = Anchor(owner->GetPosition());
        m.shape = Shape::Circle(0.f);
        m.shape.zTolerance = spec.zTolerance;
        m.createdAt = now;
        m.resolveAt = now;
        m.telegraph = false;        // the rings are the set's own (DrawZoneSetRings)
        m.zoneSet = ZoneSets::State();
        m.zoneSet->spec = spec;
        m.zoneSet->spec.tick = std::max(spec.tick, kMinZoneSetTick);
        m.zoneSet->nextTick = now;
        Registry& reg = Registry::GetOrCreate(map);
        ActiveMechanic* added = reg.Add(std::move(m));
        if (!added)
            return MechanicRef();
        reg.FinalizeTiming(*added);
        return MechanicRef(map, added->id);
    }

    uint32 ZoneSetAdd(Unit* owner, MechanicHandle set, Position const& at, float radius, Milliseconds warn,
        Milliseconds duration)
    {
        ActiveMechanic* m = SetOf(owner, set, "ZoneSetAdd");
        if (!m)
        {
            LOG_WARN(kLog, "Mechanic::ZoneSetAdd: {} is not a live ZoneSet of this owner; ignored", set.id);
            return 0;
        }
        Milliseconds const now = GameTime::GetGameTimeMS();
        Milliseconds const from = now + std::max(warn, Milliseconds(0));
        Milliseconds const until = duration > Milliseconds(0) ? from + duration : Registry::kForever;
        uint32 const id = Registry::GetOrCreate(owner->GetMap()).AddZoneSetCircle(set.id, at, radius, from, until);
        if (!id)
            LOG_WARN(kLog, "Mechanic::ZoneSetAdd: circle refused on set {} (radius {:.2f}, at least {:.1f})", set.id,
                radius, ZoneSets::kMinRadiusYd);
        return id;
    }

    bool ZoneSetRemove(Unit* owner, MechanicHandle set, uint32 circleId)
    {
        ActiveMechanic* m = SetOf(owner, set, "ZoneSetRemove");
        return m && Registry::GetOrCreate(owner->GetMap()).RemoveZoneSetCircle(set.id, circleId);
    }

    ZoneSets::State const* ZoneSetRead(Unit* owner, MechanicHandle set)
    {
        ActiveMechanic const* m = SetOf(owner, set, "ZoneSetRead");
        return m ? &*m->zoneSet : nullptr;
    }

    bool TauntSwapNow(Unit* owner, Unit* boss, Milliseconds within)
    {
        Map* map = MapOf(owner, "TauntSwapNow");
        if (!map)
            return false;
        Unit* const who = boss ? boss : owner;
        Unit const* victim = who->GetVictim();
        if (!victim)
        {
            LOG_DEBUG(kLog, "Mechanic::TauntSwapNow: {} has no victim; no swap", who->GetGUID().ToString());
            return false;
        }
        Milliseconds const now = GameTime::GetGameTimeMS();
        TauntSwapEvent ev;
        ev.boss = who->GetGUID().GetRawValue();
        ev.victim = victim->GetGUID().GetRawValue();
        ev.until = now + std::max(within, Milliseconds(0));
        Registry::GetOrCreate(map).EditDescriptor(owner->GetGUID(), [&ev, now](Descriptor& d)
        {
            TauntSwap::PruneEvents(d.tauntSwapEvents, now);
            d.tauntSwapEvents.push_back(ev);
        });
        if (GetConfig().debug)
            LOG_INFO(kLog, "Taunt swap event: {} off {} for {} ms", who->GetName(), victim->GetName(),
                within.count());
        return true;
    }

    void AddKillTogether(Descriptor& d, KillTogetherSpec const& spec)
    {
        std::vector<uint64> group;
        for (ObjectGuid const& g : spec.units)
            if (!g.IsEmpty() && std::find(group.begin(), group.end(), g.GetRawValue()) == group.end())
                group.push_back(g.GetRawValue());
        if (group.size() < 2)
        {
            LOG_WARN(kLog, "Mechanic::AddKillTogether: {} unit(s); a group needs 2 or more; ignored", group.size());
            return;
        }
        for (uint64 self : group)
            d.targets.push_back(TargetEntry::ForUnit(self, spec.priority, spec.who)
                .KillTogetherWith({}, Together::Others(group, self), spec.levelPct).Even(spec.evenPct));
        // The conditions below read the group through the unit's map, by guid (never a pointer: they may run for a
        // tick after a despawn).
        auto read = [group](Unit const* u)
        {
            std::vector<Together::Member> members;
            members.reserve(group.size());
            for (uint64 raw : group)
                if (Unit const* x = ObjectAccessor::GetUnit(*u, ObjectGuid(raw)); x && x->IsInWorld())
                    members.push_back({ raw, x->IsAlive(), x->GetHealthPct() });
            return members;
        };
        std::size_t const expected = group.size();
        // Zul'Gurub BR-TK: the level backstop, an ignore for the `who` bots on a member hit too far below the others
        // (Together::LevelHeld): a bot whose pick cannot level the bars (the healthiest out of its sight, a hold that
        // keeps it from walking) drops the member instead of hitting it to the floor.
        if (spec.levelHoldPct > 0.f)
        {
            float const level = spec.levelHoldPct;
            auto ahead = [read, level, expected](Unit const* u) -> bool
            {
                if (!u || !u->IsInWorld())
                    return false;
                return Together::LevelHeld(read(u), u->GetGUID().GetRawValue(), level, expected);
            };
            for (uint64 self : group)
                d.ignores.push_back(IgnoreEntry::ForUnit(self, BossMechanics::Condition::Custom(ahead)).For(spec.who));
        }
        if (spec.floorPct <= 0.f)
            return;
        // The floor: each member held (an Attacks hold on that unit) while Together::FloorHeld says so.
        float const floor = spec.floorPct;
        auto held = [read, floor, expected](Unit const* u) -> bool
        {
            if (!u || !u->IsInWorld())
                return false;
            return Together::FloorHeld(read(u), u->GetGUID().GetRawValue(), floor, expected);
        };
        for (uint64 self : group)
            d.holds.push_back(HoldEntry::Attacks(0, 0, BossMechanics::Condition::Custom(held)).OnUnit(self));
    }
}
