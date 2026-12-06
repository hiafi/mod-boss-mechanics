/*
 * mod-boss-mechanics: the pool ledger (Zul'Gurub BM-Z3, HANDOFF §3.2.4, §7 #22 A; gap F20, ruling 162; spec HK1-HK3,
 * HK4, HK10-HK12, HK18). Hakkar drinks from every player every 60 s; a player standing in a poison pool before the
 * drink is poisoned (the drink hurts him), so the raid steps into the pools the dead Sons leave and out again. The
 * pools are also the floor the raid loses. One registry mechanic (Kind::Pools) holds every pool and its state:
 *
 *     MechanicHandle pools = Mechanic::Pools(me, Pools::Spec().HolderAura(MARK).CorruptAura(CB, heroic))
 *         .Color(Color::Purple).Tag(HK3);                                           // at the pull
 *     uint32 pool = Mechanic::PoolAdd(me, pools, son->GetPosition(), 8.f);         // a Son dies
 *     Mechanic::PoolsDrink(me, pools, Pools::DrinkSpec().In(60s));                 // each cycle
 *
 * - A pool: a circle (8 yd; the spiders' 4 yd), poisoned or spoiled (black: corrupted, HK4), grown (HK12), flagged for
 *   the corrupted (normal HK4). The script publishes it (PoolAdd, PoolRemove, PoolSpoil, PoolGrow, PoolForCorrupted);
 *   the opt-in rules spoil a pool a corrupted player touches (CorruptAura(spell, true)) and grow one a player stands
 *   in during a drink (DrinkSpec::Grow). The ledger deals no damage: the script's pool spell reads PoolAt / occupants.
 * - A drink (DrinkSpec): the Soak window [at - lead, at - outBy] (everyone into a poisoned pool; 8 s and 0 by default),
 *   the drink [at, at + duration] (holders out when holdersOut). At the window's close the ledger judges it: an
 *   eligible player who stood in no poisoned pool during it is a MissedStack; onResolve: hits soaked, cleared missed.
 * - Outside its window a pool is a hazard (HK3): standing in one is a Hit once per entry, except a holder (the Mark of
 *   Bethekk, HK18) in a poisoned pool, and except `grace` either side of the window. A spoiled pool is always a Hit.
 * - Bots (MechanicBotView PoolsKind, PlanFor below): every pool near the bot is an Interval hazard, except in the
 *   window (a soaker's poisoned pools are free floor; its assigned pool is a hard region and a Member task) and a
 *   holder's own pool (its region from now to the next drink when holders step out). The registry assigns the pools
 *   (Assign: the nearest with room, the corrupted their own far pool on normal, nobody a pool on a spoiled pool's
 *   middle).
 * - Kill spots (HK2, §7 #22 A, KillSpots): spots for the Sons on clean floor first (no overlap, then overhang, then
 *   the least overlap), each outside every pool by the Son's margin, apart from each other, in a band round the focus.
 * - Lane aims (HK10, AimLanes): the dives' bearings from the origin: no pool crossed while the floor is clean, the
 *   most floor back per Fumes stack once it is not (black pools first: three stacks each), within a stack budget,
 *   keeping enough poisoned pools for the next drink; the aim point a lane target stands on.
 *
 * No AzerothCore includes: tests/zg_bmz3_test.cpp compiles this with the host compiler.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_POOLS_H
#define MOD_BOSS_MECHANICS_MECHANIC_POOLS_H

#include "MechanicDropSpot.h"
#include "MechanicGeometry.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace BossMechanics::Pools
{
    using Ms = std::chrono::milliseconds;

    // "Never": the same value as Registry::kForever and Solver::kForever.
    constexpr Ms kForever{ std::numeric_limits<std::int64_t>::max() / 4 };
    constexpr float kInf = std::numeric_limits<float>::infinity();

    // HK3: a Son's pool is a Circle AoE of 8 yd; HK14's spider pools are 4 yd.
    constexpr float kDefaultRadiusYd = 8.f;
    constexpr float kMinRadiusYd = 1.f;
    // HK12 grows a pool 2 yd a drink with no cap in the spec; LESSONS Z59 (an uncapped growth walled the bots off):
    // capped at 16 yd (VISUALS: the disc's largest documented scale). Spec::MaxRadius.
    constexpr float kDefaultMaxRadiusYd = 16.f;
    // HK1: the Soak window opens 8 s before the drink; the drink lasts 8 s.
    constexpr Ms kDefaultLead{ 8000 };
    constexpr Ms kDefaultDrink{ 8000 };
    // A player stepping in this early or out this late is not judged for it (a step at 7 yd/s through an 8 yd pool is
    // about 1.2 s).
    constexpr Ms kDefaultGrace{ 1500 };
    // The registry's check (occupancy, the judge, assignments): four times a second.
    constexpr Ms kDefaultCheck{ 250 };
    constexpr Ms kMinCheck{ 100 };
    // NAVMESH-REPORT 10: "a pool holds 20 players at 10 sq yd each". A bot stands kCapacityInsetYd inside the edge.
    constexpr float kDefaultPerPlayerSqYd = 10.f;
    constexpr float kCapacityInsetYd = 1.5f;
    // HANDOFF §3.7.10: up to 30 Son pools and about 72 spider pools by the heroic enrage at 40.
    constexpr std::size_t kMaxPools = 256;
    // Markers the ledger draws (one per pool: the poisoned ring, the spoiled disc); past it new pools are not drawn.
    constexpr std::size_t kDefaultMaxMarkers = 128;
    // The bots plan with this many nearest pools (as BossMechanics.Bots.ZoneSetMaxCircles).
    constexpr std::size_t kDefaultBotPools = 24;
    // HK10's Noxious Fumes: a stack per pool boiled away, three for a black one.
    constexpr std::uint32_t kStacksPoisoned = 1;
    constexpr std::uint32_t kStacksSpoiled = 3;
    // Sampling: the unit disc on a square grid of this step (about 97 samples), the deck on a grid of this.
    constexpr float kDiscSampleStep = 0.18f;
    constexpr float kDeckSampleYd = 2.f;

    enum class PoolState : std::uint8_t
    {
        Poisoned,       // a Son's pool: poisons whoever stands in it (the drink's soak)
        Spoiled         // black (HK4): no poison, corrupts whoever stands in it
    };

    inline char const* StateName(PoolState s)
    {
        return s == PoolState::Spoiled ? "spoiled" : "poisoned";
    }

    // ----------------------------------------------------------------------------------------------------------------
    // The deck (Hakkar's: 6,690 sq yd, an 85.5 by 96 box with five cut-outs, NAVMESH-REPORT 10): an outline and holes
    // ----------------------------------------------------------------------------------------------------------------

    struct Deck
    {
        std::vector<Geo::Vec3> outline;                 // 3+ points; empty: no deck (everywhere is floor)
        std::vector<std::vector<Geo::Vec3>> holes;      // cut-outs inside the outline (the 307 sq yd interior block)

        Deck& Outline(std::vector<Geo::Vec3> poly) { outline = std::move(poly); return *this; }
        Deck& Hole(std::vector<Geo::Vec3> poly) { holes.push_back(std::move(poly)); return *this; }
        bool Empty() const { return outline.size() < 3; }
    };

    inline bool OnDeck(Deck const& d, float x, float y)
    {
        if (d.Empty())
            return true;
        Geo::Vec3 const p{ x, y, 0.f };
        if (!DropSpot::InsidePolygon(d.outline, p))
            return false;
        for (std::vector<Geo::Vec3> const& h : d.holes)
            if (h.size() >= 3 && DropSpot::InsidePolygon(h, p))
                return false;
        return true;
    }

    // Distance on the plane to the nearest outline or hole edge (kInf with no deck).
    inline float EdgeDistance(Deck const& d, float x, float y)
    {
        if (d.Empty())
            return kInf;
        Geo::Vec3 const p{ x, y, 0.f };
        float best = kInf;
        auto edges = [&](std::vector<Geo::Vec3> const& poly)
        {
            for (std::size_t i = 0; i < poly.size(); ++i)
                best = std::min(best, DropSpot::SegmentDistance(p, poly[i], poly[(i + 1) % poly.size()]));
        };
        edges(d.outline);
        for (std::vector<Geo::Vec3> const& h : d.holes)
            if (h.size() >= 3)
                edges(h);
        return best;
    }

    inline float PolygonArea(std::vector<Geo::Vec3> const& poly)
    {
        float a = 0.f;
        for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
            a += (poly[j].x + poly[i].x) * (poly[j].y - poly[i].y);
        return std::fabs(a) * 0.5f;
    }

    inline float DeckArea(Deck const& d)
    {
        if (d.Empty())
            return 0.f;
        float a = PolygonArea(d.outline);
        for (std::vector<Geo::Vec3> const& h : d.holes)
            if (h.size() >= 3)
                a -= PolygonArea(h);
        return std::max(0.f, a);
    }

    struct Box
    {
        float minX = 0.f, maxX = 0.f, minY = 0.f, maxY = 0.f;
    };

    inline Box DeckBox(Deck const& d)
    {
        Box b{ kInf, -kInf, kInf, -kInf };
        for (Geo::Vec3 const& p : d.outline)
        {
            b.minX = std::min(b.minX, p.x);
            b.maxX = std::max(b.maxX, p.x);
            b.minY = std::min(b.minY, p.y);
            b.maxY = std::max(b.maxY, p.y);
        }
        return b;
    }

    // The unit disc's samples (equal area each).
    inline std::vector<std::pair<float, float>> const& DiscSamples()
    {
        static std::vector<std::pair<float, float>> const samples = []
        {
            std::vector<std::pair<float, float>> out;
            for (float x = -1.f + kDiscSampleStep * 0.5f; x < 1.f; x += kDiscSampleStep)
                for (float y = -1.f + kDiscSampleStep * 0.5f; y < 1.f; y += kDiscSampleStep)
                    if (x * x + y * y <= 1.f)
                        out.emplace_back(x, y);
            return out;
        }();
        return samples;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // The ledger's state
    // ----------------------------------------------------------------------------------------------------------------

    struct Pool
    {
        std::uint32_t id = 0;
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
        float radius = 0.f;
        float baseRadius = 0.f;         // as added (before HK12's growth)
        PoolState state = PoolState::Poisoned;
        std::uint8_t grown = 0;         // times grown (HK12)
        bool forCorrupted = false;      // the script names it the corrupted's pool (normal HK4)
        std::uint64_t source = 0;       // the unit that left it (the Son, a spider; raw guid, 0: none)
        Ms addedAt{ 0 };
        Ms from{ 0 };                   // live (a hazard, judged) from here
        std::uint64_t spoiledBy = 0;    // the corrupted player who spoiled it (raw guid)
        Ms spoiledAt{ 0 };
        std::uint32_t grownInDrink = 0; // the drink id that last grew it (once a drink)
        std::vector<std::uint64_t> occupants;   // players inside at the last check (raw guids, ascending)
        // its marker (the registry's): a ring while poisoned, a disc while spoiled
        std::uint64_t marker = 0;
        float drawnRadius = 0.f;
        PoolState drawnState = PoolState::Poisoned;
    };

    inline bool Good(Pool const& p) { return p.state == PoolState::Poisoned; }
    inline bool Live(Pool const& p, Ms now) { return now >= p.from; }

    inline bool Inside(Pool const& p, float x, float y, float z, float zTolerance)
    {
        float const dx = x - p.x;
        float const dy = y - p.y;
        return std::fabs(z - p.z) <= zTolerance && dx * dx + dy * dy <= p.radius * p.radius;
    }

    // One drink (HK1). `at` absolute; the window [at - lead, at - outBy], the drink [at, at + duration].
    struct DrinkSpec
    {
        Ms in{ 0 };                     // from now to the drink (PoolsDrink makes it absolute)
        Ms lead = kDefaultLead;         // the Soak window opens this long before (HK11: "as late as it can be")
        Ms outBy{ 0 };                  // ...and closes this long before (HK12 with Hethiss: "out before it starts")
        Ms duration = kDefaultDrink;    // the drink (the tenth: kForever)
        bool holdersOut = true;         // HK18 bots: the Marks step out for the drink
        float growYd = 0.f;             // HK12: a pool with a player in it during the drink grows this much, once

        DrinkSpec& In(Ms ms) { in = ms; return *this; }
        DrinkSpec& Lead(Ms ms) { lead = ms; return *this; }
        DrinkSpec& OutBy(Ms ms) { outBy = ms; return *this; }
        DrinkSpec& Duration(Ms ms) { duration = ms; return *this; }
        DrinkSpec& HoldersStay() { holdersOut = false; return *this; }
        DrinkSpec& Grow(float yd) { growYd = yd; return *this; }
    };

    struct Drink
    {
        std::uint32_t id = 0;
        Ms at{ 0 };
        Ms lead = kDefaultLead;
        Ms outBy{ 0 };
        Ms duration = kDefaultDrink;
        bool holdersOut = true;
        float growYd = 0.f;
        // the judge
        bool closed = false;
        std::set<std::uint64_t> soaked;         // stood in a poisoned pool during the window
        std::vector<std::uint64_t> missed;      // eligible at the close, never soaked (MissedStack)
        std::uint32_t insideAtClose = 0;        // expected players in a poisoned pool at the close

        Ms SoakFrom() const { return at - lead; }
        Ms Close() const { return at - std::min(outBy, lead); }
        Ms End() const { return duration >= kForever - at ? kForever : at + duration; }
    };

    // The last judged drink (PoolsRead, `.mech list`).
    struct DrinkRecord
    {
        std::uint32_t id = 0;
        Ms at{ 0 };
        std::uint32_t soaked = 0;
        std::uint32_t missed = 0;
        std::uint32_t expected = 0;
        std::uint32_t insideAtClose = 0;
    };

    // Mechanic::PoolKillSpot's options: the park circle for the unit's bot tank, and the bots' attack hold on the unit.
    struct KillSpotHold
    {
        float radiusYd = 4.f;           // the park circle (the tank stops the unit inside it)
        Ms life{ 30000 };               // the park, the hold and the watch last at most this long
        float floorPct = 40.f;          // bots hold their attacks on the unit at or below this until it stands on the
                                        // spot (100: no damage off the spot at all; 0: no hold)
        std::uint32_t tag = 0;          // the park's tag (0: the ledger's)

        KillSpotHold& Radius(float yd) { radiusYd = yd; return *this; }
        KillSpotHold& Life(Ms ms) { life = ms; return *this; }
        KillSpotHold& Floor(float pct) { floorPct = pct; return *this; }
        KillSpotHold& Tag(std::uint32_t t) { tag = t; return *this; }
    };

    // A kill spot the ledger watches (PoolKillSpot): the unit should die within radius + slack of `spot`.
    struct KillSpotEntry
    {
        std::uint64_t unit = 0;
        Geo::Vec3 spot;
        float radiusYd = 4.f;
        Ms until{ 0 };
        std::uint32_t park = 0;         // the registry's Park circle (mechanic id)
        Geo::Vec3 last;                 // where the unit stood at the last check
        bool seen = false;
    };

    struct Spec
    {
        Ms check = kDefaultCheck;
        float zTolerance = 6.f;
        Ms grace = kDefaultGrace;
        std::uint32_t holderAura = 0;   // HK18: the Mark of Bethekk (holders hold a poisoned pool)
        std::uint32_t corruptAura = 0;  // HK4: Corrupted Blood
        bool corruptSpoils = false;     // heroic: a carrier spoils a pool it touches; carriers stay out of pools
        float perPlayerSqYd = kDefaultPerPlayerSqYd;
        float maxRadius = kDefaultMaxRadiusYd;
        bool markers = true;
        std::size_t maxMarkers = kDefaultMaxMarkers;
        std::uint8_t spoiledColor = 8;  // a spoiled pool's disc: a marker palette index (8: Color::Black, VISUALS)
        std::size_t botPools = kDefaultBotPools;
        Deck deck;                      // kill spots, lane aims, the clean floor (empty: everywhere)
        // Called after the check that changed the pool (never inside the registry's iteration): the emote, the disc.
        std::function<void(std::uint32_t pool, std::uint64_t player)> onSpoiled;
        std::function<void(std::uint32_t pool, float radius)> onGrown;

        Spec& Check(Ms ms) { check = ms; return *this; }
        Spec& ZTolerance(float yd) { zTolerance = yd; return *this; }
        Spec& Grace(Ms ms) { grace = ms; return *this; }
        Spec& HolderAura(std::uint32_t spell) { holderAura = spell; return *this; }
        Spec& CorruptAura(std::uint32_t spell, bool spoils)
        {
            corruptAura = spell;
            corruptSpoils = spoils;
            return *this;
        }
        Spec& PerPlayer(float sqYd) { perPlayerSqYd = sqYd; return *this; }
        Spec& MaxRadius(float yd) { maxRadius = yd; return *this; }
        Spec& NoMarkers() { markers = false; return *this; }
        Spec& MaxMarkers(std::size_t n) { maxMarkers = n; return *this; }
        Spec& SpoiledColor(std::uint8_t color) { spoiledColor = color; return *this; }
        Spec& BotPools(std::size_t n) { botPools = n; return *this; }
        Spec& OnDeck(Deck d) { deck = std::move(d); return *this; }
        Spec& OnSpoiled(std::function<void(std::uint32_t, std::uint64_t)> fn)
        {
            onSpoiled = std::move(fn);
            return *this;
        }
        Spec& OnGrown(std::function<void(std::uint32_t, float)> fn) { onGrown = std::move(fn); return *this; }
    };

    inline void Normalize(Spec& s)
    {
        s.check = std::max(s.check, kMinCheck);
        s.grace = std::max(s.grace, Ms(0));
        s.perPlayerSqYd = std::max(s.perPlayerSqYd, 1.f);
        s.maxRadius = std::max(s.maxRadius, kMinRadiusYd);
        s.zTolerance = std::max(s.zTolerance, 0.5f);
        s.botPools = std::min<std::size_t>(s.botPools, 128);
    }

    struct State
    {
        Spec spec;
        std::vector<Pool> pools;                    // add order, oldest first
        std::vector<Drink> drinks;                  // by `at`
        std::vector<KillSpotEntry> killSpots;
        std::uint32_t nextPoolId = 1;
        std::uint32_t nextDrinkId = 1;
        Ms nextCheck{ 0 };
        // player -> pool id: holders always, soakers while a window is open (Assign)
        std::map<std::uint64_t, std::uint32_t> assigned;
        std::set<std::uint32_t> corruptPools;       // the window's pools for the corrupted (normal)
        std::set<std::uint64_t> inBad;              // in a pool where they must not be at the last check
        std::uint32_t phaseKey = 0;                 // the last (drink, phase) seen (a change bumps the revision)
        DrinkRecord last;
        // counters (`.mech list`)
        std::uint32_t added = 0, removed = 0, spoiled = 0, grown = 0, assigns = 0, judged = 0, missedTotal = 0,
            hits = 0, killed = 0, killedOff = 0, killedInPool = 0, markersSkipped = 0;
    };

    inline Pool* Find(State& s, std::uint32_t id)
    {
        for (Pool& p : s.pools)
            if (p.id == id)
                return &p;
        return nullptr;
    }

    inline Pool const* Find(State const& s, std::uint32_t id)
    {
        for (Pool const& p : s.pools)
            if (p.id == id)
                return &p;
        return nullptr;
    }

    inline int Index(State const& s, std::uint32_t id)
    {
        for (std::size_t i = 0; i < s.pools.size(); ++i)
            if (s.pools[i].id == id)
                return static_cast<int>(i);
        return -1;
    }

    // Adds a pool live from `from` (at least now). 0: refused (not finite, radius below kMinRadiusYd, kMaxPools).
    inline std::uint32_t Add(State& s, float x, float y, float z, float radius, Ms now, Ms from,
        std::uint64_t source = 0)
    {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(radius)
            || radius < kMinRadiusYd || s.pools.size() >= kMaxPools)
            return 0;
        Pool p;
        p.id = s.nextPoolId++;
        if (!s.nextPoolId)
            s.nextPoolId = 1;
        p.x = x;
        p.y = y;
        p.z = z;
        p.radius = std::min(radius, s.spec.maxRadius);
        p.baseRadius = p.radius;
        p.source = source;
        p.addedAt = now;
        p.from = std::max(from, now);
        s.pools.push_back(p);
        ++s.added;
        return p.id;
    }

    // Removes a pool (boiled away, HK10). Its marker (raw guid, 0: none) goes to `marker` for despawning.
    inline bool Remove(State& s, std::uint32_t id, std::uint64_t* marker = nullptr)
    {
        auto it = std::find_if(s.pools.begin(), s.pools.end(), [id](Pool const& p) { return p.id == id; });
        if (it == s.pools.end())
            return false;
        if (marker)
            *marker = it->marker;
        s.pools.erase(it);
        ++s.removed;
        for (auto a = s.assigned.begin(); a != s.assigned.end();)
            a = a->second == id ? s.assigned.erase(a) : std::next(a);
        s.corruptPools.erase(id);
        return true;
    }

    inline bool Spoil(State& s, std::uint32_t id, std::uint64_t by, Ms now)
    {
        Pool* p = Find(s, id);
        if (!p || p->state == PoolState::Spoiled)
            return false;
        p->state = PoolState::Spoiled;
        p->spoiledBy = by;
        p->spoiledAt = now;
        ++s.spoiled;
        for (auto a = s.assigned.begin(); a != s.assigned.end();)
            a = a->second == id ? s.assigned.erase(a) : std::next(a);
        s.corruptPools.erase(id);
        return true;
    }

    // Grows a pool by `yd` (capped at spec.maxRadius). Returns the new radius (0: no such pool).
    inline float Grow(State& s, std::uint32_t id, float yd)
    {
        Pool* p = Find(s, id);
        if (!p)
            return 0.f;
        float const r = std::clamp(p->radius + yd, kMinRadiusYd, s.spec.maxRadius);
        if (r != p->radius)
        {
            p->radius = r;
            if (yd > 0.f && p->grown < 255)
                ++p->grown;
            ++s.grown;
        }
        return p->radius;
    }

    // The live pool holding the point: a spoiled one before a poisoned one, then the oldest. nullptr: none.
    inline Pool const* PoolAt(State const& s, float x, float y, float z, Ms now)
    {
        Pool const* best = nullptr;
        for (Pool const& p : s.pools)
        {
            if (!Live(p, now) || !Inside(p, x, y, z, s.spec.zTolerance))
                continue;
            if (!best || (!Good(p) && Good(*best)))
                best = &p;
        }
        return best;
    }

    inline std::size_t GoodCount(State const& s, Ms now)
    {
        return static_cast<std::size_t>(std::count_if(s.pools.begin(), s.pools.end(), [now](Pool const& p)
        {
            return Good(p) && Live(p, now);
        }));
    }

    // Players a pool holds standing kCapacityInsetYd inside its edge at perPlayerSqYd each (at least 1).
    inline std::size_t Capacity(Pool const& p, float perPlayerSqYd)
    {
        float const r = std::max(p.radius - kCapacityInsetYd, 0.5f);
        return std::max<std::size_t>(1, static_cast<std::size_t>(Geo::kPi * r * r / std::max(perPlayerSqYd, 1.f)));
    }

    // A poisoned pool whose middle a spoiled pool covers is no soak (its region is mostly black).
    inline bool Blocked(State const& s, Pool const& p, Ms now)
    {
        for (Pool const& o : s.pools)
            if (!Good(o) && Live(o, now) && &o != &p && Inside(o, p.x, p.y, p.z, s.spec.zTolerance))
                return true;
        return false;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Drinks and phases
    // ----------------------------------------------------------------------------------------------------------------

    // Adds a drink at `at` (absolute); keeps the list by time. Returns its id.
    inline std::uint32_t AddDrink(State& s, Ms at, DrinkSpec const& spec)
    {
        Drink d;
        d.id = s.nextDrinkId++;
        if (!s.nextDrinkId)
            s.nextDrinkId = 1;
        d.at = at;
        d.lead = std::max(spec.lead, Ms(0));
        d.outBy = std::clamp(spec.outBy, Ms(0), d.lead);
        d.duration = std::max(spec.duration, Ms(0));
        d.holdersOut = spec.holdersOut;
        d.growYd = std::max(spec.growYd, 0.f);
        auto it = std::upper_bound(s.drinks.begin(), s.drinks.end(), d.at, [](Ms t, Drink const& o)
        {
            return t < o.at;
        });
        s.drinks.insert(it, d);
        return d.id;
    }

    enum class Phase : std::uint8_t
    {
        Free,       // no window open: pools are hazards
        Soak,       // [at - lead, close): into a poisoned pool
        Drink       // [close, end): out of the pools (holders too when holdersOut)
    };

    inline char const* PhaseName(Phase p)
    {
        switch (p)
        {
            case Phase::Free: return "free";
            case Phase::Soak: return "soak";
            case Phase::Drink: return "drink";
        }
        return "?";
    }

    // The drink that matters now: the first one not over (now < its end). nullptr: none scheduled.
    inline Drink const* Current(State const& s, Ms now)
    {
        for (Drink const& d : s.drinks)
            if (now < d.End())
                return &d;
        return nullptr;
    }

    inline Drink* CurrentMutable(State& s, Ms now)
    {
        for (Drink& d : s.drinks)
            if (now < d.End())
                return &d;
        return nullptr;
    }

    inline Phase PhaseOf(Drink const* d, Ms now)
    {
        if (!d || now < d->SoakFrom())
            return Phase::Free;
        if (now < d->Close())
            return Phase::Soak;
        if (now < d->End())
            return Phase::Drink;
        return Phase::Free;
    }

    // A key that changes whenever the (drink, phase) the ledger is in changes (the registry bumps its revision then).
    inline std::uint32_t PhaseKey(State const& s, Ms now)
    {
        Drink const* d = Current(s, now);
        return d ? d->id * 4u + static_cast<std::uint32_t>(PhaseOf(d, now)) : 0u;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Who stands where: the facts the registry gathers (and the bot view reads for one bot)
    // ----------------------------------------------------------------------------------------------------------------

    struct Seen
    {
        std::uint64_t guid = 0;
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
        bool eligible = true;           // the mechanic's Eligible: soaks (the others only keep out)
        bool holder = false;            // carries spec.holderAura
        bool corrupt = false;           // carries spec.corruptAura
    };

    // A carrier who must never touch a pool (heroic: it would spoil it).
    inline bool StaysOut(Spec const& spec, Seen const& p)
    {
        return p.corrupt && spec.corruptSpoils;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Assignment (the registry, every check): holders always, soakers while a window is open
    // ----------------------------------------------------------------------------------------------------------------

    // The pools reserved for the corrupted this window (normal HK4: "the corrupted take a pool of their own", "hold the
    // far pool"): the ones the script flagged, else the poisoned pool farthest from `focus` (with two or more).
    inline std::set<std::uint32_t> CorruptPoolsFor(State const& s, Geo::Vec3 const& focus, Ms now)
    {
        std::set<std::uint32_t> out;
        std::vector<Pool const*> good;
        for (Pool const& p : s.pools)
            if (Good(p) && Live(p, now) && !Blocked(s, p, now))
                good.push_back(&p);
        for (Pool const* p : good)
            if (p->forCorrupted)
                out.insert(p->id);
        if (!out.empty() || good.size() < 2)
            return out;
        Pool const* far = nullptr;
        float farD = -1.f;
        for (Pool const* p : good)
        {
            float const d = Geo::Dist2d(p->x, p->y, focus.x, focus.y);
            if (d > farD + 1e-4f || (std::fabs(d - farD) <= 1e-4f && far && p->id < far->id))
            {
                farD = d;
                far = p;
            }
        }
        out.insert(far->id);
        return out;
    }

    // Recomputes s.assigned for `players` (holders always; soakers when `soakOpen`), keeping every assignment that is
    // still valid (the pool poisoned, live, not blocked, allowed for the player and within capacity), then giving each
    // unassigned player the pool with room nearest its edge (pairs by distance, ties by guid then pool id; past every
    // capacity the nearest allowed one). Corrupted soakers (not StaysOut) take the reserved pools. Returns whether the
    // assignment changed.
    inline bool Assign(State& s, std::vector<Seen> const& players, Geo::Vec3 const& focus, bool soakOpen, Ms now)
    {
        std::map<std::uint64_t, std::uint32_t> next;
        std::vector<Seen> who;
        for (Seen const& p : players)
            if (p.eligible && !StaysOut(s.spec, p) && (p.holder || soakOpen))
                who.push_back(p);
        std::sort(who.begin(), who.end(), [](Seen const& a, Seen const& b) { return a.guid < b.guid; });

        bool const anyCorrupt = soakOpen && std::any_of(who.begin(), who.end(), [](Seen const& p)
        {
            return p.corrupt && !p.holder;
        });
        std::set<std::uint32_t> reserved = anyCorrupt ? CorruptPoolsFor(s, focus, now) : std::set<std::uint32_t>();

        std::vector<std::size_t> good;
        for (std::size_t i = 0; i < s.pools.size(); ++i)
            if (Good(s.pools[i]) && Live(s.pools[i], now) && !Blocked(s, s.pools[i], now))
                good.push_back(i);
        bool const othersShare = reserved.size() >= good.size();    // the only pools there are: everyone shares

        auto allowed = [&](Seen const& p, Pool const& pool)
        {
            bool const isReserved = reserved.count(pool.id) != 0;
            if (p.corrupt && !p.holder && !reserved.empty())
                return isReserved;
            return !isReserved || othersShare;
        };
        std::map<std::uint32_t, std::size_t> load;
        auto room = [&](Pool const& pool) { return load[pool.id] < Capacity(pool, s.spec.perPlayerSqYd); };

        // Keep what still holds.
        for (Seen const& p : who)
        {
            auto it = s.assigned.find(p.guid);
            if (it == s.assigned.end())
                continue;
            int const k = Index(s, it->second);
            if (k < 0)
                continue;
            Pool const& pool = s.pools[static_cast<std::size_t>(k)];
            if (std::find(good.begin(), good.end(), static_cast<std::size_t>(k)) == good.end() || !allowed(p, pool)
                || !room(pool))
                continue;
            next[p.guid] = pool.id;
            ++load[pool.id];
        }
        // The rest by distance to each pool's edge.
        struct Pair { float d; std::uint64_t guid; std::uint32_t pool; std::size_t who; std::size_t index; };
        std::vector<Pair> pairs;
        for (std::size_t w = 0; w < who.size(); ++w)
        {
            if (next.count(who[w].guid))
                continue;
            for (std::size_t i : good)
            {
                Pool const& pool = s.pools[i];
                if (!allowed(who[w], pool))
                    continue;
                float const d = std::max(0.f, Geo::Dist2d(who[w].x, who[w].y, pool.x, pool.y) - pool.radius);
                pairs.push_back({ d, who[w].guid, pool.id, w, i });
            }
        }
        std::sort(pairs.begin(), pairs.end(), [](Pair const& a, Pair const& b)
        {
            return std::tie(a.d, a.guid, a.pool) < std::tie(b.d, b.guid, b.pool);
        });
        for (Pair const& pr : pairs)
        {
            if (next.count(pr.guid) || !room(s.pools[pr.index]))
                continue;
            next[pr.guid] = pr.pool;
            ++load[pr.pool];
        }
        // Over every capacity: the nearest allowed pool anyway.
        for (Pair const& pr : pairs)
        {
            if (next.count(pr.guid))
                continue;
            next[pr.guid] = pr.pool;
            ++load[pr.pool];
        }
        bool const changed = next != s.assigned || (soakOpen && reserved != s.corruptPools);
        s.assigned = std::move(next);
        s.corruptPools = soakOpen ? std::move(reserved) : std::set<std::uint32_t>();
        if (changed)
            ++s.assigns;
        return changed;
    }

    inline std::uint32_t AssignedTo(State const& s, std::uint64_t guid)
    {
        auto it = s.assigned.find(guid);
        return it == s.assigned.end() ? 0 : it->second;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // The judge (the registry, every check)
    // ----------------------------------------------------------------------------------------------------------------

    struct JudgeOut
    {
        std::vector<std::uint64_t> hits;                            // entered a pool where they must not be
        std::vector<std::pair<std::uint32_t, std::uint64_t>> spoils;    // pool, by (corruptSpoils)
        std::vector<std::uint32_t> grown;                           // pools grown by the drink (DrinkSpec::Grow)
        bool closed = false;                                        // a drink's window closed this check
        std::uint32_t drink = 0;
        std::vector<std::uint64_t> soaked;
        std::vector<std::uint64_t> missed;
        std::uint32_t expected = 0;
        std::uint32_t insideAtClose = 0;
        bool occupancyChanged = false;
    };

    // May `p` stand in a poisoned pool now (drink `d`, phase `ph`)? The grace covers a step in early and out late.
    inline bool MayStandInGood(Spec const& spec, Seen const& p, Drink const* d, Ms now)
    {
        if (StaysOut(spec, p) || !p.eligible)
            return false;
        if (p.holder)
            return !(d && d->holdersOut && now >= d->Close() + spec.grace && now + spec.grace < d->End());
        return d && now >= d->SoakFrom() - spec.grace && now < d->Close() + spec.grace;
    }

    // One check over the players (alive, on the map): occupants, spoils (corruptSpoils), hits (once per entry), the
    // soak record, growth (once a drink), the window's close (once). Prunes drinks over by more than the grace.
    inline JudgeOut Judge(State& s, std::vector<Seen> const& players, Ms now)
    {
        JudgeOut out;
        Drink* d = CurrentMutable(s, now);

        // Occupants.
        for (Pool& pool : s.pools)
        {
            std::vector<std::uint64_t> in;
            if (Live(pool, now))
                for (Seen const& p : players)
                    if (Inside(pool, p.x, p.y, p.z, s.spec.zTolerance))
                        in.push_back(p.guid);
            std::sort(in.begin(), in.end());
            if (in != pool.occupants)
                out.occupancyChanged = true;
            pool.occupants = std::move(in);
        }

        // HK4 heroic: a carrier in a poisoned pool spoils it, for good.
        if (s.spec.corruptSpoils && s.spec.corruptAura)
            for (Seen const& p : players)
            {
                if (!p.corrupt)
                    continue;
                for (Pool& pool : s.pools)
                    if (Good(pool) && Live(pool, now) && Inside(pool, p.x, p.y, p.z, s.spec.zTolerance)
                        && Spoil(s, pool.id, p.guid, now))
                        out.spoils.emplace_back(pool.id, p.guid);
            }

        // Hits (once per entry) and the soak record.
        bool const window = d && now >= d->SoakFrom() && now <= d->Close() && !d->closed;
        std::set<std::uint64_t> bad;
        for (Seen const& p : players)
        {
            bool inGood = false;
            bool inSpoiled = false;
            for (Pool const& pool : s.pools)
            {
                if (!Live(pool, now) || !Inside(pool, p.x, p.y, p.z, s.spec.zTolerance))
                    continue;
                (Good(pool) ? inGood : inSpoiled) = true;
            }
            bool const wrong = inSpoiled || (inGood && !MayStandInGood(s.spec, p, d, now));
            if (wrong)
            {
                bad.insert(p.guid);
                if (!s.inBad.count(p.guid))
                    out.hits.push_back(p.guid);
            }
            if (window && inGood && p.eligible && !StaysOut(s.spec, p))
                d->soaked.insert(p.guid);
        }
        s.inBad = std::move(bad);
        s.hits += static_cast<std::uint32_t>(out.hits.size());

        // HK12: a pool with a player in it during the drink grows, once a drink.
        if (d && d->growYd > 0.f && now >= d->at && now < d->End())
            for (Pool& pool : s.pools)
                if (Good(pool) && !pool.occupants.empty() && pool.grownInDrink != d->id)
                {
                    pool.grownInDrink = d->id;
                    float const before = pool.radius;
                    if (Grow(s, pool.id, d->growYd) != before)
                        out.grown.push_back(pool.id);
                }

        // The window's close: who soaked, who missed.
        for (Drink& dr : s.drinks)
        {
            if (dr.closed || now < dr.Close())
                continue;
            dr.closed = true;
            out.closed = true;
            out.drink = dr.id;
            for (Seen const& p : players)
            {
                if (!p.eligible || StaysOut(s.spec, p))
                    continue;
                ++out.expected;
                if (dr.soaked.count(p.guid))
                    out.soaked.push_back(p.guid);
                else
                    out.missed.push_back(p.guid);
                for (Pool const& pool : s.pools)
                    if (Good(pool) && Live(pool, now) && Inside(pool, p.x, p.y, p.z, s.spec.zTolerance))
                    {
                        ++out.insideAtClose;
                        break;
                    }
            }
            dr.missed = out.missed;
            dr.insideAtClose = out.insideAtClose;
            s.last = { dr.id, dr.at, static_cast<std::uint32_t>(out.soaked.size()),
                static_cast<std::uint32_t>(out.missed.size()), out.expected, out.insideAtClose };
            ++s.judged;
            s.missedTotal += static_cast<std::uint32_t>(out.missed.size());
            break;      // one close a check (two windows never close together unless scheduled so)
        }

        // Drinks over by more than the grace go (their record is in s.last).
        std::erase_if(s.drinks, [&](Drink const& dr) { return dr.closed && dr.End() < kForever
            && now >= dr.End() + s.spec.grace; });
        return out;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // The bots (MechanicBotView PoolsKind): one bot's hazards and region now
    // ----------------------------------------------------------------------------------------------------------------

    struct BotHazard
    {
        std::size_t pool = 0;           // index into s.pools
        Ms from{ 0 };
        Ms to = kForever;
    };

    enum class BotRole : std::uint8_t
    {
        None,       // keeps out of every pool
        Soaker,     // in the window: its assigned pool
        Holder      // its assigned pool, but for the drink when holders step out
    };

    struct BotPlan
    {
        BotRole role = BotRole::None;
        int region = -1;                // index into s.pools: the pool to stand in (hard region), -1: none
        Ms regionFrom{ 0 };
        Ms regionTo{ 0 };
        std::vector<BotHazard> hazards;
    };

    // `reachYd`: how far the bot plans (its run over the horizon plus slack); `cap`: the nearest this many pools whose
    // edge lies within it become hazards (s.spec.botPools when 0).
    inline BotPlan PlanFor(State const& s, Seen const& bot, Ms now, float reachYd, std::size_t cap = 0)
    {
        BotPlan plan;
        Drink const* d = Current(s, now);
        Phase const ph = PhaseOf(d, now);
        bool const out = StaysOut(s.spec, bot) || !bot.eligible;
        std::uint32_t const mine = out ? 0 : AssignedTo(s, bot.guid);
        int const mineIndex = mine ? Index(s, mine) : -1;
        if (!out && bot.holder)
        {
            plan.role = BotRole::Holder;
            bool const stepOut = d && d->holdersOut && ph == Phase::Drink;
            if (!stepOut && mineIndex >= 0)
            {
                plan.region = mineIndex;
                plan.regionFrom = now;
                plan.regionTo = d && d->holdersOut ? std::max(now, d->Close()) : kForever;
            }
        }
        else if (!out && ph == Phase::Soak)
        {
            plan.role = BotRole::Soaker;
            if (mineIndex >= 0)
            {
                plan.region = mineIndex;
                plan.regionFrom = now;
                plan.regionTo = d->Close();
            }
        }
        // In the window a soaker (or a holder) crosses poisoned pools freely: it is poisoned anyway.
        bool const goodFree = !out && ph == Phase::Soak;

        std::vector<std::pair<float, std::size_t>> near;
        for (std::size_t i = 0; i < s.pools.size(); ++i)
        {
            Pool const& p = s.pools[i];
            if (static_cast<int>(i) == plan.region)
                continue;
            if (Good(p) && goodFree)
                continue;
            float const edge = Geo::Dist2d(p.x, p.y, bot.x, bot.y) - p.radius;
            if (edge <= reachYd)
                near.emplace_back(edge, i);
        }
        std::sort(near.begin(), near.end(), [&s](auto const& a, auto const& b)
        {
            return std::tie(a.first, s.pools[a.second].id) < std::tie(b.first, s.pools[b.second].id);
        });
        std::size_t const limit = cap ? cap : s.spec.botPools;
        if (near.size() > limit)
            near.resize(limit);
        for (auto const& [edge, i] : near)
            plan.hazards.push_back({ i, s.pools[i].from, kForever });
        return plan;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Floor: the clean share of the deck, a circle's overlap and overhang
    // ----------------------------------------------------------------------------------------------------------------

    struct Virtual
    {
        float x = 0.f, y = 0.f, radius = 0.f;
    };

    // The share of a circle at (x, y) of radius r that lies on a pool (live or coming, or a virtual one) and the share
    // off the deck.
    inline void CircleWaste(State const& s, Deck const& deck, float x, float y, float r,
        std::vector<Virtual> const& extra, float& overlap, float& overhang)
    {
        std::size_t onPool = 0, offDeck = 0, n = 0;
        for (auto const& [ux, uy] : DiscSamples())
        {
            float const px = x + ux * r;
            float const py = y + uy * r;
            ++n;
            if (!OnDeck(deck, px, py))
            {
                ++offDeck;
                continue;
            }
            bool covered = false;
            for (Pool const& p : s.pools)
                if ((px - p.x) * (px - p.x) + (py - p.y) * (py - p.y) <= p.radius * p.radius)
                {
                    covered = true;
                    break;
                }
            for (std::size_t i = 0; !covered && i < extra.size(); ++i)
                covered = (px - extra[i].x) * (px - extra[i].x) + (py - extra[i].y) * (py - extra[i].y)
                    <= extra[i].radius * extra[i].radius;
            if (covered)
                ++onPool;
        }
        overlap = n ? static_cast<float>(onPool) / static_cast<float>(n) : 0.f;
        overhang = n ? static_cast<float>(offDeck) / static_cast<float>(n) : 0.f;
    }

    // The deck's share no pool covers (1 with no deck or no pools). Sampled every kDeckSampleYd.
    inline float CleanShare(State const& s, Deck const& deck)
    {
        if (deck.Empty())
            return 1.f;
        Box const b = DeckBox(deck);
        std::size_t on = 0, clean = 0;
        for (float x = b.minX + kDeckSampleYd * 0.5f; x < b.maxX; x += kDeckSampleYd)
            for (float y = b.minY + kDeckSampleYd * 0.5f; y < b.maxY; y += kDeckSampleYd)
            {
                if (!OnDeck(deck, x, y))
                    continue;
                ++on;
                bool covered = false;
                for (Pool const& p : s.pools)
                    if ((x - p.x) * (x - p.x) + (y - p.y) * (y - p.y) <= p.radius * p.radius)
                    {
                        covered = true;
                        break;
                    }
                if (!covered)
                    ++clean;
            }
        return on ? static_cast<float>(clean) / static_cast<float>(on) : 1.f;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Kill spots (HK2, §7 #22 A): where the off tank holds each Son as it dies
    // ----------------------------------------------------------------------------------------------------------------

    struct KillSpotRule
    {
        std::size_t count = 2;          // spots wanted (a wave: 2 normal, 3 heroic)
        float poolRadiusYd = kDefaultRadiusYd;  // the pool each Son leaves
        float sonMarginYd = 2.f;        // a Son's spot stays this far outside every pool's edge (it heals in one)
        float apartYd = 0.f;            // between the wave's spots (0: poolRadiusYd + sonMarginYd: each Son dies
                                        // outside the pools of the ones before it)
        float edgeInsetYd = 3.f;        // from the deck's edges and holes (the tank and the Son stay on it)
        float stepYd = 2.f;             // the candidate grid
        float nearYd = 14.f;            // the band round the focus the spots prefer (the melee's dip, the tank's walk;
                                        // 14: an 8 yd pool's edge 6 yd off the boss, clear of his tank)
        float farYd = 30.f;
        std::vector<Geo::Vec3> avoid;   // keep-out points (the stair heads, the tank's spot)
        float avoidYd = 8.f;
        // costs: a share of the new pool over an old one, off the deck, and per yard outside the band
        float overlapWeight = 10.f;
        float overhangWeight = 2.f;
        float bandWeightPerYd = 0.2f;

        KillSpotRule& Count(std::size_t n) { count = n; return *this; }
        KillSpotRule& PoolRadius(float yd) { poolRadiusYd = yd; return *this; }
        KillSpotRule& Band(float nearest, float farthest) { nearYd = nearest; farYd = farthest; return *this; }
        KillSpotRule& Avoid(Geo::Vec3 p) { avoid.push_back(p); return *this; }
        KillSpotRule& Apart(float yd) { apartYd = yd; return *this; }
    };

    struct KillSpot
    {
        Geo::Vec3 at;
        float overlap = 0.f;            // share of its pool over an old one (and the wave's earlier spots)
        float overhang = 0.f;           // share off the deck
        float cost = 0.f;
        bool clean = false;             // overlap 0 and overhang 0: the whole pool on clean floor
        bool relaxed = false;           // only found with the Son's margin dropped (the deck is nearly full)
    };

    // Up to rule.count spots, best first, greedy (each chosen spot's pool counts as covered for the next). Clean floor
    // first: the cost is overlap x 10 + overhang x 2 + 0.2 a yard outside the band (so a whole pool on clean floor 20
    // yd out wins over one 3 yd closer that overlaps). z of each spot: the focus's.
    // F-b (R-FW m6, 30-65 ms a wave before): the deck tests (OnDeck, EdgeDistance) run once per grid cell per call, a
    // cell's disc samples are tested against the deck once (lazily) and reused by every spot and pass, and the cells
    // run in order of their band cost (a lower bound: overlap and overhang only add), so the scan stops as soon as no
    // cell can beat the best. Same result as the plain grid scan (ties: the grid's x-then-y order), pinned by
    // tests/zg_bmz3_test.cpp against a copy of it.
    inline std::vector<KillSpot> KillSpots(State const& s, Deck const& deck, Geo::Vec3 const& focus,
        KillSpotRule const& rule, Ms now)
    {
        (void)now;
        std::vector<KillSpot> out;
        float const apart = rule.apartYd > 0.f ? rule.apartYd : rule.poolRadiusYd + rule.sonMarginYd;
        Box b;
        if (deck.Empty())
            b = { focus.x - rule.farYd - rule.poolRadiusYd, focus.x + rule.farYd + rule.poolRadiusYd,
                focus.y - rule.farYd - rule.poolRadiusYd, focus.y + rule.farYd + rule.poolRadiusYd };
        else
            b = DeckBox(deck);
        float const step = std::max(rule.stepYd, 0.5f);
        struct Cell
        {
            float x = 0.f, y = 0.f;
            float df = 0.f;
            float floor = 0.f;                      // band cost + the distance tie term: the cost's lower bound
            std::uint32_t order = 0;                // the grid's x-then-y order (ties)
            bool sampled = false;
            float overhang = 0.f;
            std::vector<std::uint8_t> onDeck;       // per disc sample
        };
        std::vector<Cell> cells;
        std::uint32_t order = 0;
        for (float x = b.minX + step * 0.5f; x < b.maxX; x += step)
            for (float y = b.minY + step * 0.5f; y < b.maxY; y += step)
            {
                std::uint32_t const o = order++;
                if (!OnDeck(deck, x, y) || EdgeDistance(deck, x, y) < rule.edgeInsetYd)
                    continue;
                bool ok = true;
                for (std::size_t i = 0; ok && i < rule.avoid.size(); ++i)
                    ok = Geo::Dist2d(x, y, rule.avoid[i].x, rule.avoid[i].y) >= rule.avoidYd;
                if (!ok)
                    continue;
                Cell c;
                c.x = x;
                c.y = y;
                c.order = o;
                c.df = Geo::Dist2d(x, y, focus.x, focus.y);
                float const band = c.df < rule.nearYd ? rule.nearYd - c.df : (c.df > rule.farYd ? c.df - rule.farYd
                    : 0.f);
                c.floor = band * rule.bandWeightPerYd + c.df * 1e-4f;
                cells.push_back(std::move(c));
            }
        std::sort(cells.begin(), cells.end(), [](Cell const& a, Cell const& c)
        {
            return a.floor != c.floor ? a.floor < c.floor : a.order < c.order;
        });
        auto const& samples = DiscSamples();
        float const r = rule.poolRadiusYd;
        auto sample = [&](Cell& c)
        {
            if (c.sampled)
                return;
            c.sampled = true;
            c.onDeck.resize(samples.size());
            std::size_t offDeck = 0;
            for (std::size_t i = 0; i < samples.size(); ++i)
            {
                c.onDeck[i] = OnDeck(deck, c.x + samples[i].first * r, c.y + samples[i].second * r) ? 1 : 0;
                if (!c.onDeck[i])
                    ++offDeck;
            }
            c.overhang = samples.empty() ? 0.f : static_cast<float>(offDeck) / static_cast<float>(samples.size());
        };
        std::vector<Virtual> chosen;
        for (std::size_t k = 0; k < rule.count; ++k)
        {
            KillSpot best;
            std::uint32_t bestOrder = 0;
            bool found = false;
            for (int pass = 0; pass < 2 && !found; ++pass)
            {
                float const margin = pass == 0 ? rule.sonMarginYd : 0.f;
                for (Cell& cell : cells)
                {
                    if (found && (cell.floor > best.cost || (cell.floor == best.cost && cell.order > bestOrder)))
                        break;                      // sorted by floor: no later cell can win
                    float const x = cell.x;
                    float const y = cell.y;
                    bool ok = true;
                    for (Pool const& p : s.pools)
                        if (Geo::Dist2d(x, y, p.x, p.y) < p.radius + margin)
                        {
                            ok = false;
                            break;
                        }
                    for (std::size_t i = 0; ok && i < chosen.size(); ++i)
                        ok = Geo::Dist2d(x, y, chosen[i].x, chosen[i].y) >= apart;
                    if (!ok)
                        continue;
                    sample(cell);
                    std::size_t onPool = 0;
                    for (std::size_t i = 0; i < samples.size(); ++i)
                    {
                        if (!cell.onDeck[i])
                            continue;
                        float const px = x + samples[i].first * r;
                        float const py = y + samples[i].second * r;
                        bool covered = false;
                        for (Pool const& p : s.pools)
                            if ((px - p.x) * (px - p.x) + (py - p.y) * (py - p.y) <= p.radius * p.radius)
                            {
                                covered = true;
                                break;
                            }
                        for (std::size_t j = 0; !covered && j < chosen.size(); ++j)
                            covered = (px - chosen[j].x) * (px - chosen[j].x) + (py - chosen[j].y) * (py - chosen[j].y)
                                <= chosen[j].radius * chosen[j].radius;
                        if (covered)
                            ++onPool;
                    }
                    KillSpot c;
                    c.at = { x, y, focus.z };
                    c.overlap = samples.empty() ? 0.f : static_cast<float>(onPool) / static_cast<float>(samples.size());
                    c.overhang = cell.overhang;
                    float const band = cell.df < rule.nearYd ? rule.nearYd - cell.df : (cell.df > rule.farYd
                        ? cell.df - rule.farYd : 0.f);
                    c.cost = c.overlap * rule.overlapWeight + c.overhang * rule.overhangWeight
                        + band * rule.bandWeightPerYd + cell.df * 1e-4f;
                    c.clean = c.overlap <= 0.f && c.overhang <= 0.f;
                    c.relaxed = pass == 1;
                    if (!found || c.cost < best.cost || (c.cost == best.cost && cell.order < bestOrder))
                    {
                        best = c;
                        bestOrder = cell.order;
                        found = true;
                    }
                }
            }
            if (!found)
                break;
            out.push_back(best);
            chosen.push_back({ best.at.x, best.at.y, rule.poolRadiusYd });
        }
        return out;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Lanes (HK10): which pools a lane crosses, and where to aim the dives
    // ----------------------------------------------------------------------------------------------------------------

    // Does a lane from `origin` along `bearing` (radians), `length` long and `width` wide, touch the pool?
    inline bool LaneTouches(Pool const& p, Geo::Vec3 const& origin, float bearing, float length, float width)
    {
        float const c = std::cos(bearing);
        float const sn = std::sin(bearing);
        float const dx = p.x - origin.x;
        float const dy = p.y - origin.y;
        float const along = dx * c + dy * sn;
        float const across = -dx * sn + dy * c;
        float const ax = std::clamp(along, 0.f, length);
        float const ay = std::clamp(across, -width * 0.5f, width * 0.5f);
        return (along - ax) * (along - ax) + (across - ay) * (across - ay) <= p.radius * p.radius;
    }

    // The live pools a lane touches (ids, add order): the script boils these away when its Burning Wake lands.
    inline std::vector<std::uint32_t> Crossed(State const& s, Geo::Vec3 const& origin, float bearing, float length,
        float width, Ms now)
    {
        std::vector<std::uint32_t> out;
        for (Pool const& p : s.pools)
            if (Live(p, now) && LaneTouches(p, origin, bearing, length, width))
                out.push_back(p.id);
        return out;
    }

    inline std::uint32_t FumesStacks(State const& s, std::vector<std::uint32_t> const& pools)
    {
        std::uint32_t n = 0;
        for (std::uint32_t id : pools)
            if (Pool const* p = Find(s, id))
                n += Good(*p) ? kStacksPoisoned : kStacksSpoiled;
        return n;
    }

    struct LaneAimRule
    {
        std::size_t lanes = 2;          // HK10: two crossing lanes
        float lengthYd = 60.f;          // the dive (through the player to the deck's far side)
        float widthYd = 8.f;
        float aimYd = 15.f;             // the lane's target stands about this far out (between minAim and length)
        float minAimYd = 8.f;
        float minSepDeg = 30.f;         // the lanes cross: at least this far apart (and from each other's reverse)
        float stepDeg = 5.f;
        std::uint32_t maxStacks = 4;    // Noxious Fumes stacks the dives may cost at once (all lanes)
        std::size_t keepGood = 3;       // poisoned pools left for the next drink, at least
        float boilBelowClean = 0.6f;    // boil pools only once the clean floor is below this share of the deck
        float stackCostSqYd = 60.f;     // a stack is worth this much floor (an 8 yd pool is 201 sq yd)
        float spoiledBonusSqYd = 120.f; // a black pool gone is worth this much more (a hazard that hides no Mark)
        std::vector<Geo::Vec3> avoid;   // players to keep the lanes off (the raid; never the lane's own target)
        float avoidPadYd = 2.f;
        float avoidCost = 100.f;        // per player a lane passes within width / 2 + pad of

        LaneAimRule& Lanes(std::size_t n) { lanes = n; return *this; }
        LaneAimRule& Length(float yd) { lengthYd = yd; return *this; }
        LaneAimRule& Width(float yd) { widthYd = yd; return *this; }
        LaneAimRule& AimAt(float yd) { aimYd = yd; return *this; }
        LaneAimRule& MaxStacks(std::uint32_t n) { maxStacks = n; return *this; }
        LaneAimRule& KeepGood(std::size_t n) { keepGood = n; return *this; }
        LaneAimRule& BoilBelow(float share) { boilBelowClean = share; return *this; }
        LaneAimRule& Avoid(Geo::Vec3 p) { avoid.push_back(p); return *this; }
    };

    struct LaneAim
    {
        float bearing = 0.f;            // radians
        Geo::Vec3 aim;                  // where the lane's target stands (z: the origin's)
        bool aimClean = false;          // on the deck, out of every pool
        std::vector<std::uint32_t> pools;   // the pools it boils
        std::uint32_t stacks = 0;
        float reclaimedSqYd = 0.f;
        std::uint32_t allies = 0;       // avoid points it passes
        float score = 0.f;
    };

    // The floor a set of pools gives back if boiled: each pool's area on the deck that no other remaining pool covers.
    inline float Reclaimed(State const& s, Deck const& deck, std::set<std::uint32_t> const& boiled)
    {
        float total = 0.f;
        for (Pool const& p : s.pools)
        {
            if (!boiled.count(p.id))
                continue;
            std::size_t freed = 0, n = 0;
            for (auto const& [ux, uy] : DiscSamples())
            {
                float const px = p.x + ux * p.radius;
                float const py = p.y + uy * p.radius;
                ++n;
                if (!OnDeck(deck, px, py))
                    continue;
                bool still = false;
                for (Pool const& o : s.pools)
                    if (!boiled.count(o.id)
                        && (px - o.x) * (px - o.x) + (py - o.y) * (py - o.y) <= o.radius * o.radius)
                    {
                        still = true;
                        break;
                    }
                // Boiled pools earlier in the set already counted their shared floor: count a sample once.
                for (Pool const& o : s.pools)
                {
                    if (still || o.id == p.id)
                        break;
                    if (boiled.count(o.id)
                        && (px - o.x) * (px - o.x) + (py - o.y) * (py - o.y) <= o.radius * o.radius)
                        still = true;
                }
                if (!still)
                    ++freed;
            }
            total += n ? Geo::kPi * p.radius * p.radius * static_cast<float>(freed) / static_cast<float>(n) : 0.f;
        }
        return total;
    }

    // Where a lane's target stands along `bearing`: aimYd out, else the nearest distance in [minAim, length - 2] on the
    // deck (edgeInset 2 yd) and out of every pool. `clean` false: none found (aimYd out anyway).
    inline Geo::Vec3 AimPoint(State const& s, Deck const& deck, Geo::Vec3 const& origin, float bearing,
        LaneAimRule const& rule, bool& clean)
    {
        float const c = std::cos(bearing);
        float const sn = std::sin(bearing);
        auto ok = [&](float dist)
        {
            float const x = origin.x + c * dist;
            float const y = origin.y + sn * dist;
            if (!OnDeck(deck, x, y) || EdgeDistance(deck, x, y) < 2.f)
                return false;
            for (Pool const& p : s.pools)
                if (Geo::Dist2d(x, y, p.x, p.y) <= p.radius + 1.f)
                    return false;
            return true;
        };
        float const hi = std::max(rule.minAimYd, rule.lengthYd - 2.f);
        for (float off = 0.f; off <= hi; off += 1.f)
            for (float dist : { rule.aimYd - off, rule.aimYd + off })
                if (dist >= rule.minAimYd && dist <= hi && ok(dist))
                {
                    clean = true;
                    return { origin.x + c * dist, origin.y + sn * dist, origin.z };
                }
        clean = false;
        return { origin.x + c * rule.aimYd, origin.y + sn * rule.aimYd, origin.z };
    }

    // The dives' aims: rule.lanes bearings from `origin`, each at least minSepDeg from the others and their reverses.
    // While the clean floor is at or above boilBelowClean a lane crosses as few pools as it can (zero Fumes). Below it,
    // each lane takes the most floor back for its stacks (reclaimed sq yd + spoiledBonusSqYd a black pool -
    // stackCostSqYd a stack; a black pool is three stacks), within maxStacks over all lanes and leaving keepGood
    // poisoned pools. Players in rule.avoid cost avoidCost each. A bearing whose aim point finds no clean spot loses
    // to any that does.
    inline std::vector<LaneAim> AimLanes(State const& s, Deck const& deck, Geo::Vec3 const& origin,
        LaneAimRule const& rule, Ms now)
    {
        std::vector<LaneAim> out;
        bool const boil = CleanShare(s, deck) < rule.boilBelowClean;
        std::size_t goodLeft = GoodCount(s, now);
        std::uint32_t stacksLeft = rule.maxStacks;
        std::set<std::uint32_t> taken;
        float const step = Geo::DegToRad(std::max(rule.stepDeg, 1.f));
        float const minSep = Geo::DegToRad(std::clamp(rule.minSepDeg, 0.f, 89.f));
        // The fewest stacks any bearing costs: each lane still to aim keeps that much of the budget.
        std::uint32_t minStacks = std::numeric_limits<std::uint32_t>::max();
        for (float b = 0.f; b < Geo::kTwoPi - 1e-4f; b += step)
            minStacks = std::min(minStacks, FumesStacks(s, Crossed(s, origin, Geo::WrapPi(b), rule.lengthYd,
                rule.widthYd, now)));
        for (std::size_t k = 0; k < rule.lanes; ++k)
        {
            std::uint32_t const reserve = minStacks * static_cast<std::uint32_t>(rule.lanes - 1 - k);
            std::uint32_t const budget = stacksLeft > reserve ? stacksLeft - reserve : 0;
            LaneAim best;
            bool found = false;
            bool bestClean = false;
            // Every bearing over the budget (each crosses too much): the one costing the fewest stacks.
            LaneAim cheapest;
            bool anyCheapest = false;
            for (float b = 0.f; b < Geo::kTwoPi - 1e-4f; b += step)
            {
                bool sepOk = true;
                for (LaneAim const& prev : out)
                {
                    float const diff = std::fabs(Geo::WrapPi(b - prev.bearing));     // [0, pi]
                    if (diff < minSep || diff > Geo::kPi - minSep)
                        sepOk = false;
                }
                if (!sepOk)
                    continue;
                LaneAim c;
                c.bearing = Geo::WrapPi(b);
                for (std::uint32_t id : Crossed(s, origin, c.bearing, rule.lengthYd, rule.widthYd, now))
                    if (!taken.count(id))
                        c.pools.push_back(id);
                c.stacks = FumesStacks(s, c.pools);
                std::size_t goodHit = 0;
                for (std::uint32_t id : c.pools)
                    if (Pool const* p = Find(s, id); p && Good(*p))
                        ++goodHit;
                std::size_t const blackHit = c.pools.size() - goodHit;
                for (Geo::Vec3 const& a : rule.avoid)
                {
                    float const dx = a.x - origin.x;
                    float const dy = a.y - origin.y;
                    float const along = dx * std::cos(c.bearing) + dy * std::sin(c.bearing);
                    float const across = -dx * std::sin(c.bearing) + dy * std::cos(c.bearing);
                    if (along >= 0.f && along <= rule.lengthYd
                        && std::fabs(across) <= rule.widthYd * 0.5f + rule.avoidPadYd)
                        ++c.allies;
                }
                bool clean = false;
                c.aim = AimPoint(s, deck, origin, c.bearing, rule, clean);
                c.aimClean = clean;
                if (boil)
                {
                    // Over the budget or below the soak's pools: the lane may not boil that much.
                    if (c.stacks > budget || goodLeft < goodHit + rule.keepGood)
                    {
                        if (!anyCheapest || std::tie(c.stacks, c.allies) < std::tie(cheapest.stacks, cheapest.allies))
                        {
                            cheapest = c;
                            anyCheapest = true;
                        }
                        continue;
                    }
                    std::set<std::uint32_t> set(c.pools.begin(), c.pools.end());
                    c.reclaimedSqYd = Reclaimed(s, deck, set);
                    c.score = c.reclaimedSqYd + rule.spoiledBonusSqYd * static_cast<float>(blackHit)
                        - rule.stackCostSqYd * static_cast<float>(c.stacks)
                        - rule.avoidCost * static_cast<float>(c.allies);
                }
                else
                    c.score = -1000.f * static_cast<float>(c.stacks) - rule.avoidCost * static_cast<float>(c.allies);
                if (!found || (clean && !bestClean) || (clean == bestClean && c.score > best.score + 1e-3f))
                {
                    best = c;
                    bestClean = clean;
                    found = true;
                }
            }
            if (!found && anyCheapest)
            {
                best = cheapest;
                found = true;
            }
            if (!found)
                break;
            for (std::uint32_t id : best.pools)
            {
                taken.insert(id);
                if (Pool const* p = Find(s, id); p && Good(*p) && goodLeft)
                    --goodLeft;
            }
            stacksLeft -= std::min(stacksLeft, best.stacks);
            out.push_back(best);
        }
        return out;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // Kill spots watched by the ledger (PoolKillSpot): where each unit died
    // ----------------------------------------------------------------------------------------------------------------

    // How far past its kill spot's radius a unit may die and still count as on it (the corpse's last step).
    constexpr float kKillSpotSlackYd = 2.f;

    struct KillVerdict
    {
        std::uint64_t unit = 0;
        bool onSpot = false;
        bool inPool = false;            // died inside a live pool (the Son drank it, HK2)
        Geo::Vec3 at;
    };

    inline KillVerdict JudgeKill(State const& s, KillSpotEntry const& k, Ms now)
    {
        KillVerdict v;
        v.unit = k.unit;
        v.at = k.last;
        v.onSpot = Geo::Dist2d(k.last.x, k.last.y, k.spot.x, k.spot.y) <= k.radiusYd + kKillSpotSlackYd;
        v.inPool = PoolAt(s, k.last.x, k.last.y, k.last.z, now) != nullptr;
        return v;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // `.mech list`
    // ----------------------------------------------------------------------------------------------------------------

    inline std::string Describe(State const& s, Ms now)
    {
        std::size_t good = 0, spoiled = 0, grownPools = 0;
        for (Pool const& p : s.pools)
        {
            (Good(p) ? good : spoiled) += 1;
            if (p.grown)
                ++grownPools;
        }
        Drink const* d = Current(s, now);
        std::string out = "pools: " + std::to_string(good) + " poisoned, " + std::to_string(spoiled) + " spoiled, "
            + std::to_string(grownPools) + " grown; " + std::to_string(s.added) + " added, "
            + std::to_string(s.removed) + " removed; phase " + PhaseName(PhaseOf(d, now));
        if (d)
            out += " (drink " + std::to_string(d->id) + " in " + std::to_string((d->at - now).count()) + " ms)";
        out += "; " + std::to_string(s.assigned.size()) + " assigned (" + std::to_string(s.assigns) + " assignment(s))";
        out += "; last drink " + std::to_string(s.last.id) + ": " + std::to_string(s.last.soaked) + " of "
            + std::to_string(s.last.expected) + " soaked, " + std::to_string(s.last.insideAtClose)
            + " in at the close; " + std::to_string(s.hits) + " hit(s), " + std::to_string(s.missedTotal)
            + " missed; kill spots " + std::to_string(s.killSpots.size()) + " watched, " + std::to_string(s.killed)
            + " died (" + std::to_string(s.killedOff) + " off the spot, " + std::to_string(s.killedInPool)
            + " in a pool)";
        return out;
    }
}

#endif
