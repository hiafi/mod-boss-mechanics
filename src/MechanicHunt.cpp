/*
 * mod-boss-mechanics: the Zul'Gurub raid additions of BM-Z2 (HANDOFF §3.2.4, §7 #8 A; Arlokk AR2, AR6, AR10; gap F18):
 * the Search kind (the honest search sweep), the Screen kind (bots ring a moving Mark) and LockAim (a lane aimed at a
 * player stops following it). The script API (Mechanic::Search, SearchRead, Screen, ScreenRead, LockAim) and the
 * registry's steps for them (StepSearch, StepScreen, LockAimAt). The pure rules: MechanicSearch.h, MechanicScreen.h,
 * MechanicAimOff.h (the drop rule's AimOff term lives in MechanicSolver.h); the bots: MechanicBotView.cpp (SearchKind,
 * ScreenKind); README "Zul'Gurub additions (BM-Z2)".
 */

#include "BossMechanics.h"
#include "BossMechanicsConfig.h"
#include "GameTime.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Unit.h"
#include <algorithm>
#include <unordered_set>

using namespace BossMechanics;

namespace
{
    constexpr char const* kLog = "module.bossmechanics";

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

    ActiveMechanic const* LiveOf(Unit const* owner, MechanicHandle h)
    {
        if (!owner || !owner->IsInWorld())
            return nullptr;
        Registry const* reg = Registry::Get(owner->GetMap());
        ActiveMechanic const* m = reg ? reg->Find(h.id) : nullptr;
        if (!m || m->cancelled || m->finished || m->owner != owner->GetGUID())
            return nullptr;
        return m;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Registry: Search
// ---------------------------------------------------------------------------------------------------------------------

void Registry::StepSearch(ActiveMechanic& m, Milliseconds now)
{
    if (!m.search)
    {
        m.finished = true;
        return;
    }
    if (now < m.resolveAt)
        return;
    Searches::State& s = *m.search;
    bool const opening = !s.opened;
    if (opening)
    {
        s.opened = true;
        m.resolved = true;
        s.nextCheck = now;
        BumpRevision();
    }
    if (now >= s.nextCheck)
    {
        s.nextCheck = now + s.spec.check;
        // Every candidate walks (sweeps points, finds); the roster walks routes.
        std::vector<Player*> const players = CandidatePlayers(m);
        std::vector<Searches::Walker> walkers;
        std::map<uint64, Geo::Vec3> trails;
        walkers.reserve(players.size());
        for (Player* p : players)
        {
            uint64 const raw = p->GetGUID().GetRawValue();
            Geo::Vec3 const at = VecOf(p->GetPosition());
            auto it = s.trails.find(raw);
            walkers.push_back({ raw, it != s.trails.end() ? it->second : at, at });
            trails[raw] = at;
        }
        s.trails = std::move(trails);
        for (Searches::Walker const& w : walkers)
            Searches::Sweep(s, w.guid, w.from, w.to);

        // The roster: the listed searchers (alive candidates), else the eligible ones; less a live Screen's holders
        // of the same owner with ExceptScreens.
        std::unordered_set<uint64> screened;
        if (s.spec.exceptScreens)
            for (auto const& [id, other] : _mechanics)
                if (other.screen && other.owner == m.owner && !other.cancelled && !other.finished)
                    for (Screens::Slot const& sl : other.screen->slots)
                        screened.insert(sl.holder);
        std::vector<uint64> roster;
        for (Player* p : players)
        {
            uint64 const raw = p->GetGUID().GetRawValue();
            if (screened.count(raw))
                continue;
            bool const listed = s.spec.searchers.empty() ? IsEligible(m, p)
                : std::binary_search(s.spec.searchers.begin(), s.spec.searchers.end(), raw);
            if (listed)
                roster.push_back(raw);
        }
        std::sort(roster.begin(), roster.end());
        Searches::SyncRoster(s, roster);
        std::vector<Geo::Vec3> at;
        at.reserve(s.searchers.size());
        for (Searches::Searcher& r : s.searchers)
        {
            auto it = s.trails.find(r.guid);
            at.push_back(it != s.trails.end() ? it->second : Geo::Vec3());
            Searches::TrackStall(s, r, at.back(), now);
        }
        if (Searches::NeedsReplan(s, now) && Searches::Plan(s, at, now))
        {
            BumpRevision();
            if (GetConfig().debug)
                LOG_INFO(kLog, "Search {} (tag {}): plan {} for {} searcher(s), {} of {} point(s) left, about {:.1f} s",
                    m.id, m.tag, s.plans, s.searchers.size(), s.spec.points.size() - s.sweptCount,
                    s.spec.points.size(), Searches::PlannedSeconds(s, at));
        }

        // The finds.
        std::size_t const units = s.spec.hiddenUnits.size();
        for (std::size_t h = 0; h < s.found.size(); ++h)
        {
            if (s.found[h])
                continue;
            Geo::Vec3 where;
            uint64 hiddenRaw = 0;
            if (h < units)
            {
                hiddenRaw = s.spec.hiddenUnits[h];
                Unit const* u = FindUnit(ObjectGuid(hiddenRaw));
                if (!u || !u->IsInWorld())
                    continue;
                where = VecOf(u->GetPosition());
            }
            else
                where = s.spec.hiddenPoints[h - units];
            uint64 const finder = Searches::FinderOf(where, walkers, s.spec.findYd, s.spec.zToleranceYd);
            if (!finder)
                continue;
            s.found[h] = 1;
            s.finds.push_back({ static_cast<uint32>(h), finder, now });
            BumpRevision();
            LOG_INFO(kLog, "Search {} (tag {}): hidden {} found by {} after {} ms ({} of {} point(s) searched)", m.id,
                m.tag, h, ObjectGuid(finder).ToString(), (now - m.resolveAt).count(), s.sweptCount,
                s.spec.points.size());
            if (s.spec.onFound && OwnerPresent(m))
            {
                auto const fn = s.spec.onFound;     // the callback may cancel the search or end the encounter
                fn(hiddenRaw, static_cast<uint32>(h), finder);
                if (m.cancelled || m.finished)
                    return;
            }
        }
    }
    bool const allFound = Searches::AllFound(s);
    if (!allFound && now < m.expireAt)
        return;
    m.finished = true;
    for (std::size_t h = 0; h < s.found.size(); ++h)
    {
        if (s.found[h])
            continue;
        FailureEvent e;
        e.encounter = m.owner;
        e.mechanicId = m.id;
        e.tag = m.tag;
        e.kind = m.kind;
        e.type = FailureEvent::Type::NotFound;
        e.at = now;
        PostFailure(e);
    }
    LOG_INFO(kLog, "Search {} (tag {}) ends after {} ms: {} of {} found, {} of {} point(s) searched, {} plan(s), "
        "{} stall(s)", m.id, m.tag, (now - m.resolveAt).count(), Searches::FoundCount(s), s.found.size(),
        s.sweptCount, s.spec.points.size(), s.plans, s.stalls);
    ResolveResult r;
    r.mechanicId = m.id;
    r.tag = m.tag;
    r.kind = m.kind;
    for (Searches::Find const& f : s.finds)
        r.hits.push_back(ObjectGuid(f.finder));
    r.count = static_cast<uint32>(s.finds.size());
    Report(m, r);
}

// ---------------------------------------------------------------------------------------------------------------------
// Registry: Screen
// ---------------------------------------------------------------------------------------------------------------------

void Registry::StepScreen(ActiveMechanic& m, Milliseconds now)
{
    if (!m.screen || !m.anchor.IsUnit())
    {
        m.finished = true;
        return;
    }
    if (now < m.resolveAt)
        return;
    Screens::State& s = *m.screen;
    Unit const* mark = FindUnit(m.anchor.unit);
    bool const markGone = !mark || !mark->IsInWorld() || !mark->IsAlive();
    if (!markGone && (!s.opened || now >= s.nextCheck))
    {
        bool const opening = !s.opened;
        s.opened = true;
        m.resolved = true;
        s.nextCheck = now + s.spec.check;
        Geo::Vec3 const markAt = VecOf(mark->GetPosition());
        uint64 const markRaw = m.anchor.unit.GetRawValue();
        std::vector<Screens::Member> members;
        std::vector<uint64> roster;
        for (Player* p : CandidatePlayers(m))
        {
            uint64 const raw = p->GetGUID().GetRawValue();
            if (raw == markRaw)
                continue;
            bool const listed = s.spec.players.empty() ? IsEligible(m, p)
                : std::binary_search(s.spec.players.begin(), s.spec.players.end(), raw);
            if (!listed)
                continue;
            roster.push_back(raw);
            members.push_back({ raw, VecOf(p->GetPosition()) });
        }
        std::sort(roster.begin(), roster.end());
        // F-b (R-FW M2): the holders of the owner's other live Screens stay on their own ring.
        std::vector<uint64> held;
        for (auto const& [id, other] : _mechanics)
            if (id != m.id && other.screen && other.owner == m.owner && !other.cancelled && !other.finished)
                for (Screens::Slot const& sl : other.screen->slots)
                    held.push_back(sl.holder);
        Screens::DropHeld(roster, members, std::move(held));
        // Picked again only when a holder left the roster or the slot count it wants changed.
        std::size_t const want = std::min<std::size_t>(s.spec.slots ? std::min(s.spec.slots,
            Screens::Capacity(s.spec.radiusYd)) : Screens::Capacity(s.spec.radiusYd), roster.size());
        bool holderGone = false;
        for (Screens::Slot const& sl : s.slots)
            if (!std::binary_search(roster.begin(), roster.end(), sl.holder))
                holderGone = true;
        if (opening || holderGone || s.slots.size() != want)
        {
            s.slots = Screens::Assign(markAt, members, s.spec);
            ++s.assigns;
            BumpRevision();
            if (GetConfig().debug)
                LOG_INFO(kLog, "Screen {} (tag {}): {} slot(s) at {:.1f} yd round {}", m.id, m.tag, s.slots.size(),
                    s.spec.radiusYd, mark->GetName());
        }
        s.roster = std::move(roster);
        if (!s.slots.empty())
        {
            ++s.samples;
            s.filledSum += Screens::Filled(s, markAt, members);
            s.slotSum += s.slots.size();
        }
    }
    if (!markGone && now < m.expireAt)
        return;
    m.finished = true;
    if (GetConfig().debug)
        LOG_INFO(kLog, "Screen {} (tag {}) ends{}: on the ring {}% of {} check(s), {} assignment(s)", m.id, m.tag,
            markGone ? " (the Mark is gone)" : "", Screens::CoveragePct(s), s.samples, s.assigns);
    ResolveResult r;
    r.mechanicId = m.id;
    r.tag = m.tag;
    r.kind = m.kind;
    for (Screens::Slot const& sl : s.slots)
        r.hits.push_back(ObjectGuid(sl.holder));
    r.count = Screens::CoveragePct(s);
    Report(m, r);
}

// ---------------------------------------------------------------------------------------------------------------------
// Registry: LockAim
// ---------------------------------------------------------------------------------------------------------------------

bool Registry::LockAimAt(uint32 id, Position const& at)
{
    ActiveMechanic* m = FindMutable(id);
    if (!m || m->cancelled || m->finished || !m->to || !m->to->IsUnit())
        return false;
    m->to = Anchor(at);
    BumpRevision();
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Script API
// ---------------------------------------------------------------------------------------------------------------------

namespace Mechanic
{
    MechanicRef Search(Unit* owner, Searches::Spec const& spec, Milliseconds window, Milliseconds warn)
    {
        Map* map = MapOf(owner, "Search");
        if (!map)
            return MechanicRef();
        Searches::Spec norm = spec;
        if (!Searches::Normalize(norm))
        {
            LOG_WARN(kLog, "Mechanic::Search: {} point(s), {} hidden; needs both; ignored", spec.points.size(),
                Searches::HiddenCount(spec));
            return MechanicRef();
        }
        Milliseconds const now = GameTime::GetGameTimeMS();
        ActiveMechanic m;
        m.owner = owner->GetGUID();
        m.kind = Kind::Search;
        m.anchor = Anchor(owner->GetPosition());
        m.shape = Shape::Circle(0.f);
        m.shape.zTolerance = norm.zToleranceYd;
        m.createdAt = now;
        m.resolveAt = now + std::max(warn, Milliseconds(0));
        m.holdWindow = std::max(window, Milliseconds(0));
        m.telegraph = false;
        m.search = Searches::Make(std::move(norm));
        Registry& reg = Registry::GetOrCreate(map);
        ActiveMechanic* added = reg.Add(std::move(m));
        if (!added)
            return MechanicRef();
        reg.FinalizeTiming(*added);
        return MechanicRef(map, added->id);
    }

    Searches::State const* SearchRead(Unit* owner, MechanicHandle search)
    {
        ActiveMechanic const* m = LiveOf(owner, search);
        return m && m->search ? &*m->search : nullptr;
    }

    MechanicRef Screen(Unit* owner, Unit* mark, Screens::Spec const& spec, Milliseconds window, Milliseconds warn)
    {
        Map* map = MapOf(owner, "Screen");
        if (!map)
            return MechanicRef();
        if (!mark || !mark->IsInWorld() || mark->GetMap() != map)
        {
            LOG_WARN(kLog, "Mechanic::Screen: no mark on the owner's map; ignored");
            return MechanicRef();
        }
        Screens::Spec norm = spec;
        Screens::Normalize(norm);
        Milliseconds const now = GameTime::GetGameTimeMS();
        ActiveMechanic m;
        m.owner = owner->GetGUID();
        m.kind = Kind::Screen;
        m.anchor = Anchor(mark);
        m.shape = Shape::Circle(0.f);
        m.createdAt = now;
        m.resolveAt = now + std::max(warn, Milliseconds(0));
        m.holdWindow = std::max(window, Milliseconds(0));
        m.telegraph = false;
        Screens::State st;
        st.spec = std::move(norm);
        m.screen = std::move(st);
        Registry& reg = Registry::GetOrCreate(map);
        ActiveMechanic* added = reg.Add(std::move(m));
        if (!added)
            return MechanicRef();
        reg.FinalizeTiming(*added);
        return MechanicRef(map, added->id);
    }

    Screens::State const* ScreenRead(Unit* owner, MechanicHandle screen)
    {
        ActiveMechanic const* m = LiveOf(owner, screen);
        return m && m->screen ? &*m->screen : nullptr;
    }

    bool LockAim(Unit* owner, MechanicHandle lane)
    {
        ActiveMechanic const* m = LiveOf(owner, lane);
        if (!m || !m->to || !m->to->IsUnit())
            return false;
        Unit const* to = ObjectAccessor::GetUnit(*owner, m->to->unit);
        Position const at = to && to->IsInWorld() && to->GetMap() == owner->GetMap() ? to->GetPosition()
            : m->to->point;
        return Registry::GetOrCreate(owner->GetMap()).LockAimAt(lane.id, at);
    }
}
