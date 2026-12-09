/*
 * mod-boss-mechanics: the pool ledger of Zul'Gurub BM-Z3 (HANDOFF §3.2.4, §7 #22 A; gap F20, ruling 162; Hakkar
 * HK1-HK4, HK10-HK12, HK18). The script API (Mechanic::PoolLedger, PoolAdd, PoolRemove, PoolSpoil, PoolGrow,
 * PoolForCorrupted, PoolsDrink, PoolsRead, PoolAt, PoolKillSpots, PoolKillSpot, PoolLaneAims) and the registry's side
 * (StepPools: the assignments, the judge, the kill spots it watches; DrawPoolMarkers; EditPools). The pure rules:
 * MechanicPools.h; the bots: MechanicBotView.cpp (PoolsKind); README "Zul'Gurub additions (BM-Z3)".
 */

#include "BossMechanics.h"
#include "BossMechanicsConfig.h"
#include "Creature.h"
#include "GameTime.h"
#include "Log.h"
#include "Map.h"
#include "MechanicTelegraph.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Unit.h"
#include <algorithm>
#include <cmath>

using namespace BossMechanics;

namespace
{
    constexpr char const* kLog = "module.bossmechanics";
    // A kill spot's hold releases once the unit stands this far past the park circle's radius.
    constexpr float kHoldReleaseSlackYd = 1.f;

    Geo::Vec3 VecOf(Position const& p)
    {
        return { p.GetPositionX(), p.GetPositionY(), p.GetPositionZ() };
    }

    Map* MapOf(Unit const* owner, char const* what)
    {
        if (!owner || !owner->IsInWorld())
        {
            LOG_WARN(kLog, "Mechanic::{}: owner is null or not in world; ignored", what);
            return nullptr;
        }
        return owner->GetMap();
    }

    // The owner's live ledger (nullptr: none, with a warning naming `what`).
    ActiveMechanic const* LedgerOf(Unit const* owner, MechanicHandle h, char const* what)
    {
        Map* map = MapOf(owner, what);
        Registry const* reg = map ? Registry::Get(map) : nullptr;
        ActiveMechanic const* m = reg ? reg->Find(h.id) : nullptr;
        if (!m || !m->pools || m->cancelled || m->finished || m->owner != owner->GetGUID())
        {
            LOG_WARN(kLog, "Mechanic::{}: {} is not a live pool ledger of this owner; ignored", what, h.id);
            return nullptr;
        }
        return m;
    }

    // The ground under (x, y) near z (the pool's and the spot's floor), else z.
    float GroundZ(Unit const* owner, float x, float y, float z)
    {
        float const ground = owner->GetMap()->GetHeight(owner->GetPhaseMask(), x, y, z + 2.f, true, 10.f);
        return ground > INVALID_HEIGHT && std::fabs(ground - z) <= 6.f ? ground : z;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Registry: the ledger
// ---------------------------------------------------------------------------------------------------------------------

void Registry::StepPools(ActiveMechanic& m, Milliseconds now)
{
    if (!m.pools)
    {
        m.finished = true;
        return;
    }
    Pools::State& s = *m.pools;
    if (now < s.nextCheck)
        return;
    s.nextCheck = now + s.spec.check;
    m.resolved = true;

    std::vector<Pools::Seen> seen;
    for (Player* p : CandidatePlayers(m))
    {
        Pools::Seen v;
        v.guid = p->GetGUID().GetRawValue();
        v.x = p->GetPositionX();
        v.y = p->GetPositionY();
        v.z = p->GetPositionZ();
        v.eligible = IsEligible(m, p);
        v.holder = s.spec.holderAura && p->HasAura(s.spec.holderAura);
        v.corrupt = s.spec.corruptAura && p->HasAura(s.spec.corruptAura);
        seen.push_back(v);
    }

    bool bump = false;
    uint32 const key = Pools::PhaseKey(s, now);
    if (key != s.phaseKey)
    {
        s.phaseKey = key;
        bump = true;
        if (GetConfig().debug)
            LOG_INFO(kLog, "Pools {} (tag {}): phase {}", m.id, m.tag,
                Pools::PhaseName(Pools::PhaseOf(Pools::Current(s, now), now)));
    }
    Unit const* owner = FindUnit(m.owner);
    Geo::Vec3 const focus = owner ? VecOf(owner->GetPosition()) : Geo::Vec3{ m.lastPose.x, m.lastPose.y, m.lastPose.z };
    bool const soakOpen = Pools::PhaseOf(Pools::Current(s, now), now) == Pools::Phase::Soak;
    if (Pools::Assign(s, seen, focus, soakOpen, now))
        bump = true;

    Pools::JudgeOut const out = Pools::Judge(s, seen, now);
    if (!out.spoils.empty() || !out.grown.empty())
    {
        bump = true;
        DrawPoolMarkers(m);
    }
    for (uint64 raw : out.hits)
        PlayerFailure(m, ObjectGuid(raw), FailureEvent::Type::Hit);
    ResolveResult r;
    if (out.closed)
    {
        for (uint64 raw : out.missed)
            PlayerFailure(m, ObjectGuid(raw), FailureEvent::Type::MissedStack);
        LOG_INFO(kLog, "Pools {} (tag {}): drink {} judged: {} of {} soaked, {} missed, {} in a pool at the close, {} "
            "poisoned pool(s)", m.id, m.tag, out.drink, out.soaked.size(), out.expected, out.missed.size(),
            out.insideAtClose, Pools::GoodCount(s, now));
        r.mechanicId = m.id;
        r.tag = m.tag;
        r.kind = m.kind;
        r.pass = out.drink;
        for (uint64 raw : out.soaked)
            r.hits.push_back(ObjectGuid(raw));
        for (uint64 raw : out.missed)
            r.cleared.push_back(ObjectGuid(raw));
        r.count = static_cast<uint32>(out.soaked.size());
    }

    // The kill spots: where each watched unit died.
    for (auto it = s.killSpots.begin(); it != s.killSpots.end();)
    {
        Unit const* u = FindUnit(ObjectGuid(it->unit));
        if (u && u->IsInWorld() && u->IsAlive())
        {
            it->last = VecOf(u->GetPosition());
            it->seen = true;
            if (now >= it->until)
            {
                it = s.killSpots.erase(it);     // outlived its spot: no verdict
                continue;
            }
            ++it;
            continue;
        }
        if (it->seen)
        {
            Pools::KillVerdict const v = Pools::JudgeKill(s, *it, now);
            ++s.killed;
            if (!v.onSpot || v.inPool)
            {
                FailureEvent e;
                e.encounter = m.owner;
                e.mechanicId = m.id;
                e.tag = m.tag;
                e.kind = m.kind;
                e.type = v.onSpot ? FailureEvent::Type::Hit : FailureEvent::Type::OffSpot;
                e.at = now;
                PostFailure(e);
                (v.onSpot ? s.killedInPool : s.killedOff) += 1;
            }
            LOG_INFO(kLog, "Pools {} (tag {}): {} died {:.1f} yd from its kill spot{}", m.id, m.tag,
                ObjectGuid(v.unit).ToString(), Geo::Dist2d(v.at.x, v.at.y, it->spot.x, it->spot.y),
                v.inPool ? " (in a pool)" : "");
            Cancel(it->park);
        }
        it = s.killSpots.erase(it);
    }

    if (bump)
        BumpRevision();

    // Callbacks last (never inside the registry's iteration); each may cancel the ledger or end the encounter.
    uint32 const id = m.id;
    auto alive = [this, id]()
    {
        ActiveMechanic const* again = Find(id);
        return again && !again->cancelled && !again->finished && OwnerPresent(*again);
    };
    for (auto const& [pool, by] : out.spoils)
    {
        if (!alive())
            return;
        LOG_INFO(kLog, "Pools {} (tag {}): pool {} spoiled by {}", id, m.tag, pool, ObjectGuid(by).ToString());
        if (auto const fn = s.spec.onSpoiled)
            fn(pool, by);
    }
    for (uint32 pool : out.grown)
    {
        if (!alive())
            return;
        Pools::Pool const* p = Pools::Find(s, pool);
        if (auto const fn = s.spec.onGrown; fn && p)
            fn(pool, p->radius);
    }
    if (out.closed && alive())
        Report(m, r);
}

void Registry::DrawPoolMarkers(ActiveMechanic& m)
{
    Pools::State& s = *m.pools;
    if (!s.spec.markers)
        return;
    Unit const* owner = FindUnit(m.owner);
    float const lift = GetConfig().lift;
    std::size_t drawn = 0;
    for (Pools::Pool& p : s.pools)
    {
        bool const stale = p.marker && (p.drawnRadius != p.radius || p.drawnState != p.state);
        if (stale)
        {
            if (Creature* c = _map->GetCreature(ObjectGuid(p.marker)))
                if (c->IsInWorld())
                    c->DespawnOrUnsummon();
            p.marker = 0;
        }
        if (p.marker)
            ++drawn;
    }
    uint32 skipped = 0;
    for (Pools::Pool& p : s.pools)
    {
        if (p.marker)
            continue;
        if (drawn >= s.spec.maxMarkers)
        {
            ++skipped;
            continue;
        }
        bool const spoiled = p.state == Pools::PoolState::Spoiled;
        uint8 const color = spoiled ? std::min<uint8>(s.spec.spoiledColor, Ids::COLOR_COUNT - 1)
            : static_cast<uint8>(m.color);
        uint32 const display = Ids::MarkerDisplay(color, spoiled ? Ids::MarkerShape::Disc : Ids::MarkerShape::Ring);
        Position const at(p.x, p.y, p.z + lift, 0.f);
        if (Creature* c = Telegraph::SummonMarker(_map, at, owner, display, p.radius, m.markerInvisibility,
            m.phaseMask))
        {
            p.marker = c->GetGUID().GetRawValue();
            p.drawnRadius = p.radius;
            p.drawnState = p.state;
            ++drawn;
        }
    }
    s.markersSkipped = skipped;
}

bool Registry::EditPools(uint32 id, std::function<bool(Pools::State&)> const& fn)
{
    ActiveMechanic* m = FindMutable(id);
    if (!m || !m->pools || m->cancelled || m->finished)
        return false;
    if (fn(*m->pools))
    {
        BumpRevision();
        DrawPoolMarkers(*m);
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Script API
// ---------------------------------------------------------------------------------------------------------------------

namespace Mechanic
{
    MechanicRef PoolLedger(Unit* owner, Pools::Spec const& spec)
    {
        Map* map = MapOf(owner, "PoolLedger");
        if (!map)
            return MechanicRef();
        Milliseconds const now = GameTime::GetGameTimeMS();
        ActiveMechanic m;
        m.owner = owner->GetGUID();
        m.kind = Kind::Pools;
        // A zero circle at the registration point: readers that do not know the ledger see nothing.
        m.anchor = Anchor(owner->GetPosition());
        m.shape = Shape::Circle(0.f);
        m.shape.zTolerance = spec.zTolerance;
        m.createdAt = now;
        m.resolveAt = now;
        m.telegraph = false;        // the markers are the ledger's own (DrawPoolMarkers)
        Pools::State st;
        st.spec = spec;
        Pools::Normalize(st.spec);
        st.nextCheck = now;
        m.pools = std::move(st);
        Registry& reg = Registry::GetOrCreate(map);
        ActiveMechanic* added = reg.Add(std::move(m));
        if (!added)
            return MechanicRef();
        reg.FinalizeTiming(*added);
        return MechanicRef(map, added->id);
    }

    uint32 PoolAdd(Unit* owner, MechanicHandle pools, Position const& at, float radius, Milliseconds warn,
        Unit const* source)
    {
        if (!LedgerOf(owner, pools, "PoolAdd"))
            return 0;
        Milliseconds const now = GameTime::GetGameTimeMS();
        uint64 const src = source ? source->GetGUID().GetRawValue() : 0;
        uint32 id = 0;
        Registry::GetOrCreate(owner->GetMap()).EditPools(pools.id, [&](Pools::State& s)
        {
            id = Pools::Add(s, at.GetPositionX(), at.GetPositionY(), at.GetPositionZ(), radius, now,
                now + std::max(warn, Milliseconds(0)), src);
            return id != 0;
        });
        if (!id)
            LOG_WARN(kLog, "Mechanic::PoolAdd: pool refused on ledger {} (radius {:.2f}, at least {:.1f}; at most {} "
                "pools)", pools.id, radius, Pools::kMinRadiusYd, Pools::kMaxPools);
        else if (GetConfig().debug)
            LOG_INFO(kLog, "Pools {}: pool {} r={:.1f} at ({:.1f}, {:.1f})", pools.id, id, radius, at.GetPositionX(),
                at.GetPositionY());
        return id;
    }

    bool PoolRemove(Unit* owner, MechanicHandle pools, uint32 pool)
    {
        if (!LedgerOf(owner, pools, "PoolRemove"))
            return false;
        bool removed = false;
        Registry::GetOrCreate(owner->GetMap()).EditPools(pools.id, [&](Pools::State& s)
        {
            uint64 marker = 0;
            removed = Pools::Remove(s, pool, &marker);
            if (marker)
                if (Creature* c = owner->GetMap()->GetCreature(ObjectGuid(marker)))
                    if (c->IsInWorld())
                        c->DespawnOrUnsummon();
            return removed;
        });
        return removed;
    }

    bool PoolSpoil(Unit* owner, MechanicHandle pools, uint32 pool, Unit const* by)
    {
        if (!LedgerOf(owner, pools, "PoolSpoil"))
            return false;
        bool done = false;
        Registry::GetOrCreate(owner->GetMap()).EditPools(pools.id, [&](Pools::State& s)
        {
            done = Pools::Spoil(s, pool, by ? by->GetGUID().GetRawValue() : 0, GameTime::GetGameTimeMS());
            return done;
        });
        return done;
    }

    float PoolGrow(Unit* owner, MechanicHandle pools, uint32 pool, float yd)
    {
        if (!LedgerOf(owner, pools, "PoolGrow"))
            return 0.f;
        float r = 0.f;
        Registry::GetOrCreate(owner->GetMap()).EditPools(pools.id, [&](Pools::State& s)
        {
            Pools::Pool const* p = Pools::Find(s, pool);
            float const before = p ? p->radius : 0.f;
            r = Pools::Grow(s, pool, yd);
            return r != before;
        });
        return r;
    }

    bool PoolForCorrupted(Unit* owner, MechanicHandle pools, uint32 pool, bool on)
    {
        if (!LedgerOf(owner, pools, "PoolForCorrupted"))
            return false;
        bool found = false;
        Registry::GetOrCreate(owner->GetMap()).EditPools(pools.id, [&](Pools::State& s)
        {
            Pools::Pool* p = Pools::Find(s, pool);
            found = p != nullptr;
            if (!p || p->forCorrupted == on)
                return false;
            p->forCorrupted = on;
            return true;
        });
        return found;
    }

    uint32 PoolsDrink(Unit* owner, MechanicHandle pools, Pools::DrinkSpec const& drink)
    {
        if (!LedgerOf(owner, pools, "PoolsDrink"))
            return 0;
        Milliseconds const now = GameTime::GetGameTimeMS();
        uint32 id = 0;
        Registry::GetOrCreate(owner->GetMap()).EditPools(pools.id, [&](Pools::State& s)
        {
            id = Pools::AddDrink(s, now + std::max(drink.in, Milliseconds(0)), drink);
            s.nextCheck = now;      // a window that opens now is seen at the next tick
            return true;
        });
        if (GetConfig().debug)
            LOG_INFO(kLog, "Pools {}: drink {} in {} ms (lead {} ms, out by {} ms, {} ms long)", pools.id, id,
                drink.in.count(), drink.lead.count(), drink.outBy.count(), drink.duration.count());
        return id;
    }

    Pools::State const* PoolsRead(Unit* owner, MechanicHandle pools)
    {
        ActiveMechanic const* m = LedgerOf(owner, pools, "PoolsRead");
        return m ? &*m->pools : nullptr;
    }

    Pools::Pool const* PoolAt(Unit* owner, MechanicHandle pools, Position const& p)
    {
        ActiveMechanic const* m = LedgerOf(owner, pools, "PoolAt");
        return m ? Pools::PoolAt(*m->pools, p.GetPositionX(), p.GetPositionY(), p.GetPositionZ(),
            GameTime::GetGameTimeMS()) : nullptr;
    }

    std::vector<Position> PoolKillSpots(Unit* owner, MechanicHandle pools, Position const& focus,
        Pools::KillSpotRule const& rule)
    {
        std::vector<Position> out;
        ActiveMechanic const* m = LedgerOf(owner, pools, "PoolKillSpots");
        if (!m)
            return out;
        for (Pools::KillSpot const& k : Pools::KillSpots(*m->pools, m->pools->spec.deck, VecOf(focus), rule,
            GameTime::GetGameTimeMS()))
        {
            out.emplace_back(k.at.x, k.at.y, GroundZ(owner, k.at.x, k.at.y, focus.GetPositionZ()), 0.f);
            if (GetConfig().debug)
                LOG_INFO(kLog, "Pools {}: kill spot ({:.1f}, {:.1f}) overlap {:.2f} overhang {:.2f}{}{}", pools.id,
                    k.at.x, k.at.y, k.overlap, k.overhang, k.clean ? " clean" : "", k.relaxed ? " relaxed" : "");
        }
        if (out.size() < rule.count)
            LOG_INFO(kLog, "Pools {}: {} of {} kill spot(s) found (the deck is full)", pools.id, out.size(),
                rule.count);
        return out;
    }

    MechanicHandle PoolKillSpot(Unit* owner, MechanicHandle pools, Unit* unit, Position const& spot,
        Pools::KillSpotHold const& hold, SpotBounds const* bounds)
    {
        ActiveMechanic const* m = LedgerOf(owner, pools, "PoolKillSpot");
        if (!m || !unit || !unit->IsInWorld() || unit->GetMap() != owner->GetMap())
            return MechanicHandle();
        uint32 const tag = hold.tag ? hold.tag : m->tag;
        Milliseconds const now = GameTime::GetGameTimeMS();
        Milliseconds const life = std::max(hold.life, Milliseconds(1000));
        Eligibility tankOnly;
        tankOnly.roles = Role::Tank;
        MechanicHandle park;
        {
            MechanicRef ref = Circle(owner, Anchor(spot), std::max(hold.radiusYd, 1.f), life);
            ref.Park(unit).NoTelegraph().Eligible(tankOnly).Tag(tag);
            if (bounds)
                ref.Within(*bounds);
            park = ref;
        }
        if (!park)
            return park;
        uint64 const raw = unit->GetGUID().GetRawValue();
        if (hold.floorPct > 0.f)
        {
            // The bots' hold: no attack on the unit at or below the floor while it stands off its spot, until the
            // spot's life ends (the condition reads the unit itself; never a stored pointer).
            float const floor = hold.floorPct;
            float const sx = spot.GetPositionX();
            float const sy = spot.GetPositionY();
            float const release = hold.radiusYd + kHoldReleaseSlackYd;
            Milliseconds const until = now + life;
            auto held = [floor, sx, sy, release, until](Unit const* u) -> bool
            {
                if (!u || !u->IsInWorld() || !u->IsAlive() || GameTime::GetGameTimeMS() >= until)
                    return false;
                return u->GetHealthPct() <= floor && u->GetExactDist2d(sx, sy) > release;
            };
            EditDescriptor(owner, [raw, &held](Descriptor& d)
            {
                d.holds.push_back(HoldEntry::Attacks(0, 0, BossMechanics::Condition::Custom(held)).OnUnit(raw));
            });
        }
        Registry::GetOrCreate(owner->GetMap()).EditPools(pools.id, [&](Pools::State& s)
        {
            Pools::KillSpotEntry k;
            k.unit = raw;
            k.spot = VecOf(spot);
            k.radiusYd = hold.radiusYd;
            k.until = now + life;
            k.park = park.id;
            k.last = VecOf(unit->GetPosition());
            k.seen = true;
            s.killSpots.push_back(k);
            return false;
        });
        return park;
    }

    std::vector<Pools::LaneAim> PoolLaneAims(Unit* owner, MechanicHandle pools, Position const& origin,
        Pools::LaneAimRule const& rule)
    {
        std::vector<Pools::LaneAim> out;
        ActiveMechanic const* m = LedgerOf(owner, pools, "PoolLaneAims");
        if (!m)
            return out;
        out = Pools::AimLanes(*m->pools, m->pools->spec.deck, VecOf(origin), rule, GameTime::GetGameTimeMS());
        for (Pools::LaneAim& a : out)
        {
            a.aim.z = GroundZ(owner, a.aim.x, a.aim.y, origin.GetPositionZ());
            if (GetConfig().debug)
                LOG_INFO(kLog, "Pools {}: lane at {:.0f} deg aims at ({:.1f}, {:.1f}){}: {} pool(s), {} stack(s), "
                    "{:.0f} sq yd back", pools.id, Geo::RadToDeg(a.bearing), a.aim.x, a.aim.y,
                    a.aimClean ? "" : " (no clean spot)", a.pools.size(), a.stacks, a.reclaimedSqYd);
        }
        return out;
    }
}
