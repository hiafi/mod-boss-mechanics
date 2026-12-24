/*
 * mod-boss-mechanics: pure timelines and geometry of `.mech drill` and the M3 `.mech test` landings
 * (STAGE-M3-HANDOFF §3.11).
 *
 * No AzerothCore includes: the command (MechanicCommand.cpp) runs each drill step through the `.mech test` parser,
 * and tests/drill_test.cpp compiles this header with the host compiler to desk-check every drill against the boss doc
 * rows it reproduces (shapes, timings, the separations the pairs need) and the landing geometry below.
 *
 * A drill is a list of steps per cycle. A step is the argument line of one `.mech test` (shape, size, ms, keys), run
 * at `atMs` after the cycle start from the test owner's scheduler (or, with `after=`, after the previous step: see
 * StepOffsets; `cycle=even|odd|<k>/<m>` skips it in the other cycles), or the drill-only pseudo shape `marker <stacks>`
 * (sets Marked (drill) 205009 on group members, see Step; drill setup never hands out Weakened). The command appends
 * `dmg=<n>` to every damage step (DamageStep). Positions are yards in map coordinates; angles in radians; "ahead" is
 * along the GM's facing, "left" 90 degrees counterclockwise from it.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_DRILL_H
#define MOD_BOSS_MECHANICS_MECHANIC_DRILL_H

#include "MechanicClearBehind.h"
#include "MechanicGeometry.h"
#include "MoltenCoreDrill.h"
#include "WorldBossesDrillTags.h"
#include "ZulGurubDrillTags.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace BossMechanics::Drill
{
    // ---- landing geometry ------------------------------------------------------------------------------------------

    // The mean of the points (x, y, z); the origin when empty. `at=group` lands on it.
    inline Geo::Vec3 Centroid(std::vector<Geo::Vec3> const& points)
    {
        Geo::Vec3 c{ 0.f, 0.f, 0.f };
        if (points.empty())
            return c;
        for (Geo::Vec3 const& p : points)
        {
            c.x += p.x;
            c.y += p.y;
            c.z += p.z;
        }
        float const n = static_cast<float>(points.size());
        return { c.x / n, c.y / n, c.z / n };
    }

    // `shift=<ahead>:<left>`: moves `p` by `ahead` yd along `facing` and `left` yd to its left.
    inline Geo::Vec3 Shifted(Geo::Vec3 const& p, float facing, float ahead, float left)
    {
        float const c = std::cos(facing);
        float const s = std::sin(facing);
        return { p.x + ahead * c - left * s, p.y + ahead * s + left * c, p.z };
    }

    // `spot ... ring=`: n spots on a circle of `ring` yd around `center`, the first at bearing `rotation`, then
    // counterclockwise at equal steps (members in guid order take them in turn).
    inline std::vector<Geo::Vec3> RingSpots(Geo::Vec3 const& center, float ring, std::uint32_t n, float rotation)
    {
        std::vector<Geo::Vec3> out;
        out.reserve(n);
        for (std::uint32_t i = 0; i < n; ++i)
        {
            float const a = rotation + Geo::kTwoPi * static_cast<float>(i) / static_cast<float>(n);
            out.push_back({ center.x + ring * std::cos(a), center.y + ring * std::sin(a), center.z });
        }
        return out;
    }

    // The distance between neighboring spots of RingSpots (the chord of one step).
    inline float RingSpacing(float ring, std::uint32_t n)
    {
        return n < 2 ? 0.f : 2.f * ring * std::sin(Geo::kPi / static_cast<float>(n));
    }

    // `shape=line` on stack and soak: the source end of a lane of `length` centered on `center` along `facing`
    // (a line's anchor is its source end; the lane runs from there along the facing).
    inline Geo::Vec3 LaneSource(Geo::Vec3 const& center, float facing, float length)
    {
        return Shifted(center, facing, -length / 2.f, 0.f);
    }

    // ---- drill steps -----------------------------------------------------------------------------------------------

    // One step: a `.mech test` line, or `marker <stacks> [pick=nontank]` (Marked (drill) 205009, the drills' stand-in
    // for an eligibility or order aura; stacks > 0: one random group member below that many stacks, never the selected
    // creature's victim with pick=nontank, gets exactly that many; 0: Marked off every group member). Weakened is for
    // failures only: no step sets or clears it (orchestrator ruling on STAGE-M4-R-REPORT M-2).
    struct Step
    {
        std::uint32_t atMs = 0;
        char const* line = "";
    };

    struct Def
    {
        char const* name = "";
        char const* summary = "";       // one line for the command's reply
        std::uint32_t cycleMs = 0;
        bool ownerAtCreature = false;   // the test owner (the Bait's owner) stands at the selected creature (moved
                                        // there at the start and before each step)
        std::vector<Step> steps;        // in start order (StepOffsets: atMs, or after the previous step with after=)
        std::uint32_t defaultCycles = 3;    // `cycles=` when not given
    };

    // Shapes that carry damage keys (dmg=, weak=); stack, soak, holdstill and spot never deal damage (a bell soak's
    // landing does: DamageStep), nor the drill-only steps marker, walk, leash, chase, holdfacing, blink, cast,
    // afflict, partner, stalk, floes and controls (Dire Maul G1-N), nor `crawl` (a soak on a moving unit), nor
    // BM-Z3's `pools`, `killspot` and `pledge` (the ledger, the park and the keep-buff watch judge only; Zul'Gurub G2),
    // nor the phased bot's `dream` (Wailing Caverns G1-A), nor `clone` (Razorfen Kraul G1: a member's body or a totem),
    // nor `knock` (Sunken Temple BM-ST1: knockbacks on members, no hit), nor `flight` (Molten Core BM-MC1, as knock).
    inline bool DamageShape(std::string_view shape)
    {
        return shape != "stack" && shape != "soak" && shape != "holdstill" && shape != "spot" && shape != "marker"
            && shape != "walk" && shape != "leash" && shape != "chase" && shape != "holdfacing" && shape != "crawl"
            && shape != "blink" && shape != "cast" && shape != "afflict" && shape != "partner" && shape != "stalk"
            && shape != "floes" && shape != "lights" && shape != "movecost" && shape != "saturated"
            && shape != "pools" && shape != "killspot" && shape != "pledge" && shape != "controls"
            && shape != "dream" && shape != "clone" && shape != "knock" && shape != "flight";
    }

    // Alexei's slots: one rule (or heroic pair) per slot. Singles warn 3 s (normal), pairs 4 s (heroic); the window is
    // 6 s; at-close rules resolve at warning + window.
    constexpr std::uint32_t kAlexeiSlotMs = 12000;

    // Deadmines Pilot gap 8 (deadmines-pilot.HANDOFF §3.9): the ledger tags of `deadmines-followups`. First shapes:
    // 1 (dash), 4 (Shockwave), 6 (donut), 8 (Saw Spin), 11 (Cave In). Follow-ups (FollowupTag): 2 and 3 (second and
    // third dash), 5 (both aftershocks), 7 (Haft Slam), 9 (Splinter Spray cone, even cycles), 10 (Runaway line, odd
    // cycles), 12 (Lookout wave).
    constexpr std::uint32_t kFollowupTags[] = { 2, 3, 5, 7, 9, 10, 12 };

    inline bool FollowupTag(std::uint32_t tag)
    {
        for (std::uint32_t t : kFollowupTags)
            if (t == tag)
                return true;
        return false;
    }

    // ---- the chase (`hunt`, `soak bell=`; Shadowfang Keep build §3.9, drill `sfk-hunt`) ----------------------------
    // `hunt <r> <ms> speed=<rate> persist=<ms> [tick=] [pick=]`: a chaser (a Mechanic Marker) starts at the selected
    // unit and fixates one member; a circle of r on the chaser, eligible = that member only, stands through the `ms`
    // warning (the howl), then the chaser walks at the member for `persist` ms at `rate` x player run speed,
    // re-aimed at every pass (`tick`). The first pass that holds the member is a catch: one hit, and the hunt ends.
    // `soak <r> <ms> bell=<n> [apart=15] [land=6] [jump=2000]`: an alarm bell, the soak on one of n fixed points
    // `apart` yd from each other around the selected unit; the live hunt's member is not eligible. Filled at its
    // resolve, it ends the hunt and the chaser bounds to the bell, landing `jump` ms later with a circle of `land`
    // there: tag + 1 for everyone but the ringers, tag + 2 for the ringers (BellLandingTag, BellRingerTag).

    constexpr float kPlayerRunYdS = 7.f;        // a player's base run speed (baseMoveSpeed[MOVE_RUN])
    constexpr float kHuntRateNormal = 0.8f;     // Odo's Hunt, normal: speed_run 0.8 (SK 840-842, HANDOFF §8 #11)
    constexpr float kHuntRateHeroic = 0.95f;    // Relentless Hunt, heroic
    constexpr float kMaxHuntRate = 2.f;         // `speed=` above this is refused
    constexpr std::uint32_t kMinBells = 2;
    constexpr std::uint32_t kMaxBells = 6;

    // Ledger tags of `sfk-hunt` (sweep keys `<Kind>/<tag>`): Zone/1 a catch at 80%, MissedSoak/2 a bell nobody rang,
    // Zone/3 someone other than the ringer in the bell landing, Zone/4 the ringer in it, Zone/5 a catch at 95%.
    constexpr std::uint32_t kHuntTagCatchNormal = 1;
    constexpr std::uint32_t kHuntTagBell = 2;
    constexpr std::uint32_t kHuntTagLanding = 3;
    constexpr std::uint32_t kHuntTagRinger = 4;
    constexpr std::uint32_t kHuntTagCatchHeroic = 5;

    constexpr std::uint32_t BellLandingTag(std::uint32_t bellTag)
    {
        return bellTag + 1;
    }

    constexpr std::uint32_t BellRingerTag(std::uint32_t bellTag)
    {
        return bellTag + 2;
    }

    // A pass of the catch circle is a catch only when it hit the hunted player (Stratholme SWEEP-2 D5: the hunted
    // player's pet on the chaser's start used to end the hunt at the end of the howl). The circle is players only
    // (Eligibility::playersOnly), so nobody else is hit; a hit on anyone else would still not be the catch.
    template <class Id>
    bool HuntCaught(std::vector<Id> const& hits, Id const& hunted)
    {
        return std::find(hits.begin(), hits.end(), hunted) != hits.end();
    }

    // The chaser's speed in yd/s at `rate` x player run speed.
    constexpr float HuntSpeedYdS(float rate)
    {
        return rate * kPlayerRunYdS;
    }

    // The ring radius that puts n points `apart` yd from their neighbors (0 below two points).
    inline float BellRing(float apart, std::uint32_t n)
    {
        return n < 2 ? 0.f : apart / (2.f * std::sin(Geo::kPi / static_cast<float>(n)));
    }

    // The n bell points around `center`, the first at bearing `facing`, neighbors `apart` yd apart.
    inline std::vector<Geo::Vec3> BellPoints(Geo::Vec3 const& center, float facing, std::uint32_t n, float apart)
    {
        return RingSpots(center, BellRing(apart, n), n, facing);
    }

    // One step of the chase as the runtime drives it (a straight walk at the target, re-aimed every step): the chaser
    // moves `speed` x `dtS` yd toward `target`, never past it.
    inline Geo::Vec3 ChaseStep(Geo::Vec3 const& chaser, Geo::Vec3 const& target, float speed, float dtS)
    {
        float const dx = target.x - chaser.x;
        float const dy = target.y - chaser.y;
        float const d = std::sqrt(dx * dx + dy * dy);
        float const step = speed * dtS;
        if (d <= step || d < 1e-4f)
            return { target.x, target.y, chaser.z };
        return { chaser.x + dx / d * step, chaser.y + dy / d * step, chaser.z };
    }

    // A desk model of one hunt (the host test reads the bar's premises with it): the chaser stands through `warnMs`,
    // then walks at `chaserYdS` for `chaseMs`, judged every `tickMs` from the end of the warning. The member starts
    // `startGap` yd away and, from `reactMs` after the hunt starts, walks straight away from the chaser at `fleeYdS`
    // (0: stands). The ms of the first pass with the member within `radius`, or nullopt (never caught).
    struct ChaseModel
    {
        float startGap = 6.f;
        float radius = 3.f;
        float chaserYdS = HuntSpeedYdS(kHuntRateNormal);
        float fleeYdS = kPlayerRunYdS;
        std::uint32_t reactMs = 0;
        std::uint32_t warnMs = 2000;
        std::uint32_t chaseMs = 10000;
        std::uint32_t tickMs = 200;
    };

    inline std::optional<std::uint32_t> CatchMs(ChaseModel const& m)
    {
        constexpr std::uint32_t kStepMs = 50;
        Geo::Vec3 chaser{ 0.f, 0.f, 0.f };
        Geo::Vec3 member{ m.startGap, 0.f, 0.f };
        std::uint32_t const end = m.warnMs + m.chaseMs;
        std::uint32_t nextPass = m.warnMs;
        for (std::uint32_t t = 0; t <= end; t += kStepMs)
        {
            if (t >= nextPass)
            {
                if (Geo::Dist2d(chaser.x, chaser.y, member.x, member.y) <= m.radius)
                    return t;
                nextPass += std::max<std::uint32_t>(m.tickMs, 1);
            }
            float const dt = static_cast<float>(kStepMs) / 1000.f;
            if (t >= m.reactMs && m.fleeYdS > 0.f)
            {
                // Straight away from the chaser.
                float const dx = member.x - chaser.x;
                float const dy = member.y - chaser.y;
                float const d = std::max(std::sqrt(dx * dx + dy * dy), 1e-4f);
                member.x += dx / d * m.fleeYdS * dt;
                member.y += dy / d * m.fleeYdS * dt;
            }
            if (t >= m.warnMs)
                chaser = ChaseStep(chaser, member, m.chaserYdS, dt);
        }
        return std::nullopt;
    }

    // ---- Scholomance shapes (Scholomance build §3.9, drill `scholomance-shapes`) -----------------------------------
    // The short warnings of the Scholomance build that need a drill before its heroic sign-off. Landing keys of
    // `.mech test` this adds (the runtime is MechanicCommand.cpp):
    //   away=<yd>      a point anchor moves exactly that far at a random bearing (MA6: a circle 2 yd off each player;
    //                  GD4: a portal on the room's edge);
    //   at=prev        the centre of the previous point-anchored circle of this command (or drill run); none yet: the
    //                  selected unit (PK2: the next specimen stands inside the last ring; with away=);
    //   at=predict     where a member (pick=) will be `lead=` ms later at its heading and speed, on it while it
    //                  stands (IB1: MoveHeading, PredictSpot);
    //   grid=<n> apart=<yd> decoys=<k>    (circle) n x n circles `apart` yd apart, centred on the anchor point and
    //                  squared to the facing, k of them Decoy() at random (JB1 heroic: GridPoints, PickDistinct);
    //   decoy=1        the shape is a Decoy() (Mechanic::Decoy; lanes safe=1: the free lane drawn as one).

    constexpr std::uint32_t kMaxGrid = 5;               // grid= at most 5 x 5
    constexpr std::uint32_t kDefaultPredictLeadMs = 1500;

    // A grid of circles of radius r leaves no gap between four neighbors when apart <= r x sqrt(2).
    inline bool GridCovers(float r, float apart)
    {
        return apart > 0.f && apart <= r * std::sqrt(2.f) + 1e-4f;
    }

    // n x n points `apart` yd apart centred on `center`, rows along `facing` (row-major from the back left).
    inline std::vector<Geo::Vec3> GridPoints(Geo::Vec3 const& center, float facing, std::uint32_t n, float apart)
    {
        std::vector<Geo::Vec3> out;
        out.reserve(static_cast<std::size_t>(n) * n);
        float const half = (static_cast<float>(n) - 1.f) / 2.f;
        for (std::uint32_t i = 0; i < n; ++i)
            for (std::uint32_t j = 0; j < n; ++j)
                out.push_back(Shifted(center, facing, (static_cast<float>(i) - half) * apart,
                    (half - static_cast<float>(j)) * apart));
        return out;
    }

    // k distinct indices below n, in pick order; `index(m)` returns a random index below m (k is capped at n).
    template <class IndexFn>
    std::vector<std::uint32_t> PickDistinct(std::uint32_t n, std::uint32_t k, IndexFn&& index)
    {
        std::vector<std::uint32_t> pool(n);
        for (std::uint32_t i = 0; i < n; ++i)
            pool[i] = i;
        std::vector<std::uint32_t> out;
        for (std::uint32_t taken = 0; taken < k && !pool.empty(); ++taken)
        {
            std::uint32_t const at = std::min<std::uint32_t>(index(static_cast<std::uint32_t>(pool.size())),
                static_cast<std::uint32_t>(pool.size()) - 1);
            out.push_back(pool[at]);
            pool.erase(pool.begin() + at);
        }
        return out;
    }

    // `away=`: `p` moved `yd` along `bearing`.
    inline Geo::Vec3 Away(Geo::Vec3 const& p, float bearing, float yd)
    {
        return Shifted(p, bearing, yd, 0.f);
    }

    // `at=predict`: the direction a mover goes from its movement keys (forward, back, strafe), relative to its
    // orientation; nullopt when it stands or the keys cancel out. A server-driven move (a bot's spline) sets forward
    // and faces along its path.
    inline std::optional<float> MoveHeading(float orientation, bool forward, bool back, bool left, bool right)
    {
        float const ahead = (forward ? 1.f : 0.f) - (back ? 1.f : 0.f);
        float const side = (left ? 1.f : 0.f) - (right ? 1.f : 0.f);
        if (ahead == 0.f && side == 0.f)
            return std::nullopt;
        return orientation + std::atan2(side, ahead);
    }

    // Where the mover stands `leadMs` from now at `speed` yd/s along `heading`; where it stands now without one.
    inline Geo::Vec3 PredictSpot(Geo::Vec3 const& at, std::optional<float> heading, float speed, std::uint32_t leadMs)
    {
        if (!heading || speed <= 0.f)
            return at;
        return Away(at, *heading, speed * static_cast<float>(leadMs) / 1000.f);
    }

    // Ledger tags of `scholomance-shapes` (sweep keys `Zone/<tag>`). The lead-ins (1, 6) warn 2 s like any first shape
    // and are reported; every other tag is a §3.9 short warning under the sweep's bar (ScholoBarTag).
    constexpr std::uint32_t kScholoTagFuse = 1;         // PK2: the first fuse ring, 2 s
    constexpr std::uint32_t kScholoTagChain = 2;        // PK2: chained rings, 1 s each
    constexpr std::uint32_t kScholoTagBarrage = 3;      // MA6: three offset waves, 1.5 s, 1 s apart
    constexpr std::uint32_t kScholoTagRead = 4;         // IB1: the first marker on the read player, 1.5 s
    constexpr std::uint32_t kScholoTagForesight = 5;    // IB1: the predicted markers, 1.5 s each
    constexpr std::uint32_t kScholoTagOssuary = 6;      // RG4: the first ring, 2 s
    constexpr std::uint32_t kScholoTagOut = 7;          // RG4: rings outward, 1.5 s apart
    constexpr std::uint32_t kScholoTagIn = 8;           // RG4 heroic: rings back inward, 1 s apart
    constexpr std::uint32_t kScholoTagSigil = 9;        // JB1 heroic: the real sigils and the room's edge, 6 s
    constexpr std::uint32_t kScholoTagPortal = 10;      // GD4: portal lanes from the edge through players, 2 s
    constexpr std::uint32_t kScholoBarTags[] = { 2, 3, 4, 5, 7, 8, 9, 10 };

    inline bool ScholoBarTag(std::uint32_t tag)
    {
        for (std::uint32_t t : kScholoBarTags)
            if (t == tag)
                return true;
        return false;
    }

    // JB1 heroic in the drill: a 3 x 3 grid of 8 yd sigils 11 yd apart (one a decoy) and the room's edge, a donut
    // from kSigilEdgeInner (inside the grid's outer rim, about 17.7 yd) to kSigilEdgeOuter (ratio 0.25, a ladder
    // step, so the drawn hole is the real one): the decoy's circle is the only safe ground within a 6 s run.
    constexpr float kSigilRadius = 8.f;
    constexpr float kSigilApart = 11.f;
    constexpr std::uint32_t kSigilGrid = 3;
    constexpr float kSigilEdgeInner = 17.f;
    constexpr float kSigilEdgeOuter = 68.f;

    // ---- Stratholme follow-ups (Stratholme build §3.9, drill `stratholme-followups`) -------------------------------
    // The chained follow-ups and the hidden lines of the Stratholme build that need a drill before their heroic
    // sign-off. `.mech test` keys this adds (the runtime is MechanicCommand.cpp):
    //   cone to=member|target|me       the cone turns to aim at that unit live from its anchor (BZ1: a cone from the
    //                  boss that tracks a moving player); no follow=1 with it;
    //   exempt=target  (cone, line, projectile with to=) the unit the shape aims at is not eligible: every other scope
    //                  member is (Eligibility carriers, AllBut; BZ1: the target leads the cone, nobody else may stand
    //                  in it).
    // ST's "hidden flag" (WY9) is the existing `tele=0` (NoTelegraph): the line resolves from a hidden marker and bots
    // read it like any other.

    // exempt=target: the members that stay eligible (every member but `exempt`, in order).
    template <class Id>
    std::vector<Id> AllBut(std::vector<Id> const& members, Id const& exempt)
    {
        std::vector<Id> out;
        out.reserve(members.size());
        for (Id const& m : members)
            if (!(m == exempt))
                out.push_back(m);
        return out;
    }

    // Ledger tags of `stratholme-followups` (sweep keys `Zone/<tag>`). The first shapes (1, 3, 5, 7) are reported;
    // the follow-ups (2, 4, 6, 8) and the hidden Barrage lines (9) are under the sweep's bar (StratBarTag).
    constexpr std::uint32_t kStratTagRank = 1;          // UF1: the first rank, a 30 x 10 lane on the frame's X axis
    constexpr std::uint32_t kStratTagCrossing = 2;      // UF1 heroic: the crossing rank, 1.5 s after the first passes
    constexpr std::uint32_t kStratTagSmash = 3;         // MZ7: circle 8 on the owner, tank included, 2 s
    constexpr std::uint32_t kStratTagAftershock = 4;    // MZ8 heroic: donut 8 / 14, 1.5 s after the smash
    constexpr std::uint32_t kStratTagWail = 5;          // BA4: circle 12 on the owner, 3 s
    constexpr std::uint32_t kStratTagEcho = 6;          // BA5 heroic: donut from 8 yd, 2 s after the wail
    constexpr std::uint32_t kStratTagSwarm = 7;         // BZ1: a 60 / 30 cone tracking a non-tank, 2.5 s
    constexpr std::uint32_t kStratTagSecondSwarm = 8;   // BZ1 heroic: a second cone at another non-tank, 1.5 s later
    constexpr std::uint32_t kStratTagBarrage = 9;       // WY9 heroic: five hidden half-hall lines, 1.5 s apart
    constexpr std::uint32_t kStratBarTags[] = { 2, 4, 6, 8, 9 };

    inline bool StratBarTag(std::uint32_t tag)
    {
        for (std::uint32_t t : kStratBarTags)
            if (t == tag)
                return true;
        return false;
    }

    // UF1: the rank and the crossing rank, each a 30 x 10 lane through the center of a fixed frame (frame=30x10 on X,
    // 10x30 on Y: one lane fills the frame's width, so it is centered, never placed at random).
    constexpr float kRankLength = 30.f;
    constexpr float kRankWidth = 10.f;
    // BA5: the echo is "beyond 8 yd from her". The drill draws it 8 to 32 yd (ratio 0.25, the ladder's smallest step,
    // so the drawn hole is the real one; the leash is 30 yd). 8 to 60 (ratio 0.13) draws a full disc, no hole shown.
    constexpr float kEchoInner = 8.f;
    constexpr float kEchoOuter = 32.f;
    // WY9: Willey's hall frame is 58 x 20 yd (NAVMESH-REPORT §5 (b)), halves 10 yd wide on either side of its axis.
    // The drill centers the hall on the owner: each half is a 58 x 10 line from 29 yd behind it, 5 yd off the axis.
    constexpr float kHallLength = 58.f;
    constexpr float kHalfWidth = 10.f;
    constexpr std::uint32_t kBarrageBlasts = 5;
    constexpr std::uint32_t kBarrageGapMs = 1500;
    constexpr std::uint32_t kBarrageCallMs = 3000;      // the called order lands 3 s before the first blast

    // ---- Stratholme drop spots (Stratholme build X2, drill `stratholme-drops`) --------------------------------------
    // The drop spot rule (MechanicDropSpot.h, MechanicRef::DropSpot): a shape a member carries lands where the member's
    // bot takes it. `.mech test` keys this adds (the runtime is MechanicCommand.cpp):
    // `drop=<edge,away,behind,prefer,avoid>` on a circle anchor=member or a line to=member, `room=<yd>` (a circle room
    // around the selected unit, default 30), `dwell=<ms>` (an enterable spot opens this long before the landing,
    // default 800); `prefer` makes every live persistent circle of the test owner an enterable preferred spot, `avoid`
    // an avoid point. Ledger tags: the old webs (1, reported: a carrier that steps in for the drop takes a tick), and
    // the carried shapes' hits on the others (2-5, under the bar).
    constexpr std::uint32_t kDropTagWeb = 1;            // NE3: two old webs, 5 yd, near the group
    constexpr std::uint32_t kDropTagGlob = 2;           // NE1: a 5 yd glob onto an old web, else the edge
    constexpr std::uint32_t kDropTagRot = 3;            // BR3: a 6 yd Death and Decay to the edge, away from the group
    constexpr std::uint32_t kDropTagLane = 4;           // HM3: a 6 yd lane from the creature to a member
    constexpr std::uint32_t kDropTagHolyFire = 5;       // GF1: a 4 yd fire behind the group (your facing = its travel)
    constexpr std::uint32_t kDropBarTags[] = { 2, 3, 4, 5 };

    inline bool DropBarTag(std::uint32_t tag)
    {
        for (std::uint32_t t : kDropBarTags)
            if (t == tag)
                return true;
        return false;
    }

    // ---- Stratholme jump (Stratholme build X3, drill `stratholme-jump`) ---------------------------------------------
    // The Jump kind (Mechanic::Jump, MechanicJump.h): `jump <r> <ms>` sweeps a circle of r at the end of the warning
    // and spares whoever is in the air; bots hop for it. Timmy's Jump Rope (TC8, TC9; ST "M4. Jump Rope"): three 2 s
    // casts back to back, the trip 25% plus Weakened; heroic Freeze Tag runs beside it (a 6 yd RunOut on a non-tank
    // that lands in the third skip's hop); and the heroic fallback Double Dutch (ST, Timmy's heroic): five skips of 2,
    // 2, 1.5, 1.5 and 1.5 s. Ledger tags (sweep keys `Jump/<tag>`, `RunOut/<tag>`): the bar is no Jump hit at all.
    constexpr std::uint32_t kJumpTagRope = 1;           // TC8: three 2 s skips back to back
    constexpr std::uint32_t kJumpTagTag = 2;            // TC2: Freeze Tag's RunOut during the rope
    constexpr std::uint32_t kJumpTagDutch = 3;          // Double Dutch: the two 2 s skips
    constexpr std::uint32_t kJumpTagDutchFast = 4;      // Double Dutch: the three 1.5 s skips
    constexpr float kJumpRopeRadius = 40.f;             // the whole square around the selected unit

    // ---- Blackrock Spire follow-ups (Blackrock Spire build §3.9, drill `blackrock-spire-followups`) ----------------
    // The follow-ups of the Blackrock Spire build that gate a heroic sign-off (wave 1: B1 Omokk, B7 Gizrul and
    // Halycon, B9's hard mode, B3 Voone). `.mech test` keys this adds (the runtime is MechanicCommand.cpp, Dice::ends):
    //   at=last:<n>       the far end of the fixed line registered n lines before the last one (`at=last` is
    //                     `at=last:0`); a shape placed after a later line still reads an earlier one (HG3's pounces
    //                     register with their own charge and read `at=last`);
    //   to=last[:<n>]     (line) aims a line from its source at that recorded end, frozen at registration like fix=1
    //                     (reach=1 ends it there). A line aimed this way records no end of its own (it is a recorded
    //                     point already), so the hauls of two chains read last:1 and last.
    // Every command (and drill run) keeps the ends of its last kMaxLineEnds fixed lines (LineEnds); an index past the
    // recorded ones lands where the selected unit stands (as `at=last` with no line yet).
    constexpr std::uint32_t kMaxLineEnds = 8;

    // The index of `at=` / `to=` "last" or "last:<n>" (n below kMaxLineEnds); nullopt for anything else.
    inline std::optional<std::uint32_t> LastIndex(std::string_view v)
    {
        if (v == "last")
            return 0;
        if (v.size() < 6 || v.substr(0, 5) != "last:")
            return std::nullopt;
        std::uint32_t n = 0;
        for (char const ch : v.substr(5))
        {
            if (ch < '0' || ch > '9')
                return std::nullopt;
            n = n * 10 + static_cast<std::uint32_t>(ch - '0');
            if (n >= kMaxLineEnds)
                return std::nullopt;
        }
        return n;
    }

    // The far ends of the last kMaxLineEnds fixed lines, oldest first (P: a position type).
    template <class P>
    class LineEnds
    {
    public:
        void Push(P const& end)
        {
            if (_ends.size() == kMaxLineEnds)
                _ends.erase(_ends.begin());
            _ends.push_back(end);
        }

        // The end `back` lines before the last one (0: the last); nullopt when fewer were recorded.
        std::optional<P> Back(std::uint32_t back) const
        {
            if (back >= _ends.size())
                return std::nullopt;
            return _ends[_ends.size() - 1 - back];
        }

        std::size_t Size() const { return _ends.size(); }

    private:
        std::vector<P> _ends;
    };

    // Ledger tags of `blackrock-spire-followups` (sweep keys `Zone/<tag>`, the Call's `Spot/13`). The first shapes (1,
    // 3, 5; wave 2: 8, 9, 11, 13) are reported; the follow-ups (2, 6, 7: 1.5 s; 4: the pounce, landing 1.5 s after its
    // charge; wave 2: 10 the later rings, 12 the second wall, 14 the challenger in the ring, 15-19 the blows) are under
    // the sweep's bar (BrsBarTag).
    constexpr std::uint32_t kBrsTagHaymaker = 1;        // OM2: a 5 x 30 line toward a non-tank's spot, 2.5 s
    constexpr std::uint32_t kBrsTagOneTwo = 2;          // OM2 heroic: the second line at that player's new spot, 1.5 s
    constexpr std::uint32_t kBrsTagCharge = 3;          // HG2 heroic: two 5 x 30 charges 1 s apart, 3 s
    constexpr std::uint32_t kBrsTagPounce = 4;          // HG3 heroic: circle 8 at each charge's end, with its line
    constexpr std::uint32_t kBrsTagChain = 5;           // WT11 / VO11: a 2 yd chain to each of two axes, 8 s
    constexpr std::uint32_t kBrsTagHaul = 6;            // WT11 hard mode: a 3 yd haul along each chain, 1.5 s taut
    constexpr std::uint32_t kBrsTagRecall = 7;          // VO12 heroic: War Cry's recall lanes, 4 yd, 1.5 s
    // Wave 2 (WP-G2; "Blackrock Spire follow-ups, wave 2" below)
    constexpr std::uint32_t kBrsTagNova = 8;            // EM2 heroic: the nova, 2.5 s
    constexpr std::uint32_t kBrsTagRingFirst = 9;       // EM3 heroic: ring 1, its slice shown 5 s ahead
    constexpr std::uint32_t kBrsTagRingNext = 10;       // EM3 heroic: rings 2-4, 1.5 s apart, turned 60 degrees
    constexpr std::uint32_t kBrsTagWall = 11;           // RG6: the wall, 3 s
    constexpr std::uint32_t kBrsTagWallSecond = 12;     // RG6 heroic: the second wall 3 s later, gap on the other side
    constexpr std::uint32_t kBrsTagCall = 13;           // DR18's Call stand-in: everyone to a spot 7 yd from him
    constexpr std::uint32_t kBrsTagRing = 14;           // DR17: the challenger in the lethal ring's band
    constexpr std::uint32_t kBrsTagSweep = 15;          // DR18's blows (1.5 s each, the challenger only)
    constexpr std::uint32_t kBrsTagCleave = 16;
    constexpr std::uint32_t kBrsTagFireBlast = 17;
    constexpr std::uint32_t kBrsTagRingOfFlame = 18;
    constexpr std::uint32_t kBrsTagThunderclap = 19;
    constexpr std::uint32_t kBrsBarTags[] = { 2, 4, 6, 7, 10, 12, 14, 15, 16, 17, 18, 19 };

    inline bool BrsBarTag(std::uint32_t tag)
    {
        for (std::uint32_t t : kBrsBarTags)
            if (t == tag)
                return true;
        return false;
    }

    constexpr std::uint32_t kBrsFollowupMs = 1500;      // every follow-up's warning (§3.9; §7 #26: 2 s on a fail)
    // HG3's pounce is drawn with its charge line (B7 builds SP's reading) and lands kBrsFollowupMs after the charge:
    // the charge's 3 s plus 1.5 s. Its bar still counts the pounce hits (B7's heroic gate).
    constexpr std::uint32_t kPounceWarnMs = 3000 + kBrsFollowupMs;
    constexpr float kHaymakerLength = 30.f;             // OM2 and HG2: 5 x 30 yd
    constexpr float kHaymakerWidth = 5.f;
    constexpr float kChargeMinYd = 15.f;                // HG2 "at the farthest non-tanks": min=, else the farthest
    constexpr std::uint32_t kChargeGapMs = 1000;        // HG2 heroic: the two charges 1 s apart
    constexpr float kPounceRadius = 8.f;                // HG3
    constexpr float kChainWidth = 2.f;                  // WT11 / VO11
    constexpr std::uint32_t kChainLifeMs = 8000;        // WT11: the haul's taut warning starts as the chain ends
    constexpr std::uint32_t kChainTickMs = 2000;        // a crossing hits once per chain per 2 s
    constexpr float kHaulWidth = 3.f;                   // WT11
    constexpr float kRecallWidth = 4.f;                 // VO7 (VO12 recalls with a 1.5 s warning)
    constexpr float kRecallExclude = 5.f;               // VO7 ExcludeSourceEnd(5): the lanes spare the boss's 5 yd

    // ---- Blackrock Spire follow-ups, wave 2 (Blackrock Spire build §3.9 rows 18-30, WP-G2) --------------------------
    // The Upper Spire rows of `blackrock-spire-followups`, each on its boss's numbers as built (B10, B12, B15). The
    // cycle is 40 s: wave 1's rows at 0-21.5 s every cycle, then one wave 2 row from 22 s, rotating with
    // `cycle=<k>/3` (cycles 0, 3: Emberseer; 1, 4: Rend; 2, 5: the Challenge), so the sweep's 120 s run (3 cycles)
    // runs each once. `.mech test` keys this adds (MechanicCommand.cpp):
    //   next=<deg>        (conefront) ConeFrontSpec::nextTurnDeg: the clockwise turn to the next ring's slice, the hint
    //                     the kit sets on every ring that has a next one (WP-SF: the bots' ring orbit reads it);
    //   edge=<yd>         (linefront) the gap's whole width this far inside the wall's ends (Front::PlaceGap edgeYd):
    //                     Rend's 68 yd wall keeps its gap in the 40 yd main strip with edge=15;
    //   inside=<yd>       Within(a circle of <yd> round the selected unit where it stands at registration): the bots'
    //                     hard bounds (B15's RingInside; Rend's room width);
    //   lethal=1          (circle, donut, cone, line) MechanicRef::Lethal(): bots never plan a way across (the ring);
    //   only=member       eligible to one player only, drawn with pick= (pick=same: the member of the last pick): the
    //                     challenger.
    // And the plan key `cycle=<k>/<m>` (CycleOf): the step runs in cycles k, k + m, k + 2m ... (even = 0/2, odd = 1/2).
    constexpr std::uint32_t kBrsWave2Ms = 22000;        // the wave 2 row's start in its cycle
    constexpr std::uint32_t kBrsWave2Rows = 3;          // cycle=<k>/3: rows 18, 24, 30
    // Row 18, Pyroguard Emberseer EM2 + EM3 heroic at 16 stacks (B10 EmberseerLogic.h through the kit's PlanRings,
    // with the rolling front rulings): ring 1 (45 degree slice, random) shown 5 s ahead, from the nova's edge; the nova
    // (7 + 0.3 x 16 = 11.8 yd) registered 2.5 s in with its 2.5 s warning, erupting as ring 1 launches; rings 2-4 each
    // shown as the one before launches (1.5 s), from the apex (ruling 2) pinned at the nova's centre (at=prev: the
    // kit fixes the apex for the pulse, and the parked tank must not drag it), turned 60 degrees clockwise, each
    // carrying the turn to the next (next=60; none on the last); 4 yd band, 8 yd/s, to 45 yd; the bot tank parks him
    // in each slice until the band passes nova + 12 yd. Every hit 30% x (1 + 4% x 16) = 49.2%, fire, Weakened.
    constexpr std::uint32_t kEmberStacks = 16;
    constexpr float kEmberNovaYd = 11.8f;               // 7 + 0.3 x 16
    constexpr std::uint32_t kEmberRingWarnMs = 5000;    // ring 1 (ruling 1)
    constexpr std::uint32_t kEmberNovaWarnMs = 2500;
    constexpr std::uint32_t kEmberRings = 4;            // heroic, 14+ stacks
    constexpr std::uint32_t kEmberSpacingMs = 1500;     // heroic
    constexpr float kEmberSliceDeg = 45.f;              // heroic
    constexpr float kEmberTurnDeg = 60.f;               // heroic
    constexpr float kEmberEndYd = 45.f;
    constexpr float kEmberSafeExtraYd = 12.f;
    constexpr float kEmberPct = 49.2f;
    // Row 24, Rend RG6 heroic (B12 RendGythLogic.h kSweep*): a 68 yd wall, 4 yd band, 8 yd/s over 86 yd, 3 s after
    // the call; one 8 yd gap in the 40 yd main strip (the kit's span 40 with edge 1 = edge 15 on the 68 yd wall); the
    // second wall 3 s later (both registered at the call), its gap on the other side within 20 yd of the first. 25%,
    // frost, Weakened (Frozen 2 s left out: no drill rider). The room's 40 yd width as inside=20.
    constexpr float kRendTravelYd = 86.f;
    constexpr float kRendWidthYd = 68.f;
    constexpr float kRendSpanYd = 40.f;
    constexpr float kRendGapYd = 8.f;
    constexpr float kRendEdgeYd = 15.f;                 // (68 - 40) / 2 + 1
    constexpr float kRendApartYd = 20.f;
    constexpr std::uint32_t kRendWarnMs = 3000;
    constexpr std::uint32_t kRendSpacingMs = 3000;
    constexpr float kRendRoomYd = 20.f;
    // Row 30, General Drakkisath DR17 + DR18 (B15 DrakkisathHardModeLogic.h): the Call (everyone to a 2 yd spot on a
    // 7 yd ring round him, 4 s: the stand-in for SP's 4 yd call circle 8 yd ahead, so the challenger stands within
    // the 9.5 yd that keeps the ring centred on him), then the Challenge on a non-tank: the lethal ring (12 yd with a 2
    // yd band: a donut 11-13, armed 1.5 s after the close, 10.5 s armed, eligible to the challenger only; its kill is
    // 50% here) and six blows 2 s apart, each telegraphed 1.5 s, eligible to the challenger only, inside=10
    // (RingInside: the band's inner edge less 1 yd). The order is fixed (B15 shuffles): Thunderclap, Ring of Flame,
    // Sweep, Fire Blast, Overhead Cleave, then Ring of Flame again (the sixth is one of the first four). It leaves out
    // B15's one step no bot can take: the Sweep right after the Thunderclap (the challenger 8.75-10 yd out, and the
    // only way out of a 10 yd half disc inside 10 yd bounds is behind him: brs_upper_followups_test, STAGE-G2-REPORT).
    constexpr std::uint32_t kCallMs = 4000;
    constexpr float kCallRingYd = 7.f;
    constexpr float kRingRadiusYd = 12.f;
    constexpr float kRingWidthYd = 2.f;
    constexpr std::uint32_t kRingArmMs = 1500;
    constexpr std::uint32_t kRingLifeMs = 10500;
    constexpr float kRingInsideYd = 10.f;               // 12 - 2 / 2 - 1
    constexpr std::uint32_t kBlows = 6;
    constexpr std::uint32_t kBlowEveryMs = 2000;
    constexpr std::uint32_t kBlowWarnMs = 1500;
    constexpr float kSweepDeg = 180.f;
    constexpr float kSweepYd = 10.f;
    constexpr float kCleaveDeg = 60.f;
    constexpr float kCleaveYd = 15.f;
    constexpr float kFireBlastYd = 4.f;
    constexpr float kFireBlastAroundYd = 5.f;
    constexpr float kRingOfFlameInner = 4.f;
    constexpr float kRingOfFlameOuter = 12.f;
    constexpr float kThunderclapYd = 8.f;

    // ---- Rolling fronts (Blackrock Spire build WP-RF, drill `rolling-fronts`) ---------------------------------------
    // The two rolling front kinds (MechanicFront.h) on the shapes and numbers of their first users, heroic numbers
    // (pct= in the percent mode), round the selected creature (the boss; park=1 has the bot tank lead it into each
    // ring's slice, Mechanic::FrontSafe). `.mech test` keys (MechanicCommand.cpp):
    //   conefront <end> <ms> slice=<deg> [bearing=<deg>|turn=<deg>] start=<yd> band=4 speed=8 [park=1 until=<yd>]
    //       a rolling cone front from the anchor point (at=prev: the last point circle's centre, the nova), its band
    //       from start= out to <end>; the slice random, at bearing= from the GM's facing, or turned turn= degrees
    //       clockwise from the previous conefront of the run (EM3's next ring);
    //   linefront <travel> <ms> width=<yd> gap=<yd> [side=left|right|other|any] [apart=<yd>] band=4 speed=8 facing=0
    //       a wall across the anchor point (the middle of the swept area) along the GM's facing turned by facing=,
    //       with one gap; side=other puts it across the centreline from the previous linefront's, apart= at most that
    //       far from it (RG6 heroic). segments=<yd> (Uldaman F-2d): the wall in alternating two-colored pieces that
    //       wide, a gap at every color 0 piece; side=other right after (same width= and segments=) takes color 1
    //       of the same cut (Front::ColorSegmentGaps, the kit's colored wall).
    // The Emberseer pulses follow the rolling front rulings (HANDOFF §10, as the kit's PlanRings and G2's row 18):
    // ring 1 (random slice, from the nova's edge) shown 5 s ahead; the nova registered 2.5 s in with its 2.5 s warning,
    // erupting as ring 1 launches; each later ring shown as the one before launches, from the apex (start=0) at the
    // nova's centre (at=prev), and every ring that has a next one carries its turn (next=). 0 s, normal at 7 stacks:
    // the nova (7 + 0.3 x 7 = 9.1 yd) and two rings 2 s apart (60 degree slices, the second turned 45). 12 s, heroic
    // at 14 stacks: the nova (11.2 yd) and four rings 1.5 s apart (45 degree slices turned 60). 27.5 s, Rend RG6: a
    // 30 yd wide wall over 50 yd with an 8 yd gap, then (heroic) a second 3 s later, its gap on the other side and
    // within 20 yd of the first (ruling 3; README "Rolling fronts"). Ledger tags (sweep keys `Zone/<tag>`): 1 and 4
    // the novas, 2 and 5 the first rings, 3 and 6 the later rings (the follow-ups under the bar, FrontBarTag), 7 the
    // first wall, 8 the second.
    constexpr std::uint32_t kFrontTagNova = 1;
    constexpr std::uint32_t kFrontTagRing = 2;
    constexpr std::uint32_t kFrontTagRingNext = 3;
    constexpr std::uint32_t kFrontTagNovaHeroic = 4;
    constexpr std::uint32_t kFrontTagRingHeroic = 5;
    constexpr std::uint32_t kFrontTagRingNextHeroic = 6;
    constexpr std::uint32_t kFrontTagWall = 7;
    constexpr std::uint32_t kFrontTagWallSecond = 8;
    constexpr std::uint32_t kFrontBarTags[] = { 3, 6, 8 };

    inline bool FrontBarTag(std::uint32_t tag)
    {
        for (std::uint32_t t : kFrontBarTags)
            if (t == tag)
                return true;
        return false;
    }

    // ---- Blackrock Depths shapes (Blackrock Depths build §3.9, WP-G1, drill `blackrock-depths-shapes`) ------------
    // The wave 1 shapes no drill had run, on the heroic numbers of their bosses (pct= in the percent mode). Two
    // drill-only steps (the runner handles them like `marker`, MechanicCommand.cpp RunDrillWith; ParseWalk / ParseLeash
    // below):
    //   walk <yd> <ms> [offset=<deg>]   the selected unit walks <yd> along the run's facing (turned by offset=,
    //                                   counterclockwise) over <ms>, relocated every kWalkStepMs (WalkPoint): a boss
    //                                   with combat movement off (Roccor's Restless March). Works on a rooted unit (the
    //                                   sim's boss stand-in); it keeps its orientation.
    //   leash <yd> <ms> [role=tank|healer|nonhealer|any] [anchor=tank] [tick=<ms>] tag=<n>
    //                                   for <ms>, every tick (default 1000), each alive scope member farther than <yd>
    //                                   from the selected unit (2D; role=: only the members the role provider calls
    //                                   tanks / healers / not healers) takes a ledger failure `Zone/<n>` (OffSpot).
    //                                   anchor=tank measures from the member's nearest alive tank of the scope instead
    //                                   (not itself; no such tank: the member is skipped), as a healer's real reach
    //                                   is to the tank (ruling 2026-11-18). Nothing is registered, so the bots never
    //                                   see it: it judges whether they keep up on their own.
    // And on `.mech test` lines: `offset=<deg>` turns a line's fixed facing (and the axes of its shift=) from the run's
    // facing, counterclockwise (not with to= or follow=1): a lane across the strip (offset=90), a Rampage back along
    // the route (offset=180).
    // Hide (D13 Bael'Gar) is WP-HK's row, in cycle 0 from 52.5 s to 59.5 s (kBrdTagHide): `hide <range> <ms>
    // [blockers=3] [apart=8] [r=2.5] [display=3711] [go=148503] [behind=3] [share=2] [eye=<yd>] [linger=3000]` (the
    // Hide kind, MechanicHide.h): game objects summoned on a ring round the selected unit, which is the source.
    constexpr std::uint32_t kWalkStepMs = 250;          // one relocation per 250 ms (1.5 yd/s: 0.375 yd a step)
    constexpr float kMaxWalkYd = 60.f;
    constexpr std::uint32_t kDefaultLeashTickMs = 1000;

    // The relocations of a walk of `ms` after the start (one every kWalkStepMs, the last at `ms`): at least 1.
    constexpr std::uint32_t WalkSteps(std::uint32_t ms)
    {
        return ms < kWalkStepMs ? 1u : (ms + kWalkStepMs - 1) / kWalkStepMs;
    }

    // When relocation k (1..WalkSteps) of a walk of `ms` lands (ms after the walk starts).
    constexpr std::uint32_t WalkStepAt(std::uint32_t k, std::uint32_t ms)
    {
        return k * kWalkStepMs < ms ? k * kWalkStepMs : ms;
    }

    // Where the walker stands `elapsedMs` into a walk of `yd` over `ms` from `start` along `heading` (radians): a
    // straight line at an even pace, held at the end (z is the start's; the runtime snaps it to the floor).
    inline Geo::Vec3 WalkPoint(Geo::Vec3 const& start, float heading, float yd, std::uint32_t ms,
        std::uint32_t elapsedMs)
    {
        float const f = ms ? std::min(1.f, static_cast<float>(elapsedMs) / static_cast<float>(ms)) : 1.f;
        return Shifted(start, heading, yd * f, 0.f);
    }

    // The judge passes of a leash of `ms` (at tick, 2 x tick, ... while within `ms`).
    constexpr std::uint32_t LeashTicks(std::uint32_t ms, std::uint32_t tickMs)
    {
        return tickMs ? ms / tickMs : 0u;
    }

    // Is `member` farther than `yd` from `unit` on the ground plane?
    inline bool OutOfLeash(Geo::Vec3 const& unit, Geo::Vec3 const& member, float yd)
    {
        float const dx = member.x - unit.x;
        float const dy = member.y - unit.y;
        return dx * dx + dy * dy > yd * yd;
    }

    // Who a leash judges (role=) and what it measures from (anchor=; see the step's comment above).
    enum class LeashRole : std::uint8_t
    {
        Any,
        Tank,
        Healer,
        NonHealer
    };

    enum class LeashAnchor : std::uint8_t
    {
        Unit,           // the selected unit (the walking boss)
        Tank,           // anchor=tank: the member's nearest alive tank of the scope
        Self            // anchor=self (Scarlet Monastery G2): where the member itself stood as the leash started
    };

    // Does a leash of `role` judge a member the role provider calls a tank / a healer?
    constexpr bool LeashJudges(LeashRole role, bool tank, bool healer)
    {
        switch (role)
        {
            case LeashRole::Tank:
                return tank;
            case LeashRole::Healer:
                return healer;
            case LeashRole::NonHealer:
                return !healer;
            default:
                return true;
        }
    }

    // anchor=tank: is `member` farther than `yd` from every one of `tanks` (the scope's alive tanks other than the
    // member)? nullopt with no tank: the member is skipped, not failed.
    inline std::optional<bool> OutOfTankLeash(std::vector<Geo::Vec3> const& tanks, Geo::Vec3 const& member, float yd)
    {
        if (tanks.empty())
            return std::nullopt;
        for (Geo::Vec3 const& t : tanks)
            if (!OutOfLeash(t, member, yd))
                return false;
        return true;
    }

    // Ledger tags of `blackrock-depths-shapes` (sweep keys `Zone/<tag>`, the ward's `Stack/11`).
    constexpr std::uint32_t kBrdTagRampage = 1;         // RO3 heroic: 20 x 8 lane from him at each route end, 2.5 s
    constexpr std::uint32_t kBrdTagTankLeash = 2;       // RO1: the tank more than 8 yd from the walking boss
    constexpr std::uint32_t kBrdTagRangeLeash = 3;      // RO1: a non-healer more than 40 yd from him (ranged
                                                        // reposition), a healer more than 40 yd from the tank
    constexpr std::uint32_t kBrdTagLeapLine = 4;        // GR4 heroic: three 3 yd hound-to-landing lines, 1.5 s
    constexpr std::uint32_t kBrdTagLeapLanding = 5;     // GR3 heroic: the 5 yd landing at the marked spot, 1.5 s
    constexpr std::uint32_t kBrdTagAxe = 6;             // GO2 heroic: the 3 yd axe landing on a player's spot, 2 s
    constexpr std::uint32_t kBrdTagAxeShown = 7;        // GO2: the return line shown before its lock (4 s, no damage)
    constexpr std::uint32_t kBrdTagAxeReturn = 8;       // GO2 heroic: the locked return line axe to him, 2 s
    constexpr std::uint32_t kBrdTagRupture = 9;         // OK1 normal: donut from 8 yd to the arena, 3 s
    constexpr std::uint32_t kBrdTagRuptureHeroic = 10;  // OK1 heroic: donut from 6 yd, 3 s
    constexpr std::uint32_t kBrdTagWard = 11;           // LG1: the ward's Stack (Stack/11)
    constexpr std::uint32_t kBrdTagTide = 12;           // LG1 heroic: Fire Tide, donut from the ward's edge, 4 s
    constexpr std::uint32_t kBrdTagEdgeBand = 13;       // IN8 / the necks: 4 yd lethal bands on the strip's edges, 5 s
    constexpr std::uint32_t kBrdTagCrumble = 14;        // IN13 (§7 #14 A): the next 2 yd of the long edges, 5 s
    constexpr std::uint32_t kBrdTagSweep = 15;          // IN11: the 10 yd Arm Sweep band across the strip, 4 s
    constexpr std::uint32_t kBrdTagHide = 16;           // BG4 heroic: Molten Furnace, hide behind 3 blockers, 5 s
    constexpr std::uint32_t kBrdBarTags[] = { 2, 3, 4, 5, 8, 9, 10, 12, 13, 14, 15, 16 };

    inline bool BrdBarTag(std::uint32_t tag)
    {
        for (std::uint32_t t : kBrdBarTags)
            if (t == tag)
                return true;
        return false;
    }

    // Cycle 0 (cycle=0/2): Lord Roccor RO1 + RO3 heroic: a Rampage lane, then 30 yd out at 1.5 yd/s (speed_walk 0.6),
    // a Rampage back along the route, 30 yd back (a 60 yd path), the three leashes on each leg (the tank on him, the
    // non-healers on him, the healers on the tank); then Houndmaster Grebmar GR3 + GR4 heroic twice (a member, then a
    // non-tank, as the double whistle below 30%): three hound lines from 10 yd round him to the marked spot and the 5
    // yd landing there. Cycle 1 (cycle=1/2): Gorosh GO2 heroic (axe, shown return, locked return), Ok'thor OK1
    // normal then heroic, Loregrain LG1-LG3 heroic (three tides at three ward spots hugging him, radius 5, 3, 4),
    // Incendius IN8 / IN13 / IN11 on a 48 x 22 strip round him (long axis along the run's facing).
    constexpr std::uint32_t kBrdCycleMs = 60000;
    constexpr std::uint32_t kBrdCycles = 2;
    constexpr float kRoccorWalkYd = 30.f;
    constexpr std::uint32_t kRoccorWalkMs = 20000;      // 30 yd at 1.5 yd/s
    constexpr float kRoccorWalkYdS = 1.5f;
    constexpr float kRampageLength = 20.f;
    constexpr float kRampageWidth = 8.f;
    constexpr std::uint32_t kRampageMs = 2500;
    constexpr float kTankLeashYd = 8.f;
    constexpr float kRangeLeashYd = 40.f;
    constexpr float kLeapLineWidth = 3.f;
    constexpr float kLeapLandingYd = 5.f;
    constexpr std::uint32_t kLeapMs = 1500;
    constexpr float kHoundAwayYd = 10.f;
    constexpr std::uint32_t kHounds = 3;
    constexpr float kAxeLandingYd = 3.f;
    constexpr std::uint32_t kAxeLandingMs = 2000;
    constexpr std::uint32_t kAxeStuckMs = 6000;         // the return line shows this long, locked for the last 2 s
    constexpr std::uint32_t kAxeLockMs = 2000;
    constexpr float kAxeReturnWidth = 4.f;              // §7 #21 default (S1 846: unset)
    constexpr float kRuptureOuterYd = 45.f;             // §7 #21 default (S1 922: "the whole arena")
    constexpr float kRuptureInnerYd = 8.f;
    constexpr float kRuptureInnerHeroicYd = 6.f;
    constexpr std::uint32_t kRuptureMs = 3000;
    constexpr float kTideOuterYd = 45.f;                // §7 #21 default (S2 182: unset)
    constexpr std::uint32_t kTideMs = 4000;
    constexpr float kStripLength = 48.f;                // §7 #14 A: the Anvil bulge, s -24 to +24
    constexpr float kStripWidth = 22.f;
    constexpr float kEdgeBandYd = 4.f;
    constexpr float kCrumbleBandYd = 2.f;
    constexpr std::uint32_t kBandWarnMs = 5000;
    constexpr float kSweepWidth = 10.f;
    constexpr std::uint32_t kSweepMs = 4000;

    // ---- Blackrock Depths shapes, wave 2 (Blackrock Depths build §3.9, WP-G2, drill `blackrock-depths-shapes-2`) --
    // A second drill rather than more rows in `blackrock-depths-shapes`: both of its 60 s cycles are full (cycle 0 to
    // 59.5 s with the hide, cycle 1 to 58 s with the bands), and a third cycle would retime every wave 1 row, its
    // tests and its 120 s sweep. One sweep per drill (§3.9), so the wave 2 sweep runs on its own. Tags 21-27 never
    // meet the wave 1 tags 1-16. Two keys of `.mech test` added for it (MechanicCommand.cpp):
    //   soak <width> <ms> shape=line to=target|member|me
    //                                   a beam from the anchor to that unit: Shapes::Line(from, to, width), the
    //                                   D23 call. It turns with the unit live; its length is the distance at the
    //                                   registration (BossMechanics.h), so a unit that drifts along the beam leaves
    //                                   it short or long by the drift (BeamLengthError below).
    //   at=target                       the point is where the selected unit stands as the step registers. A drill
    //                                   parses every step at its start, so a plain point stays where a walking boss
    //                                   stood then (Moira's spot, the hall's axis); at=target follows him.
    constexpr std::uint32_t kBrd2TagBeam = 21;          // EM2 heroic: Nemesis, a 2 yd line Soak Moira to him (group)
    constexpr std::uint32_t kBrd2TagLoner = 22;         // TS4 heroic: Seething Cold, 2 others within 6 yd (Stack/22)
    constexpr std::uint32_t kBrd2TagLivewire = 23;      // AR8 heroic: 8 yd round a carrier, 4% every 2 s
    constexpr std::uint32_t kBrd2TagLivewireBurst = 24; // AR8: the burst at the dispel, 30% within 8 yd
    constexpr std::uint32_t kBrd2TagCrossfire = 25;     // MG3 heroic: the 10 yd lane across the hall at his spot
    constexpr std::uint32_t kBrd2TagCrossfireBurn = 26; // MG3: the lane burning on, 15% a second
    constexpr std::uint32_t kBrd2TagFlameWall = 27;     // MG4 heroic: the 12 yd strip along a wall, 15% a second
    // Gated per member: the loner and the three fire shapes. The beam's MissedSoak is a group failure (the sweep's
    // "group" bar); Livewire (AR8, no §3.9 row) is reported.
    constexpr std::uint32_t kBrd2BarTags[] = { 22, 25, 26, 27 };
    constexpr std::uint32_t kBrd2GroupTags[] = { 21 };

    inline bool Brd2BarTag(std::uint32_t tag)
    {
        for (std::uint32_t t : kBrd2BarTags)
            if (t == tag)
                return true;
        return false;
    }

    // Cycle 0 (cycle=0/2): the Emperor EM2 heroic: three Nemesis channels 20 s apart from Moira's spot, rooted 15 yd
    // to the left of his start (§7 #19), the first while the tank drifts him 6 yd along the run's facing, the second
    // while he drifts back, the third standing. Cycle 1 (cycle=1/2): the Seven TS4 heroic (Seething Cold), Argelmach
    // AR8 heroic (Livewire and its burst), then Magmus MG3 + MG4 heroic in a 39 yd hall whose axis is the run's
    // facing: a Crossfire at his spot while the tank walks him 12 yd out of it, a Flame Wall along the left wall, a
    // second Crossfire 12 s after the first that walks him home.
    constexpr std::uint32_t kBrd2CycleMs = 60000;
    constexpr std::uint32_t kBrd2Cycles = 2;
    constexpr float kBeamWidth = 2.f;                   // §7 #19 default (S4: unset; DG34 gap 12)
    constexpr float kMoiraYd = 15.f;                    // §7 #19: Dagran held 12-20 yd from Moira
    constexpr std::uint32_t kBeamWarnMs = 3000;         // from the channel start to the first judged second
    constexpr std::uint32_t kNemesisMs = 8000;          // EM2: the 8 s channel
    constexpr std::uint32_t kNemesisEveryMs = 20000;    // EM2 heroic
    constexpr float kDagranDriftYd = 6.f;               // the tank's drift during one channel
    constexpr float kLonerYd = 6.f;
    constexpr std::uint32_t kLonerOthers = 2;
    constexpr std::uint32_t kLonerCastMs = 3000;        // TS4: the 3 s mood cast
    constexpr std::uint32_t kLonerMs = 10000;
    constexpr float kLivewireYd = 8.f;
    constexpr std::uint32_t kLivewireMs = 12000;        // AR8: the 12 s debuff
    constexpr std::uint32_t kLivewireTickMs = 2000;
    constexpr float kHallWidth = 39.f;                  // NAVMESH §4.5: x 1361.2-1400.2 (spec 34)
    constexpr float kCrossfireWidth = 10.f;
    constexpr std::uint32_t kCrossfireGlowMs = 3000;
    constexpr std::uint32_t kCrossfireBurnMs = 6000;    // the ignition second and five more
    constexpr std::uint32_t kCrossfireEveryMs = 12000;  // MG3 heroic
    constexpr float kMagmusDragYd = 12.f;               // S4 1182: the tank walks him at least 10 yd out
    constexpr float kFlameWallWidth = 12.f;
    constexpr float kFlameWallLength = 40.f;
    constexpr std::uint32_t kFlameWallMs = 8000;
    constexpr std::uint32_t kFlameWallGlowMs = 3000;

    // A beam Shapes::Line(from, to) after `to` drifted: its length is still the distance at the registration, its
    // direction the live one. > 0: it stops that far short of `to`; < 0: it runs that far past it.
    inline float BeamLengthError(Geo::Vec3 const& from, Geo::Vec3 const& toAtStart, Geo::Vec3 const& toNow)
    {
        return Geo::Dist2d(from.x, from.y, toNow.x, toNow.y) - Geo::Dist2d(from.x, from.y, toAtStart.x, toAtStart.y);
    }

    // ---- Scarlet Monastery shapes (Scarlet Monastery build §3.9, WP-G1, drill `scarlet-monastery-shapes`) ----------
    // The wave 1 shapes no drill had run, on the heroic numbers of their bosses (pct= in the percent mode). Grammar
    // added for it (MechanicCommand.cpp):
    //   pick=tank                       the selected unit's victim (the tank; none: anyone): Torment on the tank,
    //                                   whose bot backs off along the beam (EndBacksOff, SM-BM F2).
    //   leash ... near=1                the leash inverted: a member fails while it stands CLOSER than <yd>
    //                                   (LeashFails): the tank that did not back off from a Torment aimed at it.
    //   chase <yd> <ms> [home=1]        drill-only step: for <ms> the selected creature steps after its victim like
    //                                   an unrooted boss (ChaseRelocation, every kChaseStepMs at kChaseSpeedYdS, from
    //                                   its melee range in to its stop distance), never more than <yd> from where the
    //                                   chase started; home=1 puts it back there at the end. The sim's boss stand-in
    //                                   is rooted (SimTankDummyAI), so without it a tank's drag-out (the banner, a
    //                                   rot pool under him) leaves him behind in the zone.
    //   marker <n>                      now also remembers the marked member as the command's last pick, so a later
    //                                   pick=same lands on it (the Mark carrier's trail).
    // Tanks are judged separately (§3.9): tags 2 and 6 judge only the tank, so the sweep bars them on the reference
    // members too (DRILL_BARS "references"); so are the trail's 4 and 5 and the spike's pillar 13 (the carrier is a
    // random member, so the member under test carries one Mark in four and one Spike in five: the F5 signal is the
    // whole group's).
    constexpr std::uint32_t kSmTagTorment = 1;          // VI4 heroic: the beam Soak, 4 others, a group failure (Soak/1)
    constexpr std::uint32_t kSmTagBackOff = 2;          // VI4: the targeted tank still within 8.5 yd of him (OffSpot)
    constexpr std::uint32_t kSmTagScent = 3;            // LK3: the scent (Bait, 5 s) landing, flat, reported
    constexpr std::uint32_t kSmTagTrail = 4;            // LK3 heroic: a trail marker landing on anyone but the carrier
    constexpr std::uint32_t kSmTagTrailCarrier = 5;     // LK3 heroic: a trail marker landing on the carrier
    constexpr std::uint32_t kSmTagBanner = 6;           // RH1: the tank in the banner's 10 yd (tank-only, no damage)
    constexpr std::uint32_t kSmTagRot = 7;              // IR1 heroic: the growing Grave Rot under him, 7 -> 10 yd
    constexpr std::uint32_t kSmTagEyePool = 8;          // IR5: a 7 yd pool under a player (2 s marker)
    constexpr std::uint32_t kSmTagGlare = 9;            // IR6 heroic: facing the source at the end of a 2 s cast
    constexpr std::uint32_t kSmTagWallMark = 10;        // DN3 heroic: an 8 yd burst carried to the wall, on others
    constexpr std::uint32_t kSmTagFirePool = 11;        // DN3a heroic: the 3 yd fire pool 1 s after a burst
    constexpr std::uint32_t kSmTagSpikeCarry = 12;      // TH3: the carried 4 yd marker (no damage), reported
    constexpr std::uint32_t kSmTagSpikePillar = 13;     // TH3 heroic: the pillar 1.5 s after the landing, carrier too
    constexpr std::uint32_t kSmTagSpikePool = 14;       // TH3 heroic: the 4 yd pool, 30 s
    constexpr std::uint32_t kSmBarTags[] = { 2, 4, 5, 6, 7, 8, 9, 10, 11, 13, 14 };
    constexpr std::uint32_t kSmGroupTags[] = { 1 };
    constexpr std::uint32_t kSmReferenceTags[] = { 2, 4, 5, 6, 13 };

    inline bool SmBarTag(std::uint32_t tag)
    {
        for (std::uint32_t t : kSmBarTags)
            if (t == tag)
                return true;
        return false;
    }

    // Cycle 0 (cycle=0/3): Vishas VI4 heroic twice (the beam on the tank, who backs off; then on a non-tank, the tank
    // soaking at his end), Loksey LK3 heroic twice (a non-tank carrier scented for 5 s, walking 22 yd off him, then a
    // 4.5 s trail of nine 5 yd markers 0-2 yd round it every 0.5 s, each landing 1.5 s later). Cycle 1 (cycle=1/3):
    // Ironspine IR1 + IR5 + IR6 heroic (the rot under him growing 7 -> 10 yd over 30 s by re-registration, two eye
    // pools under players with each rot, a Glare every 6 s; the boss chases the tank that drags him off the rot), then
    // Doan DN3 + DN3a heroic (three non-tanks carry an 8 yd burst to the edge of a 19 yd chamber, a fire pool 1 s
    // after). Cycle 2 (cycle=2/3, F-1b: STAGE-R-1-GY MN-1): Thalnos's crypt on a hard mode pull, Galvar's RH1 banner
    // at his feet that only the tank sees for 30 s, the boss chasing the tank off it, and TH3 Flame Spike twice (a
    // random carrier, tank included, walks a 4 yd marker 2 s to the edge; the pillar 1.5 s later, then a 30 s pool).
    // The live numbers are the bosses' Logic headers (CORE mod-dungeon-bosses ScarletMonastery/*Logic.h), mirrored
    // here by hand: keep them in step.
    constexpr std::uint32_t kSmCycleMs = 60000;
    constexpr std::uint32_t kSmCycles = 3;
    constexpr float kTormentWidth = 3.f;                // §3.5 D1: SM-BM's example width (VI4: unset)
    constexpr std::uint32_t kTormentWarnMs = 1500;      // VishasLogic.h kTormentWarnMs: the emote to the first tick
    constexpr std::uint32_t kTormentJudgedMs = 8000;    // VishasLogic.h kTormentMs: 8 judged seconds, a 9.5 s channel
    constexpr std::uint32_t kTormentSoakers = 4;        // a 5-man group: everyone but the target
    constexpr float kTormentBackOffYd = 10.f;           // SM-BM F2 example (D1's call)
    constexpr float kTormentTankNearYd = 4.f;
    constexpr float kTormentBackOffJudgeYd = 8.5f;      // sm_shapes_test: the tank walks back past 8.5 yd in time
    constexpr std::uint32_t kScentMs = 5000;            // LK3: the 5 s Scent debuff
    constexpr float kScentOthersYd = 22.f;              // LokseyLogic.h kScentFarYd: the carrier walks 22 yd off him
    constexpr std::uint32_t kTrailMarkers = 9;          // three hounds and six pups: the longest normal trail
    constexpr std::uint32_t kTrailEveryMs = 500;
    constexpr std::uint32_t kTrailWarnMs = 1500;
    constexpr float kTrailMarkerYd = 5.f;
    constexpr float kTrailScatterYd = 2.f;
    constexpr float kBannerYd = 10.f;                   // RH1: 10 yd round the banner at Galvar's feet
    constexpr std::uint32_t kBannerWarnMs = 3000;
    constexpr std::uint32_t kBannerMs = 30000;          // ThalnosHardModeLogic.h kBannerMs: 3 s warned + 27 s judged
    constexpr float kRotFromYd = 7.f;                   // IR1 heroic: 7 -> 10 yd over 30 s
    constexpr float kRotToYd = 10.f;
    constexpr std::uint32_t kRotStepMs = 10000;         // KT-SM GrowingZone: a step every 10 s, warned 1 s ahead
    constexpr std::uint32_t kRotWarnMs = 1500;          // IR1: the 1.5 s cast
    constexpr std::uint32_t kRotStepWarnMs = 1000;
    constexpr std::uint32_t kEyePoolWarnMs = 2000;      // IR5: the 2 s marker
    constexpr std::uint32_t kGlareMs = 2000;            // IR6: the 2 s cast, every 6 s while the Eye is loose
    constexpr std::uint32_t kGlareEveryMs = 6000;
    constexpr float kGlareRangeYd = 40.f;
    constexpr float kWallMarkYd = 8.f;                  // DN3: 8 yd burst, 5 s mark, three marks on heroic
    constexpr std::uint32_t kWallMarkMs = 5000;
    constexpr std::uint32_t kWallMarks = 3;
    constexpr float kDoanRoomYd = 19.f;                 // the chamber, about 1,180 sq yd: a 19.4 yd circle
    constexpr float kFirePoolYd = 3.f;                  // DN3a: 3 yd, forms 1 s after the burst
    constexpr std::uint32_t kEyePoolsEndMs = 41500;     // IR5: live 60 s; here to the last rung's end (cycle 1)
    constexpr float kSpikeYd = 4.f;                     // ThalnosLogic.h TH3: kSpikeRadius
    constexpr std::uint32_t kSpikeCastMs = 2000;        // the bar (the carry)
    constexpr std::uint32_t kSpikeMarkerMs = 1500;      // landing to the pillar
    constexpr std::uint32_t kSpikePoolMs = 30000;       // heroic
    constexpr std::uint32_t kSpikeFirstMs = 6000;       // kSpikeBeat: first at 6 s, every 15 s
    constexpr std::uint32_t kSpikeEveryMs = 15000;
    constexpr float kCryptRoomYd = 14.f;                // the crypt, 18 x 33 yd: a 13.7 yd circle of its area

    // ---- the chase (drill-only `chase` step) ----
    constexpr std::uint32_t kChaseStepMs = 250;
    constexpr float kChaseSpeedYdS = 7.f;               // a creature's base run speed
    constexpr float kMaxChaseYd = 40.f;

    struct ChaseSpec
    {
        float yd = 0.f;                 // never more than this from where the chase started
        std::uint32_t ms = 0;
        bool home = false;              // home=1: back to the start at the end
    };

    // The relocations of a chase of `ms` (one every kChaseStepMs, the last at `ms`): at least 1.
    constexpr std::uint32_t ChaseSteps(std::uint32_t ms)
    {
        return ms < kChaseStepMs ? 1u : (ms + kChaseStepMs - 1) / kChaseStepMs;
    }

    // One relocation of a chasing unit at `unit` after its victim at `victim`: none while within `triggerYd` (its
    // melee range); else toward the victim by at most `maxStepYd`, stopping `stopYd` short of it (its combat reaches
    // plus a little), and pulled back onto the circle of `maxFromStartYd` round `start`. nullopt: it stays.
    inline std::optional<Geo::Vec3> ChaseRelocation(Geo::Vec3 const& start, Geo::Vec3 const& unit,
        Geo::Vec3 const& victim, float triggerYd, float stopYd, float maxStepYd, float maxFromStartYd)
    {
        float const dx = victim.x - unit.x;
        float const dy = victim.y - unit.y;
        float const d = std::sqrt(dx * dx + dy * dy);
        if (d <= triggerYd || d <= stopYd || d <= 0.f)
            return std::nullopt;
        float const move = std::min(maxStepYd, d - stopYd);
        Geo::Vec3 p{ unit.x + dx / d * move, unit.y + dy / d * move, unit.z };
        float const sx = p.x - start.x;
        float const sy = p.y - start.y;
        float const fromStart = std::sqrt(sx * sx + sy * sy);
        if (fromStart > maxFromStartYd && fromStart > 0.f)
        {
            p.x = start.x + sx / fromStart * maxFromStartYd;
            p.y = start.y + sy / fromStart * maxFromStartYd;
        }
        float const mx = p.x - unit.x;
        float const my = p.y - unit.y;
        if (mx * mx + my * my < 0.0001f)
            return std::nullopt;
        return p;
    }

    // ---- Scarlet Monastery shapes, wave 2 (Scarlet Monastery build §3.9, WP-G2, drill `scarlet-monastery-shapes-2`) -
    // The wave 2 rows: a second drill (wave 1's two 60 s cycles are full), one sweep of its own; heroic numbers in
    // pct= (hard mode for the beams' cycle half). Tags 21-40 never meet wave 1's 1-11. NAVMESH numbers (HANDOFF §2.3,
    // §7 #28-#33 ruled A): Halden's ring 5-11 yd, Herod's pit r 13.1 and 121 yd lap, Crell's storeroom. Grammar
    // added for it (MechanicCommand.cpp):
    //   along=target                    a point's axes (shift=, a line's facing) follow the selected unit's own facing
    //                                   as the repeat registers, not the run's: Thorne's furrow 5 yd ahead of him.
    //   past=<yd>                       (line, reach=1) the fixed line runs that far past the to= unit: FixLine.
    //   shift= with to= fix=1           (line) moves the source before it is aimed (it used to move it after, along
    //                                   the aimed facing; no drill combined them): a blade thrown from the ledge.
    //   leash ... anchor=self           each member judged against where it stood as the leash started (the tank that
    //                                   walks round Thorne to re-face him).
    //   holdfacing <ms>                 drill-only step: Mechanic::HoldTankFacing(the test owner, the selected unit,
    //                                   ms) (ParseHoldFacing; SM-BM F6, D12's call).
    //   repeat= / every= on a step      now honored by the runner (RepeatOffsets above; tag kept per repeat).
    // Tanks are judged separately (§3.9): the tank-only tags (23, 25, 31) and the random-carrier tags (21, 26, 30)
    // are barred on the reference members too (DRILL_BARS "references").
    constexpr std::uint32_t kSm2TagFurrow = 21;         // GD1 heroic: a Sow carrier off the furrow at the debuff end
    constexpr std::uint32_t kSm2TagPrune = 22;          // GD1a heroic: the 120 deg / 8 yd Prune (non-tanks)
    constexpr std::uint32_t kSm2TagTankHold = 23;       // F6: the tank walked > 4 yd while the facing hold stood
    constexpr std::uint32_t kSm2TagHolyWater = 24;      // GD2 heroic: the 12 yd ring at him (2.5 s cast)
    constexpr std::uint32_t kSm2TagBlessedGround = 25;  // GD2a: the tank inside the 8 yd tank-only ground (F14)
    constexpr std::uint32_t kSm2TagBloom = 26;          // GD1c heroic (Bless the Harvest missed): 6 yd at the furrow
    constexpr std::uint32_t kSm2TagCloseRanks = 27;     // MA4 heroic: the 5-11 yd band round Halden, 12% a second
    constexpr std::uint32_t kSm2TagFlame = 29;          // WM5: the Vigil Flame 1-body soak unshared (group)
    constexpr std::uint32_t kSm2TagSeared = 30;         // WM5a: a Seared (or the flame's) player within 6 yd of it
    constexpr std::uint32_t kSm2TagFlameTank = 31;      // F7: the tank left Mograine while a non-tank could share
    constexpr std::uint32_t kSm2TagBladeSpread = 32;    // AR7: the lasting 6 yd spread of the Blade window, reported
    constexpr std::uint32_t kSm2TagStrike = 33;         // AR7 heroic: the first Proving Strike dash (2 s)
    constexpr std::uint32_t kSm2TagStrikeNext = 34;     // AR7 heroic: the four follow-up dashes (1 s each)
    constexpr std::uint32_t kSm2TagLapOut = 35;         // HB1a: the 10 yd lane out of the pit (2.5 s)
    constexpr std::uint32_t kSm2TagLapBand = 36;        // HB1b: the ledge band, closed for the lap
    constexpr std::uint32_t kSm2TagBlade = 37;          // HB1c heroic: a blade of light across the pit (1.5 s)
    constexpr std::uint32_t kSm2TagLapHome = 38;        // HB1d: the 10 yd lane home to the pit's center (1.5 s)
    constexpr std::uint32_t kSm2TagBeam = 39;           // HM3: Ravager's Beacon, two beams stepping 30 deg / 1.5 s
    constexpr std::uint32_t kSm2TagBladeHard = 40;      // HB1c hard mode: two blades at once every 1.5 s (60%)
    constexpr std::uint32_t kSm2BarTags[] = { 21, 22, 23, 24, 25, 26, 27, 30, 31, 33, 34, 35, 36, 37, 38, 39, 40 };
    constexpr std::uint32_t kSm2GroupTags[] = { 29 };
    constexpr std::uint32_t kSm2ReferenceTags[] = { 21, 23, 25, 26, 30, 31 };

    inline bool Sm2BarTag(std::uint32_t tag)
    {
        for (std::uint32_t t : kSm2BarTags)
            if (t == tag)
                return true;
        return false;
    }

    // Cycle 0 (cycle=0/3): Thorne GD1 heroic twice (a Prune every 10 s; a Sow on three carriers whose furrow is 5 yd
    // ahead of him, the tank holding his facing from the Sow to the Prune that cuts), GD2 + GD2a between them (Holy
    // Water, then the tank-only blessed ground he is dragged off), the second Sow's seeds blooming at once (Bless the
    // Harvest missed: the step-out ring inside the hold); then Halden MA4 heroic (the 5-11 yd band round him while he
    // steps 4 yd out and back). Cycle 1 (cycle=1/3): Whitemane WM5 heroic, four flares 10 s apart on four non-tank
    // carriers in turn (each Seared after, Marked (drill) the stand-in), the fourth with only the tank left to share;
    // then Crell AR7 heroic (the Blade window's lasting spread and two five-dash chains 10 s apart). Cycle 2
    // (cycle=2/3): Herod HB1 heroic (the lap: out lane, the ledge band, six blades from the lap, home lane), then HM3
    // (two beams round the planted axe, 12 steps one way, the hard mode lap at the flip, 12 steps back). The pit's
    // center is the planted axe, 3 yd past him along the run's facing (he kneels 3 yd from it, HM2).
    constexpr std::uint32_t kSm2CycleMs = 60000;
    constexpr std::uint32_t kSm2Cycles = 3;
    // Thorne (D12, CATH GD1-GD3, §7 #32: a 14.9 yd dry spot)
    constexpr float kPruneYd = 8.f;
    constexpr float kPruneAngleDeg = 120.f;
    constexpr std::uint32_t kPruneWarnMs = 2000;
    constexpr std::uint32_t kPruneEveryMs = 10000;
    constexpr std::uint32_t kSowCarriers = 3;           // heroic
    constexpr std::uint32_t kSowMs = 5000;              // the Blessed Grain debuff
    constexpr float kFurrowYd = 3.f;
    constexpr float kFurrowAheadYd = 5.f;
    constexpr std::uint32_t kFacingHoldMs = 9000;       // from the Sow to the Prune that cuts (SM-BM's D12 example)
    constexpr float kTankHoldDriftYd = 4.f;             // a re-facing walk round him moves the tank farther
    constexpr float kHolyWaterYd = 12.f;                // heroic
    constexpr std::uint32_t kHolyWaterMs = 2500;
    constexpr float kBlessedGroundYd = 8.f;
    constexpr std::uint32_t kBlessedGroundMs = 8000;
    constexpr std::uint32_t kBlessedGroundWarnMs = 500;
    constexpr float kBloomYd = 6.f;
    constexpr std::uint32_t kBloomWarnMs = 2000;
    // Halden (D10, ARM MA4, §7 #30 A: the ring 5-11 yd in the 21 x 40 yd middle chamber)
    constexpr float kRanksInnerYd = 5.f;
    constexpr float kRanksOuterYd = 11.f;
    constexpr std::uint32_t kRanksWarnMs = 2500;
    constexpr std::uint32_t kRanksMs = 8000;            // heroic: the ring turns 8 s
    constexpr float kRanksStepYd = 4.f;                 // "a boss that steps" (§3.9): out, then back
    constexpr std::uint32_t kRanksStepMs = 2000;
    // Whitemane (D14, CATH WM5, heroic)
    constexpr float kFlameYd = 6.f;
    constexpr std::uint32_t kFlameEveryMs = 10000;
    constexpr std::uint32_t kFlares = 4;                // four non-tank carriers; the fourth flare leaves the tank
    constexpr std::uint32_t kFlameRegisterLagMs = 500;  // each flare's carrier is marked after the last one resolved
    constexpr float kFlameTankLeashYd = 8.f;            // kTankLeashYd: the tank stays on Mograine
    // Crell (D9, ARM AR7, heroic: the Blade 15 s, a chain 2 s after the Issue and every 10 s)
    constexpr float kBladeSpreadYd = 6.f;
    constexpr std::uint32_t kBladeMs = 15000;
    constexpr float kStrikeWidth = 3.f;
    constexpr float kStrikePastYd = 5.f;
    constexpr std::uint32_t kStrikeFirstMs = 2000;
    constexpr std::uint32_t kStrikeNextMs = 1000;
    constexpr std::uint32_t kStrikeDashes = 5;          // every player once
    constexpr std::uint32_t kStrikeEveryMs = 10000;
    // Herod (D11 / D11H, ARM HB1 / HM3; NAVMESH: pit r 13.1, the ledge band out to the walls, lap ~121 yd)
    constexpr float kPitYd = 13.f;
    constexpr float kPitAheadYd = 3.f;                  // the pit's center (the planted axe) past his start
    constexpr float kLapRadiusYd = 19.3f;               // 121 yd / 2 pi
    constexpr float kBandOuterYd = 40.f;                // "out to the walls": the sim's floor has none
    constexpr float kLaneWidth = 10.f;                  // HB1a / HB1d: his 5 yd spin
    constexpr std::uint32_t kOutWarnMs = 2500;
    constexpr std::uint32_t kHomeWarnMs = 1500;
    constexpr float kBladeLaneWidth = 4.f;
    constexpr float kBladeLaneYd = 32.f;                // from the ledge across the pit's center to its far edge
    constexpr std::uint32_t kBladeWarnMs = 1500;
    constexpr std::uint32_t kBladeEveryMs = 1500;
    constexpr float kLapHeroicYdS = 12.f;
    constexpr float kLapHardYdS = 14.f;
    constexpr std::uint32_t kLapBlades = 6;             // heroic: a blade every 1.5 s, each landing inside the lap
    constexpr std::uint32_t kLapBladesHard = 5;         // hard mode: the 8.7 s lap lands five pairs
    constexpr float kBeamInnerYd = 3.f;
    constexpr float kBeamYd = 10.f;                     // 3 -> 13 yd: to the pit's edge
    constexpr float kBeaconWidth = 4.f;
    constexpr float kBeamStepDeg = 30.f;
    constexpr std::uint32_t kBeamStepMs = 1500;
    constexpr std::uint32_t kBeamSteps = 24;            // 12 one way (a full turn), the flip, 12 back
    constexpr float kBeamChaseYd = 12.f;

    // How long one lap of `radiusYd` takes at `ydPerS` (ms).
    inline float LapMs(float radiusYd, float ydPerS)
    {
        return ydPerS > 0.f ? Geo::kTwoPi * radiusYd / ydPerS * 1000.f : 0.f;
    }

    // Where the cyclone is `elapsedMs` into a lap that starts at bearing `startRad` (radians from the run's facing),
    // `dir` +1 counterclockwise, -1 clockwise: the bearing (radians, wrapped to [0, 2 pi)).
    inline float LapBearing(float startRad, int dir, float radiusYd, float ydPerS, float elapsedMs)
    {
        float const b = startRad + static_cast<float>(dir < 0 ? -1 : 1) * ydPerS * elapsedMs / 1000.f / radiusYd;
        float const w = std::fmod(b, Geo::kTwoPi);
        return w < 0.f ? w + Geo::kTwoPi : w;
    }

    // `shift=<ahead>:<left>` for a line turned by `offsetRad` (the run frame turned) whose source sits at `source`
    // (run frame: x ahead, y left of the boss's start): the source in the turned frame.
    inline Geo::Vec3 ShiftInTurnedFrame(Geo::Vec3 const& source, float offsetRad)
    {
        float const c = std::cos(offsetRad);
        float const s = std::sin(offsetRad);
        return { source.x * c + source.y * s, -source.x * s + source.y * c, 0.f };
    }

    // ---- Ragefire Chasm shapes (Ragefire Chasm build §3.9, WP-G1, drill `ragefire-chasm-shapes`) -------------------
    // The eight rows of HANDOFF §3.9 (and the reported ninth's burst half) on the heroic numbers of their bosses (pct=
    // in the percent mode). Each step registers what the boss WP registers (the boss's SP row is named at each tag and
    // step); change both together. Grammar added for it (MechanicCommand.cpp):
    //   mound <r> <arm ms> persist=<ms> [speed=5] [erupt=4] [boom=2000] [pick=]
    //       Oggleflint's Borer: a chaser (a Mechanic Marker) starts at the selected unit and runs at one member (pick=)
    //       at speed= yd/s for <arm> + persist, re-aimed every kMoundAimMs (DungeonKit::Chaser). A circle of <r> on it,
    //       that member only, no damage, no telegraph, Persistent(persist, tick 0): the first pass at <arm> (ledger
    //       tag=). Where it stops, a circle of erupt= with a boom= warning and the step's damage keys, for everyone
    //       (MoundEruptTag: tag= + 1). A hunted member that dies: the mound stops, its ring still erupts (§7 #36).
    //   crawl <r> <life ms> yd=<yd> [bearing=0] [off=4] [speed=3] [need=1] [last=<role>] [pick=]
    //       Jergosh's wisp, registered as DungeonKit::CrawlPickups does: a Soak of <r> and need= bodies on a unit that
    //       starts off= yd from a member (pick=) and crawls at speed= yd/s to the point yd= from the selected unit's
    //       start at bearing= from the run's facing. Telegraph only (MissedSoak Never, one claim per bot, the whole
    //       fight's warning); a member within <r> takes it (polled every kCrawlPollMs); reaching the point (or <life
    //       ms>) is a group failure, `Soak/<tag>`.
    //   pick=fresh
    //       a member, the tank included, the chain has not picked (PickPool): the second mound's own player, the beaten
    //       who is never hunted, the spots' rotation.
    //   inside=<yd>:<ahead>
    //       the Within circle fixed on the selected unit's place at the parse (the drill's start), moved <ahead> along
    //       the run's facing (negative: toward the group): a room, as the bosses' FloorBounds (inside=<yd> alone stays
    //       on the unit).
    //   hide ... of=<n> scale=<s>
    //       the blockers stand on random distinct points of n on the ring; each game object scaled (its collision model
    //       too).
    //   marker 0 one=1
    //       Marked off one random holder only (a dispel in the middle of a cast).
    // And two drill-only steps (ParseBlink, ParseCast below; nothing registers):
    //   blink <yd> 0 [pick=any|fresh|nontank|same]
    //       the selected unit appears <yd> behind a member, facing it; `blink 0 0 at=prev`: on the last point circle's
    //       centre (a leap's landing); `blink 0 0 home=1`: back where it stood before the run's first blink.
    //   cast <spell> <ms> [kick=1] [every=<ms>] tag=<n>
    //       the selected unit casts <spell> at its victim. kick=1: it goes on the encounter's interrupt list
    //       (InterruptEntry, NoteNextCast with every=) and is a group failure when it still runs kCastJudgeLeadMs
    //       before <ms>, or never started. Without kick=1 it is a must-play bar: a group failure when it does not run
    //       to its end (a school lockout, a kick). `Soak/<tag>`, MissedSoak.
    // Tags (sweep keys `<Kind>/<tag>`):
    constexpr std::uint32_t kRfcTagChase = 1;           // OG1: the 3 yd chase circle (no damage), reported
    constexpr std::uint32_t kRfcTagErupt = 2;           // OG2 heroic: the 4 yd eruption (MoundEruptTag of 1)
    constexpr std::uint32_t kRfcTagBlow = 3;            // OG4 heroic: the Beating's 3 yd blows
    constexpr std::uint32_t kRfcTagBlowChase = 4;       // OG1 beside the Beating, reported
    constexpr std::uint32_t kRfcTagBlowErupt = 5;       // OG2 beside the Beating (MoundEruptTag of 4)
    constexpr std::uint32_t kRfcTagBurn = 6;            // JR2 heroic: a 6 yd Conflagrate ring on someone else
    constexpr std::uint32_t kRfcTagWisp = 7;            // JR5: a wisp eaten (group)
    constexpr std::uint32_t kRfcTagFan = 8;             // BZ5: the 8 yd tank-inclusive Fan of Knives
    constexpr std::uint32_t kRfcTagStepFan = 9;         // BZ7 heroic: the 6 yd spin after each Shadowstep
    constexpr std::uint32_t kRfcTagRing = 10;           // TG3 heroic: a tick of the 10 yd Felstorm ring
    constexpr std::uint32_t kRfcTagSpot = 11;           // TG5 heroic: a 4 yd fel spot
    constexpr std::uint32_t kRfcTagHideThree = 12;      // TG6 normal's three spikes, seen at the Nova's end
    constexpr std::uint32_t kRfcTagHideTwo = 13;        // TG6 heroic's opposite pair of spikes, 2 + 3 behind them
    constexpr std::uint32_t kRfcTagKick = 14;           // TG2: the 5 s channel went uninterrupted (group)
    constexpr std::uint32_t kRfcTagBarSame = 15;        // a bar of the kicked school blocked or cut (group, reported)
    constexpr std::uint32_t kRfcTagBarOther = 16;       // a bar of another school blocked or cut (group)
    constexpr std::uint32_t kRfcTagBurst = 17;          // TG9 hard mode: the 6 yd globule bursts, reported (humans)
    constexpr std::uint32_t kRfcTagFiveChase = 18;      // OG1 with five mounds (from 160 s live), reported
    constexpr std::uint32_t kRfcTagFiveErupt = 19;      // OG2 with five mounds (MoundEruptTag of 18), reported first
    constexpr std::uint32_t kRfcTagKickThree = 20;      // JR4's window: the 3 s cast went uninterrupted (group)
    constexpr std::uint32_t kRfcTagKickTwo = 21;        // BZ3, BZ6's window: the 2 s cast went uninterrupted (group)
    constexpr std::uint32_t kRfcLastTag = kRfcTagKickTwo;
    constexpr std::uint32_t kRfcBarTags[] = { 2, 3, 5, 6, 8, 9, 10, 11, 12, 13 };
    constexpr std::uint32_t kRfcGroupTags[] = { 7, 14, 16, 20, 21 };
    // Barred on the reference members too: the pool is every member (§7 #33 A), or the tank must step out.
    constexpr std::uint32_t kRfcReferenceTags[] = { 2, 3, 5, 9, 10, 11 };

    inline bool RfcBarTag(std::uint32_t tag)
    {
        for (std::uint32_t t : kRfcBarTags)
            if (t == tag)
                return true;
        return false;
    }

    // A mound's eruption counts under its chase circle's tag + 1.
    constexpr std::uint32_t MoundEruptTag(std::uint32_t moundTag)
    {
        return moundTag + 1;
    }

    constexpr std::uint32_t kRfcCycleMs = 60000;
    constexpr std::uint32_t kRfcCycles = 3;
    // Oggleflint (D1, SP OG1, OG2, OG4 heroic). The Borer lives 4 s: the circle arms kMoundArmMs after the summon and
    // stands for the rest, so it ends with the chase (Persistent(kMoundLifeMs - kMoundArmMs, 0)).
    constexpr float kMoundYd = 3.f;
    constexpr std::uint32_t kMoundLifeMs = 4000;
    constexpr std::uint32_t kMoundArmMs = 500;
    constexpr float kMoundSpeedYdS = 5.f;               // heroic (normal 4)
    constexpr float kMoundSpeedNormalYdS = 4.f;
    constexpr std::uint32_t kMoundAimMs = 250;          // DungeonKit::ChaserSpec::repath
    constexpr float kEruptYd = 4.f;
    constexpr std::uint32_t kEruptMs = 2000;
    constexpr std::uint32_t kHuntEveryMs = 12000;       // heroic
    constexpr float kBlowYd = 3.f;
    constexpr std::uint32_t kBlowMs = 1500;
    constexpr std::uint32_t kBeatingBlows = 3;
    // The den (§3.8: 527 sq yd, a 13 yd circle of its area; the tank spot at the north wall, so the circle lies 8 yd
    // from him toward the group).
    constexpr float kDenYd = 13.f;
    constexpr float kDenAheadYd = -8.f;
    // Jergosh (D2, SP JR2, JR5 heroic)
    constexpr float kBurnYd = 6.f;
    constexpr std::uint32_t kBurnMs = 2500;
    constexpr float kWispYd = 2.f;
    constexpr float kWispSpeedYdS = 3.f;
    constexpr float kWispGoalYd = 50.f;                 // §7 #21 A
    constexpr float kWispOffYd = 4.f;                   // §7 #29 A
    constexpr float kWispReachYd = 1.5f;                // DungeonKit::CrawlPickupSpec::reach
    constexpr std::uint32_t kWispLifeMs = 25000;        // the drill's safety: 50 yd take 16.7 s, 62 yd 20.7 s
    constexpr std::uint32_t kCrawlPollMs = 250;         // DungeonKit::CrawlPickups::kPollMs
    constexpr std::uint32_t kCrawlRepathMs = 1000;      // ... CrawlPickupSpec::repath
    constexpr float kCrawlZBandYd = 6.f;
    // Bazzalan (D3, SP BZ5, BZ7 heroic; §3.8: his arena ends 4 yd short of the rims, a 15 yd circle)
    constexpr float kFanYd = 8.f;
    constexpr float kStepFanYd = 6.f;
    constexpr std::uint32_t kFanMs = 2000;
    constexpr std::uint32_t kShadowsteps = 3;
    constexpr std::uint32_t kStepEveryMs = 2500;        // landing to landing (kShadowstepEveryMs), never on a resolve
    constexpr std::uint32_t kStepHomeMs = 250;          // the last spin's resolve to the way home
    // No `blink` this soon after the resolve of a ring anchored on the unit: steps run before the resolves of their
    // tick, so one on the instant takes the ring along and hits whoever the unit appears behind.
    constexpr std::uint32_t kBlinkAfterResolveMs = 250;
    constexpr float kStepBehindYd = 2.f;
    constexpr float kRidgeYd = 15.f;
    constexpr float kRidgeAheadYd = -6.f;
    // Taragaman (D4, SP TG3, TG5, TG6 heroic; §3.8: 1,040 sq yd of plateau, an 18 yd circle)
    constexpr float kFelRingYd = 10.f;
    constexpr std::uint32_t kFelCastMs = 2000;
    constexpr std::uint32_t kFelSpinMs = 5000;          // heroic: five ticks
    constexpr float kFelSpotYd = 4.f;
    constexpr float kFelSpotOffYd = 4.f;                // the center 0 to 4 yd from the player
    constexpr std::uint32_t kFelSpotMs = 1500;
    constexpr std::uint32_t kFelSpotEveryMs = 500;
    constexpr std::uint32_t kFelSpots = 10;
    constexpr float kPlateauYd = 18.f;
    constexpr std::uint32_t kNovaMs = 4000;
    constexpr float kSpikeRingYd = 10.f;
    constexpr float kSpikeRadiusYd = 2.f;               // §7 #19 A: HideSpec radius 2.0 and eye 3.05, so the spots lie
    constexpr float kSpikeEyeYd = 3.05f;                // 5 yd behind the spike's centre (the default behind, 3 yd)
    constexpr float kSpikeScale = 2.f;
    constexpr std::uint32_t kSpikeDisplay = 5073;       // Stalagmite01.m2
    constexpr std::uint32_t kSpikePoints = 4;
    // The kick row's stock stand-ins (neither in spell_dbc nor scripted, live and Spell.dbc 2026-11-24): a 5 s Shadow
    // channel (PreventionType 1, CHANNEL_INTERRUPT_FLAG_INTERRUPT), a 2 s Shadow bar and a 2 s Frost one, both
    // PreventionType 0 and InterruptFlags 0.
    constexpr std::uint32_t kKickChannelSpell = 36224;  // Drain Life
    constexpr std::uint32_t kBarSameSpell = 18088;      // Corruption
    constexpr std::uint32_t kBarOtherSpell = 50097;     // Ice Spike Trigger (a dummy on itself)
    constexpr std::uint32_t kKickChannelMs = 5000;
    constexpr std::uint32_t kKickEveryMs = 15000;       // heroic Devour
    // ... and the module's own kickable casts (InterruptFlags 15, PreventionType 1, 50 damage) for the short windows.
    constexpr std::uint32_t kKickThreeSpell = 205012;   // Fireball (drill)
    constexpr std::uint32_t kKickThreeMs = 3000;        // Drain Soul's channel
    constexpr std::uint32_t kKickTwoSpell = 205010;     // Frost Bolt (drill)
    constexpr std::uint32_t kKickTwoMs = 2000;          // Eviscerate and Envenom, Jergosh's Immolate
    constexpr std::uint32_t kKickShortEveryMs = 20000;  // theirs: two short windows are never closer
    constexpr std::uint32_t kBarMs = 2000;

    // `blink`: the spot `yd` behind a member at `pos` facing `o` (Shadowstep), and the facing back at it.
    inline Geo::Vec3 BehindSpot(Geo::Vec3 const& pos, float o, float yd)
    {
        return Shifted(pos, o, -yd, 0.f);
    }

    // `crawl`: where the pickup starts, `off` yd from `from` toward `goal` (never past the goal).
    inline Geo::Vec3 CrawlStart(Geo::Vec3 const& from, Geo::Vec3 const& goal, float off)
    {
        float const dx = goal.x - from.x;
        float const dy = goal.y - from.y;
        float const d = std::sqrt(dx * dx + dy * dy);
        if (d <= 0.01f)
            return from;
        float const u = std::min(1.f, off / d);
        return { from.x + dx * u, from.y + dy * u, from.z };
    }

    // `inside=<yd>[:<ahead>]`: the radius and (with ahead) the fixed centre's offset along the run's facing.
    struct InsideSpec
    {
        float yd = 0.f;
        std::optional<float> ahead;
    };

    // ---- the rows (the drill entry below) ----
    // The 2 s and 3 s kick windows stand in the quiet seconds of cycles 0 and 2, at least 20 s apart.
    // Cycle 0 (0/3), Oggleflint: borer-den (two, three, four mounds on distinct members, tank included, 12 s apart, the
    // unit chasing a hunted tank; five at the cycle's end, reported) and beating-chain (one, then two mounds, and three
    // chained blows on a member none of them hunts; the unit lands on each blow). Cycle 1 (1/3), Jergosh and Bazzalan:
    // burn-spread (2, 3 with one dispelled in the middle of the cast, 5 carriers), wisp-soak (two wisps across the
    // rings), kick-lockout (three 5 s channels 15 s apart, each followed by a bar of another school and one of the
    // same), shadowstep-fans. Cycle 2 (2/3), Taragaman: felstorm-spots three times, spike-hide with three spikes, then
    // an opposite pair, the hard mode bursts.

    // ---- Zul'Farrak shapes (Zul'Farrak build §3.9, WP-G1, drill `zul-farrak-shapes`) -------------------------------
    // The 13 rows of HANDOFF §3.9 on the heroic numbers of their bosses (pct= in the percent mode; SP's Build spec rows
    // and the §3.5 tables, §10 rulings). Each step registers what the boss WP registers (the SP row is named at each
    // tag); change both together. Grammar added for it (MechanicCommand.cpp; parsers at the end of this file):
    //   inbox=<w>x<l>[:<ahead>]
    //       a box of hard bounds (Within) <w> wide and <l> long along the run's facing, centered <ahead> yd along it
    //       from the selected unit's place at the parse (Antu'sul's trench; BoxCorner).
    //   crawl ... from=<yd>:<bearing>
    //       the crawling unit starts <yd> from the selected unit at <bearing> degrees from the run's facing (a soul
    //       rising at a grave), not off= from a member.
    //   soak ... mark=<n>, crawl ... mark=<n>
    //       whoever fills it gains <n> Marked (drill) stacks (a Gathered Soul; the Block's Grievous Wound).
    //   pick=marked|unmarked|healer
    //       a member holding Marked (the walker), one without it (the living), a healer (else anyone).
    //   circle ... around=<yd>:<n>
    //       n circles on a ring of <yd> round the landing, the first along the run's facing (the pool's puddles).
    //   circle ... drop=prefer judge=prefer
    //       the carrier not inside a live persistent point circle of the owner at the resolve is an OffSpot failure
    //       under DropJudgeTag(tag) (the Icicle's target off the puddles; 2.5 s, §10 #40 B).
    //   cast ... twin=1
    //       a Drill Caster (300404) appears beside the selected unit and casts the same spell with it; each cast is
    //       judged (Twin Call: both must be kicked).
    // And four drill-only steps (nothing in the plan's damage keys):
    //   afflict <spell> <ms> [n=1] [pick=any|same] [lone=6] [burst=6] tag=<n>
    //       the spell on n members for <ms>, on the encounter's dispel list held while another player stands within
    //       lone= of the carrier (Calcify's spacing rule, DispelEntry when Not(NearPlayer)); a carrier that loses it
    //       before <ms> (a dispel) makes every other member within burst= yd a Hit failure (Shatter).
    //   partner <entry> <ms> [every=15000] [grace=3000] [tick=1000] [apart=6] tag=<n>
    //       a twin of <entry> beside the selected unit (its health matched) for <ms>; the kill order flips between the
    //       two every every= ms (TargetEntry by guid, the other one ignored by the DPS bots: IgnoreEntry.For(Dps)),
    //       and each DPS member whose victim is not the favored unit grace= after a flip is an OffSpot failure at each
    //       tick (Fury of the Sands' meter).
    //   stalk <speed> <ms> [every=2000] [trail=0] [trailms=15000] [trailtag=0] [home=1]
    //       the selected unit walks at <speed> yd/s toward a member picked anew every every= ms (Bladestorm); with
    //       trail=<r>, a lasting circle of r (no damage) every kZfTrailEveryYd walked (Bladestorm's trail).
    //   floes <r> <ms> n=<n> ring=<yd> [center=1] [inset=0] [grace=2000] [tick=1000] tag=<n>
    //       n circles of r on a ring round the selected unit (a random rotation; center=1 adds one on it), the strict
    //       bounds (Within ... Strict) of every member for <ms>, drawn as decoys; a member on none of them grace= after
    //       the start is an OffSpot failure at each tick (the Deluge's floes). Zul'Gurub G2: `cone=<deg>` in place
    //       of n= and ring= makes the one floe a cone of r from the selected unit along its facing then (GZ10).
    // Tags (sweep keys `<Kind>/<tag>`):
    constexpr std::uint32_t kZfTagSwarm = 1;            // TK1 heroic: the 4 yd swarm lines, two at once at 5 yd/s
    constexpr std::uint32_t kZfTagReaim = 2;            // TK1: the swarm turning at its end after him
    constexpr std::uint32_t kZfTagDevour = 3;           // TK2 heroic: the 6 yd circle on him at the arrival
    constexpr std::uint32_t kZfTagSwarmNormal = 4;      // TK1 normal: one line at 4 yd/s
    constexpr std::uint32_t kZfTagDevourNormal = 5;     // TK2 normal
    constexpr std::uint32_t kZfTagBolt = 6;             // AS6 / AS7: the 6 yd Shatterbolt circle round its target
    constexpr std::uint32_t kZfTagShatter = 7;          // AS7: a dispel with another player within 6 yd
    constexpr std::uint32_t kZfTagStoneflesh = 8;       // AS10 heroic: the 5-stack carrier's Stack on him (Stack/8)
    constexpr std::uint32_t kZfTagSoul = 9;             // ZR4 / ZR6: a soul bound at the cauldron (group)
    constexpr std::uint32_t kZfTagDelivery = 10;        // ZR6: a Bound Dead not freed by a 2-soul walker (group)
    constexpr std::uint32_t kZfTagHealerSoul = 11;      // ZR4 with a healer walker past reach: souls bound, reported
    constexpr std::uint32_t kZfTagHealerLeash = 12;     // §7 #30 A: the walking healer past 36.5 yd of the tank
    constexpr std::uint32_t kZfTagWail = 13;            // ZR13 heroic: 6 yd at the walker (walker only, seen=11)
    constexpr std::uint32_t kZfTagGrave = 14;           // ZR14 heroic: 6 yd graves near the walker (walker only)
    constexpr std::uint32_t kZfTagEcho = 15;            // ZR12 heroic: 5 yd under a living player (living only)
    constexpr std::uint32_t kZfTagSeed = 16;            // BC9 heroic: the Seed's 10 yd RunOut
    constexpr std::uint32_t kZfTagGangUp = 17;          // BC1: the 6 yd Stack on the mark (Stack/17)
    constexpr std::uint32_t kZfTagAmbush = 18;          // BC4 heroic: the 3 yd Ambush, once on the running mark
    constexpr std::uint32_t kZfTagRain = 19;            // BC8 heroic: the 8 yd Rain of Fire, 9 s
    constexpr std::uint32_t kZfTagBlock = 20;           // PY1: the Block unsoaked (group)
    constexpr std::uint32_t kZfTagBarrel = 21;          // PY4 heroic: the stair-wide barrel lane
    constexpr std::uint32_t kZfTagTrample = 22;         // PY7 heroic: the 4 yd Trampling Charge lanes
    constexpr std::uint32_t kZfTagKillOrder = 23;       // UK1: a DPS member on the disfavored boss after the grace
    constexpr std::uint32_t kZfTagBladestorm = 24;      // UK3 heroic: the 8 yd storm on the walking boss
    constexpr std::uint32_t kZfTagTrail = 25;           // UK4 heroic: the 4 yd sand trail (a slow), reported
    constexpr std::uint32_t kZfTagCreeping = 26;        // UK13 heroic: the donut from 30 down to 15 yd
    constexpr std::uint32_t kZfTagCreepingLast = 27;    // UK13 at 10 yd (reached 80 s into phase 3 live), reported
    constexpr std::uint32_t kZfTagLash = 28;            // UK12 heroic: the 8 yd Lash spread
    constexpr std::uint32_t kZfTagPit = 29;             // UK5 heroic: two 6 yd Sinking Sands pits (Sunk)
    constexpr std::uint32_t kZfTagPitSlow = 30;         // UK5: the pit's lasting slow, reported
    constexpr std::uint32_t kZfTagWater = 31;           // GZ2 / GZ12: standing in water (Charged), reported
    constexpr std::uint32_t kZfTagDischarge = 32;       // GZ3 heroic: the 3 s hot water (11 puddles of 14 + the pool)
    constexpr std::uint32_t kZfTagIcicle = 33;          // GZ6: the Icicle's 1 yd circle on others, reported
    constexpr std::uint32_t kZfTagIcicleDrop = 34;      // GZ6: the Icicle's target not in a puddle (DropJudgeTag(33))
    constexpr std::uint32_t kZfTagGather = 35;          // GZ19 hard mode: the 15 yd Stack on the walking anchor
    constexpr std::uint32_t kZfTagConductive = 36;      // GZ14 / GZ19 hard mode: the 6 yd lasting Spread
    constexpr std::uint32_t kZfTagFloe = 37;            // GZ22 / GZ23 hard mode: off every floe (OffSpot)
    constexpr std::uint32_t kZfTagStrike = 38;          // GZ24 hard mode: the 3 yd Storm Strikes, 3 a second
    constexpr std::uint32_t kZfTagChosen = 39;          // GZ17 hard mode, Bly dead: the 5 yd Stack on the mark
    constexpr std::uint32_t kZfTagTwinCall = 40;        // GZ20 hard mode: a Twin Call cast nobody kicked (group)
    constexpr std::uint32_t kZfLastTag = kZfTagTwinCall;
    constexpr std::uint32_t kZfBarTags[] = { 1, 2, 3, 4, 5, 6, 7, 8, 12, 13, 14, 15, 16, 17, 18, 19, 21, 22, 23, 24,
        26, 28, 29, 32, 34 };
    constexpr std::uint32_t kZfGroupTags[] = { 9, 10, 20 };
    // Barred on the reference members too: every gated pool takes any member, the tank included (rule 17), the leash
    // the reference healer and the kill order the reference DPS.
    constexpr std::uint32_t kZfReferenceTags[] = { 1, 2, 3, 4, 5, 6, 7, 8, 12, 13, 14, 15, 16, 17, 18, 19, 21, 22, 23,
        24, 26, 28, 29, 32, 34 };
    // Reported (§7 #58 A: rows 9, 10 and 13 are the hard mode's; 11, 25, 27, 30, 31 and 33 are by design).
    constexpr std::uint32_t kZfReportedTags[] = { 11, 25, 27, 30, 31, 33, 35, 36, 37, 38, 39, 40 };

    inline bool ZfBarTag(std::uint32_t tag)
    {
        for (std::uint32_t t : kZfBarTags)
            if (t == tag)
                return true;
        return false;
    }

    // An Icicle's drop judge counts under the circle's tag + 1.
    constexpr std::uint32_t DropJudgeTag(std::uint32_t circleTag)
    {
        return circleTag + 1;
    }

    constexpr std::uint32_t kZfCycleMs = 60000;
    constexpr std::uint32_t kZfCycles = 5;              // 300 s: the sweep runs zul-farrak-shapes:5 --duration 300
    // Theka (D1; SP TK1, TK2; §3.8: rise points 30 yd out in two sectors, here 60 degrees either side of the run's
    // facing, away from the group). The body leaves its rise point at the end of the 2 s rise and reaches his spot
    // 30 / speed later; it turns after him there (TK1 "re-aims at its end"), and TK2 is drawn 2.5 s before it lands.
    constexpr float kZfSwarmYd = 30.f;
    constexpr float kZfSwarmWidthYd = 4.f;
    constexpr float kZfSwarmSpeedYdS = 5.f;             // heroic (12.5 yd out at 2.5 s)
    constexpr float kZfSwarmSpeedNormalYdS = 4.f;       // normal (10 yd out at 2.5 s)
    constexpr std::uint32_t kZfRiseMs = 2000;
    constexpr std::uint32_t kZfReaimMs = 1500;          // the turn's warning (the body keeps moving; D1's kReaimMs)
    constexpr float kZfTheka2MovedYd = 6.f;             // the drill walks him this far while the pair travels
    constexpr float kZfDevourYd = 6.f;
    constexpr std::uint32_t kZfDevourMs = 2500;
    // Antu'sul (D2; SP AS5-AS7, AS10; §3.8: the trench is 42 yd long and 7 to 13 yd wide, median 9.5; he stands at
    // its dead end, 1.4 yd off the east wall). §7 #9 A: bots cure only a lone carrier (nobody within 6 yd).
    constexpr float kZfTrenchWidthYd = 10.f;
    constexpr float kZfTrenchLengthYd = 42.f;
    constexpr float kZfTrenchAheadYd = -19.f;           // the box runs from 2 yd behind him to 40 yd toward the group
    constexpr float kZfBoltYd = 6.f;
    constexpr std::uint32_t kZfBoltMs = 2000;           // heroic 2 s cast
    constexpr float kZfLoneYd = 6.f;
    constexpr std::uint32_t kZfStonefleshStacks = 5;
    // Zum'rah (D3; SP ZR4, ZR6, ZR12-ZR14; §7 #29 A: graves within 60 yd, souls walk the floor; §7 #30 A: a bot healer
    // takes only souls within reach of the tank). Heroic: a soul every 2 s at 4 yd/s, a 15 s walk.
    constexpr std::uint32_t kZfWalkMs = 15000;
    constexpr std::uint32_t kZfSoulEveryMs = 2000;
    constexpr float kZfSoulSpeedYdS = 4.f;
    constexpr float kZfSoulYd = 2.f;
    constexpr float kZfCauldronYd = 3.f;                // the souls' goal, toward the group (the cauldron is 2.7 yd)
    constexpr std::uint32_t kZfSoulLifeMs = 16000;      // 55 yd at 4 yd/s take 13 s
    constexpr std::uint32_t kZfDeliveryStacks = 3;      // the walker's own Marked stack plus two Gathered Souls
    constexpr float kZfHealerReachYd = 36.5f;           // MechanicLockRules (HealDistance - 2)
    constexpr std::uint32_t kZfMinLiveSouls = 6;        // crawling at once at the walk's peak (8 a walk; §3.9: 8-10)
    // The Pyramid (D4a, D4b; SP PY1, PY4, PY7; §7 #43: the Block's gap shrinks to the 4 s cast + 1 s).
    constexpr std::uint32_t kZfBlockMs = 4000;
    constexpr std::uint32_t kZfBlockFloorMs = kZfBlockMs + 1000;
    constexpr float kZfBlockYd = 2.f;
    constexpr float kZfStairWidthYd = 28.f;             // §3.8: 28 yd at the foot, 12 at the lip (§7 #31 A)
    constexpr float kZfStairYd = 35.f;
    constexpr float kZfLandingYd = 10.f;                // §3.8: the landing's best disc
    // Ukorz (D6; SP UK1, UK3-UK5, UK12, UK13; §7 #41).
    // F-1f (D6 / F-1d): the live hysteresis flips about every 10 s on normal and 7 to 8 s on heroic at bot DPS; the
    // drill is heroic numbers.
    constexpr std::uint32_t kZfFlipMs = 7500;
    constexpr std::uint32_t kZfFlipGraceMs = 3000;
    constexpr float kZfStormYd = 8.f;
    constexpr float kZfStormSpeedYdS = 5.f;             // D6's walk speed is its own constant (designer question)
    constexpr float kZfTrailYd = 4.f;
    constexpr float kZfTrailEveryYd = 2.f;
    constexpr std::uint32_t kZfStalkStepMs = 250;
    constexpr float kZfCreepOuterYd = 60.f;            // D6 Tune::kCreepOuterYd: the mesa corners are 47-49 yd out
    constexpr float kZfCreepStartYd = 30.f;
    constexpr float kZfCreepStepYd = 5.f;               // every 20 s live; every 6 s in the drill
    constexpr float kZfCreepGatedYd = 15.f;             // the last inner radius the bar holds (10: reported)
    constexpr float kZfLashYd = 8.f;
    constexpr float kZfPitYd = 6.f;
    // Velratha and Gahz'rilla (D7; SP GZ2, GZ3, GZ6; §3.8: eleven puddles of 8 yd grown 3 yd a Discharge twice, the
    // pool as a 57 x 15 yd line).
    constexpr float kZfPuddleYd = 14.f;
    constexpr std::uint32_t kZfPuddles = 11;
    constexpr float kZfPuddleRingYd = 30.f;
    constexpr std::uint32_t kZfDischargeMs = 3000;
    constexpr std::uint32_t kZfIcicleMs = 2500;         // §10 (#40 B): 2.5 s on both difficulties (§3.9 said 1.5)
    // The hard mode (D7Ha, D7Hb; SP GZ17-GZ24).
    constexpr float kZfGatherYd = 15.f;
    constexpr float kZfConductiveYd = 6.f;
    constexpr float kZfFloeYd = 8.f;
    constexpr float kZfFloeInsetYd = 1.f;               // D7Hb s3: the bots' bounds are each floe inset 1 yd
    constexpr std::uint32_t kZfFloesAlive = 5;          // D7Hb s3: 4.5 to 5.5 alive on average (the center one too)
    constexpr std::uint32_t kZfStrikeEveryMs = 333;     // three a second (ruling 43)
    constexpr float kZfStrikeYd = 3.f;
    constexpr float kZfStrikeScatterYd = 10.f;
    constexpr std::uint32_t kZfTwinCallMs = 2000;
    constexpr std::uint32_t kZfTwinCallSpell = 205010;  // Frost Bolt (drill): 2 s, InterruptFlags 15
    constexpr std::uint32_t kZfDispelSpell = 205014;    // Magic Affliction (drill): the Calcify stand-in
    constexpr std::uint32_t kZfPartnerEntry = 300405;   // Drill Add: Ruuzlu's stand-in
    constexpr std::uint32_t kZfTwinCasterEntry = 300404;    // Drill Caster: the second head

    // ---- the rows (the drill entry below) ----
    // Cycle 0 (0/5): Theka (a pair of 5 yd/s swarm lines from two rise points, him walking 6 yd meanwhile, the turn
    // after him at their end and TK2 on the arrival; then a single normal line at 4 yd/s) and Antu'sul (6 yd bolts on
    // anyone in a 10 x 42 yd trench, a lone 3-stack carrier on the dispel list, then a 5-stack carrier on the dispel
    // list who also stacks on him). Cycle 1 (1/5): Zum'rah (a walker and eight souls, the 3-stack delivery at the
    // cauldron, walker-only wails and graves next to living-only echoes; then a healer walker with healreach souls and
    // the 36.5 yd leash) and the crew (a Seed RunOut, a Gang Up Stack on a running mark and an Ambush under it inside
    // 4 s, Rain of Fire). Cycle 2 (2/5): the Block (six 1-body Soaks, gaps 12, 10, 8, 6, 5 s, the soaker marked as
    // wounded and never eligible while marked) and the stair (two barrel lanes over the whole stair with the landing
    // as bounds, two Trampling lanes). Cycle 3 (3/5): Ukorz (the kill order flipping every 7.5 s on a partner, two
    // Bladestorms walking at players with sand trails) and the Creeping Sands (30, 25, 20, 15, then 10 yd, with three
    // Lashes and two pairs of pits). Cycle 4 (4/5): the pool (eleven 14 yd puddles and the pool line, water reported,
    // two 3 s Discharges, two Icicles dropped into the puddles) and the hard mode rows (reported): the loose gather on
    // a walking anchor, three Twin Calls, two sets of floes under Storm Strikes and two Storm's Chosen Stacks.

    // ---- Gnomeregan shapes (Gnomeregan build §3.9, WP-G1, drill `gnomeregan-shapes`) --------------------------------
    // The 10 rows of HANDOFF §3.9 on the heroic numbers of their bosses (pct= in the percent mode, tankpct= equal on
    // every tank-reachable hit, rule 17; SP's Build spec rows, §3.5, §3.6, §7 and §10 rulings). One boss a cycle, six
    // 60 s cycles (the sweep runs gnomeregan-shapes:6 --duration 360). Each step registers what the boss WP registers
    // (the SP row is named at each tag); change both together: the boss Logic headers keep the same tag table (LESSONS
    // A.3 #4), one block per boss: Techbot 1-19, Fallout 20-39, Electrocutioner 40-49, the Alert System 50-59, Crowd
    // Pummeler 60-69, Thermaplugg 70-79, the Whole Workshop 80-89. Grammar added for it (MechanicCommand.cpp; the
    // parsers sit before the repeat section of this file):
    //   pick=marked:<n>
    //       the member holding exactly n Marked (drill) stacks (else anyone): two Rubber Band owners at 1 and 2 stacks
    //       keep their own chains. `marker <n> pick=unmarked` marks a member without Marked.
    //   circle ... exempt=member
    //       every scope member but the member of the step's pick= (pick=same: the last pick) is eligible: the save
    //       point that bursts on everyone else (TB6).
    //   cast ... nokick=1, cast ... twin=1 kill=<n>
    //       a do-not-kick entry (priority 0) for the spell, so a kick is the failure (Patch with no bug alive);
    //       the twin (Drill Caster) a kill target of priority n (a duplicating bug first).
    // And three drill-only steps (they register no damage; their judges post to the ledger):
    //   lights <angle> <ms> [n=1] [len=30] [speed=12] [dir=1] [start=<deg>|pick=any] [lit=0] [reverse=0] [stop=2000]
    //          [faster=0] [latch=3000] [ahead=3000] [step=500] tag=<n>
    //       turning cones on the selected unit (KT-G TurningLights): Spotted is a Hit `Zone/<tag>` once per latch, the
    //       swept floor a lasting no-damage cone re-registered every step (contacts under tag + 1). See LightsStep.
    //   movecost <above> <ms> [band=11:12|0]
    //       BM-G's move cost (more than `above` Marked stacks) and ranged band on the descriptor for `ms`.
    //   saturated <tick> <ms> tag=<n>
    //       the selected unit inside an armed lasting pool of the owner: an OffSpot on its victim every tick (VF5).
    // Tags (sweep keys `<Kind>/<tag>`). The tag is the join between drill and live, never the kind: the drill draws
    // what the bots see (Spread/44-46 for Chain Bolt and the discharges, Zone/50, 52, 54 for Spotted and the
    // cameras), while the live fights post those hits as RegistryHit RunOuts (RunOut/44-46, RunOut/50, 52, 54; D3,
    // D4). mechanics_sweep.py key_tag reads the tag alone, so a bar holds for either kind.
    constexpr std::uint32_t kGnTagLagSpike = 1;         // TB1 normal: the 5 yd circle where the picked player stood
    constexpr std::uint32_t kGnTagRubberRunOut = 2;     // TB6 heroic: the RunOut before the save point is set, reported
    constexpr std::uint32_t kGnTagSavePoint = 3;        // TB6: the 6 yd save point burst on everyone but its owner
    constexpr std::uint32_t kGnTagRubberSpike = 4;      // TB6: the chained spikes under each owner, 1.5 s apart
    constexpr std::uint32_t kGnTagBugEcho = 5;          // TB7 heroic: 4 yd at each of up to 12 bugs, on each spike
    constexpr std::uint32_t kGnTagBattleNet = 6;        // TB8 heroic: the 8 yd net
    constexpr std::uint32_t kGnTagDuplication = 10;     // TB3: a duplicating head (the stand-in or its bug) not stopped
    constexpr std::uint32_t kGnTagPatchKick = 11;       // TB4 while a bug lives: Patch not kicked (group)
    constexpr std::uint32_t kGnTagPatchNoKick = 12;     // TB4 with no bug: the never-kick Patch stopped (group)
    constexpr std::uint32_t kGnTagSlough = 20;          // VF4 / VF6: the lasting pools (Slough 7-9 yd, the glob's 5 yd)
    constexpr std::uint32_t kGnTagSaturated = 21;       // VF5: the boss in an armed pool, on its tank (OffSpot, 1 s)
    constexpr std::uint32_t kGnTagVolleyPool = 22;      // VF3: the 4 yd pool under every player
    constexpr std::uint32_t kGnTagOoze = 23;            // VF6 heroic: the 5 yd glob, two at once
    constexpr std::uint32_t kGnTagLeaking = 24;         // VF7 heroic: the Leaking trails (30 pools)
    constexpr std::uint32_t kGnTagMeltdown = 25;        // VF8 heroic: the 6 yd lasting spread of the 20+ carriers
    constexpr std::uint32_t kGnTagHalfLife = 26;        // VF9 heroic: the 10 yd Stack for 4+ dose (Stack/26)
    constexpr std::uint32_t kGnTagHalfLifeOut = 27;     // VF9: the keep-out for the rest (under 4)
    constexpr std::uint32_t kGnTagJusticeDonut = 40;    // EL2: the platform outside 8 yd
    constexpr std::uint32_t kGnTagJusticeCircle = 41;   // EL2 heroic: the 15 yd circle, in turn with the donut
    constexpr std::uint32_t kGnTagMegavolt = 42;        // EL3 heroic: two 40 degree / 30 yd cones at players
    constexpr std::uint32_t kGnTagChainBoltKick = 43;   // EL4: Chain Bolt nobody kicked (group; expected on heroic)
    constexpr std::uint32_t kGnTagChainBolt = 44;       // EL4 heroic: the 10 yd spread (jumps within 10 yd)
    constexpr std::uint32_t kGnTagChainBoltNormal = 45; // EL4 normal: the 6 yd spread
    constexpr std::uint32_t kGnTagDischarge = 46;       // EL6 heroic: a Static carrier's 10 yd discharge
    constexpr std::uint32_t kGnTagBand = 47;            // §7 #12 A: a healer past 13 yd of him (OffSpot, 1 s), reported
    constexpr std::uint32_t kGnTagCarrierDodge = 48;    // EL6 / §7 #12 A: a dodge a Static carrier still makes
    constexpr std::uint32_t kGnTagSearchlight = 50;     // MA1 normal: Spotted by the 40 degree lock-on light
    constexpr std::uint32_t kGnTagLights = 52;          // MA2 heroic: Spotted by the two turning 30 degree lights
    constexpr std::uint32_t kGnTagCameras = 54;         // §7 #21 A: past 30 yd of him (OffSpot every 3 s)
    constexpr std::uint32_t kGnTagLeftHook = 60;        // CP2: the east (left) half
    constexpr std::uint32_t kGnTagRightHook = 61;       // CP3: the west (right) half
    constexpr std::uint32_t kGnTagPummel = 62;          // CP4: within 12 yd
    constexpr std::uint32_t kGnTagClinch = 63;          // CP6 heroic: 12 to 40 yd
    constexpr std::uint32_t kGnTagUppercut = 64;        // CP5 heroic: the 8 yd lane
    constexpr std::uint32_t kGnTagBigOne = 70;          // MT13 heroic: the 8 yd Stack on the walking bomb (Stack/70)
    constexpr std::uint32_t kGnTagPlate = 71;           // MT4: a plate nobody touched (group)
    constexpr std::uint32_t kGnTagBombChase = 72;       // MT3: the walking bomb's circle (its mark only), reported
    constexpr std::uint32_t kGnTagBombBlast = 73;       // MT3: the 8 yd blast where it stops (the chase's tag + 1)
    constexpr std::uint32_t kGnTagBombRunOut = 74;      // MT3: the RunOut on the mark (others within 8 yd)
    constexpr std::uint32_t kGnTagMine = 75;            // MT5: a mine set off (the 3 yd trigger)
    constexpr std::uint32_t kGnTagMineRing = 76;        // MT5: standing in a mine's 6 yd blast ring, reported
    constexpr std::uint32_t kGnTagDetonator = 77;       // MT14: the Detonator nobody kicked (group)
    constexpr std::uint32_t kGnTagHmMines = 80;         // MT5 hard mode: the 20 mines
    constexpr std::uint32_t kGnTagHmPuddles = 81;       // MT19: 45 moving puddles
    constexpr std::uint32_t kGnTagHmLights = 82;        // MT23: Spotted by the lights on the walking boss
    constexpr std::uint32_t kGnTagHmFist = 84;          // MT24: the fist's three shapes
    constexpr std::uint32_t kGnTagHmJustice = 85;       // MT22: the room outside 8 yd of him
    constexpr std::uint32_t kGnLastTag = kGnTagHmJustice;

    // The lights' swept-floor contacts count one tag past the Spotted tag.
    constexpr std::uint32_t LightsFloorTag(std::uint32_t spottedTag)
    {
        return spottedTag + 1;
    }

    // Gated per spec run (gates the boss's heroic sign-off; §3.9 "Gates" column).
    constexpr std::uint32_t kGnBarTags[] = { 1, 3, 4, 5, 6, 20, 21, 22, 23, 24, 25, 26, 27, 40, 41, 42, 44, 45, 46, 48,
        50, 52, 54, 60, 61, 62, 63, 64, 70, 74, 75 };
    // Group failures (casts, plates).
    constexpr std::uint32_t kGnGroupTags[] = { 10, 11, 12, 43, 71, 77 };
    // Barred on the reference members too: every gated pool takes any member, the tank included (rule 17); Saturated
    // is the reference tank's.
    constexpr std::uint32_t kGnReferenceTags[] = { 1, 3, 4, 5, 6, 20, 21, 22, 23, 24, 25, 26, 27, 40, 41, 42, 44, 45,
        46, 48, 50, 52, 54, 60, 61, 62, 63, 64, 70, 74, 75 };
    // Reported: the RunOut before the save point, the healer's band, the lights' floors, the bomb's own circle and
    // blast (the mark is caught by design when nobody kills it), the mine rings, and row 10 (the hard mode, §3.9).
    constexpr std::uint32_t kGnReportedTags[] = { 2, 47, 51, 53, 72, 73, 76, 80, 81, 82, 83, 84, 85 };

    // Which boss WP each tag gates (§3.9 rows: D1 rows 1-2, D2 rows 3-4, D3 row 5, D4 row 6, D5 row 7, D6 rows 8-9,
    // D6Hb row 10 reported).
    inline char const* GnGateOf(std::uint32_t tag)
    {
        return tag < 20 ? "D1" : tag < 40 ? "D2" : tag < 50 ? "D3" : tag < 60 ? "D4" : tag < 70 ? "D5"
            : tag < 80 ? "D6" : "D6Hb";
    }

    constexpr std::uint32_t kGnCycleMs = 60000;
    constexpr std::uint32_t kGnCycles = 6;              // 360 s: the sweep runs gnomeregan-shapes:6 --duration 360
    // Techbot (D1; SP TB1-TB8, §3.6 heroic): the Rubber Band from its start, two owners.
    constexpr std::uint32_t kGnRubberMs = 5000;         // TB6: the snap-back 5 s after the band starts
    constexpr std::uint32_t kGnSaveSetMs = 2000;        // TB6: the save point is set at 2 s
    constexpr std::uint32_t kGnSpikeApartMs = 1500;     // TB6: spikes at 2 s and 3.5 s, 1.5 s each
    constexpr float kGnSavePointYd = 6.f;
    constexpr float kGnSpikeYd = 5.f;
    constexpr float kGnEchoYd = 4.f;
    constexpr std::uint32_t kGnMaxEchoes = 12;          // §3.9 row 1: up to 12 moving adds
    // Viscous Fallout (D2; SP VF3-VF9).
    constexpr float kGnSloughYd = 7.f;                  // grows 1 yd per 10 s live; 7 to 9 yd by re-registration here
    constexpr float kGnVolleyPoolYd = 4.f;
    constexpr float kGnOozeYd = 5.f;
    constexpr std::uint32_t kGnMinPools = 7;            // §3.9 row 3: 7-14 lasting pools
    constexpr std::uint32_t kGnMinLeaks = 30;           // §3.9 row 3: Leaking trails, 30-60 circles
    constexpr std::uint32_t kGnHalfLifeStacks = 4;      // fix D (DIAG-2, was 8): the bot threshold (Marked: the dose)
    constexpr float kGnHalfLifeYd = 10.f;
    constexpr float kGnMeltdownYd = 6.f;
    // Electrocutioner 6000 (D3; SP EL2-EL6, BM-G).
    constexpr float kGnJusticeInnerYd = 8.f;
    // The donut's outer edge as live: the platform plus the walkway, the farthest point plus 2 yd from the platform's
    // center (MDB GnomerElectro::JusticeOuterYd over JusticeFloor, R-1-A M1; 31.4 yd before the walkway was added).
    constexpr float kGnJusticeOuterYd = 48.6f;
    constexpr float kGnJusticeCircleYd = 15.f;
    constexpr std::uint32_t kGnJusticeMs = 4000;
    constexpr std::uint32_t kGnStaticAbove = 4;         // BM-G kMoveCostDrillAbove (Marked caps at 10; live 12)
    constexpr std::uint32_t kGnStaticStacks = 6;        // the drill's carriers: above it
    constexpr float kGnBandMinYd = 11.f;
    constexpr float kGnBandMaxYd = 12.f;
    // The Mobile Alert System (D4; SP MA1-MA4, §7 #21 A).
    constexpr float kGnSearchlightDeg = 40.f;           // MA1 normal: 40 degrees, 60 degrees swept in 3 s (20 deg/s)
    constexpr float kGnSearchlightDegPerSec = 20.f;
    constexpr std::uint32_t kGnSearchlightDimMs = 2000;
    constexpr float kGnLightDeg = 30.f;                 // MA2 heroic: two opposite 30 degree lights
    constexpr float kGnLightDegPerSec = 12.f;
    constexpr std::uint32_t kGnLightDarkMs = 3000;
    constexpr std::uint32_t kGnLightReverseMs = 15000;  // MA4: every 15 to 25 s live; the shortest in the drill
    constexpr std::uint32_t kGnLightStopMs = 2000;
    constexpr float kGnLightFasterPct = 10.f;
    constexpr float kGnLightYd = 30.f;
    constexpr std::uint32_t kGnSpottedLatchMs = 3000;   // MA3 (§7 #37 A)
    // Crowd Pummeler 9-60 (D5; SP CP1-CP7, §7 #28 A): a frame on the selected unit along the run's facing (the
    // pocket's due south). Heroic: a 1 s call per punch in order, the live marker 0.8 s, punches 1.2 s apart.
    constexpr std::uint32_t kGnCallMs = 1000;
    constexpr std::uint32_t kGnLiveMs = 800;
    constexpr std::uint32_t kGnPunchApartMs = 1200;
    constexpr float kGnPummelYd = 12.f;
    constexpr float kGnClinchYd = 40.f;
    constexpr float kGnHookReachYd = 30.f;
    constexpr float kGnUppercutWidthYd = 8.f;
    constexpr float kGnUppercutYd = 25.f;

    // When punch i of an n-punch heroic combination strikes, from its call (KT-G ComboTimeline, Sequential).
    constexpr std::uint32_t GnPunchStrikeMs(std::uint32_t n, std::uint32_t i)
    {
        return n * kGnCallMs + kGnLiveMs + i * kGnPunchApartMs;
    }

    // Mekgineer Thermaplugg (D6; SP MT3-MT14, §7 #30 A, #31 B, #38 h).
    constexpr float kGnPlateRingYd = 25.f;
    constexpr float kGnPlateApartDeg = 51.f;            // the faces: 51 degrees apart, a 103 degree gap behind
    constexpr float kGnBombSpeedYdS = 4.6f;             // §7 #31 B
    constexpr float kGnBombBlastYd = 8.f;
    constexpr float kGnMineTriggerYd = 3.f;
    constexpr float kGnMineBlastYd = 6.f;
    constexpr float kGnBigOneSpeedYdS = 3.f;            // §7 #38 h
    constexpr float kGnBigOneYd = 8.f;
    // The Whole Workshop (D6Hb; SP MT19-MT24): the fist's frame from a face 50 yd out, facing him.
    constexpr float kGnFistFaceYd = 50.f;
    constexpr std::uint32_t kGnFistWindUpMs = 4000;
    constexpr std::uint32_t kGnFistApartMs = 2500;      // ruling 69
    constexpr std::uint32_t kGnHmMines = 20;
    constexpr std::uint32_t kGnHmPuddles = 45;
    constexpr float kGnHmPuddleSpeedYdS = 2.f;

    // ---- the rows (the drill entry below) ----
    // Cycle 0 (0/6): Techbot (two normal Lag Spikes; the heroic Rubber Band on two owners at once: a RunOut, then each
    // owner's save point eligible to everyone else, chained spikes under each owner 1.5 s apart and 12 bug echoes on
    // each spike near random members; two Battle Nets) and his casts (three Duplications on a twin with a casting-first
    // kill order, Patch twice as a kick while a bug lives, twice as a never-kick entry). Cycle 1 (1/6): Viscous Fallout
    // (him following his tank's drag for 36 s while six Sloughs land under him, two globs and their pools, Volley pools
    // under everyone twice and 30 Leaking pools, Saturated judged; then two 20+ carriers spreading 6 yd and Half-Life
    // twice: a Stack for 4+ and a keep-out for the rest). Cycle 2 (2/6): Electrocutioner 6000 (the move cost and the
    // 11-12 yd band for 56 s, two pairs of Static carriers, the donut and the 15 yd circle in turn twice, three pairs
    // of Megavolt cones, Chain Bolt kicks with the 10 yd and the 6 yd spreads, two discharges, two carrier dodges).
    // Cycle 3 (3/6): the Alert System (two normal lock-on sweeps, then the two heroic lights for 42 s with reversals
    // and the speed-up, the 30 yd rule). Cycle 4 (4/6): Crowd Pummeler (combinations of 3, 5 and 8 punches on the frame
    // with One-Two pairs) and The Big One twice (the stand-in walks back 15 yd at 3 yd/s under a Stack). Cycle 5 (5/6):
    // Thermaplugg (two plates, then three after an Override, with the lockout; two walking bombs with a RunOut on the
    // mark; mines under everyone; a Detonator kick) and the hard mode (reported): 20 mines, 45 moving puddles, two
    // lights on the walking boss, two fist combinations and a Justice donut.

    // ---- Uldaman shapes (Uldaman build §3.9, WP-G1 and WP-G2, drill `uldaman-shapes`) -------------------------------
    // One boss a cycle, 60 s cycles, on the heroic numbers of SP's Build spec rows (pct= in the percent mode, tankpct=
    // equal on every tank-reachable hit, rule 17) and the §7 / §10 rulings (ruling 36: no spark cap, Wrath of Light,
    // the veering gales, Archaedas's marchers; ruling 37 / F-2e: the hard mode wakes twice heroic's marchers). Nine
    // cycles (`cycle=<k>/9`):
    // 0 Revelosh, 1 the Lost Dwarves, 2 Ironaya (G1, rows 1-4), 3 the Obsidian Sentinel, 4 the Ancient Stone Keeper,
    // 5 Galgann, 6 Grimlok (G2, rows 5-8), 7 the Stone Keepers, 8 Archaedas and the hard mode's load (G2, rows 9-11):
    // nine cycles by default (the sweep runs uldaman-shapes:9 --duration 540). Each step registers what the boss WP
    // registers (the SP row is named at each tag); the boss Logic headers keep the same tag table (LESSONS A.3 #4):
    // Revelosh 1-19, the Lost Dwarves 20-39, Ironaya 40-59, the Obsidian Sentinel 60-69, the Ancient Stone Keeper
    // 70-79, Galgann 80-89, Grimlok 90-99, the Stone Keepers 100-109, Archaedas 110-119, the Makers' Lights 120-139.
    // Grammar added for it (MechanicCommand.cpp; the parsers sit with the Gnomeregan ones):
    //   partner ... who=tank
    //       the active-unit swap (LD1, F11): the favored unit is a tank TargetEntry (priority 2), the other one 1, no
    //       DPS ignore (one pool, no kill order); each tick outside the grace a tank on the disfavored one is an
    //       OffSpot. Without who= the step is Zul'Farrak's kill-order flip, unchanged.
    //   lights ... turn=<every>:<ms> [src=<ahead>:<left>]
    //       step turns (KT-U TurningLights::TurnTo, Olaf's Guard LD4): from `lit`, every `every` ms the light turns in
    //       `ms` toward the most players (MostPlayersBearing) and holds there; src= stands the apex that far along and
    //       left of the run's facing from the selected unit (Olaf beside the active dwarf). Not with reverse= or
    //       faster=; speed= is not read.
    //   marker <n> pick=tank
    //       the selected unit's victim (a member below n), else anyone: the tank's color (IR1, tank and healer apart).
    //   <zone> ... anchor=twin[:<k>]                                                                    (WP-G2)
    //       a circle, donut, cone, line or projectile on the k-th newest live twin of the run's `partner` steps
    //       (TwinIndex, TwinPick): the Obsidian Mirrors' lines from each living shard. None live: nothing registers.
    //   projectile ... offset=<deg>                                                                     (WP-G2)
    //       turns the projectile's fixed facing as a line's (shift= reads along it): Archaedas's chords.
    // And BM-U's keys (rows 6 and 8): `hide ... from=<yd>:<bearing> inturn=1 watch=1` (a point source off the
    // stand-in, the Hides taken in turn, the spots re-placed when a lasting zone comes) and `role=rangedheal`.
    // Colors and runes ride Marked (drill) stacks (IR1-IR3): Holy = 1-2 stacks, Arcane = 3-4; each rune's carriers are
    // one stack value (Holy runes 1 and 2, Arcane runes 3 and 4), so one Stack per rune binds exactly its carriers
    // (F19: two same-color Stacks would pull each bot to both).
    // Tags (sweep keys `<Kind>/<tag>`; mechanics_sweep.py key_tag reads the tag alone, so a live RunOut/<tag> and the
    // drill's Spread/<tag> or Zone/<tag> are judged alike).
    constexpr std::uint32_t kUlTagBlue = 1;             // RV2 heroic: the Blue Arc Lattice, Spread 7
    constexpr std::uint32_t kUlTagGold = 2;             // RV3 heroic: the Gold rune, 4 yd under every player
    constexpr std::uint32_t kUlTagRed = 3;              // RV4 heroic: the Red Recoil, 10 yd on Revelosh
    constexpr std::uint32_t kUlTagSpark = 4;            // RV8 heroic (row 2): a drifting Wild Spark, 3 yd
    constexpr std::uint32_t kUlTagCommand = 5;          // RV5: Command the Shaft not kicked (group)
    constexpr std::uint32_t kUlTagShaft = 6;            // RV6 / RV7: a Shaft arc nobody took (group), order by Static
    constexpr std::uint32_t kUlTagActive = 20;          // LD1 heroic (F11): the tank on the outgoing dwarf (OffSpot)
    constexpr std::uint32_t kUlTagGuard = 22;           // LD4: in Olaf's Guard at a Shield Bash pulse (Hit, 2 s latch)
    constexpr std::uint32_t kUlTagGuardFloor = 23;      // LD4: the Guard's swept floor, reported (LightsFloorTag)
    constexpr std::uint32_t kUlTagVolley = 24;          // LD2 heroic: Arrow Volley, two 5 yd circles
    constexpr std::uint32_t kUlTagLaps = 25;            // LD3 heroic: Headbutt Laps, a 3 yd lane through a player
    constexpr std::uint32_t kUlTagPlay = 26;            // LD5 heroic: a play call not kicked (group)
    constexpr std::uint32_t kUlTagBounce = 27;          // LD6 heroic: Shield Bounce, 8 yd round Olaf, three bursts
    constexpr std::uint32_t kUlTagOverTop = 28;         // LD7 heroic (§7 #11): the 6 yd shadow behind Olaf (Stack/28)
    constexpr std::uint32_t kUlTagOverTopHit = 29;      // LD7: the 60% outside the shadow, reported (Stack/28 judges)
    constexpr std::uint32_t kUlTagHammer = 40;          // IR2 heroic: a hammer its color did not fill (group)
    constexpr std::uint32_t kUlTagWrongColor = 41;      // IR2: the other color inside a hammer
    constexpr std::uint32_t kUlTagRune = 42;            // IR3 heroic: a carrier not in its own 4 yd rune (Stack/42)
    constexpr std::uint32_t kUlTagStone = 43;           // IR3: the stone hit outside the own rune, reported
    constexpr std::uint32_t kUlTagWrathOfLight = 44;    // IR5 heroic: Wrath of Light, an 8 yd spread
    constexpr std::uint32_t kUlTagConduit = 45;         // IR6 heroic: a DPS on the unmarked Conduit (OffSpot)
    // WP-G2, row 5: the Obsidian Sentinel (D4; OS2-OS6 heroic).
    constexpr std::uint32_t kUlTagExcavation = 60;      // OS2c / OS3c / OS4c: the Excavation hits (45%, Weakened)
    constexpr std::uint32_t kUlTagMarks = 61;           // Rubble, Pit and Trench: the lasting marks (8% a second)
    constexpr std::uint32_t kUlTagSlam = 62;            // OS2a / OS2b: the 15 yd Slam, the 6-20 yd donut
    constexpr std::uint32_t kUlTagSplinter = 63;        // OS3a: Splinter's 6 yd landing (Destruction)
    constexpr std::uint32_t kUlTagLance = 64;           // OS4a: the Glass Lance to the wall (Destruction)
    constexpr std::uint32_t kUlTagMirror = 65;          // OS6 heroic: an Obsidian Mirror, a line from a living shard
    constexpr std::uint32_t kUlTagReconstitute = 66;    // OS4b: Reconstitute not kicked (group)
    constexpr std::uint32_t kUlTagShard = 67;           // a DPS on a shard twin (OffSpot), reported
    // Row 6: the Ancient Stone Keeper (D5; AK1-AK3 heroic, ruling 36's veering gales; BM-U F33 / F34).
    constexpr std::uint32_t kUlTagGale = 70;            // AK1: a gale's first Hide (90%)
    constexpr std::uint32_t kUlTagVeer = 71;            // AK1b: a veering Hide, 90 degrees on and 3 s later (90%)
    constexpr std::uint32_t kUlTagStorm = 72;           // AK2: a Sand Storm sliding into a lee, then lasting (5%)
    constexpr std::uint32_t kUlTagScouring = 73;        // AK3: Scouring Sands, the 60 degree frontal
    // Row 7: Galgann Firehammer (D6; GF1-GF3 heroic; GalgannLogic.h kDrillTags names them).
    // Drill only: live a fuse is the kit's CrawlPickups touch Soak (MissedSoak Never), and a missed head shows as the
    // cave-in (81) and the shake (82, the live group failure, kUlLiveOnlyTags); the drill's crawl posts MissedSoak/80.
    constexpr std::uint32_t kUlTagFuse = 80;            // GF1: a fuse nobody snuffed (group: MissedSoak, drill only)
    constexpr std::uint32_t kUlTagCaveIn = 81;          // GF2: the 8 yd half circle at the charge (75%)
    constexpr std::uint32_t kUlTagShake = 82;           // GF2: everyone in the cave at a blow (live only, group)
    constexpr std::uint32_t kUlTagRubble = 83;          // GF2: Burning Rubble, lasting (20% a second)
    constexpr std::uint32_t kUlTagFirebomb = 84;        // GF3: a 5 yd firebomb (45%, Weakened)
    // Row 8: Grimlok (D7; GK1-GK6 heroic; BM-U F41).
    constexpr std::uint32_t kUlTagField = 90;           // GK1: a totem field, the tank's only (no damage), reported
    constexpr std::uint32_t kUlTagDrag = 91;            // GK1: the boss in a field (Saturated, OffSpot on the tank)
    constexpr std::uint32_t kUlTagMagmaThrow = 92;      // GK6: the Magma totem's 6 yd landing (45%, Weakened)
    constexpr std::uint32_t kUlTagMagma = 93;           // GK1: the Magma field (12% a second, everyone)
    constexpr std::uint32_t kUlTagWindfury = 94;        // GK1: the Windfury Stack, the ranged and the healer
    constexpr std::uint32_t kUlTagArc = 95;             // GK6: an arc between two living totems (15% a second)
    constexpr std::uint32_t kUlTagChainBolt = 96;       // GK3: Chain Bolt not kicked (group)
    constexpr std::uint32_t kUlTagChainSpread = 97;     // GK3: its 10 yd spread (25%, no Weakened: SP GK3)
    constexpr std::uint32_t kUlTagSpikes = 98;          // GK4: Earthen Spikes (45%, Weakened)
    constexpr std::uint32_t kUlTagBasilisk = 99;        // a DPS on the basilisk twin (OffSpot), reported
    // Row 9: the Stone Keepers (D8; SK0-SK6 heroic, the Restless Ring and its echoes). StoneKeepersLogic.h KeeperTags:
    // the awake Keeper's casts 100-102, a pedestal's (a sleeper's Restless Ring or a dead Keeper's echo alike) 104-106
    // by power; 107 (the Shell held) is reserved there and never posts (a pedestal's Shell raises the awake Keeper's).
    constexpr std::uint32_t kUlTagTrample = 100;        // SK1: Trample, 8 yd on the awake Keeper
    constexpr std::uint32_t kUlTagFaultLine = 101;      // SK2: Fault Line, 4 x 30 yd through a player
    constexpr std::uint32_t kUlTagBoulder = 102;        // SK3: Boulder, the 8 yd split Stack
    constexpr std::uint32_t kUlTagCoreBurst = 103;      // SK0: Core Burst, 8 yd on the corpse
    constexpr std::uint32_t kUlTagPedTrample = 104;     // SK5: a pedestal's Trample, 8 yd on the pedestal
    constexpr std::uint32_t kUlTagPedFaultLine = 105;   // SK5: a pedestal's Fault Line, from the pedestal
    constexpr std::uint32_t kUlTagPedBoulder = 106;     // SK5: a pedestal's Boulder, the 8 yd split Stack
    // Row 10: Archaedas heroic (D9; AR1-AR4, ruling 36).
    constexpr std::uint32_t kUlTagMarcher = 110;        // AR1: a marcher's lane on a chord (60%)
    constexpr std::uint32_t kUlTagShatter = 111;        // AR1b: a Shatterpoint where two lanes meet (70%)
    constexpr std::uint32_t kUlTagGuardian = 112;       // AR2: a Guardian's out-and-back whirl (25%)
    constexpr std::uint32_t kUlTagWarder = 113;         // AR3: a Vault Warder (75%)
    constexpr std::uint32_t kUlTagCrack = 114;          // AR3: a Warder's crack trail, 8 s (12% a second)
    constexpr std::uint32_t kUlTagTremor = 115;         // AR4: Tremor, 12 yd on him
    // Row 11: the Makers' Lights' load (D9H; HM2-HM4, ruling 37), reported. 121 / 122 are MakersLights' HammerSpec
    // soakTag / zoneTag for Archaedas (D9H sets them; Ironaya's 40 / 41 stay TagsFor's default).
    constexpr std::uint32_t kUlTagHmLane = 120;         // HM2: a colored marcher's lane on the other color (60%)
    constexpr std::uint32_t kUlTagHmHammer = 121;       // HM3: a hammer its color did not fill (MissedSoak)
    constexpr std::uint32_t kUlTagHmWrongColor = 122;   // HM3: the other color inside a hammer (45%, Weakened)
    constexpr std::uint32_t kUlTagHmWall = 123;         // HM4: the Wall of Stone, a segment of the other color (80%)
    constexpr std::uint32_t kUlLastTag = kUlTagHmWall;

    // Gated per spec run (gates the boss's heroic sign-off; §3.9 "Gates" column). Row 11 is reported only.
    constexpr std::uint32_t kUlBarTags[] = { 1, 2, 3, 4, 20, 22, 24, 25, 27, 28, 41, 42, 44, 45, 60, 61, 62, 63, 64,
        65, 70, 71, 72, 73, 81, 83, 84, 91, 92, 93, 94, 95, 97, 98, 100, 101, 102, 103, 104, 105, 106, 110, 111, 112,
        113, 114, 115 };
    // Group failures (kicks, soaks). 80 is the drill's missed fuse, 82 the live one (Galgann's shake).
    constexpr std::uint32_t kUlGroupTags[] = { 5, 6, 26, 40, 66, 80, 82, 96 };
    // Barred on the reference members too: every gated shape takes any member, the tank included (rule 17); the swap
    // and the drag judge the reference tank; the Windfury Stack the reference healer.
    constexpr std::uint32_t kUlReferenceTags[] = { 1, 2, 3, 4, 20, 22, 24, 25, 27, 28, 41, 42, 44, 45, 60, 61, 62, 63,
        64, 65, 70, 71, 72, 73, 81, 83, 84, 91, 92, 93, 94, 95, 97, 98, 100, 101, 102, 103, 104, 105, 106, 110, 111,
        112, 113, 114, 115 };
    // Reported: the Guard's floor, the shadow's outside hit and the stone (their Stacks judge the same failure); the
    // twins' kill-order judges (the shard, the basilisk: an add the DPS leave alone in the drill); the fields' tank
    // contact (the drag judges it); the hard mode's load (row 11); the live-only hits the drill does not model (the
    // Dust Devil's tick, Scouring's tank share, the snuffer's burn, Choking Smoke).
    constexpr std::uint32_t kUlReportedTags[] = { 23, 29, 43, 67, 74, 75, 85, 86, 90, 99, 120, 121, 122, 123 };
    // Listed above for the live clears but never posted by the drill (the boss Logic headers' tags the drill does not
    // model): the Ancient Stone Keeper's 74 and 75, Galgann's shake 82 (the drill's group failure is 80) and 85, 86.
    constexpr std::uint32_t kUlLiveOnlyTags[] = { 74, 75, 82, 85, 86 };
    // Lingering zones (no Weakened, SP's penalty column): the Sentinel's marks, the storms, the rubble, the Magma
    // fields and the arcs, the Guardians and the Warders' cracks.
    constexpr std::uint32_t kUlLingeringTags[] = { 61, 72, 83, 93, 95, 112, 114 };
    // Hits under 50% with no Weakened besides the lingering zones (SP's penalty column "None"): Chain Bolt's spread
    // (GK3; live FinishChain clears weakened, boss_grimlok_rework.cpp, "Weakened only on the spikes and the heroic
    // landing").
    constexpr std::uint32_t kUlNoWeakTags[] = { 97 };

    // Which boss WP each tag gates (§3.9 rows: D1 rows 1-2, D2 row 3, D3 row 4, D4-D7 rows 5-8, D8 row 9, D9 row 10,
    // D9H row 11 reported).
    inline char const* UlGateOf(std::uint32_t tag)
    {
        return tag < 20 ? "D1" : tag < 40 ? "D2" : tag < 60 ? "D3" : tag < 70 ? "D4" : tag < 80 ? "D5"
            : tag < 90 ? "D6" : tag < 100 ? "D7" : tag < 110 ? "D8" : tag < 120 ? "D9" : "D9H";
    }

    constexpr std::uint32_t kUlCycleMs = 60000;
    constexpr std::uint32_t kUlPlannedCycles = 9;       // cycle=<k>/9: one boss a cycle
    constexpr std::uint32_t kUlCycles = 9;              // 540 s: the sweep runs uldaman-shapes:9 --duration 540
    // Revelosh (D1; SP RV2-RV8, ruling 36).
    constexpr std::uint32_t kUlSurgeMs = 3000;          // RV2-RV4: the Shaft's 3 s cast, registered at its start
    constexpr std::uint32_t kUlSurgeEveryMs = 14000;    // heroic
    constexpr float kUlBlueYd = 7.f;
    constexpr float kUlGoldYd = 4.f;
    constexpr float kUlRedYd = 10.f;
    constexpr std::uint32_t kUlCommandMs = 3000;        // RV5 (205012, the 3 s drill cast)
    constexpr float kUlShaftYd = 10.f;                  // RV6: the Soak round the Shaft
    constexpr float kUlShaftOffYd = 12.f;               // RV6: the knockback puts it 12 yd off
    constexpr std::uint32_t kUlShaftArcs = 6;           // RV6: about 6 arcs a plant (13 s)
    constexpr std::uint32_t kUlShaftArcMs = 1500;       // each arc's warning
    constexpr std::uint32_t kUlShaftEveryMs = 2000;     // RV6: an arc every 2 s
    constexpr std::uint32_t kUlStaticCap = 3;           // RV7: capStacks 3
    constexpr float kUlSparkYd = 3.f;                   // RV8: 3 yd round each spark (a 6 yd projectile body)
    constexpr float kUlSparkSpeedYdS = 2.5f;            // RV8: about walk speed
    constexpr std::uint32_t kUlSparkBacklog = 25;       // row 2: 25-40 live; the cycle starts with 25 and adds 6
    constexpr std::uint32_t kUlSparkMin = 25;
    constexpr std::uint32_t kUlSparkMax = 40;
    // The Lost Dwarves (D2; SP LD1-LD7, §7 #11, §10).
    constexpr std::uint32_t kUlSwapMs = 15000;          // LD1 heroic
    constexpr std::uint32_t kUlSwapGraceMs = 3000;
    constexpr float kUlGuardDeg = 120.f;                // LD4: 120 degrees, 10 yd
    constexpr float kUlGuardYd = 10.f;
    constexpr std::uint32_t kUlGuardTurnEveryMs = 8000; // LD4: turns every 8 s ...
    constexpr std::uint32_t kUlGuardTurnMs = 2000;      // ... in 2 s
    constexpr std::uint32_t kUlGuardPulseMs = 2000;     // LD4: Shield Bash every 2 s inside (the Spotted latch)
    constexpr float kUlOlafLeftYd = -6.f;               // Olaf beside the active dwarf (6 yd to its right)
    constexpr float kUlEricLeftYd = 8.f;                // Eric's laps start 8 yd to the active dwarf's left
    constexpr float kUlVolleyYd = 5.f;
    constexpr float kUlLapsWidthYd = 3.f;
    constexpr float kUlLapsYd = 30.f;                   // through a player to the wall (§7 #26 (b): 10+ yd)
    constexpr float kUlBounceYd = 8.f;
    constexpr std::uint32_t kUlBounces = 3;
    constexpr float kUlShadowYd = 6.f;                  // §7 #11: a 6 yd disc 5 yd behind Olaf
    constexpr float kUlShadowBehindYd = 5.f;
    // Ironaya (D3; SP IR1-IR6, §7 #13 B, ruling 36).
    constexpr std::uint32_t kUlHolyLow = 1;             // Marked (drill) stacks: Holy 1-2, Arcane 3-4
    constexpr std::uint32_t kUlHolyHigh = 2;
    constexpr std::uint32_t kUlArcaneLow = 3;
    constexpr std::uint32_t kUlArcaneHigh = 4;
    constexpr std::uint32_t kUlHoly = 2;                // IR1: split 2 and 3
    constexpr std::uint32_t kUlArcane = 3;
    constexpr float kUlHammerYd = 8.f;
    constexpr std::uint32_t kUlHammerMs = 3000;
    constexpr float kUlRuneYd = 4.f;                    // IR3 heroic
    constexpr std::uint32_t kUlJudgmentFallsMs = 3000;
    constexpr std::uint32_t kUlChannelMs = 12000;
    constexpr float kUlRuneAheadYd = 6.6f;              // the runes 5 yd from each pillar toward the chamber's middle
    constexpr float kUlRuneLeftYd = 5.f;                // (appendix D), squared: Holy on one diagonal, Arcane the other
    constexpr float kUlWrathOfLightYd = 8.f;
    constexpr float kUlConduitYd = 12.f;                // IR6: 12 yd from her
    // The Obsidian Sentinel (D4; SP OS1-OS6 heroic).
    constexpr std::uint32_t kUlDirectiveMs = 20000;     // OS1 heroic: a directive every 20 s ...
    constexpr std::uint32_t kUlDirectiveCastsMs[] = { 3000, 9000, 15000 };     // ... casting at +3, +9 and +15 s
    constexpr float kUlSlamYd = 15.f;                   // OS2a
    constexpr float kUlDonutInnerYd = 6.f;              // OS2b: 6 to 20 yd
    constexpr float kUlDonutOuterYd = 20.f;
    constexpr float kUlRubbleYd = 6.f;                  // OS2c
    constexpr float kUlPitYd = 5.f;                     // OS3c
    constexpr float kUlLanceWidthYd = 5.f;              // OS4a (Excavation's Trench lance 4 yd)
    constexpr float kUlTrenchWidthYd = 4.f;
    // Row 6: the Ancient Stone Keeper (D5; SP AK1-AK3 heroic, ruling 36; handoff §3.8: six pillars, a point source
    // 1 yd inside each side's middle, 21-24 yd from the hall's middle).
    constexpr std::uint32_t kUlGaleMs = 5000;           // AK1: the 5 s channel
    constexpr std::uint32_t kUlVeerMs = 3000;           // AK1b: each veer 3 s after the last
    constexpr std::uint32_t kUlPillars = 6;
    constexpr float kUlStormYd = 5.f;                   // AK2: 5 yd, drifting downwind at 2 yd/s
    constexpr float kUlStormDriftYdS = 2.f;
    // Row 7: Galgann (D6; SP GF1-GF3 heroic; §7 #21: the charges 12-17 yd from the middle).
    constexpr float kUlFuseSpeedYdS = 4.f;              // GF1 heroic
    constexpr float kUlChargeYd = 16.f;
    constexpr float kUlCaveInYd = 8.f;                  // GF2: an 8 yd half circle
    constexpr float kUlFirebombYd = 5.f;                // GF3 (five heroic: one under every member)
    // Row 8: Grimlok (D7; SP GK1-GK6 heroic).
    constexpr float kUlFieldYd = 8.f;                   // GK1
    constexpr float kUlMagmaYd = 6.f;                   // GK6 heroic: the Magma field and landing
    constexpr std::uint32_t kUlTotemMs = 36000;         // heroic totems last 36 s
    constexpr std::uint32_t kUlPlantEveryMs = 18000;    // heroic plants every 18 s
    constexpr float kUlArcWidthYd = 2.f;                // GK6: a 2 yd arc
    constexpr std::uint32_t kUlMaxArcs = 6;             // four totems
    // Row 9: the Stone Keepers (D8; SP SK0-SK6 heroic; §3.8: the Keepers 14 yd from the altar).
    constexpr float kUlKeeperRingYd = 14.f;
    constexpr float kUlTrampleYd = 8.f;
    constexpr float kUlFaultLineYd = 30.f;
    constexpr float kUlBoulderYd = 8.f;
    constexpr float kUlCoreBurstYd = 8.f;
    // Row 10: Archaedas (D9; SP AR1-AR4 heroic; §3.8: the statues on a ring of 31, Guardians 17-18.5, Warders 31-33).
    constexpr float kUlRingYd = 31.f;
    constexpr float kUlMarchYdS = 4.f;                  // AR1: 4 yd/s on a chord, the lane drawn 3 s
    constexpr std::uint32_t kUlLaneDrawMs = 3000;
    constexpr std::uint32_t kUlMarchers = 9;            // row 10: nine lanes (three wakes of three)
    constexpr float kUlShatterYd = 10.f;                // AR1b
    constexpr std::uint32_t kUlGuardians = 6;
    constexpr std::uint32_t kUlWarders = 4;
    constexpr float kUlWarderYdS = 2.f;                 // AR3: 2 yd/s, an 8 s crack behind
    constexpr std::uint32_t kUlCrackMs = 8000;
    constexpr float kUlTremorYd = 12.f;
    // Row 11: the Makers' Lights' load (D9H; ruling 37 as F-2e built it: twice heroic's count, 6, 8, 10, 12 and 14 a
    // wake from the pull to 20%). The row runs the pull's wake of six, then the 20% wake of fourteen between the walls
    // (the busiest stretch: 14 marchers with the Wall of Stone from 25%).
    constexpr std::uint32_t kUlHmWakes[] = { 6, 14 };
    constexpr std::uint32_t kUlHmLanes = 20;
    constexpr std::uint32_t kUlWallEveryMs = 8000;      // HM4: a wall every 8 s
    constexpr float kUlWallYd = 70.f;                   // HM4: 70 yd across, over after 70 yd (Tune::kWallWidthYd)
    constexpr float kUlWallSegmentYd = 4.f;             // HM4: 4 yd Holy and Arcane pieces (Tune::kWallSegmentYd)
    constexpr float kUlWallYdS = 10.f;                  // HM4: 10 yd/s (Tune::kWallSpeed)

    // ---- the rows (the drill entry below) ----
    // Cycle 0 (0/9): Revelosh heroic: 25 drifting sparks from the start, surges (Blue; Gold and Red; all three after a
    // missed Command) with a spark per color fired at each surge's end, two Commands to kick, one Grounded Shaft of six
    // ordered 2 s arcs 12 yd off with Static capped at 3. Cycle 1 (1/9): the Lost Dwarves heroic: the active unit
    // swapping every 15 s (the tank follows), Olaf's Guard beside it turning every 8 s toward the most players,
    // Volleys, Laps, two play calls, Shield Bounce and Over the Top. Cycle 2 (2/9): Ironaya heroic: colors by Marked
    // stacks (tank Arcane, healer Holy), hammers (one, then both colors), Wrath of Light, Judgment's four runes by
    // carrier sets with the stone outside, the unmarked Conduit for the channel.
    // WP-G2. Cycle 3 (3/9): the Obsidian Sentinel heroic, three 20 s directives from Excavation (its Rubble, Pit and
    // Trench all cancelled at the switch to Destruction, 19.5 s), Destruction (Slam, Splinter, a second shard, the
    // Lance with two Obsidian Mirrors from the living shards) and Preservation (the donut, Reconstitute to kick); a
    // shard left from an earlier Destruction stands from the start, so the Excavation Lance has one mirror. Cycle 4
    // (4/9): the Ancient Stone Keeper heroic, three gales of two, three and four Hides from point sources 90 degrees
    // apart, 3 s apart, round six pillars (BM-U: taken in turn, re-placed when a storm comes), two storms sliding into
    // the first source's lees during the first and the last gale, Scouring Sands between gales. Cycle 5 (5/9): Galgann
    // heroic, an Amplify Flames carrier kept off the fuses, fuses crawling at 4 yd/s to four charges (one, then two
    // at once) with the cave-in half circle at each, a charge's Burning Rubble from the start, firebombs under
    // everyone.
    // Cycle 6 (6/9): Grimlok heroic, the stand-in following its tank's drag out of tank-only fields, the basilisk twin
    // beside it, the Windfury Stack for the ranged and the healer, two Magma throws and fields, the arcs between four
    // totems (six at once), Chain Bolt kicks with their spread, Earthen Spikes. Cycle 7 (7/9): the Stone Keepers
    // heroic, the awake Keeper and two heirs on the stand-in (+15% per core), Core Bursts on the corpse, the Restless
    // Ring from the sleepers' pedestals and the echoes from the dead Keepers' pedestals. Cycle 8 (8/9): Archaedas
    // heroic (nine marchers in three wakes on chords of the 31 yd ring, a Shatterpoint timed to each wake's crossing,
    // six Guardians out and back on the star chords, four Warders with their crack trails, Tremor), then the Makers'
    // Lights' load, reported: colors, twenty colored lanes (wakes of 6 and 14), two hammers, and two Walls of Stone as
    // live (two fronts on one cut of 4 yd two-colored pieces).

    // ---- T1 world bosses shapes (T1 world bosses build §3.9, WP-G1, drills `world-bosses-shapes` and
    // `world-bosses-shapes-10`) --------------------------------------------------------------------------------------
    // Two open-world raid bosses, Azuregos (W1) and Lord Kazzak (W2), tuned at 20 players: the drill runs at
    // `--group 20` (2 tanks, 4 healers, 14 DPS; SimMechanicsConfig), and its counts are the 20-player ones (1 per
    // 10 = 2, 1 per 5 = 4; Manastorms at the 40-player 4 in cycle 1 for "2 to 8" live storms).
    // `world-bosses-shapes-10` is the one `--group 10` pass for the counts (1 per 10 = 1, 1 per 5 = 2). A drill cannot
    // read the raid count, so each drill's counts are fixed to its group size: never run one at the other's size
    // (DRILL_BARS "groups"). Every step ends inside its cycle (drill_test), so a storm wave follows only the first
    // Vacuum of a cycle (the second's waves would outlive it).
    // Tags: src/WorldBossesDrillTags.h, shared with the boss Logic headers. §3.9 rows built here: 1 (the baseline at 20
    // bots; the run itself is the health check), 2 (the Vacuum ring, then one answer, never twice running), 3
    // (storms and Living Bombs in a crowd), 4 (the overloaded kick rotation), 6 (the shuffle), 7 (the fel rifts and the
    // Immolation zone of an off-tanked infernal). Not in these drills (WP-G1 report): row 5 (one-stack taunt swaps) and
    // row 8 (hold magic damage under a reflect) need descriptor presets (MechanicDescriptorPresets.h); row 7's walking
    // shades and kill order need descriptor adds; row 9 (the count growing mid-fight) and row 10 (bystanders not in the
    // raid) cannot be built from a fixed sim group (mod-dungeon-bosses host tests, SIM-K, the playtest).
    // Stand-ins (a drill cannot teleport or read auras by spell): the Vacuum is an 8 yd Stack on the stand-in with a
    // 4 s warning, so the raid stands in the ring when the answer starts (reported: the live Vacuum moves players, it
    // has no failure); Mark of Kazzak's carriers, the Twisted Reflection bearers and the Brand bearers are Marked
    // (drill) stack values (Brand bearers 1 and 2, Reflection 3, Mark 4), so Brand's eligibility band 0-2 is §7 #10's
    // exclusion of the Mark and Reflection bearers (BM-W's exclude= key reads spells, and every role here is one
    // spell); Legion's Scar lasts 1 s past a Brand and never meets the next one (20 s), so it needs no band.
    // The Brand is a Soak of 8 on its bearer with need=4 (fewer inside: KZ6's clock penalty, a group failure), not a
    // Stack: two Stacks of one eligibility fail every eligible player outside either of them (MissedStack,
    // Registry::JudgeStackSoak), so a split onto two bearers cannot pass as Stacks (WP-G1 report, open issue 1).
    constexpr std::uint32_t kWbCycleMs = 60000;
    constexpr std::uint32_t kWbCycles = 4;              // 240 s: world-bosses-shapes:4 --duration 240 --group 20
    constexpr std::uint32_t kWb10Cycles = 2;            // 120 s: world-bosses-shapes-10:2 --duration 120 --group 10
    constexpr std::uint32_t kWbGroup = 20;
    constexpr std::uint32_t kWb10Group = 10;
    // Counts (§3.6: round(N / k), minimum 1).
    constexpr std::uint32_t kWbPer10At20 = 2;           // Manastorm, Living Bomb, Brand, rifts at 20
    constexpr std::uint32_t kWbPer5At20 = 4;            // Mark of Kazzak, Twisted Reflection at 20
    constexpr std::uint32_t kWbPer10At40 = 4;           // Manastorm at 40 (cycle 1: up to 8 live storms)
    constexpr std::uint32_t kWbPer10At10 = 1;
    constexpr std::uint32_t kWbPer5At10 = 2;
    // Azuregos (§3.7.1).
    constexpr std::uint32_t kWbVacuumEveryMs = 30000;   // AZ1: every 30 s (cycle 1's second at 31 s, after the Blasts)
    constexpr float kWbRingYd = 8.f;                    // AZ1: the ring 3-8 yd from him
    constexpr std::uint32_t kWbRingWarnMs = 4000;       // the Stack stand-in: from 30 yd at run speed
    constexpr std::uint32_t kWbAnswerDelayMs = 500;     // the answer bar starts 0.5 s after the landing
    constexpr std::uint32_t kWbAnswerMs = 3000;         // AZ2-AZ4: 3 s bars
    constexpr float kWbBreathYd = 30.f;                 // AZ2: Cone(me, 120, 30)
    constexpr float kWbBreathDeg = 120.f;
    constexpr float kWbNovaYd = 15.f;                   // AZ3: Circle(me, 15)
    constexpr float kWbImplosionInnerYd = 10.f;         // AZ4: Donut(me, 10, 50), ratio 0.20 (§7 #22)
    constexpr float kWbImplosionOuterYd = 50.f;
    constexpr float kWbStormYd = 8.f;                   // AZ5: 8 yd, 2 s marker, 20 s, 10% a second
    constexpr std::uint32_t kWbStormWarnMs = 2000;
    constexpr std::uint32_t kWbStormMs = 20000;
    constexpr std::uint32_t kWbStormWavesMs[] = { 10000, 22000 };      // AZ5: 10 and 22 s after the Vacuum
    constexpr float kWbBombYd = 10.f;                   // AZ9: RunOut(10), 6 s fuse
    constexpr std::uint32_t kWbBombFuseMs = 6000;
    constexpr std::uint32_t kWbBombAfterMs[] = { 8000, 18000 };        // AZ9: 8 and 18 s after the Fire answer lands
    constexpr std::uint32_t kWbBlastMs = 2000;          // AZ10: a 2 s cast (205010, the drill's 2.0 s kickable)
    constexpr std::uint32_t kWbBlastEveryMs = 3000;     // a restart 1 s after each stop, kicked late in the bar
    constexpr std::uint32_t kWbBlasts = 8;              // cycle 1: 8 casts from the Arcane answer to the next Vacuum
    constexpr std::uint32_t kWb10Blasts = 7;            // world-bosses-shapes-10 cycle 0: 7 casts to the cycle's end
    // Lord Kazzak (§3.7.2).
    constexpr std::uint32_t kWbMarkEveryMs = 20000;     // KZ5: from 0:10 every 20 s (waves at 9.5, 29.5, 49.5 s)
    constexpr float kWbMarkYd = 10.f;                   // KZ5: RunOut(10), 8 s fuse, others 50%
    constexpr std::uint32_t kWbMarkFuseMs = 8000;
    constexpr float kWbBrandYd = 8.f;                   // KZ6: 8 yd on the bearer, with the Mark
    constexpr std::uint32_t kWbBrandNeed = 3;           // KZ6: 3 others (bearer excluded); fewer costs 5 s of the clock
    constexpr std::uint32_t kWbBrandStacks = 1;         // Marked (drill) stack values: Brand bearers 1 (the tank) and 2
    constexpr std::uint32_t kWbReflectionStacks = 3;    // Twisted Reflection bearers
    constexpr std::uint32_t kWbMarkStacks = 4;          // Mark of Kazzak carriers
    constexpr float kWbRiftYd = 25.f;                   // KZ9: rifts 25 yd out, the infernal lands 5 s later
    constexpr float kWbInfernalYd = 8.f;                // KZ9: Circle(point, 8) 50%
    constexpr std::uint32_t kWbRiftMs = 5000;
    constexpr float kWbImmolationYd = 8.f;              // KZ10: 10% every 2 s within 8 yd, ranged and healers (§7 #11)
    constexpr std::uint32_t kWbImmolationTickMs = 2000;

    // Gated per spec run. Every gated shape takes any member, the tank included (rule 16), except Frost Breath (the
    // tank is the frontal's victim) and the Mark and the Bomb (never the current tank): all barred on the reference
    // members too.
    constexpr std::uint32_t kWbBarTags[] = { 1, 2, 11, 12, 13, 14, 15, 50, 52, 53 };
    constexpr std::uint32_t kWbReferenceTags[] = { 1, 2, 11, 12, 13, 14, 15, 50, 52, 53 };
    // Group failures: an Arcane Blast nobody stopped, a Brand with fewer than three others inside (MissedSoak).
    constexpr std::uint32_t kWbGroupTags[] = { 16, 51 };
    // Reported: the Vacuum's ring Stack (live, the Vacuum moves the players itself).
    constexpr std::uint32_t kWbReportedTags[] = { 10 };
    // The 10-player pass: no Frost Breath and no baseline.
    constexpr std::uint32_t kWb10BarTags[] = { 12, 13, 14, 15, 50, 52, 53 };
    constexpr std::uint32_t kWb10ReferenceTags[] = { 12, 13, 14, 15, 50, 52, 53 };
    constexpr std::uint32_t kWb10GroupTags[] = { 16, 51 };
    constexpr std::uint32_t kWb10ReportedTags[] = { 10 };

    // Which boss WP each tag gates (§3.9 Gates: rows 1-4 W1, rows 6-7 W2; the baseline gates both).
    inline char const* WbGateOf(std::uint32_t tag)
    {
        return tag < kWbFirstAzuregosTag ? "W1+W2" : tag < kWbFirstKazzakTag ? "W1" : "W2";
    }

    // ---- the rows (the drill entries below) ----
    // world-bosses-shapes, cycle 0 (0/4): Azuregos, the Fire answer with two storms per wave (the 20-player count) and
    // two Living Bombs among them 8 and 18 s after the Fire answer lands (W1 Q7), then the Frost answer. Cycle 1
    // (1/4): the Arcane answer with eight Arcane Blasts to kick until the next Vacuum and four storms per wave (the
    // 40-player count, eight live at 24-32 s), then the Frost answer. Answers never twice running: Fire, Frost,
    // Arcane, Frost.
    // Cycle 2 (2/4): the baseline spread and circle, then Lord Kazzak's shuffle at 9.5, 29.5 and 49.5 s: the tank and
    // one more Brand bearer, four Reflection bearers and four Mark carriers; the Marks run out 10 yd and three of the
    // rest join each Brand Soak. Cycle 3 (3/4): two Frenzies' rifts, two landings each 25 yd out 5.5 s apart
    // (at=prev reads the last landing) and an Immolation zone on each landing for the ranged and the healers.
    // world-bosses-shapes-10, cycle 0 (0/2): Azuregos at 10: the Fire answer with one storm per wave and one Living
    // Bomb twice, then the Arcane answer with seven Blasts. Cycle 1 (1/2): Kazzak at 10: one rift per Frenzy, and one
    // Brand bearer (the tank), two Reflection bearers and two Mark carriers every 20 s.

    // ---- Zul'Gurub shapes (Zul'Gurub build §3.9, WP-G1, drills `zul-gurub-shapes` and `zul-gurub-shapes-10`) -------
    // The wave 1 rows (G1) of a 20-player raid (2 tanks, 4 healers, 14 DPS; SimMechanicsConfig at `--group 20`), on
    // BM-Z1's Quiet and ZoneSet kinds and BM-Z2's Search and Screen kinds; `zul-gurub-shapes-10` is the same four
    // cycles at the 10-player counts (`--group 10`). A drill cannot read the raid count, so each drill's counts are
    // fixed to its group size (DRILL_BARS "groups"); `--jobs 1` at g20 (run-sim.sh serializes g15+, LESSONS Z23).
    // Tags: src/ZulGurubDrillTags.h, shared with the boss Logic headers (LESSONS Z18). §3.9 rows built here:
    // - cycle 0: row 1 (the baseline at 20 bots: a spread and a circle; the run itself is the health check) and row 2
    //   (Quiet windows: the Shriek, no cast running at the end of a 2.5 s warning, whole room, JK2 and HK9 on their
    //   live tags; the Gaze, 6 s of NoAttack AllowMove on 1 per 10 after a 3 s warning, MK5);
    // - cycle 1: row 3 (three hunts: a Mark, the room's 50 by 55 yd cover grid swept by everyone else for 15 s, then
    //   one of the three strikes on the Mark: Ravage a Stack of 8 (as live D5), Scatter the Herd a RunOut of 10,
    //   Pounce an 8 yd lane through the Mark and 10 yd past it);
    // - cycle 2: row 4 (the screen: 1 per 4 nearest the Mark ring it at 4 yd while prowler stand-ins, hunt chasers
    //   with a 3 yd catch at a walk, come for it one after another and move it);
    // - cycle 3: row 12 (the egg ring, 31 eggs of 3 yd 4 yd apart on a 20 yd ring, 1 loose egg per 2 inside it, and
    //   the nest's Poison Shock Spreads of 10 on 1 per 5, ML18-ML19; then one ZoneSet of 390 fire patches of 6 yd,
    //   14 yd apart, JK5's hard mode peak at 40, with Spreads of 6 among them: the bots plan with the nearest
    //   BossMechanics.Bots.ZoneSetMaxCircles (24) circles, the planning risk BM-Z1 left to this row).
    // Not in these drills (STAGE-G1 report): row 8, the three-way kill together, is the program drill
    // `zul-gurub-together` (MechanicDescriptorDrills.h; `describe ... together=`: Mechanic::AddKillTogether on the
    // drill adds, judged by its watcher); row 10, the moving vehicle with a seated player, needs a vehicle and a seat
    // (mod-dungeon-bosses kit, KT-R): its host tests, D3's clears and the playtest cover it.
    // Stand-ins: the Mark is Marked (drill) 1 stack; the hunt's strike shows 7 s after the vanish (BM-Z2's hunt model:
    // found after p95 6.0 s at 19 searchers) and lands at 15 s as live; the prowlers are hunt chasers (no health, not
    // killed), so the screen moves with a Mark that steps away from them; the eggs deal 10% a tick (live, a hatch).
    // Row 3's hunt posts D5's live Search/291; its strikes and row 4 keep G1's stand-in tags 206-209 (live, D5's
    // strike shapes are telegraph only and its prowlers are adds; STAGE-D5 report).
    constexpr std::uint32_t kZgCycleMs = 60000;
    constexpr std::uint32_t kZgCycles = 4;              // 240 s: zul-gurub-shapes:4 --duration 240 --group 20
    constexpr std::uint32_t kZg10Cycles = 4;            // 240 s: zul-gurub-shapes-10:4 --duration 240 --group 10
    constexpr std::uint32_t kZgGroup = 20;
    constexpr std::uint32_t kZg10Group = 10;
    // Counts (§3.6: round(N / k), minimum 1; 2.5 rounds up).
    constexpr std::uint32_t kZgPer10At20 = 2;           // the Gaze's watched players
    constexpr std::uint32_t kZgPer5At20 = 4;            // the nest's Poison Shock Spreads (ML19)
    constexpr std::uint32_t kZgPer4At20 = 5;            // the screen holders, the first prowler wave
    constexpr std::uint32_t kZgPer2At20 = 10;           // loose eggs (ML18)
    constexpr std::uint32_t kZgPer10At10 = 1;
    constexpr std::uint32_t kZgPer5At10 = 2;
    constexpr std::uint32_t kZgPer4At10 = 3;            // BM-Z2 Q2: at least 3 screen holders
    constexpr std::uint32_t kZgPer2At10 = 5;
    // Row 2 (JK2, HK9, MK5).
    constexpr std::uint32_t kZgShriekWarnMs = 2500;     // JK2: a 2.5 s bar, the window at its end (0 s long, as live)
    constexpr std::uint32_t kZgGazeWarnMs = 3000;       // MK5: the 2 s cast and 1 s of grace
    constexpr std::uint32_t kZgGazeWindowMs = 6000;     // MK5: 6 s of NoAttack AllowMove
    // Row 3 (AR1-AR5).
    constexpr std::uint32_t kZgHuntMs = 15000;          // AR2: the strike lands 15 s after the vanish
    constexpr std::uint32_t kZgStrikeShownMs = 7000;    // the strike's marker from 7 s (the find, p95 6.0 s at g20)
    constexpr float kZgRoomWidthYd = 50.f;              // §3.9 row 3: a 50 by 55 yd room (the search's defaults)
    constexpr float kZgRoomLengthYd = 55.f;
    constexpr float kZgFindYd = 8.f;                    // AR2: found within 8 yd
    constexpr float kZgRavageYd = 8.f;                  // AR3: Stack 8 on the Mark
    constexpr float kZgScatterYd = 10.f;                // AR4: RunOut 10 on the Mark, 60%
    constexpr float kZgPounceWidthYd = 8.f;             // AR5: from her through the Mark and 10 yd past, 8 yd wide
    constexpr float kZgPouncePastYd = 10.f;
    // Row 4 (AR6).
    constexpr float kZgScreenYd = 4.f;                  // AR6: the ring 4 yd from the Mark
    constexpr std::uint32_t kZgScreenMs = 28000;        // one Mark's screen, half a cycle
    constexpr float kZgSeenYd = 3.f;                    // AR6: a prowler is seen within 3 yd (the chaser's catch)
    constexpr float kZgProwlerRate = 0.5f;              // AR6: at a walk (half run speed)
    constexpr std::uint32_t kZgProwlerMs = 6000;        // each chaser's chase
    // Row 12 (ML18, ML19, JK5 hard mode).
    constexpr float kZgEggRingYd = 20.f;                // ML18: the ring at 20 yd, an egg every 4 yd
    constexpr float kZgEggApartYd = 4.f;
    constexpr std::uint32_t kZgEggRingCount = 31;       // round(2 pi 20 / 4)
    constexpr float kZgEggYd = 3.f;                     // ML18: a player within 3 yd hatches an egg
    constexpr float kZgLooseEggRingYd = 12.f;           // the loose eggs: evenly on a ring inside the egg ring
    constexpr float kZgNestSpreadYd = 10.f;             // ML19: Spread 10, 25%
    constexpr std::uint32_t kZgFieldCircles = 390;      // JK5 hard mode: the peak at 40 (§7 #3 A, VR flag 6)
    constexpr std::uint32_t kZg10FieldCircles = 98;     // the 20-player peak 195, halved
    constexpr float kZgFireYd = 6.f;                    // JK5: 6 yd patches, 20% a second
    constexpr float kZgFireApartYd = 14.f;              // a 3.9 yd pocket at each cell's center, 2 yd lanes
    constexpr std::uint32_t kZgLastingMs = 26000;       // the egg ring and the field last half a cycle

    // Gated per spec run. Every gated shape takes any member, the tank included (rule 16), except the strikes on
    // the Mark (the Mark is exempt or the carrier) and the Gaze (its watched players): all barred on the reference
    // members too.
    constexpr std::uint32_t kZgBarTags[] = { 200, 201, 204, 206, 207, 208, 209, 211, 214, 255, 267, 314, 408 };
    constexpr std::uint32_t kZgReferenceTags[] = { 200, 201, 204, 206, 207, 208, 209, 211, 214, 255, 267, 314, 408 };
    // Group failures: a hunt's hidden point not found (Search NotFound, D5's live tag).
    constexpr std::uint32_t kZgGroupTags[] = { 291 };
    // Reported: the live tags no G1 row posts (each boss WP's own shapes; a drill row or a live sweep gates them). The
    // wave 2 bosses' (D5H-D10) joined with G2; those G2's rows post (323, 355, 371, 375, 396) are gated by its drills.
    // D10H's live 410, 411 and 424 joined in W2-SETUP; Jeklik's landing gather 228 in BR-VJ.
    constexpr std::uint32_t kZgReportedTags[] = { 212, 219, 221, 228, 232, 233, 234, 237, 238, 241, 242, 245, 246,
        247, 248, 253, 258, 260, 265, 270, 273, 275, 280, 281, 284, 287, 288, 289, 292, 293, 294, 295, 299, 300, 301,
        305, 308, 309, 315, 316, 321, 323, 324, 325, 330, 333, 334, 336, 338, 339, 340, 345, 346, 351, 353, 355, 358,
        359, 361, 362, 367, 369, 371, 372, 374, 375, 376, 394, 396, 398, 410, 411, 424 };
    // The 10-player pass: no baseline.
    constexpr std::uint32_t kZg10BarTags[] = { 204, 206, 207, 208, 209, 211, 214, 255, 267, 314, 408 };
    constexpr std::uint32_t kZg10ReferenceTags[] = { 204, 206, 207, 208, 209, 211, 214, 255, 267, 314, 408 };
    constexpr std::uint32_t kZg10GroupTags[] = { 291 };
    constexpr std::uint32_t kZg10ReportedTags[] = { 212, 219, 221, 228, 232, 233, 234, 237, 238, 241, 242, 245, 246,
        247, 248, 253, 258, 260, 265, 270, 273, 275, 280, 281, 284, 287, 288, 289, 292, 293, 294, 295, 299, 300, 301,
        305, 308, 309, 315, 316, 321, 323, 324, 325, 330, 333, 334, 336, 338, 339, 340, 345, 346, 351, 353, 355, 358,
        359, 361, 362, 367, 369, 371, 372, 374, 375, 376, 394, 396, 398, 410, 411, 424 };

    // Which boss WP's heroic sign-off a tag gates (§3.9 Gates; the baseline gates all).
    inline char const* ZgGateOf(std::uint32_t tag)
    {
        if (tag == kZgTagBaseSpread || tag == kZgTagBaseCircle)
            return "all";
        if (tag == kZgTagPledge)
            return "D10";           // G2 row 15: HK5 (rows 5 and 6 post D10's live 396)
        if (tag == kZgTagGhostCatch)
            return "D6";            // G2 row 14: MK14
        if (tag == kZgTagFloe)
            return "D7";            // G2 row 13: GZ10
        if (tag >= kZgTagShroud - 3 && tag < kZgFirstMandokirTag)
            return "D5H";           // AR13-AR18
        if (tag == kZgTagTogether || tag == kZgTagTogetherSpread)
            return "D4+D10H";       // row 8: TK1, HK16
        if (tag == kZgTagVehicle)
            return "D3+D10H";       // row 10: ML2-ML3, HK14
        if (tag == kZgTagSpreadOnEggs)
            return "D1H";           // row 12: JK5 hard mode
        // F-b (R-FW n3): the hard modes' own live tags gate their hard-mode WP, not the boss's.
        if (tag == kZgTagAcidSplash || tag == kZgTagBlessing || tag == kZgTagBlessingOut)
            return "D2H";           // VX12, VX13
        if (tag == kZgTagMarliPark || tag == kZgTagEggs)
            return "D3H";           // ML16, ML18
        if (tag == kZgTagScentOfBlood || tag == kZgTagBloodletting)
            return "D4H";           // TK19, TK20
        if (tag == kZgTagHireekShriek || tag == kZgTagHakkarDive || tag == kZgTagHakkarWake
            || tag == kZgTagProwlerBurst)
            return "D10H";          // HK9, HK10, HK17
        if (tag < kZgFirstJeklikTag || (tag >= kZgFirstArlokkTag && tag < kZgFirstMandokirTag))
            return "D5";            // rows 3 and 4: AR2-AR6
        if (tag < kZgFirstVenoxisTag)
            return "D1";
        if (tag < kZgFirstMarliTag)
            return "D2";
        if (tag < kZgFirstThekalTag)
            return "D3";
        if (tag < kZgFirstArlokkTag)
            return "D4";
        if (tag < kZgFirstGahzrankaTag)
            return "D6";
        if (tag < kZgFirstEdgeTag)
            return "D7";
        if (tag < kZgFirstJindoTag)
            return "D8";
        if (tag < kZgFirstHakkarTag)
            return "D9";
        return tag < kZgFirstExtraStandInTag ? "D10" : "D4+D10H";
    }

    // ---- Zul'Gurub shapes, wave 2 (Zul'Gurub build §3.9, WP-G2, drills `zul-gurub-shapes-2`, `zul-gurub-shapes-2-10`
    // and the program drills `zul-gurub-killspot` and `zul-gurub-pass`) -----------------------------------------------
    // The wave 2 rows (G2) at 20 bots (`--group 20 --jobs 1`) and at the 10-player counts (`zul-gurub-shapes-2-10`,
    // `--group 10`), three 60 s cycles each, on BM-Z1's pledge, BM-Z3's pool ledger and kill spots, and the floes and
    // Spot of earlier builds. Tags: src/ZulGurubDrillTags.h (live where the boss WP named the shape, G2's stand-ins
    // 431-433 otherwise: rows 5 and 6 post D10's live pool ledger tag 396, row 15 a stand-in until D10 names HK5).
    // - cycle 0: row 5 (the timed pool Soak, HK1, HK3, HK18): 2 Marks (g10 1) hold their pools (holder=, stay=1: "Marks
    //   stay in"); four 8 yd pools (g10 2) 20 yd apart round the stand-in; three drinks 16 s apart, each window 8 s
    //   before it; everyone else into a pool in the window, out at the drink; the ledger ends at 58.5 s (life=);
    // - cycle 1: row 15 (the pledge, HK5: the members' buff cancelled at 3 owner stacks, one every 2 s) and row 11
    //   (Lucid wake, EM6: 4 Lucid (g10 2) visit 3 sleepers (g10 2) in turn, a Stack of 3 on each for the Lucid only,
    //   10 s apart);
    // - cycle 2: row 13 (the floe, GZ10: two floods of 10 s with one safe cone of 20 yd and 48 degrees from the
    //   stand-in along its facing, its tank's side) and row 14 (the ghost runner, MK14: a runner walks to a point
    //   30 yd behind the stand-in while four 3 yd chasers come at it, eligible to the runner only).
    // Program drills (MechanicDescriptorDrills.h): row 6 `zul-gurub-killspot` (two Drill Adds for the assist tank, each
    // parked on its own clean kill spot 14-30 yd out, the bots' attacks held at 40% off it; the killspot's own ledger
    // judges each death) and row 7 `zul-gurub-pass` (Marked passed at raid size, the hexed tank (Taunt Swap (drill))
    // first, and its holder walking to three named spots).
    // Not built: row 9 (hostile charmed players as kill targets) needs a charm on a player, which no drill spell gives;
    // SFK F1's descriptor tests, D9's code (`hostilePlayerAuras`, HostilePlayers(-1)) and its clears cover it.
    // Stand-ins: the Marks, the Lucid, the sleepers and the runner are Marked (drill) stacks 1, 1, 2-4 and 5; the
    // sleepers are not stunned (the Stack follows them); the evil spirits are hunt chasers at half speed (they chase
    // the runner, live they wander); the floe's flood is the OffSpot judge only (no damage), and its cone is fixed to
    // the stand-in's facing at the step (the drill's stand-in does not turn, so it reads where the tank put it).
    constexpr std::uint32_t kZg2CycleMs = 60000;
    constexpr std::uint32_t kZg2Cycles = 3;             // 180 s: zul-gurub-shapes-2:3 --duration 180 --group 20
    constexpr std::uint32_t kZg2g10Cycles = 3;          // 180 s: zul-gurub-shapes-2-10:3 --duration 180 --group 10
    // Row 5 (HK1, HK3, HK18; BM-Z3 Spec and DrinkSpec defaults).
    constexpr float kZgPoolYd = 8.f;                    // HK1: 8 yd pools
    constexpr std::uint32_t kZgPools = 4;               // 20 players: about 13 a pool at 10 sq yd each, so 2 would do;
    constexpr std::uint32_t kZg10Pools = 2;             // 4 makes the split and the walk real
    constexpr float kZgPoolApartYd = 20.f;
    constexpr std::uint32_t kZgPoolMarks = 2;           // 1 per 10 hold a pool (HK18's Marks)
    constexpr std::uint32_t kZg10PoolMarks = 1;
    constexpr std::uint32_t kZgFirstDrinkMs = 12000;    // the first window opens 4.5 s into the cycle
    constexpr std::uint32_t kZgDrinkApartMs = 16000;    // the window (8 s) plus the drink (8 s)
    constexpr std::uint32_t kZgDrinks = 3;
    constexpr std::uint32_t kZgPoolLifeMs = 58000;      // the last drink ends at 52.5 s; the ledger ends at 58.5 s
    // Row 15 (HK5).
    constexpr std::uint32_t kZgPledgeStacks = 3;        // the buff cancelled at 3 owner stacks, one every 2 s
    // Row 11 (EM6).
    constexpr float kZgLucidYd = 3.f;                   // EM6: within 3 yd of a sleeper
    constexpr std::uint32_t kZgLucid = 4;               // 1 per 5 are Lucid
    constexpr std::uint32_t kZg10Lucid = 2;
    constexpr std::uint32_t kZgSleepers = 3;            // Marked 2, 3, 4 (g10 2: Marked 2, 3)
    constexpr std::uint32_t kZg10Sleepers = 2;
    constexpr std::uint32_t kZgVisitMs = 10000;         // one sleeper every 10 s, each Stack warned 8 s
    // Row 13 (GZ10).
    constexpr float kZgFloeYd = 20.f;                   // the floe cone: 20 yd (the floes' cap), 48 degrees (D7's
    constexpr float kZgFloeDeg = 48.f;                  // half-angle 24), about 168 sq yd: 8 a player at 20
    constexpr std::uint32_t kZgFloodMs = 10000;
    // Row 14 (MK14).
    constexpr float kZgGhostRunYd = 30.f;               // the spirit 30 yd behind the stand-in
    constexpr float kZgEvilSpiritYd = 3.f;              // MK14: 3 yd circles
    // Gated per spec run (every gated shape takes any member, or its marked ones); barred on the references too.
    constexpr std::uint32_t kZg2BarTags[] = { 323, 355, 396, 431, 432, 433 };
    constexpr std::uint32_t kZg2ReferenceTags[] = { 323, 355, 396, 431, 432, 433 };
    constexpr std::uint32_t kZg2g10BarTags[] = { 323, 355, 396, 431, 432, 433 };
    constexpr std::uint32_t kZg2g10ReferenceTags[] = { 323, 355, 396, 431, 432, 433 };
    // The program drills' bars: row 6's kill verdicts (group), row 7's carrier spots (per spec run).
    constexpr std::uint32_t kZgKillSpotGroupTags[] = { 396 };
    constexpr std::uint32_t kZgPassBarTags[] = { 371, 375 };

    // ---- Stormwind Stockade shapes (Stormwind Stockade build §3.9, WP-G1, drill `stockade-shapes` and the program
    // drills `stockade-risen` and `stockade-duels`) -------------------------------------------------------------------
    // The eight rows of HANDOFF §3.9 on the heroic numbers of their bosses (pct= in the percent mode; HANDOFF §3.5
    // digests, §3.8 rooms, §10 rulings). One boss a 60 s cycle (`--programs stockade-shapes:7 --duration 420`), each
    // row's arena as the bots' bounds (inbox= or inside= on every shape, fixed on the stand-in's place at the parse;
    // Bazil's row in Hamhock's round hall, ruling #20). No new grammar (the shared parser is BM-S's file this wave):
    // every row is built from keys earlier drills ran, and the stand-ins are named at each row. The descriptor halves
    // are program drills (MechanicDescriptorDrills.h): row 4's kill order (`stockade-risen`) and row 8
    // (`stockade-duels`, which runs `stockade-lights` below). Tags 450-479 (above Zul'Gurub's 200-449): the boss WPs
    // may register their live shapes under the same numbers (a shared-file request names them first).
    // - cycle 0, row 1 (Targorr TG1-TG4 heroic): a 5 x 20 Chop lane from him through a fresh member's spot (the tank
    //   included) every 12 s; three 5 s Executions 20 s apart, each a shielded 2.5 s part nobody may kick (the
    //   Headsman's Guard hold as `cast nokick=1`: a kick there is a do-not-kick violation) and a 3 s part right after
    //   that must be kicked (the break); three chained Chops 1.5 s apart inside each one (TG4).
    // - cycle 1, row 2 (Bruegal BR1, BR2): a carried 8 yd Stack (Cuffed) anchored on one member for the other (Marked
    //   1, the carrier), 4.5 s to close, then held to 12 s; the 5 yd Haymaker on the carrier's spot 2 s after it closes
    //   (exit toward the partner). Four cuffings: random pairs, the tank as the anchor, the tank as the carrier.
    // - cycle 2, row 3 (Bruegal BR1 heroic): five members Marked 1-5 in a chain; link k is a Stack anchored on the
    //   holder of k stacks for the holder of k + 1, re-registered at 8, 6, 5 and 4 yd (Cancel and re-register, no
    //   radius setter); two Haymakers 1.5 s apart on chained members at 8, 6 and 4 yd (the 4 yd stage reported).
    // - cycle 3, row 4 (Dextren DW1, DW4): Risen rising at the six body spots 25-32 yd off and walking at 3 yd/s to the
    //   guards' corner 7.2 yd from him (crawls: a Risen reaching the corner is a group failure); Grave Dust, a 15 yd 60
    //   degree cone aimed once at a fresh member's spot, 6 s then 12 s. The kill order is `stockade-risen`.
    // - cycle 4, row 5 (Kam KD1-KD3 heroic): the three trails as persistent 2 yd white lanes (pct 0: a judge, every
    //   member, so a stamper must take its spark from beside the lane, F22), three sparks crawling them to the kegs in
    //   8, 7 and 6 s (one volley each 20 s), the Singed order as eligibility (a stamper gains Marked 1 and is out of
    //   the next claim; Singed cleared before each volley); two 3 yd bombs every 3 s; a bomb on trail 2 and one on
    //   trail 3 each lighting a spark there. Each spark carries its keg's 8 yd blast (KD2, R-1-B m-5): a circle at the
    //   keg registered as the spark lights, its warning the run plus 0.5 s (KamLogic.h BlastWarnMs), 60% plus
    //   Weakened. It covers the last 35-44% of each trail, so a stamper takes its spark before the spark enters it.
    //   Reported: a drill circle cannot be canceled by the stamp as the live blast is, so a hit there may be a
    //   stamper the live fight would spare.
    // - cycle 5, row 6 (Hamhock HH1, HH3): a persistent 8 yd Spread, two 3.5 s gold catches (1 body, the catcher Winded
    //   as Marked 1 and out of the next) 10 yd off the group and a 6 yd body circle beside the second; then heroic:
    //   Static as Marked 1, 2 and 4 stacks on three members, the Spread per player (`perstack=`, 8 + 1.2 a stack, the
    //   pair rule the larger, §7 #19 A, #22 A), two catches and one then two bodies 12 s apart.
    // - cycle 6, row 7 (Bazil BT2-BT4, BT6 heroic, in the hall): four 5 yd smoke clouds at his feet 15 s apart that
    //   never fade (choke 20% per 2 s), the stand-in following its tank (`chase`) so the tank drags him out, his victim
    //   judged while he stands in a cloud (`saturated`, the Shrouded rule), a dash into the newest cloud (`blink
    //   at=prev`) twice, Out of the Smoke marks 2, 3 then 4 at 1.5 s steps, the 90 degree 8 yd Flurry (1.5 s, then 3 s
    //   at 15% a 0.5 s).
    // - row 8 (the hard mode, reported): `stockade-duels`, a stream of Drill Adds (the rioters, one every 5 s, each
    //   gone after its 30 s duel) above the dummy, then Lights Out: four Drill Copies (the friendly guards, ignored and
    //   on the frontal protect list, BM-S F51) and `stockade-lights`.
    // Stand-ins (no live unit or aura in a drill): Marked (drill) 205009 is the cuff carrier, the chain position,
    // Singed, Winded and Static in turn; the Execution's shield is a do-not-kick cast (Ritual (drill) 205013, Arcane)
    // and the break a kickable one (Fireball (drill) 205012, Fire: another school, so the kick's lockout cannot touch
    // the next shield); the Risen and the sparks are crawls (taken on touch, not killed); the lanterns are points on a
    // 10 yd ring.
    constexpr std::uint32_t kStkTagChop = 450;          // TG1: the 5 x 20 Chop lane
    constexpr std::uint32_t kStkTagChopChain = 451;     // TG4 heroic: three chained Chops inside an Execution
    constexpr std::uint32_t kStkTagShieldKick = 452;    // TG2: the shielded part kicked or cut (group, a must-play bar)
    constexpr std::uint32_t kStkTagExecution = 453;     // TG3: the part after the break nobody kicked (group)
    constexpr std::uint32_t kStkTagCuffed = 454;        // BR1: the carrier outside its 8 yd Cuffed Stack (Stack/454)
    constexpr std::uint32_t kStkTagHaymaker = 455;      // BR2: the 5 yd Haymaker on the cuffed carrier
    constexpr std::uint32_t kStkTagChain = 456;         // BR1 heroic: a chain link at 8, 6 or 5 yd (Stack/456)
    constexpr std::uint32_t kStkTagChainShort = 457;    // BR1 heroic: a chain link at 4 yd (89 s live), reported
    constexpr std::uint32_t kStkTagHaymakerPair = 458;  // BR2 heroic: two Haymakers on chained members, 8 and 6 yd
    constexpr std::uint32_t kStkTagHaymakerShort = 459; // BR2 heroic at 4 yd links, reported
    constexpr std::uint32_t kStkTagRisen = 460;         // DW1: a Risen reached the guards' corner (group)
    constexpr std::uint32_t kStkTagGraveDust = 461;     // DW4: the 15 yd 60 degree cone
    constexpr std::uint32_t kStkTagSpark = 462;         // KD1: a spark reached its keg (group)
    constexpr std::uint32_t kStkTagTrail = 463;         // KD3 / F22: a member on a trail strip (pct 0, a tick a second)
    constexpr std::uint32_t kStkTagBomb = 464;          // KD3: the 3 yd bombs
    constexpr std::uint32_t kStkTagLitSpark = 465;      // KD3: a spark a bomb lit on a trail reached its keg (group)
    constexpr std::uint32_t kStkTagCatch = 466;         // HH1: a thrown guard nobody caught (group)
    constexpr std::uint32_t kStkTagBody = 467;          // HH1 heroic / HH2: a body's red circle
    constexpr std::uint32_t kStkTagStatic = 468;        // HH3: the persistent 8 yd Spread (pct 0, a tick a second)
    constexpr std::uint32_t kStkTagStaticStacks = 469;  // HH3 heroic: the per-player Spread, 8 + 1.2 a Static stack
    constexpr std::uint32_t kStkTagSmoke = 470;         // BT2: a choke tick in a smoke cloud
    constexpr std::uint32_t kStkTagShrouded = 471;      // BT2: the boss in a cloud (OffSpot on his victim, a second)
    constexpr std::uint32_t kStkTagMark = 472;          // BT4: Out of the Smoke's 4 yd mark circles
    constexpr std::uint32_t kStkTagFlurry = 473;        // BT6: the 8 yd 90 degree Flurry
    constexpr std::uint32_t kStkTagLantern = 474;       // HM8: a member out of its assigned lantern, reported (the
                                                        // live lantern Stacks register under it too, D6H kTagLantern)
    constexpr std::uint32_t kStkTagLightsFlurry = 475;  // HM8: the Flurry in Lights Out, reported
    constexpr std::uint32_t kStkTagKegBlast = 479;      // KD2: a spark's 8 yd keg blast (live 4621), reported
    // Live-only tags (no drill row; the boss WPs' registry shapes, listed so the block stays collision free):
    //   476 BT5 heroic: a rioter's ambush strike circle (D6, BazilLogic.h kTagAmbush)
    //   477 HM9: a guard's mark, a 1-body Soak (D6, BazilLogic.h kTagGuardMark)
    //   478 HM8: the room-wide choke tick in the dark, Storm the Room's room choke (D6H, BazilHardModeLogic.h
    //       kTagRoomChoke)
    constexpr std::uint32_t kStkFirstTag = kStkTagChop;
    constexpr std::uint32_t kStkLastTag = kStkTagKegBlast;
    // Gated per spec run; every gated shape takes any member, the tank included (the Shrouded judge the tank): barred
    // on the reference members too.
    constexpr std::uint32_t kStkBarTags[] = { 450, 451, 454, 455, 456, 458, 461, 463, 464, 467, 468, 469, 470, 471,
        472, 473 };
    constexpr std::uint32_t kStkReferenceTags[] = { 450, 451, 454, 455, 456, 458, 461, 463, 464, 467, 468, 469, 470,
        471, 472, 473 };
    constexpr std::uint32_t kStkGroupTags[] = { 452, 453, 460, 462, 465, 466 };
    constexpr std::uint32_t kStkReportedTags[] = { 457, 459, 479 };
    // `stockade-duels` (row 8, the hard mode): reported only.
    constexpr std::uint32_t kStkDuelsReportedTags[] = { 474, 475 };
    constexpr std::uint32_t kStkCycleMs = 60000;
    constexpr std::uint32_t kStkCycles = 7;             // 420 s: stockade-shapes:7 --duration 420
    constexpr std::uint32_t kStkLightsCycleMs = 30000;  // `stockade-lights`, one cycle inside `stockade-duels`
    // Row 1, Targorr (D1 TG1-TG4; §3.8 room x 146.8-173.2, y -6.8 to 8.2, he stands 0.4 yd behind its middle).
    constexpr float kStkChopYd = 20.f;
    constexpr float kStkChopWidthYd = 5.f;
    constexpr std::uint32_t kStkChopMs = 2000;
    constexpr std::uint32_t kStkChopEveryMs = 12000;
    constexpr std::uint32_t kStkExecutionMs = 5000;     // the channel: shield part + break part (+ 250 ms between)
    constexpr std::uint32_t kStkShieldMs = 2500;        // Ritual (drill) 205013's cast
    constexpr std::uint32_t kStkBreakMs = 3000;         // Fireball (drill) 205012's cast
    constexpr std::uint32_t kStkBreakGapMs = 250;       // a cast never starts on the tick the last one ends
    constexpr std::uint32_t kStkExecutionEveryMs = 20000;   // heroic
    constexpr std::uint32_t kStkChainEveryMs = 1500;    // TG4: three chained Chops 1.5 s apart
    // Row 2 and 3, Bruegal (D2 BR1, BR2; §7 #18 A: the cell's open floor, 3 yd behind its middle).
    constexpr float kStkCuffYd = 8.f;
    constexpr std::uint32_t kStkCuffCloseMs = 4500;     // the 1.5 s Slap and 3 s to close
    constexpr std::uint32_t kStkCuffMs = 12000;
    constexpr std::uint32_t kStkHaymakerAfterMs = 2000; // after the cuffs closed
    constexpr float kStkHaymakerYd = 5.f;
    constexpr std::uint32_t kStkHaymakerMs = 2000;
    constexpr std::uint32_t kStkChainLinks = 4;         // five chained members
    constexpr float kStkChainYd[] = { 8.f, 6.f, 5.f, 4.f };     // the heroic shrink (1 yd a cuffing from 53 s live)
    // Row 4, Dextren (D3 DW1, DW4; body spots and the guards' corner from him, the run's facing as map +x).
    constexpr float kStkCornerYd = 7.21f;
    constexpr float kStkCornerBearing = 193.5f;
    constexpr float kStkRisenSpeedYdS = 3.f;            // 26.1 yd by path in 8.7 s
    constexpr std::uint32_t kStkRisenLifeMs = 12000;
    constexpr float kStkGraveDustYd = 15.f;
    constexpr float kStkGraveDustDeg = 60.f;
    // Row 5, Kam (D4 KD1-KD3; trails from §3.5 D4, the room box 24 x 27.6 centered 1.4 yd ahead of him).
    constexpr float kStkTrailWidthYd = 2.f;
    constexpr float kStkTrailYd[] = { 20.6f, 22.6f, 18.3f };
    constexpr float kStkSparkSpeedYdS[] = { 2.58f, 2.82f, 2.28f };  // 8 s a trail
    constexpr std::uint32_t kStkSparkMs[] = { 8000, 7000, 6000 };   // heroic: 1 s faster a volley
    constexpr float kStkBombYd = 3.f;
    constexpr std::uint32_t kStkBombMs = 1500;
    constexpr std::uint32_t kStkBombEveryMs = 3000;     // heroic: two every 3 s
    constexpr float kStkKegBlastYd = 8.f;               // KD2: KamLogic.h Tune::kBlastYd
    constexpr std::uint32_t kStkKegBlastMarginMs = 500; // KamLogic.h Tune::kBlastMarginMs: the warning is run + 0.5 s
    constexpr float kStkKegBlastPct = 60.f;             // heroic, plus Weakened (Tune::kBlastPct, kBlastWeakened)
    // Row 6, Hamhock (D5 HH1, HH3; the hall r 14.5-16.5: inside=15.5).
    constexpr float kStkHallYd = 15.5f;
    constexpr float kStkStaticYd = 8.f;
    constexpr float kStkStaticPerStackYd = 1.2f;        // §7 #19 A
    constexpr float kStkCatchYd = 3.f;
    constexpr std::uint32_t kStkCatchMs = 3500;         // the 3.5 s flight
    constexpr float kStkCatchAwayYd = 10.f;             // §7 #19 A: 8-18 yd from the nearest player
    constexpr float kStkBodyYd = 6.f;
    // Row 7, Bazil (D6 BT2-BT4, BT6; Hamhock's hall, ruling #20).
    constexpr float kStkSmokeYd = 5.f;
    constexpr std::uint32_t kStkSmokeEveryMs = 15000;
    constexpr std::uint32_t kStkSmokeTickMs = 2000;
    constexpr float kStkMarkYd = 4.f;
    constexpr std::uint32_t kStkMarkEveryMs = 1500;
    constexpr float kStkFlurryYd = 8.f;
    constexpr float kStkFlurryDeg = 90.f;               // §7 #24 A
    constexpr std::uint32_t kStkFlurryWindupMs = 1500;
    constexpr std::uint32_t kStkFlurryMs = 3000;
    constexpr std::uint32_t kStkFlurryTickMs = 500;
    constexpr float kStkChaseYd = 12.f;                 // the stand-in stays inside the hall
    // Row 8, Lights Out (D6H HM8): 5 yd of clear air round a guard; one lantern a player (§7 #23 A).
    constexpr float kStkLanternYd = 5.f;
    constexpr float kStkLanternRingYd = 10.f;

    // ---- Dire Maul East shapes (Dire Maul build §3.9 rows 1-4, WP G1-E, drill `dire-maul-east-shapes` and the
    // program drill `dire-maul-pimgib`) ------------------------------------------------------------------------------
    // The four East rows on the heroic numbers of their bosses (pct= in the percent mode; HANDOFF §3.5 digests D1-D4H,
    // docs/dungeons/dire-maul-1-east.md Build specs). One 60 s cycle a boss, Alzzin's hard mode two
    // (`--programs dire-maul-east-shapes:5 --duration 300`). No new grammar: every key ran in an earlier drill except
    // BM-D1's `parkclear=1` (F18). The kill-order hold of row 3 is the program drill `dire-maul-pimgib`
    // (MechanicDescriptorDrills.h). Tags 480-509 (above the Stockade's 450-479; West and North start at 510): the boss
    // WPs register their live shapes under the same numbers (STAGE-G1-E report).
    // - cycle 0, row 1 (Zevrim ZT1-ZT3, ZT5 heroic; F18): the stand-in's start is the altar. Four Sacrifices 12.5 s
    //   apart (the stand-in chases its tank between them and goes home at each: the leap), each with a Blood on the
    //   Stone pool 10-18 yd off the altar growing 4, 5.5 then 7 yd (0.75 yd a second for 4 s of a clean bind, by
    //   re-registration at the same center) and staying to the cycle's end; two Roots casts 25 s apart, each a 3 x 40
    //   yd lane from the altar through the tank (Park + ParkClear: the tank holds him on it and out of every pool and
    //   old wall) and one through a non-tank, each leaving a Bloodroot wall once its 3 s root would end. The judge
    //   `saturated` posts the stand-in standing in a pool (fed) on its tank.
    // - cycle 1, row 2 (Hydrospawn HS1-HS3, HS5): a normal flood (three spouts 12 yd round him asking 2, 2 and 1: a
    //   Soak's count is a minimum, so five members fill 2 + 2 + 1), then the heroic waves: a two-wave and a three-wave
    //   flood, five one-seat spouts a set on a 10 yd ring, each later set turned 36 degrees (6.2 yd from an old spout)
    //   and rising as the last one erupts with a 3.5 s warning. A filled spout marks its riders (Marked 1, `mark=1`);
    //   the wave 0.5 s later hits every unmarked member (`aura=205009:0:0`, no marker); the riders hold still for the
    //   2 s flight (the launch's stand-in) and are unmarked as they land, 1.5 s before the next set erupts. Geysers
    //   under two members through the floods, Riptide on him outside them.
    // - cycle 2, row 3 (Lethtendris LT3, LT6, the tank spot): the Web 10 yd behind her start; a Park donut 15-40 yd
    //   round it that nobody is eligible for (the tank's parking target only), the stand-in chasing its tank from
    //   inside the 15 yd hole; `saturated` on a 15 yd circle round the Web nobody is eligible for (her tank posted
    //   while she stands inside); the 10 yd Spread on the ranged and the healers all cycle (`role=rangedheal`, as live;
    //   pct 0, a judge); Blast Wave at the Web every 12 s.
    // - cycles 3 and 4, row 4 (Alzzin hard mode AZ2, AZ6, AZ15-AZ18; reported): the Vine 15 yd behind his start;
    //   tendrils 3 x 40 yd from it toward fresh members (2, then 2 more at 10 s, then 4 more at 20 s: 8 at once) that
    //   stay; Run the Vine along all eight (`to=last:<k>`, 50 yd: 10 past each tip), 1.5 s apart; Corruption as Marked
    //   1-5 on five members, Ironbark's Dream (3 seats, most first) then a Fel Meteor (3 bodies, fewest first). Cycle
    //   4: two tendrils, Thorn Blades twice (a pair Marked 1 and 2 holds still 3 s, then a 3 yd line from the first
    //   through the second and 10 yd past it locks and erupts 1.5 s later; `at=last` off a hidden decoy line that ends
    //   on the first), Bonds of the Vine twice (the tank as the anchor, then a random pair: a carried 5 yd Stack).
    // Not drilled: the Thorn Bindings and Pimgib's adds (kill order: `dire-maul-pimgib` is row 3's), the 10 yd past the
    // first Thorn Blades member (no key extends a line behind its source), Turned (no drill spell charms a player;
    // KT-DM's dire_maul_kit_test and D4H's clears cover it, as Zul'Gurub's row 9), the Hydroling drinking a spout, and
    // a pool's growth tied to an add's life (it grows on the clean-play clock).
    // Stand-ins: Marked (drill) 205009 is a spout's rider, Corruption, the Thorn Blades pair and the Bonds pair in
    // turn.
    constexpr std::uint32_t kDmeTagPool = 480;          // ZT2: a Blood on the Stone pool tick (25% heroic)
    constexpr std::uint32_t kDmeTagRoots = 481;         // ZT3: a root lane through a non-tank
    constexpr std::uint32_t kDmeTagRootsTank = 482;     // ZT3: the tank's own lane (FF flag 20: eaten by design)
    constexpr std::uint32_t kDmeTagWall = 483;          // ZT5 heroic: a Bloodroot wall tick
    constexpr std::uint32_t kDmeTagFed = 484;           // ZT2: the stand-in in a pool (OffSpot on its tank, a second)
    // 485: free (D1 took none)
    constexpr std::uint32_t kDmeTagSpout = 486;         // HS2 normal: a 2-seat spout short (group)
    constexpr std::uint32_t kDmeTagFlood = 487;         // HS1 normal: a member on the ground at the wave
    constexpr std::uint32_t kDmeTagGeyser = 488;        // HS3: Massive Geyser, 5 yd
    constexpr std::uint32_t kDmeTagRiptide = 489;       // HS5: Riptide, 10 yd on him
    constexpr std::uint32_t kDmeTagSpoutWave = 490;     // HS2 heroic: a 1-seat spout of a wave's set short (group)
    constexpr std::uint32_t kDmeTagFloodWave = 491;     // HS1 heroic: a member on the ground at a wave
    constexpr std::uint32_t kDmeTagAirborne = 492;      // HS2: a rider moving in its flight (the stand-in), reported
    constexpr std::uint32_t kDmeTagVoidArc = 493;       // LT3: the 10 yd ranged Spread (pct 0, a tick a second)
    constexpr std::uint32_t kDmeTagBlastWave = 494;     // LT6: Blast Wave, 10 yd on Pimgib at the Web
    constexpr std::uint32_t kDmeTagNearWeb = 495;       // tank spot: she stands within 15 yd of the Web (OffSpot on
                                                        // her tank, a second; also the judged circle's tag)
    constexpr std::uint32_t kDmeTagWebPark = 496;       // the Park donut 15-40 yd round the Web (nobody eligible)
    // 497: D3's live-only tag (her script-picked hits, LethtendrisLogic.h kTagHit)
    constexpr std::uint32_t kDmeTagTendril = 498;       // AZ2: a tendril tick (30% hard mode)
    constexpr std::uint32_t kDmeTagRunVine = 499;       // AZ6: Run the Vine, a lane along a tendril
    constexpr std::uint32_t kDmeTagDream = 500;         // AZ15: Ironbark's Dream short of 3 (group)
    constexpr std::uint32_t kDmeTagMeteor = 501;        // AZ18: Fel Meteor short of 3 (group)
    constexpr std::uint32_t kDmeTagBladesHold = 502;    // AZ16: the marked pair moving before the lock
    constexpr std::uint32_t kDmeTagBlades = 503;        // AZ16: the locked Thorn Blades line (and its decoy guide)
    constexpr std::uint32_t kDmeTagBonds = 504;         // AZ17: the Bonds carrier outside 5 yd of its anchor
    constexpr std::uint32_t kDmeTagTurned = 505;        // AZ14: Turned, live only (not drilled)
    // 506 (Wither) and 507 (a Shard pick-up) are D4's live-only tags, 508 (Fel Seep) D4H's; 509 free.
    constexpr std::uint32_t kDmeFirstTag = kDmeTagPool;
    constexpr std::uint32_t kDmeLastTag = 509;
    // Gated per spec run (rows 1-3; every gated shape takes any member, the tank included, so the reference members
    // are barred too); row 4 (the hard mode) is reported, as are the tank's own lane (by design), the flight stand-in
    // and the Park donut (nobody eligible).
    // Drill only on the live side (R-1-E): the live Hydrospawn never posts 486, 490 (its spouts' Soaks take
    // MissedSoak Never) or 487, 491 (the flood is the script's, no registry shape: its log line carries the hits), so a
    // live sweep reads those four from the boss log, not the ledger.
    constexpr std::uint32_t kDmeBarTags[] = { 480, 481, 483, 484, 487, 488, 489, 491, 493, 494, 495 };
    constexpr std::uint32_t kDmeReferenceTags[] = { 480, 481, 483, 484, 487, 488, 489, 491, 493, 494, 495 };
    constexpr std::uint32_t kDmeGroupTags[] = { 486, 490 };
    constexpr std::uint32_t kDmeReportedTags[] = { 482, 492, 496, 498, 499, 500, 501, 502, 503, 504 };
    constexpr std::uint32_t kDmeCycleMs = 60000;
    constexpr std::uint32_t kDmeCycles = 5;             // 300 s: dire-maul-east-shapes:5 --duration 300
    // Row 1, Zevrim (D1 ZT1-ZT3, ZT5 heroic; the altar is the stand-in's start).
    constexpr std::uint32_t kDmeSacrificeEveryMs = 12500;   // heroic (ruling 16)
    constexpr std::uint32_t kDmeSacrificeCastMs = 2000;
    constexpr float kDmePoolYd[] = { 4.f, 5.5f, 7.f };  // 4 yd + 0.75 yd a second for a 4 s bind
    constexpr std::uint32_t kDmePoolStepMs = 2000;
    constexpr float kDmePoolMinAwayYd = 8.f;            // never within 8 yd of the altar
    constexpr float kDmeLaneYd = 40.f;
    constexpr float kDmeLaneWidthYd = 3.f;
    constexpr std::uint32_t kDmeLaneMs = 2000;
    constexpr std::uint32_t kDmeRootMs = 3000;          // the wall hardens as the root would end
    constexpr std::uint32_t kDmeRootsEveryMs = 25000;
    // Row 2, Hydrospawn (D2 HS1, HS2; heroic beat: erupt 0.5 s before a wave, the next set 3.5 s, 2 s of flight).
    constexpr float kDmeSpoutYd = 4.f;
    constexpr float kDmeGeyserPctNormal = 50.f;         // HS3 Massive Geyser (live NH 50 / 70): the normal flood's pair
    constexpr float kDmeGeyserPctHeroic = 70.f;
    constexpr float kDmeSpoutRingYd = 12.f;             // normal: 8-15 yd from the group
    constexpr float kDmeWaveRingYd = 10.f;              // heroic: five on a ring, 11.8 yd apart (8 at least)
    constexpr float kDmeWaveTurnDeg = 36.f;             // the next set 6.2 yd from an old spout (6-10)
    constexpr std::uint32_t kDmeFloodCastMs = 4500;     // first set: rises at the cast, erupts 0.5 s before its end
    constexpr std::uint32_t kDmeLaterSetMs = 3500;      // later sets: rise as the last erupts
    constexpr std::uint32_t kDmeWaveAfterMs = 500;      // the wave lands 0.5 s after its set erupts
    constexpr std::uint32_t kDmeFlightMs = 2000;
    constexpr float kDmeFloodYd = 60.f;
    // Row 3, Lethtendris (D3 LT3, LT6, the tank spot).
    constexpr float kDmeWebBehindYd = 10.f;             // the Web behind her start: she starts inside the 15 yd hole
    constexpr float kDmeWebClearYd = 15.f;
    constexpr float kDmeVoidArcYd = 10.f;
    constexpr float kDmeBlastWaveYd = 10.f;
    // Row 4, Alzzin hard mode (D4 AZ2, AZ6; D4H AZ15-AZ18).
    constexpr float kDmeVineBehindYd = 15.f;
    constexpr float kDmeTendrilYd = 40.f;
    constexpr float kDmeRunYd = 50.f;                   // 10 yd past each tip (heroic and hard mode)
    constexpr std::uint32_t kDmeRunEveryMs = 1500;
    constexpr std::uint32_t kDmeMaxTendrils = 8;        // the ends a run keeps (Drill::LineEnds)
    constexpr float kDmeDreamYd = 6.f;
    constexpr float kDmeMeteorYd = 8.f;
    constexpr float kDmeBladesPastYd = 10.f;
    constexpr std::uint32_t kDmeBladesHoldMs = 3000;
    constexpr std::uint32_t kDmeBladesMs = 1500;
    constexpr float kDmeBondsYd = 5.f;

    // ---- Dire Maul West shapes (Dire Maul build §3.9 rows 5-9, WP G1-W, drill `dire-maul-west-shapes` and the
    // program drills `dire-maul-die-together` and `dire-maul-kalendris`) ----------------------------------------------
    // The five West rows on the heroic numbers of their bosses (pct= in the percent mode; HANDOFF §3.5 digests D5-D9H,
    // docs/dungeons/dire-maul-2-west.md Build specs). One 60 s cycle a boss (`--programs dire-maul-west-shapes:5
    // --duration 300`). No new grammar. Tags 510-549 (above East's 480-509; North starts at 550): the boss WPs register
    // their live shapes under the same numbers (STAGE-G1-W report; D5 picked 510-516 first, kept as they were).
    // - cycle 0, row 5 (Tendris TW1, TW2, TW4-TW6 heroic; F39, F40): four beds 18-22 yd off his start, 15 s apart, each
    //   a 6 yd Park circle nobody is eligible for (the tank's parking target) that ends as his next Trample starts
    //   casting (every 14 s from 10 s: the drill's own beat, so every bed has a park window); the stand-in chases its
    //   tank all cycle. Trample 12 yd on him (3 s), Entangle 4 yd under two fresh members every 15 s, a Protector's
    //   8 yd Trample on the first bed every 10 s from 25 s. Seeds: eight one-seat 2 yd soaks 16 yd round him as the
    //   first Trample lands (four resolving 5 s later, four 9 s later: one claim a bot, four non-tanks), four more at
    //   the third; each held 2 s (`persist=2000`: the dwell's stand-in), the tank never eligible (`role=nontank`).
    // - cycle 1, row 6's shapes (Illyanna IR1, IR5, IR7, IR10 heroic): the stand-in is Ferra, chasing her tank. Six
    //   thrown traps (3 yd mines 6 yd off a random member, armed 2 s, lasting to 58 s), Sic 'Em twice (a 4 yd lane from
    //   Ferra to a non-tank and 5 yd past), Volley twice (8 yd, 6 s); at 36 s Illyanna dies (Unleashed): Ferra's charge
    //   lanes every 8 s (70%, at any member, her tank too, and 5 yd past: the live heroic charge). The heroic Die
    //   Together kill order is the program drill `dire-maul-die-together`.
    // - cycle 2, row 7's shapes (Kalendris MK2-MK4 heroic): Pain is Marked (1 or more). The 12 yd ranged Spread while
    //   any Pain is out (pct 0, a judge); every 12 s the Pain jumps to whoever stands within 12 yd of a carrier (a
    //   RunOut on the carriers whose hit adds a Marked stack: the jump); from 32 s (his 75%) the carriers walk to
    //   within 10 yd of him (a Stack on him, carriers only) and are dispelled there (Marked off). The dispel hold and
    //   the weapon/spell body split are the program drill `dire-maul-kalendris`.
    // - cycle 3, row 8 (the Prince PT2-PT7 heroic; F48, F49): two streams on opposite sides, each a one-seat 3 yd beam
    //   Soak from a source 20 yd out to him, held 5 s (`persist=5000`), the soaker Overcharged (Marked, `mark=1`) and
    //   never eligible again (`aura=205009:0:0`); a second pair, then Overcharged ends and one normal stream (the
    //   healer last). Counterspell as a 0 s Quiet window every 20 s from 14 s; Flame Sweep (a 10 yd half circle
    //   turning with him that hits his tank too, R2 B: a cone, not the tank-exempt frontal), Frost Lance (a 4 x 30 yd
    //   lane through his tank) and Arcane Step (he appears behind a non-tank: a blink has no farthest pick; 8 yd on
    //   him), one more Sweep and Lance after a Borrowed Power.
    // - cycle 4, row 9 (Immol'thar hard mode IM2, IM5, IM6, IM9; reported): five dark pylons on a 14 yd ring (§7 #22
    //   A), 72 degrees apart; the Withering Gaze is Marked on one member; the script names a pylon and a one-seat 3 yd
    //   soak there takes a DPS without the gaze (`role=dps aura=205009:0:0`) for 5 s; the second forge has a Portal
    //   (6 yd) land on its pylon mid-dwell (the dweller leaves: the spec's choice) and is named again after the
    //   Trample (10, 13, 16 yd on him, 2 s apart, 4 s after each Portal); Chain Snap from the first pylon 30 s after
    //   its forge (6 x 14 yd, him to the pylon).
    // Not drilled: the Saplings, Protectors and Eyes as units (kill order, live only), Grasping Vines (the kick list),
    // the trap types and Ferra springing them, Grief (Ferra's death: the other outcome of the same bond), Mind Blast,
    // Mend the Shade and Mind Flay, the enchant cycle's tank damage, the Overcharged kill, the Forge's damage to the
    // channeler and the chains' counts. Stand-ins: Marked (drill) 205009 is a Pain carrier, Overcharged and the
    // Withering Gaze in turn; nobody holds 9 Marked, so `aura=205009:9:9` is the Park circles' nobody-eligible band.
    constexpr std::uint32_t kDmwTagBedPark = 510;       // TW1: the tank's Park circle on the newest bed (reported)
    constexpr std::uint32_t kDmwTagTrample = 511;       // TW2: Trample, 12 yd on him (the tank included)
    constexpr std::uint32_t kDmwTagEntangle = 512;      // TW4: a 4 yd eruption under a member
    constexpr std::uint32_t kDmwTagProtTrample = 513;   // TW6: the Protector's 8 yd Trample
    constexpr std::uint32_t kDmwTagSeed = 514;          // TW5 heroic: a one-seat seed short (group)
    // 515 (the landed Vines) and 516 (the bed's marker) are D5's live-only tags; 517-519 free for D5.
    constexpr std::uint32_t kDmwTagTrap = 520;          // IR1: a thrown trap (a 3 yd mine) set off
    constexpr std::uint32_t kDmwTagSicEm = 521;         // IR5: Sic 'Em, Ferra's 4 yd lane to the mark and 5 past
    constexpr std::uint32_t kDmwTagVolley = 522;        // IR7: Volley, 8 yd for 6 s
    constexpr std::uint32_t kDmwTagCharge = 523;        // IR10: Unleashed Ferra's charge lane
    // 524 (a sprung trap's burst) and 525 (her script-picked hits) are D6's live-only tags; 526-527 free.
    constexpr std::uint32_t kDmwTagPainSpread = 528;    // MK3: the 12 yd ranged Spread (pct 0, a tick a second)
    constexpr std::uint32_t kDmwTagPainRunOut = 529;    // MK3: a member within 12 yd of a carrier at a jump
    constexpr std::uint32_t kDmwTagPainWalk = 530;      // MK4 heroic: a carrier outside 10 yd of him (a tick)
    // 531 (Mind Blast's registry hit) is D7's live-only tag; 532-535 free.
    constexpr std::uint32_t kDmwTagStream = 536;        // PT6: a one-seat stream short (group)
    constexpr std::uint32_t kDmwTagCounterspell = 537;  // PT7: casting as the Quiet window shuts
    constexpr std::uint32_t kDmwTagFlameSweep = 538;    // PT2: Flame Sweep, 10 yd half circle
    constexpr std::uint32_t kDmwTagFrostLance = 539;    // PT3: Frost Lance, 4 x 30 yd through his tank
    constexpr std::uint32_t kDmwTagArcaneStep = 540;    // PT4: Arcane Step, 8 yd on him where he lands
    // 541 (the stream's hit) and 542 (Counterspell's hit) are D8's live-only tags; 543 free.
    constexpr std::uint32_t kDmwTagForge = 544;         // IM9 HM: a forge dwell short (group; reported)
    constexpr std::uint32_t kDmwTagPortal = 545;        // IM5: Portal of Immol'thar, 6 yd (reported)
    constexpr std::uint32_t kDmwTagImTrample = 546;     // IM6: Trample, 10 yd and 3 more a stomp (reported)
    constexpr std::uint32_t kDmwTagChainSnap = 547;     // IM2: Chain Snap, 6 x 14 yd him to the pylon (reported)
    // 548 (the no-reach pulse) is D9's live-only tag (544 Forge is D9H's); 549 free.
    constexpr std::uint32_t kDmwFirstTag = kDmwTagBedPark;
    constexpr std::uint32_t kDmwLastTag = 549;
    static_assert(kDmwFirstTag == kDmeLastTag + 1, "West's block follows East's");
    // The sweep's bar arrays (mod-dpssim tools/mechanics_sweep.py DRILL_BARS["dire-maul-west-shapes"]): gated, the
    // reference rows, the group bars and the reported tags (the Park target, the hard mode).
    constexpr std::uint32_t kDmwBarTags[] = { 511, 512, 513, 520, 521, 522, 523, 528, 529, 530, 537, 538, 539, 540 };
    constexpr std::uint32_t kDmwReferenceTags[] = { 511, 512, 513, 520, 521, 522, 523, 528, 529, 530, 537, 538, 539,
        540 };
    constexpr std::uint32_t kDmwGroupTags[] = { 514, 536 };
    constexpr std::uint32_t kDmwReportedTags[] = { 510, 544, 545, 546, 547 };
    constexpr std::uint32_t kDmwCycleMs = 60000;
    constexpr std::uint32_t kDmwCycles = 5;             // 300 s: dire-maul-west-shapes:5 --duration 300
    // Row 5, Tendris (D5 TW1, TW2, TW4-TW6 heroic).
    constexpr std::uint32_t kDmwBedEveryMs = 15000;     // heroic
    constexpr std::uint32_t kDmwBedMarkerMs = 2000;
    constexpr float kDmwBedYd = 6.f;
    constexpr float kDmwBedMinYd = 15.f;                // the bed's center 15-25 yd from him
    constexpr float kDmwBedMaxYd = 25.f;
    constexpr std::uint32_t kDmwTrampleFirstMs = 10000; // the drill's beat (live: 8 s, then 12 s)
    constexpr std::uint32_t kDmwTrampleEveryMs = 14000;
    constexpr std::uint32_t kDmwTrampleCastMs = 3000;
    constexpr float kDmwTrampleYd = 12.f;
    constexpr float kDmwEntangleYd = 4.f;
    constexpr std::uint32_t kDmwEntangleEveryMs = 15000;
    constexpr float kDmwProtTrampleYd = 8.f;
    constexpr float kDmwSeedYd = 2.f;
    constexpr float kDmwSeedRingYd = 16.f;              // outside his 12 yd Trample (D5: 13 at least)
    constexpr std::uint32_t kDmwSeedDwellMs = 2000;
    constexpr std::uint32_t kDmwMaxSeeds = 8;           // row 5: up to 8 at once
    // Row 6, Illyanna (D6 IR1, IR5, IR7, IR10 heroic).
    constexpr float kDmwTrapYd = 3.f;
    constexpr float kDmwTrapAwayYd = 6.f;               // within 8 yd of a random member
    constexpr std::uint32_t kDmwTrapArmMs = 2000;
    constexpr std::uint32_t kDmwTrapEveryMs = 6000;     // heroic
    constexpr std::uint32_t kDmwTrapsUntilMs = 58000;   // every trap gone by then (inside the cycle)
    constexpr float kDmwSicEmWidthYd = 4.f;
    constexpr float kDmwSicEmPastYd = 5.f;
    constexpr std::uint32_t kDmwSicEmMs = 2500;
    constexpr float kDmwVolleyYd = 8.f;
    constexpr std::uint32_t kDmwVolleyMs = 6000;
    constexpr std::uint32_t kDmwUnleashedAtMs = 36000;  // Illyanna dies: Ferra charges every 8 s
    constexpr std::uint32_t kDmwChargeEveryMs = 8000;
    constexpr std::uint32_t kDmwChargeMs = 1500;
    constexpr float kDmwChargePct = 70.f;               // heroic (live NH 50 / 70), any member: the tank too
    // Row 7, Kalendris (D7 MK2-MK4 heroic).
    constexpr float kDmwPainSpreadYd = 12.f;            // heroic (normal 8)
    constexpr std::uint32_t kDmwPainJumpEveryMs = 12000;
    constexpr std::uint32_t kDmwSplitAtMs = 32000;      // his 75%: Pain ends only near the Magister
    constexpr float kDmwMagisterYd = 10.f;
    // Row 8, the Prince (D8 PT2-PT7 heroic).
    constexpr float kDmwStreamYd = 20.f;
    constexpr float kDmwStreamWidthYd = 3.f;
    constexpr std::uint32_t kDmwStreamHoldMs = 5000;
    constexpr std::uint32_t kDmwStreamEveryMs = 25000;  // heroic
    constexpr std::uint32_t kDmwCounterspellEveryMs = 20000;
    constexpr float kDmwFlameSweepYd = 10.f;
    constexpr float kDmwFrostLanceYd = 30.f;
    constexpr float kDmwFrostLanceWidthYd = 4.f;
    constexpr float kDmwArcaneStepYd = 8.f;
    // Row 9, Immol'thar hard mode (D9 IM2, IM5, IM6; D9H IM9).
    constexpr float kDmwPylonRingYd = 14.f;             // §7 #22 A
    constexpr float kDmwPylonApartDeg = 72.f;
    constexpr float kDmwForgeYd = 3.f;                  // KT-DM's Dwell Point Soak
    constexpr std::uint32_t kDmwForgeMs = 5000;
    constexpr float kDmwPortalYd = 6.f;
    constexpr float kDmwImTrampleYd = 10.f;
    constexpr float kDmwImTrampleGrowYd = 3.f;
    constexpr std::uint32_t kDmwImTrampleApartMs = 2000;
    constexpr std::uint32_t kDmwImTrampleAfterPortalMs = 4000;
    constexpr std::uint32_t kDmwChainSnapAfterMs = 30000;
    constexpr float kDmwChainSnapWidthYd = 6.f;

    // ---- Dire Maul North shapes (Dire Maul build §3.9 rows 10-16, WP G1-N, drill `dire-maul-north-shapes` and the
    // program drill `dire-maul-kromcrush`) ----------------------------------------------------------------------------
    // The seven North rows on the heroic numbers of their bosses (pct= in the percent mode; HANDOFF §3.5 digests
    // D10-D15H, docs/dungeons/dire-maul-3-north.md Build specs). One 60 s cycle a boss, the King's hard mode (Da Court)
    // two (`--programs dire-maul-north-shapes:8 --duration 480`). Tags 550-639 (above West's 510-549): the boss WPs
    // register their live shapes under the same numbers (STAGE-G1-N report). New grammar (G1-N): `flee=1` on a circle
    // on a unit (MechanicRef::Flee, F60), `judge=clear` on a carried line (`drop=clear`: the line crossing a lasting
    // hazard fails its carrier under DropJudgeTag, F65), `stalk ... mark=1 honor=1` (the chaser fixates the Marked
    // holder and obeys players' stuns, roots, slows and taunts, F60, F61) and the drill step `controls` (BM-D2's
    // controls by kind on the stand-in, worth 2, 1, then 0 uses: diminishing returns).
    // - cycle 0, row 10 (Mol'dar GM1-GM4 heroic): the stand-in chases its tank; the Door (a 30 yd half circle in front,
    //   tank exempt, pct 0) to 34 s; Shield Charge at a non-tank (a 6 yd lane from him) with a geometric Hide round him
    //   (six pillars 20 yd out: the marked player stands in a pillar's shadow), then the heroic Battering Ram chains:
    //   two lanes 1.5 s apart (a new player each), then three; Shield Bash (8 yd half circle) after the Door breaks.
    // - cycle 1, row 11 (Kreeg SK2-SK5 heroic): mug rounds of 1, 2 and 3 one-seat soaks (fewest Drunk first, the tank
    //   later, the healer last; the drinker Drunk +1: Marked), Booze Spit (15 yd cone at a random player), Whirlwind
    //   (9 yd: 8 + a Sloshed), Volatile Rum (a mug, then a RunOut 8 on its drinker), Molasses Firewater (a mug, then
    //   the drinker's 6 yd puddle dropped away) and the lit Spit (its cone burning 5 s).
    // - cycle 2, row 12 (Fengus GF1, GF4 heroic): `controls` all cycle (protect 8 round the chased player); four
    //   chases, each a Marked player (a non-tank, the healer, the tank, anyone) the stand-in stalks at 5.6, 8.4, 9.8,
    //   then 10.5 yd/s with a 4 yd catch circle on it that only the chased player is eligible for (flee=1); Shield
    //   Charge (a 4 yd lane to the chased player) mid-chase.
    // - cycle 3, row 13 (Slip'kik GS1-GS6 heroic): the stand-in stands still (the web stays where it was laid). Ice,
    //   Fire, Spring, Ice and Fire traps (4 yd mines at fixed spots, to 58 s), each later one wired (a 1 yd lasting
    //   line, `offset=` with the shift in its turned frame) to an earlier trap; the Fire trap's 6 yd patch at 30 s;
    //   Shield Charge twice; the Yank three times (a 2 yd line to the farthest player, drawn at pct 0: its carrier
    //   takes a clear line, judged under 583); Gotcha (4 yd on a Marked player, not on them).
    // - cycle 4, row 14 (Kromcrush CK3-CK6, CK9 heroic): the stand-in chases its tank; Smash 'Em (8 yd on a Captain's
    //   and a Reaver's spot), Flamestrike under a random player and its lasting patch, Mortal Cleave, a Captain's
    //   Shout, a Reaver's Cleave cone, the orders (casts to kick); "Get da little one" at 30 s: a non-tank Marked, the
    //   stand-in stalking it at 10.5 yd/s under `controls` (slows, roots, stuns, knockbacks; protect 12) with its
    //   catch circle (flee=1). The ranks and the 12% hold are the program drill `dire-maul-kromcrush`.
    // - cycle 5, row 15 (Gordok KG2-KG10 heroic): Berserker Charge, War Stomp, the set-up casts, Flamestrike and its
    //   patch; tag team 1 (Shaman + Mage, 6 beats 2 s apart): Thunder Stomp beats (10 yd where a fresh player stood,
    //   8 yd round two totems) and Burning Path beats (a 6 yd lane at a fresh player and 20 past, a 6 yd Flamestrike
    //   under everyone, Arcane Explosion round the patch on alternate path beats); tag team 2 (Mage + Priest, 7 beats):
    //   a Marked player Pained, the Spare charge lane to them and 10 past (the Cleave through them: KG10's 610 is live
    //   only), their 8 yd burst; a persistent 6 yd Spread through both tag teams (pct 0, a judge).
    // - cycles 6 and 7, row 16 (Da Court, the King's hard mode HM1-HM14; reported): the burning donut outside 35 yd
    //   both cycles. Cycle 6: round 1 (Fengus's four 4 s chases at 10.5 yd/s with his Whirlwinds and controls,
    //   Mol'dar's 8 yd lanes through the farthest player, the King's leaps on unmarked players; the full-circle Stomp
    //   with the gather in the 10 yd rear cone); round 2 (two wired trap triangles, five mugs, Kreeg's 16 yd Whirlwind
    //   paths, three Yanks, two traps sprung 8 yd); round 3's Triple Charge, the King's Stomp and its Aftershock. Cycle
    //   7: the orders round (Reavers at fixed spots: Stomp!, Close in!, Split!, Again!, Charge! from the edge, then
    //   five Reavers), Royal Whirl (four 45 degree cones a quarter turn apart, then turned 45 degrees) and a
    //   final-round slice (the chase, a leap, the full Stomp and the gather).
    // Not drilled: Kreeg's stomp SK1 (unavoidable), the King's adds as units (kill order: `dire-maul-kromcrush` is
    // row 14's), the Door's break by damage (the drill's clock), Molasses's slow, Get Da Little One's three chasers
    // (one stand-in), the tribute choices. Stand-ins: Marked (drill) 205009 is a drinker's Drunk, the chased player,
    // Gotcha's target, the little one and the Pained player in turn; a Drill Caster's cast 205010 is an order or a
    // set-up cast; in a sim the tank dummy is stun immune (stuns never land: the drill reads the rest).
    constexpr std::uint32_t kDmnTagDoor = 550;          // GM1: a non-tank in his front half (pct 0)
    constexpr std::uint32_t kDmnTagCharge = 551;        // GM2: Shield Charge, 6 yd lane to the marked player
    constexpr std::uint32_t kDmnTagChargeChain = 552;   // GM2 heroic: the chained lanes, 1.5 s apart
    constexpr std::uint32_t kDmnTagBait = 553;          // GM3: the marked player not in a pillar's shadow
    constexpr std::uint32_t kDmnTagShieldBash = 554;    // GM4: Shield Bash, 8 yd half circle
    // 555 (the Door hold after a Charge, log only) is D10's live-only tag; 556-557 free.
    constexpr std::uint32_t kDmnTagMug = 558;           // SK2: a one-seat mug short (group)
    constexpr std::uint32_t kDmnTagSpit = 559;          // SK4: Booze Spit, 15 yd cone
    constexpr std::uint32_t kDmnTagWhirlwind = 560;     // SK5: Whirlwind, 9 yd on him
    constexpr std::uint32_t kDmnTagRum = 561;           // SK3 heroic: Volatile Rum, RunOut 8 on the drinker
    constexpr std::uint32_t kDmnTagFirewater = 562;     // SK3 heroic: Molasses Firewater's 6 yd puddle
    constexpr std::uint32_t kDmnTagLitSpit = 563;       // SK3/SK4 heroic: the lit Spit burning
    // 564 (the carried Firewater ring) is D11's live-only tag; 565-567 free.
    constexpr std::uint32_t kDmnTagChase = 568;         // GF1: a blow on the chased player (flee)
    constexpr std::uint32_t kDmnTagFengusCharge = 569;  // GF4: Shield Charge, 4 yd lane to the mark
    // 570-575 free (D12 took none).
    constexpr std::uint32_t kDmnTagIceTrap = 576;       // GS1: Ice Trap, a 4 yd mine
    constexpr std::uint32_t kDmnTagFireTrap = 577;      // GS2 heroic: Fire trap, a 4 yd mine
    constexpr std::uint32_t kDmnTagFirePatch = 578;     // GS2 heroic: the Fire trap's 6 yd patch
    constexpr std::uint32_t kDmnTagSpringTrap = 579;    // GS2 heroic: Spring trap, a 4 yd mine
    constexpr std::uint32_t kDmnTagTripwire = 580;      // GS3 heroic: a 1 yd wire between two traps
    constexpr std::uint32_t kDmnTagSlipCharge = 581;    // GS4: Shield Charge, 6 yd lane
    constexpr std::uint32_t kDmnTagYank = 582;          // GS5: the Yank line to the farthest player (reported)
    constexpr std::uint32_t kDmnTagYankCrossed = 583;   // GS5: its carrier's line through a trap or wire (judge)
    constexpr std::uint32_t kDmnTagGotcha = 584;        // GS6: Gotcha, 4 yd on the frozen player
    // 585 (the Yank telegraph line) is D13's live-only tag; 586-587 free.
    constexpr std::uint32_t kDmnTagSmash = 588;         // CK5: Smash 'Em, 8 yd on a Captain or Reaver
    constexpr std::uint32_t kDmnTagKromFlamestrike = 589;   // CK5: the Mage-Lord's Flamestrike, 6 yd
    constexpr std::uint32_t kDmnTagMortalCleave = 590;  // CK6: Mortal Cleave, 8 yd frontal
    constexpr std::uint32_t kDmnTagLittleOne = 591;     // CK4: the squad chaser's catch (flee)
    constexpr std::uint32_t kDmnTagSquadCleave = 592;   // CK9 heroic: a Reaver's 8 yd Cleave cone
    constexpr std::uint32_t kDmnTagShout = 593;         // CK9 heroic: a Captain's Demoralizing Shout, 10 yd
    constexpr std::uint32_t kDmnTagKromPatch = 594;     // CK9 heroic: the Mage-Lord's lasting patch
    constexpr std::uint32_t kDmnTagOrder = 595;         // CK3-CK5: an order nobody kicked (group)
    // 596-599 free (D14 took none).
    constexpr std::uint32_t kDmnTagGordokCharge = 600;  // KG2: Berserker Charge lane
    constexpr std::uint32_t kDmnTagWarStomp = 601;      // KG3: War Stomp, 10 yd on him
    constexpr std::uint32_t kDmnTagGordokFlamestrike = 602;     // KG6: Cho'Rush's Flamestrike, 6 yd
    constexpr std::uint32_t kDmnTagGordokPatch = 603;   // KG6: the lasting patch
    constexpr std::uint32_t kDmnTagTotem = 604;         // KG8: 8 yd round a totem on a stomp beat
    constexpr std::uint32_t kDmnTagThunderStomp = 605;  // KG8: 10 yd where the beat's player stood
    constexpr std::uint32_t kDmnTagBurningPath = 606;   // KG9: 6 yd lane at the beat's player
    constexpr std::uint32_t kDmnTagPathFlame = 607;     // KG9: a 6 yd Flamestrike under every player
    constexpr std::uint32_t kDmnTagPatchBurst = 608;    // KG9: Arcane Explosion 10 yd round the patch
    constexpr std::uint32_t kDmnTagSpareCharge = 609;   // KG10: the charge lane to the beat's player, 10 past
    constexpr std::uint32_t kDmnTagSpareCleave = 610;   // KG10: the Cleave cone through them, live only (not drilled)
    constexpr std::uint32_t kDmnTagPainBurst = 611;     // KG10: a Pained player's 8 yd burst
    constexpr std::uint32_t kDmnTagTagSpread = 612;     // F73: the tag team's persistent Spread (pct 0)
    constexpr std::uint32_t kDmnTagSetUp = 613;         // KG5-KG7: a set-up cast nobody kicked (group)
    // 614-615 free (D15 took none).
    constexpr std::uint32_t kDmnTagOutOfBounds = 616;   // HM1: outside the 35 yd circle (reported from here on)
    constexpr std::uint32_t kDmnTagTripleCharge = 617;  // HM3: Triple Charge lanes, 1 s apart
    constexpr std::uint32_t kDmnTagAftershock = 618;    // HM4: Aftershock, donut 10-35 yd 2 s after a Stomp
    constexpr std::uint32_t kDmnTagRoyalWhirl = 619;    // HM5: Royal Whirl, 45 degree cones a quarter turn apart
    constexpr std::uint32_t kDmnTagFengusChase = 620;   // HM6: a blow on the chased player (flee)
    constexpr std::uint32_t kDmnTagFengusWhirl = 621;   // HM7: Fengus's Whirlwind, 8 yd
    constexpr std::uint32_t kDmnTagMoldarLane = 622;    // HM8: Mol'dar's 8 yd lane through the farthest player
    constexpr std::uint32_t kDmnTagKingLeap = 623;      // HM9: the King's leap Stomp on a player's spot and his Stomp
    constexpr std::uint32_t kDmnTagFullStomp = 624;     // HM10: the full-circle Stomp (cone 330 + donut 10-40)
    constexpr std::uint32_t kDmnTagDoorGather = 625;    // HM10: the gather in the 10 yd rear cone
    constexpr std::uint32_t kDmnTagWebTrap = 626;       // HM11: a web Ice Trap, 4 yd mine
    constexpr std::uint32_t kDmnTagWebWire = 627;       // HM11: a web wire
    constexpr std::uint32_t kDmnTagWebSprung = 628;     // HM11: a trap sprung on the last beat, 8 yd
    constexpr std::uint32_t kDmnTagKreegMug = 629;      // HM12: a one-seat mug short
    constexpr std::uint32_t kDmnTagKreegWhirl = 630;    // HM12: Kreeg's 16 yd Whirlwind path
    constexpr std::uint32_t kDmnTagKingYank = 631;      // HM13: the King's Yank line (pct 0)
    constexpr std::uint32_t kDmnTagKingYankCrossed = 632;   // HM13: its line through a trap or wire (judge)
    constexpr std::uint32_t kDmnTagOrderStomp = 633;    // HM14 "Stomp!": 10 yd round a Reaver
    constexpr std::uint32_t kDmnTagOrderCloseIn = 634;  // HM14 "Close in!": beyond 8 yd of a Reaver
    constexpr std::uint32_t kDmnTagOrderSplit = 635;    // HM14 "Split!": 15 yd cones either side of a Reaver
    constexpr std::uint32_t kDmnTagOrderCharge = 636;   // HM14 "Charge!": 8 yd lane from the edge
    // 637 (the King's Yank telegraph line) is D15H's live-only tag; 638-639 free.
    constexpr std::uint32_t kDmnFirstTag = kDmnTagDoor;
    constexpr std::uint32_t kDmnLastTag = 639;
    static_assert(kDmnFirstTag == kDmwLastTag + 1, "North's block follows West's");
    static_assert(kDmnTagYankCrossed == kDmnTagYank + 1 && kDmnTagKingYankCrossed == kDmnTagKingYank + 1,
        "a judge=clear line's judge posts under DropJudgeTag(tag)");
    // The sweep's bar arrays (mod-dpssim tools/mechanics_sweep.py DRILL_BARS["dire-maul-north-shapes"]): gated (the
    // Yank's judge 583 included: the drawn Yank line itself is reported), the reference rows, the group bars and the
    // reported tags (the Yank lines, the hard mode).
    constexpr std::uint32_t kDmnBarTags[] = { 550, 551, 552, 553, 554, 559, 560, 561, 562, 563, 568, 569, 576, 577,
        578, 579, 580, 581, 583, 584, 588, 589, 590, 591, 592, 593, 594, 600, 601, 602, 603, 604, 605, 606, 607, 608,
        609, 611, 612 };
    constexpr std::uint32_t kDmnReferenceTags[] = { 550, 551, 552, 553, 554, 559, 560, 561, 562, 563, 568, 569, 576,
        577, 578, 579, 580, 581, 583, 584, 588, 589, 590, 591, 592, 593, 594, 600, 601, 602, 603, 604, 605, 606, 607,
        608, 609, 611, 612 };
    constexpr std::uint32_t kDmnGroupTags[] = { 558, 595, 613 };
    constexpr std::uint32_t kDmnReportedTags[] = { 582, 616, 617, 618, 619, 620, 621, 622, 623, 624, 625, 626, 627,
        628, 629, 630, 631, 632, 633, 634, 635, 636 };
    constexpr std::uint32_t kDmnCycleMs = 60000;
    constexpr std::uint32_t kDmnCycles = 8;             // 480 s: dire-maul-north-shapes:8 --duration 480
    // Row 10, Mol'dar (D10 GM1-GM4 heroic).
    constexpr float kDmnDoorYd = 30.f;
    constexpr std::uint32_t kDmnDoorBreaksMs = 34000;   // the drill's clock (live: by damage)
    constexpr float kDmnChargeWidthYd = 6.f;
    constexpr std::uint32_t kDmnChainApartMs = 1500;
    constexpr float kDmnPillarRingYd = 20.f;
    constexpr std::uint32_t kDmnPillars = 6;
    constexpr float kDmnShieldBashYd = 8.f;
    // Row 11, Kreeg (D11 SK2-SK5 heroic).
    constexpr float kDmnMugYd = 2.f;
    constexpr float kDmnSpitYd = 15.f;
    constexpr float kDmnWhirlwindYd = 9.f;              // 8 + 1 a Sloshed
    constexpr float kDmnRumYd = 8.f;
    constexpr float kDmnFirewaterYd = 6.f;
    // Row 12, Fengus (D12 GF1, GF4 heroic).
    constexpr float kDmnChaseSpeeds[] = { 5.6f, 8.4f, 9.8f, 10.5f };    // 80, 120, 140, 150% of 7 yd/s
    constexpr float kDmnCatchYd = 4.f;
    constexpr float kDmnFengusChargeWidthYd = 4.f;
    constexpr float kDmnProtectYd = 8.f;
    // Row 13, Slip'kik (D13 GS1-GS6 heroic).
    constexpr float kDmnTrapYd = 4.f;
    constexpr std::uint32_t kDmnTrapsUntilMs = 58000;
    constexpr float kDmnWireWidthYd = 1.f;
    constexpr float kDmnFirePatchYd = 6.f;
    constexpr float kDmnYankWidthYd = 2.f;
    constexpr float kDmnGotchaYd = 4.f;
    // Row 14, Kromcrush (D14 CK3-CK6, CK9 heroic).
    constexpr float kDmnSmashYd = 8.f;
    constexpr float kDmnMortalCleaveYd = 8.f;
    constexpr std::uint32_t kDmnLittleOneAtMs = 30000;
    constexpr float kDmnLittleOneSpeed = 10.5f;
    constexpr float kDmnLittleOneProtectYd = 12.f;
    // Row 15, Gordok (D15 KG2-KG10 heroic).
    constexpr std::uint32_t kDmnBeatMs = 2000;
    constexpr std::uint32_t kDmnTagTeam1AtMs = 28000;   // 6 beats
    constexpr std::uint32_t kDmnTagTeam2AtMs = 44000;   // 7 beats
    constexpr float kDmnStompYd = 10.f;
    constexpr float kDmnTotemYd = 8.f;
    constexpr float kDmnPathPastYd = 20.f;
    constexpr float kDmnSparePastYd = 10.f;
    constexpr float kDmnPainYd = 8.f;
    constexpr float kDmnTagSpreadYd = 6.f;
    // Row 16, Da Court (D15H HM1-HM14).
    constexpr float kDmnCourtYd = 35.f;
    constexpr float kDmnCourtOuterYd = 60.f;
    constexpr float kDmnFullStompYd = 40.f;
    constexpr float kDmnFullStompAngleDeg = 330.f;      // all but the 30 degree rear cone
    constexpr float kDmnStompHoleYd = 10.f;
    constexpr float kDmnGatherBehindYd = 7.f;
    constexpr float kDmnWebSideYd = 10.f;
    constexpr float kDmnKreegPathWidthYd = 16.f;
    constexpr float kDmnRoyalWhirlYd = 40.f;
    constexpr float kDmnRoyalWhirlAngleDeg = 45.f;

    // ---- Wailing Caverns shapes (Wailing Caverns build G1-A, HANDOFF §3.9 row 1; program `wailing-caverns-shapes`) --
    // Row 1, the phased bot (the Shared Dream, F15-F20; KT-WC's DreamWorld / DreamPortal, BM-W1's PhaseMask, PB-W1's
    // heal filter): a portal with N places opens, humans have it alone for 3 s, then the bots it names by role (ranged
    // DPS, melee DPS, a healer only while another awake healer stays; never the tank, the stand-in's victim or a
    // dreamer) take the places; the taker gets the phase aura (phase 2) and Marked (drill) 1 (the dream shapes' pick),
    // solves dream-only Zones and a one-seat dream Soak, holds its dream object (the job) and wakes on the job or the
    // timer; the awake members solve awake-only Zones meanwhile. The drill-only step `dream` (ParseDream, below; the
    // runner's ScheduleDream in MechanicCommand.cpp) applies the phase aura itself: the drill cannot run the kit
    // (mod-dungeon-bosses), so the portal order is a copy of the kit's PortalBotOrder (DungeonKitDreamLogic.h). Its
    // judges post under fixed tags (kDreamTag*: the cast watch, the combat check, the wrong taker) whatever drill uses
    // it. Tags 640-649; G1-B (rows 2-10) takes 650-739.
    constexpr std::uint32_t kWcDreamingAura = 219440;   // the kit's Dreaming (MDB FangLordDream.h SPELL_DREAMING):
                                                        // SPELL_AURA_PHASE misc 2
    constexpr std::uint32_t kWcTagPortal = 640;         // a named bot not through the portal before it closed
    constexpr std::uint32_t kWcTagDreamZone = 641;      // a dream-only circle on a dreamer (phasemask=2)
    constexpr std::uint32_t kWcTagDreamSoak = 642;      // a one-seat dream Soak short (group)
    constexpr std::uint32_t kWcTagDreamJob = 643;       // a dreamer woken by the timer, the dream object not held
    constexpr std::uint32_t kWcTagAwakeZone = 644;      // an awake-only circle on an awake member (phasemask=1)
    constexpr std::uint32_t kDreamTagStaleCast = 645;   // a scope bot's harmful cast check at a unit in another phase
    constexpr std::uint32_t kDreamTagCrossPick = 646;   // a scope bot's helpful cast check at a member in another phase
                                                        // (a healer bot picking a dreamer, PB-W1)
    constexpr std::uint32_t kDreamTagCombatLost = 647;  // a dreamer out of combat with the stand-in (a dungeon map)
    constexpr std::uint32_t kDreamTagCombatLostOpenWorld = 648; // the same on an open-world map, where it is
                                                        // expected: the core's 15 s combat range check
                                                        // (PlayerUpdates.cpp, open world only) uses IsWithinDistInMap,
                                                        // which checks the phase (the dummy and the sim run there)
    constexpr std::uint32_t kDreamTagWrongTaker = 649;  // a bot the portal rule forbids took a place
    constexpr std::uint32_t kWcFirstTag = kWcTagPortal;
    constexpr std::uint32_t kWcRow1LastTag = 649;
    static_assert(kWcFirstTag == kDmnLastTag + 1, "Wailing Caverns' block follows Dire Maul North's");
    // Rows 2-10 (WP G1-B, HANDOFF §3.9; one 60 s cycle a row, rows 9 and 10 share Mutanus's cycle): the heroic
    // numbers of each fight (pct= in the percent mode; the boss reports STAGE-D1 ... D9H and the Build specs). The tag
    // is the join between the drill and the live fight (LESSONS rule 29): a row takes the numbers its boss's Logic
    // header registers live (D1 650-657, D2 660-664, D5 690-699, D8 710-716; D3 670-677, D4 680-688 and D7 700-705
    // from their Logic headers while they were still being built; D9 and D9H had not started: provisional, to be
    // re-aligned with their reports). A tag no step names is the boss's live-only tag (653, 656, 672-675, 677, 694,
    // 695, 705, 715, 716) or free; 678, 679, 706, 707 and 699 are drill-only. D6 (the rare, no drill row) posts
    // 736-738 live: no step names them.
    // Row 2, Lady Anacondra heroic (D1 AN1, AN2, AN7): Seeds in the Dream.
    constexpr std::uint32_t kWcTagAnSow = 650;          // AN1: Sow, 5 yd at her feet (awake only)
    constexpr std::uint32_t kWcTagAnPatch = 651;        // AN2: a patch, the awake zone (phase 1, 20% a second)
    constexpr std::uint32_t kWcTagAnPatchDream = 652;   // AN2 heroic: the same patch 5 yd wider in the dream
    constexpr std::uint32_t kWcTagAnSeed = 654;         // AN7: a one-seat seed Soak short (group)
    constexpr std::uint32_t kWcTagAnSprout = 655;       // AN7: a sprout, 5 yd on a waking player (1.5 s)
    constexpr std::uint32_t kWcTagAnPortal = 657;       // AN7: the portal (a named bot not through)
    // Row 3, Kresh heroic (D2 KR2, KR5, KR7): Ricochet.
    constexpr std::uint32_t kWcTagKrSlide = 660;        // KR2: the first lane, from him through the farthest player
    constexpr std::uint32_t kWcTagKrRicochet = 661;     // KR7: a later leg from the impact, re-aimed (1.5 s)
    constexpr std::uint32_t kWcTagKrChurn = 662;        // KR7: a used lane lingering 5 s (20% a second)
    constexpr std::uint32_t kWcTagKrSpin = 663;         // KR5: Righting Spin, 8 yd on the last impact
    constexpr std::uint32_t kWcTagKrBaitLine = 664;     // the baiter's carried line on the longest ray (reported)
    // Row 4, Lord Cobrahn heroic (D3, CobrahnLogic.h in progress): the open door, two worlds.
    constexpr std::uint32_t kWcTagCbStrike = 670;       // CB2 Serpent Strike in the dream: the 3 s rear, 8 yd lane
    constexpr std::uint32_t kWcTagCbShimmer = 671;      // CB2 Serpent Strike awake: the same lane's 1.5 s shimmer
    constexpr std::uint32_t kWcTagCbCrossing = 676;     // CB4 heroic: the door (a named bot not through)
    constexpr std::uint32_t kWcTagCbCrossLate = 678;    // drill only: the crossing back (the Waking Light) late
    constexpr std::uint32_t kWcTagCbEven = 679;         // drill only: the bodies' kill order, one world (reported)
    // Row 5, Lord Pythas heroic (D4, PythasLogic.h in progress): the storm, the leap, the eye and the rod.
    constexpr std::uint32_t kWcTagPyStorm = 680;        // PY1 Thunderstorm: a 5 yd circle in both worlds
    constexpr std::uint32_t kWcTagPyStormDream = 681;   // PY1 heroic: the dream's extra circles (dream only)
    constexpr std::uint32_t kWcTagPyCharged = 682;      // PY1 heroic: charged ground, 5 s at 20% a second
    constexpr std::uint32_t kWcTagPyClap = 683;         // PY2 Thunderclap after the leap: 10 yd where he lands
    constexpr std::uint32_t kWcTagPyLeap = 684;         // PY2 heroic: Storm Leap's Bait on the farthest (10 yd)
    constexpr std::uint32_t kWcTagPyEye = 685;          // PY4 heroic: Eye of the Storm, the 6-25 yd donut on him
    constexpr std::uint32_t kWcTagPyOverload = 686;     // PY3 heroic: the rod's 15 yd overload (3 s)
    constexpr std::uint32_t kWcTagPyRod = 687;          // PY3 the rod (the dream object) not used before the timer
    constexpr std::uint32_t kWcTagPyPortal = 688;       // PY3 the portal (a named bot not through)
    // Row 6, Skum heroic (D5; names from MDB SkumLogic.h kDrillTags, diffed by DT test_wailing_caverns_skum.py).
    constexpr std::uint32_t kWcTagSkumStampede = 690;   // the 8 yd lane, out and back
    constexpr std::uint32_t kWcTagSkumPool = 691;       // Sparking Pool: the 4 yd landing and its 20 s
    constexpr std::uint32_t kWcTagSkumStalactite = 692; // the falling stalactite's 4 yd marker at the wall impact
    constexpr std::uint32_t kWcTagSkumChainedBolt = 693; // Chained Bolt's 8 yd Spread
    constexpr std::uint32_t kWcTagSkumDischarge = 694;  // live only: a player's discharge
    constexpr std::uint32_t kWcTagSkumOwnDischarge = 695;   // live only: his own discharge
    constexpr std::uint32_t kWcTagSkumDrain = 696;      // a drain trip's Stack on a stalagmite (Static above 12)
    constexpr std::uint32_t kWcTagSkumPark = 697;       // the tank's park circle beside a stalagmite (reported)
    constexpr std::uint32_t kWcTagSkumLiveFloor = 698;  // the Live Floor's three quarters (going live, the burn)
    constexpr std::uint32_t kWcTagSkumJudge = 699;      // drill only: the tank walking during a Stampede
    // Row 7, Lord Serpentis heroic (D7, SerpentisLogic.h in progress): Kill Command, the soothe, the kill order.
    constexpr std::uint32_t kWcTagSeBreath = 700;       // LS2 Zephyra's 60 degree, 20 yd cone at the named player
    constexpr std::uint32_t kWcTagSePounce = 701;       // LS2 Ripclaw's 6 yd pounce on the named player's spot
    constexpr std::uint32_t kWcTagSeLunge = 702;        // LS2 Old Coil's 6 x 25 yd lane through the named player
    constexpr std::uint32_t kWcTagSeSoothe = 703;       // LS3 the soothe (a 2 s held Soak on a dream pet) not done
    constexpr std::uint32_t kWcTagSePortal = 704;       // LS3 the portal (a named bot not through)
    constexpr std::uint32_t kWcTagSeHeal = 706;         // drill only: Healing Touch nobody kicked (group)
    constexpr std::uint32_t kWcTagSeKillOrder = 707;    // drill only: a DPS on the pet the order spares (reported)
    // Row 8, Verdan the Everliving heroic (D8): the aimed Slam and the vines.
    constexpr std::uint32_t kWcTagVdSlam = 710;         // Slam: 90 degrees, 10 + stacks yd on him, the tank included
    constexpr std::uint32_t kWcTagVdEarthshaker = 711;  // Earthshaker: 8 + stacks yd on him
    constexpr std::uint32_t kWcTagVdVines = 712;        // Grasping Vines: 4 yd under a named player (2 s)
    constexpr std::uint32_t kWcTagVdVineSpot = 713;     // a named player's Spot in his reach (3 s)
    constexpr std::uint32_t kWcTagVdAimSpot = 714;      // the tank's aim Spot (the fallback mode)
    // Row 9, Mutanus heroic (D9; provisional): the keep-away and the dream.
    constexpr std::uint32_t kWcTagMuKeepAway = 720;     // a tank-only 20 yd circle on a thorn or an ectoplasm
    constexpr std::uint32_t kWcTagMuFed = 721;          // the stand-in inside a keep-away circle (Devour's reach)
    constexpr std::uint32_t kWcTagMuPortal = 722;       // the portal (a named bot not through)
    constexpr std::uint32_t kWcTagMuThorns = 723;       // the thorns (the dream object) not pulled before the timer
    constexpr std::uint32_t kWcTagMuThundercrack = 724; // Thundercrack, 12 yd on him
    constexpr std::uint32_t kWcTagMuTerrify = 725;      // Terrify (look away)
    constexpr std::uint32_t kWcTagMuLunge = 726;        // the dream lunge, 60 degrees, 12 yd at a dreamer
    // Row 10, Wake Him All at Once (D9H; provisional; reported): Swallowed Whole.
    constexpr std::uint32_t kWcTagHmSwallow = 730;      // everyone dreaming at once (the step's tag; posts nothing)
    constexpr std::uint32_t kWcTagHmDevoured = 731;     // the burning donut outside the shrinking safe circle
    constexpr std::uint32_t kWcTagHmGarden = 732;       // echo 1: Anacondra's sprouts
    constexpr std::uint32_t kWcTagHmStorm = 733;        // echo 2: Pythas's storm
    constexpr std::uint32_t kWcTagHmKillCommand = 734;  // echo 3: a shade pet's Kill Command
    constexpr std::uint32_t kWcTagHmStrike = 735;       // echo 4: Cobrahn's Serpent Strike
    constexpr std::uint32_t kWcTagHmThundercrack = 739; // Thundercrack inside the swallow (736-738 are D6's)
    constexpr std::uint32_t kWcLastTag = 739;
    constexpr std::uint32_t kWcRareFirstTag = 736;      // D6's live tags (no drill row)
    constexpr std::uint32_t kWcRareLastTag = 738;
    // The tags each row (2-10) may name: its block (§3.9).
    struct WcRowBlock
    {
        std::uint32_t row;
        std::uint32_t cycle;            // its cycle of `wailing-caverns-shapes` (cycle=<k>/kWcCycles)
        std::uint32_t firstTag;
        std::uint32_t lastTag;
    };
    constexpr WcRowBlock kWcRowBlocks[] = { { 2, 2, 650, 659 }, { 3, 3, 660, 669 }, { 4, 4, 670, 679 },
        { 5, 5, 680, 689 }, { 6, 6, 690, 699 }, { 7, 7, 700, 709 }, { 8, 8, 710, 719 }, { 9, 9, 720, 729 },
        { 10, 9, 730, 739 } };
    // The sweep's bar arrays (mod-dpssim tools/mechanics_sweep.py DRILL_BARS["wailing-caverns-shapes"]): gated, the
    // reference rows, the group bars (the one-seat Soaks, the kicks) and the reported tags (row 1's stale cast and
    // open-world combat, the baiter line, the one-world kill orders, the park circle nobody is eligible for, row 10).
    constexpr std::uint32_t kWcBarTags[] = { 640, 641, 643, 644, 646, 647, 649, 650, 651, 652, 655, 657, 660, 661,
        662, 663, 670, 671, 676, 678, 680, 681, 682, 683, 684, 685, 686, 687, 688, 690, 691, 692, 693, 696, 698, 699,
        700, 701, 702, 703, 704, 710, 711, 712, 713, 714, 720, 721, 722, 723, 724, 725, 726 };
    constexpr std::uint32_t kWcReferenceTags[] = { 640, 641, 643, 644, 646, 647, 649, 650, 651, 652, 655, 657, 660,
        661, 662, 663, 670, 671, 676, 678, 680, 681, 682, 683, 684, 685, 686, 687, 688, 690, 691, 692, 693, 696, 698,
        699, 700, 701, 702, 703, 704, 710, 711, 712, 713, 714, 720, 721, 722, 723, 724, 725, 726 };
    constexpr std::uint32_t kWcGroupTags[] = { 642, 654, 706 };
    constexpr std::uint32_t kWcReportedTags[] = { 645, 648, 664, 679, 697, 707, 730, 731, 732, 733, 734, 735, 739 };
    constexpr std::uint32_t kWcCycleMs = 60000;
    constexpr std::uint32_t kWcCycles = 10;             // 600 s: wailing-caverns-shapes:10 --duration 600
    constexpr std::uint32_t kWcRow1Cycles = 2;          // row 1 runs in cycles 0 and 1
    // Row 1's numbers: the kit's portal (rule 77: 10 s, humans 3 s, places by role), its dream spots 8-14 yd out.
    constexpr std::uint32_t kWcPortalOpenMs = 10000;
    constexpr std::uint32_t kWcHumansFirstMs = 3000;
    constexpr float kWcPortalYd = 3.f;
    constexpr float kWcJobYd = 12.f;                    // the dream object from the portal
    constexpr float kWcJobReachYd = 2.5f;
    constexpr std::uint32_t kWcJobDwellMs = 1000;       // the rod and thorns' 1 s use
    constexpr std::uint32_t kWcDreamWoundPct = 50;      // a dreamer enters at half health (a lure for the healers)
    // Rows 2-10's numbers (the Build specs' heroic column; the drill's own choices marked).
    constexpr std::uint32_t kWcAnSeedsPerPlace = 6;     // AN7 heroic: 6 seeds a place
    constexpr std::uint32_t kWcAnDreamMs = 10000;       // AN7 heroic: the dream up to 10 s
    constexpr float kWcAnPatchDreamWiderYd = 5.f;       // AN2 heroic: the dream draws each patch 5 yd wider
    constexpr float kWcKrLaneWidthYd = 6.f;
    constexpr std::uint32_t kWcKrChurnMs = 5000;
    constexpr float kWcCbLaneWidthYd = 8.f;
    constexpr std::uint32_t kWcCbRearMs = 3000;         // the dream's 3 s rear
    constexpr std::uint32_t kWcCbShimmerMs = 1500;      // the waking world's 1.5 s shimmer
    constexpr std::uint32_t kWcPyStormApartMs = 500;    // one circle every 0.5 s
    constexpr float kWcPyEyeInnerYd = 6.f;
    constexpr float kWcPyEyeOuterYd = 25.f;
    constexpr float kWcPyOverloadYd = 15.f;
    constexpr std::uint32_t kWcPyOverloadMs = 3000;
    constexpr std::uint32_t kWcPyOverloadEyeGapMs = 3000;   // the overload never within 3 s of the eye
    constexpr std::uint32_t kWcSkumStaticAbove = 4;     // Marked above 4 stands for Static above 12 (BM-G's drill rule)
    constexpr float kWcSkumDrainYd = 3.f;
    constexpr float kWcSkumQuarterYd = 26.f;            // D5: the room's farthest hull corner + 2
    constexpr std::uint32_t kWcSeSootheDwellMs = 2000;  // the 2 s soothe
    constexpr float kWcVdSlamYd = 14.f;                 // 10 + 4 stacks
    constexpr float kWcVdEarthshakerYd = 12.f;          // 8 + 4 stacks
    constexpr float kWcMuKeepAwayYd = 20.f;
    constexpr std::uint32_t kWcMuMaxKeepAways = 12;     // §3.9 row 9: up to a dozen circles live at once
    constexpr float kWcHmSafeStartYd = 30.f;            // the safe circle on the bed, 30 to 8 yd
    constexpr float kWcHmSafeEndYd = 8.f;

    // ---- Razorfen Kraul shapes (Razorfen Kraul build G1, HANDOFF §3.9 rows 1-11; program `razorfen-kraul-shapes`) --
    // One 60 s cycle a row (rows 10 and 11 share cycle 9: row 10 in its first half, row 11 in its second), ten cycles
    // a run: the sweep runs `razorfen-kraul-shapes:10 --duration 600`. Tags 750-859 (740-749 are S0's and KT's shared
    // block, RazorfenKraulRework.h kDrillTagBlockShared); each row its own block of ten. The boss work packages had not
    // reported when G1 wrote these: every tag is the drill's proposal, and a boss's Logic header registers the same
    // number for the same mechanic (LESSONS rule 29) or the row is re-aligned to it. Heroic numbers where the row gates
    // a heroic, normal ones where it gates a normal fight (pct= of the reference health, the Build specs).
    // Row 1, Roogug heroic (D1): the Pour's unlit slicks, the Spark switched per cast (flip=1, F17), the Spread before
    // each Pour, a chain lit by touch.
    constexpr std::uint32_t kRfkTagRgPour = 750;        // a Pour's unlit slick, 5 yd (pct=0; reported)
    constexpr std::uint32_t kRfkTagRgBurn = 751;        // a burning pool, 20% a second for 20 s
    constexpr std::uint32_t kRfkTagRgSparkHold = 752;   // a chain-1 Spark (do not kick) cut (group)
    constexpr std::uint32_t kRfkTagRgSparkKick = 753;   // a chain-2+ Spark nobody kicked (group)
    constexpr std::uint32_t kRfkTagRgSpread = 754;      // the 10 yd Spread before each Pour (pct=0)
    constexpr std::uint32_t kRfkTagRgLight = 755;       // a slick lighting under a player (60%)
    constexpr std::uint32_t kRfkTagRgChain = 756;       // a chain lit by touch (60% on each of its slicks)
    constexpr std::uint32_t kRfkTagRgChainBelch = 757;  // the Belch that crosses the chain (50%)
    // Row 2, Roogug heroic (D1): the Belch at a random player kept off live slicks by per-cast Avoid circles (§7 #9 A:
    // `drop=avoid,clear`; no AvoidTag), judged on the cone crossing one (judge=clear: DropJudgeTag(760)).
    constexpr std::uint32_t kRfkTagRgBelch = 760;       // Phlogiston Belch, 60 degrees, 20 yd (50%)
    constexpr std::uint32_t kRfkTagRgBelchCross = 761;  // the Belch's cone over a live slick at its resolve
    constexpr std::uint32_t kRfkTagRgBelchSlick = 762;  // the row's unlit slicks (pct=0; reported)
    // Row 3, Death Speaker Jargba normal (D2): bodies of members (`clone ... look=45204`), the DPS off them, the tank
    // holding two, a frontal and a spin on a body, its Mending kicked (`cast ... by=twin`), Reclaim on its fall.
    constexpr std::uint32_t kRfkTagJbDpsOnBody = 770;   // a DPS member on a body (ticks)
    constexpr std::uint32_t kRfkTagJbLoose = 771;       // a body loose on a non-tank (ticks)
    constexpr std::uint32_t kRfkTagJbMight = 772;       // Borrowed Might, an 8 yd cone from a body (40%)
    constexpr std::uint32_t kRfkTagJbFury = 773;        // Borrowed Fury, an 8 yd circle on a body (40%)
    constexpr std::uint32_t kRfkTagJbMending = 774;     // Borrowed Mending nobody kicked (group)
    constexpr std::uint32_t kRfkTagJbAim = 775;         // Borrowed Aim, 5 yd at a random player (30%)
    constexpr std::uint32_t kRfkTagJbReclaim = 776;     // Reclaim, the owner-only 6 s Soak on a fallen body, short
    // Row 4, Aggem Thorncurse heroic (D3): Thorncurse carried (Marked), the boar's lanes, the carriers on the dazed
    // boar at the lane's end; one carrier, then two with the tank one of them.
    constexpr std::uint32_t kRfkTagAgThorns = 780;      // a friend within 5 yd of a carrier (10% a second)
    constexpr std::uint32_t kRfkTagAgLane = 781;        // a boar charge, a 4 yd lane through a player (60%)
    constexpr std::uint32_t kRfkTagAgOnBoar = 782;      // a carrier not within 5 yd of the dazed boar (Stack)
    // Row 5, Overlord Ramtusk heroic (D4): the holder (Marked) chased by the Berserker, thrown at, the Reclaim's
    // deadline cast and charge, the banner retaken by a held Soak. The Pass itself (fewest Marks) is the program drill
    // `razorfen-kraul-banner` (MechanicDescriptorDrills.h): a drill line cannot register a Pass.
    constexpr std::uint32_t kRfkTagRtCatch = 790;       // the Berserker catching the holder (30%)
    constexpr std::uint32_t kRfkTagRtSpear = 791;       // Spear Throw, 5 yd at the holder (50%)
    constexpr std::uint32_t kRfkTagRtClap = 792;        // Thunderclap, 10 yd on him (50%)
    constexpr std::uint32_t kRfkTagRtReclaim = 793;     // the Reclaim's cast cut (group)
    constexpr std::uint32_t kRfkTagRtCharge = 794;      // the charge at the holder (70%; reported: nobody passes here)
    constexpr std::uint32_t kRfkTagRtRetake = 795;      // the replanted banner not retaken (a held 1 s Soak; group)
    // Row 6, Earthcaller Halmgar (D5): a slowed member (Earthbind 3600 by `afflict`), a totem at its feet (`clone ...
    // kill=5`), the Ground Slam's 8 yd circle there after 3 s; a pair 2 s apart (heroic) at the end.
    constexpr std::uint32_t kRfkTagHgSlow = 800;        // the slow taken off early (afflict's Shatter; reported)
    constexpr std::uint32_t kRfkTagHgTotem = 801;       // a totem still standing at its slam's end (group)
    constexpr std::uint32_t kRfkTagHgSlam = 802;        // Ground Slam, 8 yd on the totem (40%)
    // Row 7, Agathelos the Raging (D6): Gore by most health (normal: not marked), then by fewest stacks and most health
    // (heroic), Left for Dead as Marked; Tusk Sweep a Soak of 2 in front of him on the tank, his facing held.
    constexpr std::uint32_t kRfkTagAtGore = 810;        // a normal Gore short (group)
    constexpr std::uint32_t kRfkTagAtSweep = 811;       // a normal Tusk Sweep short (group)
    constexpr std::uint32_t kRfkTagAtGoreH = 812;       // a heroic Gore short (group)
    constexpr std::uint32_t kRfkTagAtSweepH = 813;      // a heroic Tusk Sweep short (group)
    // Row 8, Blind Hunter heroic (D7): the Screech (a bar that must land), then the strict HoldStill (BM-R1).
    constexpr std::uint32_t kRfkTagBhHold = 820;        // a member moving or acting in the 2 s window
    constexpr std::uint32_t kRfkTagBhScreech = 821;     // the Screech cut (group)
    // Row 9, Charlga Razorflank (D8): pools 25 yd out she walks to at 5 yd a second, held 3 s by fewest stacks, slows
    // on her walk, Purity on the drinkers, Chain Bolt kicked, a human-only pool (nobody here may take it).
    constexpr std::uint32_t kRfkTagChPool = 830;        // a pool short (group)
    constexpr std::uint32_t kRfkTagChPurity = 831;      // Purity, 6 yd on a drinker (30%)
    constexpr std::uint32_t kRfkTagChBolt = 832;        // Chain Bolt nobody kicked (group)
    constexpr std::uint32_t kRfkTagChHumanPool = 833;   // the human-only pool (need=0, keepout=1; reported)
    // Row 10, Charlga heroic and hard mode (D8, D8H): twelve player-only stains growing 1 yd per 10 s, Stir the Blood's
    // 5 yd splash on each, the drinkers' Purity Spread kept off them.
    constexpr std::uint32_t kRfkTagChStain = 840;       // a stain, 20% a second
    constexpr std::uint32_t kRfkTagChStir = 842;        // Stir the Blood, 5 yd on a stain (50%)
    constexpr std::uint32_t kRfkTagChPurityH = 843;     // Purity, 6 yd on a drinker (60%)
    // Row 11, Our New Allies (D8H; reported): a hard hitter beside her on the tank (a partner who=tank), its cloud,
    // walkers crawling to pools (a crawl reaching its pool is the group's).
    constexpr std::uint32_t kRfkTagHmAbom = 850;        // the tank on the Abomination (partner who=tank; reported)
    constexpr std::uint32_t kRfkTagHmCloud = 851;       // its 8 yd cloud (5% a second; reported)
    constexpr std::uint32_t kRfkTagHmWalker = 852;      // a walker reaching its pool (reported)
    constexpr std::uint32_t kRfkFirstTag = kRfkTagRgPour;
    constexpr std::uint32_t kRfkLastTag = 859;
    static_assert(kRfkFirstTag == kWcLastTag + 11, "Razorfen Kraul's rows follow S0's shared block 740-749");
    struct RfkRowBlock
    {
        std::uint32_t row;
        std::uint32_t cycle;            // its cycle of `razorfen-kraul-shapes` (cycle=<k>/kRfkCycles)
        std::uint32_t firstTag;
        std::uint32_t lastTag;
    };
    constexpr RfkRowBlock kRfkRowBlocks[] = { { 1, 0, 750, 759 }, { 2, 1, 760, 769 }, { 3, 2, 770, 779 },
        { 4, 3, 780, 789 }, { 5, 4, 790, 799 }, { 6, 5, 800, 809 }, { 7, 6, 810, 819 }, { 8, 7, 820, 829 },
        { 9, 8, 830, 839 }, { 10, 9, 840, 849 }, { 11, 9, 850, 859 } };
    // The sweep's bar arrays (mod-dpssim tools/mechanics_sweep.py DRILL_BARS["razorfen-kraul-shapes"]).
    constexpr std::uint32_t kRfkBarTags[] = { 751, 754, 755, 756, 757, 760, 761, 770, 771, 772, 773, 775, 780, 781,
        782, 790, 791, 792, 802, 820, 831, 840, 842, 843 };
    constexpr std::uint32_t kRfkReferenceTags[] = { 751, 754, 755, 756, 757, 760, 761, 770, 771, 772, 773, 775, 780,
        781, 782, 790, 791, 792, 802, 820, 831, 840, 842, 843 };
    constexpr std::uint32_t kRfkGroupTags[] = { 752, 753, 774, 776, 793, 795, 801, 810, 811, 812, 813, 821, 830,
        832 };
    constexpr std::uint32_t kRfkReportedTags[] = { 750, 762, 794, 800, 833, 850, 851, 852 };
    constexpr std::uint32_t kRfkCycleMs = 60000;
    constexpr std::uint32_t kRfkCycles = 10;            // 600 s: razorfen-kraul-shapes:10 --duration 600
    // The rows' numbers (the Build specs; the drill's own choices marked).
    constexpr float kRfkSlickYd = 5.f;                  // Pour
    constexpr float kRfkTouchYd = 10.f;                 // D1 heroic: a chain is centers within 10 yd
    constexpr float kRfkChainApartYd = 8.f;             // the drill's chain: slicks 8 yd apart (touching)
    constexpr std::uint32_t kRfkPourEveryMs = 12000;
    constexpr std::uint32_t kRfkSparkMs = 3000;
    constexpr std::uint32_t kRfkBurnMs = 20000;         // heroic burning pool
    constexpr float kRfkBelchYd = 20.f;
    constexpr float kRfkBelchAngleDeg = 60.f;
    constexpr std::uint32_t kRfkCloneLook = 45204;      // Clone Me! (§7 #10 A, the user's GM probe)
    constexpr float kRfkBodyKitYd = 8.f;                // Might's cone and Fury's circle
    constexpr std::uint32_t kRfkReclaimMs = 6000;
    constexpr float kRfkThornsYd = 5.f;
    constexpr float kRfkLaneWidthYd = 4.f;
    constexpr std::uint32_t kRfkLaneMs = 2500;
    constexpr std::uint32_t kRfkDazeMs = 3000;
    constexpr std::uint32_t kRfkReclaimCastMs = 2500;   // 205013's own 2.5 s stands for the 3 s Reclaim (drill)
    constexpr std::uint32_t kRfkEarthbindSpell = 3600;  // the stand-in slow (Earthbind, 50%, Magic, 5 s)
    constexpr float kRfkSlamYd = 8.f;
    constexpr std::uint32_t kRfkSlamWindUpMs = 3000;
    constexpr std::uint32_t kRfkTotemHp = 4000;         // §3.6 heroic totem (the sweep runs at 60)
    constexpr float kRfkGoreYd = 4.f;
    constexpr float kRfkGoreAwayYd = 12.f;              // 10 to 15 yd from him
    constexpr std::uint32_t kRfkGoreHealthBandPct = 10; // BM-R1's suggested band
    constexpr std::uint32_t kRfkScreechMs = 2500;       // 205013's own 2.5 s stands for the 2 s Screech (drill)
    constexpr float kRfkPoolAwayYd = 25.f;              // 20 to 35 yd from her
    constexpr std::uint32_t kRfkWalkMs = 5000;          // 25 yd at 5 yd a second
    constexpr std::uint32_t kRfkPoolDrinkMs = 3000;
    constexpr std::uint32_t kRfkMaxStains = 12;
    constexpr float kRfkStainYd = 3.f;
    constexpr float kRfkStirYd = 5.f;

    // ---- Blackfathom Deeps shapes (Blackfathom Deeps build G1, HANDOFF §3.9 rows 1-11) ------------------------------
    // Tags 900-1049 (WP-0: free in every worktree and pending SQL), one block a boss: Baron 900, Ghamoo-ra 920,
    // Sarevess 940, Gelihast 960, Lorgus 980, Kelris 1000, Serra'kis 1010, Aku'mai and the hard mode 1030. Every tag
    // below is G1's proposal until the boss WP registers the same number for the same mechanic in its Logic header
    // (LESSONS rule 29; the report's table names the boss rows still to fill).
    //
    // Two drills and a program drill:
    // - `blackfathom-deeps-shapes`, rows 2-11 on flat ground (the sweep: `blackfathom-deeps-shapes:10 --duration
    //   600`, one 60 s cycle a row; row 9 without its depth part (F60): BM-B2 adds no `.mech test` key (its
    //   interfaces file, item 5), a shape at depth takes its z from Mechanic::PoolFloorZ and Depth::Column in D7's
    //   script, so the depth part is proven in the clears (`.dbtest bfd`) and BM-B2's host test; 1012-1029 kept).
    // - `blackfathom-deeps-rocks`, row 1 on Baron's rocks (map 48 only: the hop links are map 48's table, F17). The
    //   sweep cannot stand there: mod-dpssim creates each member with sMapMgr->CreateMap(48, player) before the group
    //   exists, and an instanceable map gives every unbound, groupless player its own instance
    //   (MapInstanced::CreateInstanceForPlayer, InstanceSaveMgr::PlayerGetDestinationInstanceId), so the five would
    //   stand in five copies. `.mech drill` has no map check: a GM in a Blackfathom Deeps instance with a bot group
    //   runs it standing at kBfdRocksGm facing kBfdRocksGmFacing (`.go xyz -341.8 36.7 -52.6 48 0`), a creature the
    //   tank holds on the ridge selected; every shape lands at the GM (at=gm) shifted to a rock.
    // - the program drill `blackfathom-deeps-static` (MechanicDescriptorDrills.h; row 7's hold, F47): a drill line
    //   cannot carry a bot condition, so the preset does.
    // Row 1, Baron Aquanis (`blackfathom-deeps-rocks`)
    constexpr std::uint32_t kBfdTagBaSwellRidge = 900;  // Swell on the ridge, a 23.8 by 12 line (30%)
    constexpr std::uint32_t kBfdTagBaSwellSmall = 901;  // Swell on the small island, a circle (30%)
    constexpr std::uint32_t kBfdTagBaSwellBig = 902;    // Swell on the big island, a circle (30%; the slowed member's)
    constexpr std::uint32_t kBfdTagBaSurge = 903;       // Surge, the Stack on the calm rock, short (group)
    constexpr std::uint32_t kBfdTagBaSlow = 904;        // the slowed member (Earthbind for Frostbolt's slow; reported)
    constexpr std::uint32_t kBfdTagBaFrostbolt = 905;   // Frostbolt nobody kicked (group)
    // Row 2, cycle 0, Ghamoo-ra (normal and the heroic geysers)
    constexpr std::uint32_t kBfdTagGhSpout = 920;       // Spout, the turning 45 by 4 line light, Spotted (Hit)
    constexpr std::uint32_t kBfdTagGhSpoutFloor = 921;  // its swept floor's contacts (LightsFloorTag; reported)
    constexpr std::uint32_t kBfdTagGhShell = 922;       // Shell Spin, 5 yd on him during Spout (10% a second)
    constexpr std::uint32_t kBfdTagGhGeyser = 923;      // heroic Geysers, 4 yd at members, 0.5 s apart (40%)
    constexpr std::uint32_t kBfdTagGhOrb = 924;         // a Water Orb's carrier (no damage; reported)
    constexpr std::uint32_t kBfdTagGhOrbDrop = 925;     // the orb's 3 yd circle where the carrier dropped it
    // Row 3, cycle 1, Ghamoo-ra heroic (F28: the carrier drops at the band's outer edge while the line turns)
    constexpr std::uint32_t kBfdTagGhSpoutH = 927;      // Spout, Spotted
    constexpr std::uint32_t kBfdTagGhSpoutFloorH = 928; // its floor's contacts (reported)
    constexpr std::uint32_t kBfdTagGhOrbH = 929;        // the heroic carrier (no damage; reported)
    constexpr std::uint32_t kBfdTagGhOrbDropH = 930;    // its circle at the band's edge (40% a second)
    // Row 4, cycle 2, Lady Sarevess (F33, F35)
    constexpr std::uint32_t kBfdTagSaArrows = 940;      // Cold Arrows, the 8 yd Spread on the marked
    constexpr std::uint32_t kBfdTagSaRod = 941;         // a lightning rod (2 yd, pct=0; reported)
    constexpr std::uint32_t kBfdTagSaFork = 942;        // normal Forked Lightning: her to the nearest rod, it to each
    constexpr std::uint32_t kBfdTagSaForkH = 943;       // heroic: every rod to every other, her to the nearest
    constexpr std::uint32_t kBfdTagSaLink = 944;        // heroic tornado links: her to a moving unit, live length
    constexpr std::uint32_t kBfdTagSaTornado = 945;     // a roaming tornado catching a member (4 yd at 4 yd a second)
    // Row 5, cycle 3, Gelihast's March (F41)
    constexpr std::uint32_t kBfdTagGeMarch = 960;       // a row wall to wall, two 6 yd gaps (30%)
    constexpr std::uint32_t kBfdTagGeMarchH = 961;      // heroic rows from different walls (60%)
    constexpr std::uint32_t kBfdTagGeSpear = 962;       // heroic Hurl Spear, 4 yd at a member (60%)
    // Row 6, cycle 4, Gelihast's net and adds (F40, F42 not shipped: the Puffer Carrier is killed in the kill order)
    constexpr std::uint32_t kBfdTagGeRoot = 963;        // the netted member's root (reported)
    constexpr std::uint32_t kBfdTagGeNet = 964;         // the net still standing at its end (group)
    constexpr std::uint32_t kBfdTagGeMuck = 965;        // a Muckdweller fixed on the netted member (reported)
    constexpr std::uint32_t kBfdTagGeOracle = 966;      // the Oracle still standing at its end (group)
    constexpr std::uint32_t kBfdTagGeMending = 967;     // Mending Tide nobody kicked (group)
    constexpr std::uint32_t kBfdTagGePuffer = 968;      // the Puffer Carrier's walk catching its member (60%)
    constexpr std::uint32_t kBfdTagGePufferBody = 969;  // the Puffer Carrier still standing at its end (group)
    // Row 7, cycle 5, Lorgus Jett (F47; the hold itself is `blackfathom-deeps-static`)
    constexpr std::uint32_t kBfdTagLoOverload = 980;    // Overload, 8 yd on him (70%)
    constexpr std::uint32_t kBfdTagLoTotem = 981;       // the Stormcall Totem still standing at its end (group)
    constexpr std::uint32_t kBfdTagLoBolt = 982;        // Lightning Bolt nobody kicked (group)
    constexpr std::uint32_t kBfdTagLoRecast = 983;      // the shield's recast nobody kicked (group)
    // Row 8, cycle 6, Twilight Lord Kelris (F52, F55)
    constexpr std::uint32_t kBfdTagKeDream = 1000;      // a named dreamer not through the Dream's door
    constexpr std::uint32_t kBfdTagKeLight = 1001;      // a dreamer that never found its light (jobtag; reported)
    constexpr std::uint32_t kBfdTagKeNightmare = 1002;  // a nightmare touched in the dream (pct=0; reported)
    constexpr std::uint32_t kBfdTagKeWaking = 1003;     // the Waking Nightmare catching the healer (40%)
    constexpr std::uint32_t kBfdTagKeMindBlast = 1004;  // Mind Blast nobody kicked (group)
    constexpr std::uint32_t kBfdTagKeTwin = 1005;       // heroic: the dreamer's waking light left empty (group)
    // Row 9, cycle 7, Old Serra'kis on flat ground (F63; the depth part, F60, is BM-B2's: 1012-1029 kept)
    constexpr std::uint32_t kBfdTagSeRush = 1010;       // Thresher's Rush, a 40 by 6 lane through a member (70%)
    constexpr std::uint32_t kBfdTagSeThrash = 1011;     // Thrash, 8 yd on him sparing his front (25% a second)
    // Row 10, cycle 8, Aku'mai (F70, F71)
    constexpr std::uint32_t kBfdTagAkBlast = 1030;      // Corrosive Blast, a 30 yd 60 degree cone at a member (60%)
    constexpr std::uint32_t kBfdTagAkPool = 1031;       // a Cleansing Pool nobody washed in (group)
    constexpr std::uint32_t kBfdTagAkSpit = 1032;       // Corrosive Spit, 4 yd under every member (40%)
    constexpr std::uint32_t kBfdTagAkPark = 1033;       // the tank parking her by its pool (pct=0; reported)
    constexpr std::uint32_t kBfdTagAkDark = 1034;       // the dark pool (need 0, kept out; reported)
    // Row 11, cycle 9, The Void (D8H; human only, reported but the kills and the kick)
    constexpr std::uint32_t kBfdTagHmWalker = 1040;     // a Voidspawn walking from its pool (crawl; reported)
    constexpr std::uint32_t kBfdTagHmVoidspawn = 1041;  // a Voidspawn still standing at its end (group)
    constexpr std::uint32_t kBfdTagHmBolt = 1042;       // a Void Globule's Shadow Bolt nobody kicked (group)
    constexpr std::uint32_t kBfdTagHmSeep = 1043;       // the Void Spit's lasting puddles (2% a second)
    // Live-only tags (the boss WPs' own; no drill line draws them, INT): 906 Baron's Surge hit on every other rock,
    // 907 a flooded rock's wash-off (BaronAquanisLogic.h); 946 the BarLatch id of Sarevess's Forked Lightning bar, no
    // shape (LadySarevessLogic.h); 984 Lorgus's zap of a spent charge, 985 his heroic thrown charges
    // (LorgusJettLogic.h); 1006 Kelris's Rude Awakening, the Dream's timeout (KelrisLogic.h); 1012 Serra'kis's wake
    // on everyone (OldSerrakisLogic.h, the first of the kept depth tags); 1035 a heroic globule's burst, 1036 a heroic
    // Spit puddle (AkumaiLogic.h); 1044 Dark Protection's rise and fall, 1045 a tenth Shadow Seep's death
    // (TheVoidLogic.h, log tags). Drill only: 927 and 928 (the live heroic Spout posts 920 and 921) and 941 (the live
    // rod is a unit, no shape).
    constexpr std::uint32_t kBfdFirstTag = kBfdTagBaSwellRidge;
    constexpr std::uint32_t kBfdLastTag = 1049;
    static_assert(kBfdFirstTag > kRfkLastTag, "Blackfathom Deeps' rows follow Razorfen Kraul's");
    // The tags kept for D7's depth shapes (row 9's depth part, F60): no drill line draws them (BM-B2 adds no key);
    // D7 uses 1012 for the live wake.
    constexpr std::uint32_t kBfdDepthFirstTag = 1012;
    constexpr std::uint32_t kBfdDepthLastTag = 1029;
    constexpr std::uint32_t kBfdNoCycle = 99;           // row 1: `blackfathom-deeps-rocks`, not a shapes cycle
    struct BfdRowBlock
    {
        std::uint32_t row;
        std::uint32_t cycle;            // its cycle of `blackfathom-deeps-shapes` (cycle=<k>/kBfdCycles)
        std::uint32_t firstTag;
        std::uint32_t lastTag;
    };
    constexpr BfdRowBlock kBfdRowBlocks[] = { { 1, kBfdNoCycle, 900, 919 }, { 2, 0, 920, 926 }, { 3, 1, 927, 939 },
        { 4, 2, 940, 959 }, { 5, 3, 960, 962 }, { 6, 4, 963, 979 }, { 7, 5, 980, 999 }, { 8, 6, 1000, 1009 },
        { 9, 7, 1010, 1029 }, { 10, 8, 1030, 1039 }, { 11, 9, 1040, 1049 } };
    // The sweep's bar arrays (mod-dpssim tools/mechanics_sweep.py DRILL_BARS["blackfathom-deeps-shapes"]).
    constexpr std::uint32_t kBfdBarTags[] = { 920, 922, 923, 925, 927, 930, 940, 942, 943, 944, 945, 960, 961, 962,
        968, 980, 1000, 1003, 1010, 1011, 1030, 1032, 1043 };
    constexpr std::uint32_t kBfdReferenceTags[] = { 920, 922, 923, 925, 927, 930, 940, 942, 943, 944, 945, 960, 961,
        962, 968, 980, 1000, 1003, 1010, 1011, 1030, 1032, 1043 };
    constexpr std::uint32_t kBfdGroupTags[] = { 964, 966, 967, 969, 981, 982, 983, 1004, 1005, 1031, 1041, 1042 };
    // Sunken Temple F-1b (R-1 BOT M1): Kelris's dream rows post the dream step's fixed judges 645 (a harmful cast
    // check at a unit in another phase) and 648 (combat lost on an open-world map) on open ground: reported, as WC's.
    constexpr std::uint32_t kBfdReportedTags[] = { 645, 648, 921, 924, 928, 929, 941, 963, 965, 1001, 1002, 1033,
        1034, 1040 };
    constexpr std::uint32_t kBfdCycleMs = 60000;
    constexpr std::uint32_t kBfdCycles = 10;            // 600 s: blackfathom-deeps-shapes:10 --duration 600
    // The rows' numbers (the Build specs; the drill's own choices marked).
    constexpr float kBfdSpoutLengthYd = 45.f;           // D2: 45 by 4, one turn in 16 s
    constexpr float kBfdSpoutWidthYd = 4.f;
    constexpr float kBfdSpoutDegPerSec = 22.5f;
    constexpr std::uint32_t kBfdSpoutMs = 16000;
    constexpr std::uint32_t kBfdSpoutWindUpMs = 3000;   // the wind-up: the light dark and still (lit=)
    constexpr std::uint32_t kBfdSpoutAheadMs = 1500;    // rule 103: the swept floor at least 1.5 s ahead
    constexpr float kBfdOrbitInnerYd = 5.f;             // the orbit band (BM-B1's strict Donut)
    constexpr float kBfdOrbitOuterYd = 17.8f;
    constexpr float kBfdForkWidthYd = 3.f;              // D3: Forked Lightning lines 3 yd wide
    constexpr float kBfdMarchGapYd = 6.f;               // D4: two 6 yd gaps a row, 57 yd in 8 s
    constexpr float kBfdMarchTravelYd = 57.f;
    constexpr float kBfdRushWidthYd = 6.f;              // D7: Thresher's Rush 40 by 6
    constexpr float kBfdThrashSpareDeg = 60.f;          // D7: Thrash spares his front (CircleSparingFront, F63)
    constexpr float kBfdPoolYd = 5.f;                   // D8: the Cleansing Pools
    // Row 4's rods (the drill's own: around the group's side of the stand-in, run frame <ahead>:<left> from it). The
    // lines are fixed lines from a shifted source turned by offset= (its shift is in the turned frame).
    struct BfdRod
    {
        float ahead;
        float left;
    };
    constexpr BfdRod kBfdRods[] = { { -4.f, 10.f }, { -4.f, -10.f }, { -16.f, 6.f }, { -16.f, -6.f } };
    // Row 10's pools (the drill's own, run frame from the stand-in): ranked 8, 6, 3 (most washes left first) and dark.
    constexpr BfdRod kBfdPools[] = { { -8.f, 14.f }, { -18.f, 14.f }, { -8.f, -14.f }, { -18.f, -14.f } };
    // Row 1 on Baron's rocks (NAVMESH-REPORT 5.1, the comps' centers; BM-B1's MechanicLinks.h table): the GM stands on
    // the ridge's center facing north (+x), so a shift=<ahead>:<left> is a world (x, y) offset.
    constexpr float kBfdRocksGmX = -341.8f;
    constexpr float kBfdRocksGmY = 36.7f;
    constexpr float kBfdRocksGmFacing = 0.f;
    constexpr BfdRod kBfdSmallIslandShift = { 5.8f, 18.5f };    // (-336.0, 55.2)
    constexpr BfdRod kBfdBigIslandShift = { 30.6f, 10.0f };     // (-311.2, 46.7)
    constexpr float kBfdRidgeSwellSourceAhead = -13.4f;         // the ridge's line: (-355.2, 38.0) north, 23.8 by 12
    constexpr float kBfdRidgeSwellSourceLeft = 1.3f;

    // Lady Sarevess's Forked Lightning load (F35, the marker load G1 measures against §3.6): the lines of one cast
    // with `rods` rods and `tornadoes` tornadoes (a tornado counts as a rod). Normal: her to the nearest rod, then that
    // rod to each other (rods lines). Heroic: every rod to every other, plus her to the nearest.
    constexpr std::uint32_t BfdForkLines(std::uint32_t rods, std::uint32_t tornadoes, bool heroic)
    {
        std::uint32_t const n = rods + tornadoes;
        if (!n)
            return 0;
        return heroic ? n * (n - 1) / 2 + 1 : n;
    }

    // The heroic tornadoes alive at a Forked Lightning cast k (0 first): two at the pull, one more every second
    // cycle (spec: "0 / 2, one more every second cycle").
    constexpr std::uint32_t BfdTornadoesAt(std::uint32_t castIndex)
    {
        return 2 + castIndex / 2;
    }

    // ---- Razorfen Downs shapes (Razorfen Downs build G1, HANDOFF §3.9 rows 1-8) ------------------------------------
    // Tags 1050-1199 (WP-0: free in every worktree and pending SQL; FACTS-FRAMEWORK §4.2), split per boss as
    // RazorfenDownsRework.h's IdSlices: shared S0 / KT 1050-1059, The Idol 1060-1079 (1070-1079 its heroic half),
    // Tuten'kash 1080-1099, Mordresh Fire Eye 1100-1119, Glutton 1120-1139, Ragglesnout 1140-1149 (no drill row: his
    // Spread, kicks and dispels are shapes earlier drills ran), Amnennar 1150-1169, The Long Cold 1170-1189, spare
    // 1190-1199. Every tag below is G1's proposal until the boss WP registers the same number for the same mechanic in
    // its Logic header (LESSONS rule 29; G1-TAGS-READY.txt and the report's table).
    //
    // One drill, `razorfen-downs-shapes`, rows 1-8 on flat ground, one 60 s cycle a row (the sweep:
    // `razorfen-downs-shapes:8 --duration 480`). The sweep cannot stand on map 129: mod-dpssim creates each member with
    // sMapMgr->CreateMap(129, player) before the group exists, and an instanceable map gives every unbound, groupless
    // player its own instance (as BFD's G1 found for map 48), so rows 1, 4 and 8's map geometry (the idol room's wave
    // exits, north-west and south-west, with north-east Plaguemaw's alone (HANDOFF s10 (d)); the wall-to-wall chords
    // of Tuten'kash's room west of the gong (s10 #14 A) from KT's WallRay; the spiral ramp and its landings) is proven
    // by the boss WPs' host tests and by `.dbtest rfd` GM stands in the clears. `.mech drill razorfen-downs-shapes` has
    // no map check: a GM may run it inside a Razorfen Downs instance with a bot group, every shape relative to the
    // stand-in.
    // Grammar added: `crossable=1` (MechanicCommand.cpp, F34) on row 4's strands. What no drill line can draw is named
    // at its row and in the report (F17's loose pack, F25's walker controls, the purge, the Cast Down teleport).
    // Row 1, cycle 0, The Idol's waves (D1; F17): packs every 20 s as kill-order bodies (Captain first), Flame Strike
    // kicked, Flame Spit and its fat, the fat under the pile dragged out
    constexpr std::uint32_t kRfdTagIdSpit = 1060;       // Flame Spit, 5 yd at a member (30%)
    constexpr std::uint32_t kRfdTagIdFat = 1061;        // the spit's fat, 8 s (2% a second; also under the pile)
    constexpr std::uint32_t kRfdTagIdStrike = 1062;     // Flame Strike, 5 yd under a member (30%)
    constexpr std::uint32_t kRfdTagIdStrikeKick = 1063; // Flame Strike nobody kicked (group)
    constexpr std::uint32_t kRfdTagIdWave = 1064;       // a wave body still standing at the next wave (group)
    // Row 2, cycle 1, The Idol's set pieces (D1; F20-F22): the Breath from a fixed point through a mark, the Meat
    // Hook to the farthest, the Chef's Cleaver re-faced by the tank, Plaguemaw's Putrid Belch
    constexpr std::uint32_t kRfdTagIdBreath = 1065;     // the Breath, a 40 yd 30 degree cone from the mouth (40%)
    constexpr std::uint32_t kRfdTagIdHook = 1066;       // Meat Hook, a 3 yd line from the Chef to the farthest (30%)
    constexpr std::uint32_t kRfdTagIdChef = 1067;       // the Chef's body: a DPS on it (body mode; reported)
    constexpr std::uint32_t kRfdTagIdCleaver = 1068;    // Cleaver, an 8 yd frontal on the Chef (30%)
    constexpr std::uint32_t kRfdTagIdBelch = 1069;      // Putrid Belch, 10 yd on Plaguemaw (30%)
    // Row 3, cycle 2, The Idol heroic (D1; F25): Patrons walking to Plaguemaw intercepted, Bloodlust and Stoke the
    // Oven kicked at two priorities, the heroic spits and Breath
    constexpr std::uint32_t kRfdTagIdPatron = 1070;     // a Patron reaching Plaguemaw (a crawl nobody met; group)
    constexpr std::uint32_t kRfdTagIdBloodlust = 1071;  // Bloodlust nobody kicked (group)
    constexpr std::uint32_t kRfdTagIdStoke = 1072;      // Stoke the Oven nobody kicked (group)
    constexpr std::uint32_t kRfdTagIdCaptain = 1073;    // the heroic Captain still standing (group)
    constexpr std::uint32_t kRfdTagIdSpitH = 1074;      // heroic Flame Spit, three at 50%
    constexpr std::uint32_t kRfdTagIdBreathH = 1075;    // heroic Breath (60%)
    constexpr std::uint32_t kRfdTagIdFatH = 1076;       // heroic fat (2% a second)
    // Row 4, cycle 3, Tuten'kash (D2; F32-F34, F37): crossable point strands, the bait onto the meet point, Pounce,
    // Web Spray and its fan, Spin kicked, the web's bodies, the heroic strands, a boxed-in crossing
    constexpr std::uint32_t kRfdTagTkStrand = 1080;     // a strand, 2 yd, crossable (a touch is a tug; reported)
    constexpr std::uint32_t kRfdTagTkStrandH = 1081;    // a heroic strand through a member (reported)
    constexpr std::uint32_t kRfdTagTkBait = 1082;       // the tug bait's hidden carried circle (pct=0; reported)
    constexpr std::uint32_t kRfdTagTkBaitJudge = 1083;  // the bait's carrier off the meet point (DropJudgeTag(1082))
    constexpr std::uint32_t kRfdTagTkPounce = 1084;     // Pounce, 5 yd on the meet point (30%)
    constexpr std::uint32_t kRfdTagTkSpray = 1085;      // Web Spray, a 20 yd 60 degree cone at a member (30%)
    constexpr std::uint32_t kRfdTagTkFan = 1086;        // the Spray's fan of strands from his feet (reported)
    constexpr std::uint32_t kRfdTagTkSpin = 1087;       // a Reaver's Spin nobody kicked (group)
    constexpr std::uint32_t kRfdTagTkBody = 1088;       // a Reaver or Fiend still standing (group)
    constexpr std::uint32_t kRfdTagTkMeet = 1089;       // the meet point where three strands cross (pct=0; reported)
    constexpr std::uint32_t kRfdTagTkFlood = 1090;      // the flood on the group: out across a strand (40%)
    // Row 5, cycle 4, Mordresh Fire Eye (D3; F39, F44): Fireball carried away from 12 standing skeletons in four
    // clusters, his step and Fire Nova, Bone Burst on a Flaming corpse, the heroic park of a lit add
    constexpr std::uint32_t kRfdTagMoSkeleton = 1100;   // an unlit skeleton (1 yd, pct=0; reported)
    constexpr std::uint32_t kRfdTagMoFireball = 1101;   // Fireball's 5 yd splash on the others (30%; heroic 50%)
    constexpr std::uint32_t kRfdTagMoNova = 1102;       // Fire Nova, 10 yd on him after his step (30%)
    constexpr std::uint32_t kRfdTagMoFlaming = 1103;    // a Flaming Skeleton still standing (group)
    constexpr std::uint32_t kRfdTagMoBurst = 1104;      // Bone Burst, 5 yd on the corpse (30%)
    constexpr std::uint32_t kRfdTagMoPark = 1105;       // heroic: the tank parking a lit add away (pct=0; reported)
    constexpr std::uint32_t kRfdTagMoKick = 1106;       // Fireball nobody kicked (group)
    // Row 6, cycle 5, Glutton (D4; F47, F48): five ranked corpses, the tank park before the meal, Bile carried onto a
    // corpse, its pool, Gore to the farthest, Frost Breath, Venom Spit
    constexpr std::uint32_t kRfdTagGlCorpse = 1120;     // a corpse (1.5 yd, pct=0; reported)
    constexpr std::uint32_t kRfdTagGlPark = 1121;       // the tank parking him by the best corpse (pct=0; reported)
    constexpr std::uint32_t kRfdTagGlBile = 1122;       // Bile, 4 yd carried (30%)
    constexpr std::uint32_t kRfdTagGlBileJudge = 1123;  // Bile's carrier off a corpse (DropJudgeTag(1122); reported)
    constexpr std::uint32_t kRfdTagGlPool = 1124;       // the Bile pool (2% a second)
    constexpr std::uint32_t kRfdTagGlGore = 1125;       // Gore, a 4 yd lane to the farthest (30%)
    constexpr std::uint32_t kRfdTagGlBreath = 1126;     // Frost Breath, a 15 yd frontal (30%)
    constexpr std::uint32_t kRfdTagGlSpit = 1127;       // Venom Spit, 5 yd under a member (30%)
    // Row 7, cycle 6, Amnennar the Coldbringer (D6; F57, F58, F60): four then eight spectre novas staggered round the
    // room, the Blizzard storm chasing its mark (fled), Death and Decay dragged out, Frostbolt and Shadow Bolt kicked
    constexpr std::uint32_t kRfdTagAmNova = 1150;       // a spectre's Frost Nova, 8 yd after a 2 s glow (30%)
    constexpr std::uint32_t kRfdTagAmNovaH = 1151;      // heroic, 10 yd (50%)
    constexpr std::uint32_t kRfdTagAmStorm = 1152;      // the Blizzard storm catching its mark (8%)
    constexpr std::uint32_t kRfdTagAmDecay = 1153;      // Death and Decay, 8 yd under him (10% a second)
    constexpr std::uint32_t kRfdTagAmFrostbolt = 1154;  // Frostbolt nobody kicked (group)
    constexpr std::uint32_t kRfdTagAmShadowBolt = 1155; // Shadow Bolt nobody kicked (group)
    // Row 8, cycle 7, The Long Cold (D6H; F69-F71): the stand-in climbs a 14 yd ramp and back, the group behind it
    // through drifting storms and novas spanning the ramp (hold short, pass after); the Cast Down teleport, the
    // landings and Deepening Cold are D6H's and KT's (no drill line)
    constexpr std::uint32_t kRfdTagLcStorm = 1170;      // a ramp storm, 5 yd (12% a second)
    constexpr std::uint32_t kRfdTagLcNova = 1171;       // a ramp spectre's Frost Nova, 10 yd across the ramp (50%)
    constexpr std::uint32_t kRfdTagLcShadowNova = 1172; // a shadow ramp spectre's Shadow Nova (50%)
    constexpr std::uint32_t kRfdTagLcStraggler = 1173;  // a non-healer more than 30 yd behind (leash; reported)
    // Live-only tags are the boss WPs' own (no drill line draws them): G1-TAGS-READY.txt keeps the table.
    constexpr std::uint32_t kRfdFirstTag = 1050;
    constexpr std::uint32_t kRfdLastTag = 1199;
    static_assert(kRfdFirstTag > kBfdLastTag, "Razorfen Downs' rows follow Blackfathom Deeps'");
    constexpr std::uint32_t kRfdSharedFirstTag = 1050;  // S0 / KT: no drill line
    constexpr std::uint32_t kRfdSharedLastTag = 1059;
    constexpr std::uint32_t kRfdRagglesnoutFirstTag = 1140; // D5: no drill row
    constexpr std::uint32_t kRfdRagglesnoutLastTag = 1149;
    constexpr std::uint32_t kRfdSpareFirstTag = 1190;
    constexpr std::uint32_t kRfdSpareLastTag = 1199;
    struct RfdRowBlock
    {
        std::uint32_t row;
        std::uint32_t cycle;            // its cycle of `razorfen-downs-shapes` (cycle=<k>/kRfdCycles)
        std::uint32_t firstTag;
        std::uint32_t lastTag;
    };
    constexpr RfdRowBlock kRfdRowBlocks[] = { { 1, 0, 1060, 1064 }, { 2, 1, 1065, 1069 }, { 3, 2, 1070, 1079 },
        { 4, 3, 1080, 1099 }, { 5, 4, 1100, 1119 }, { 6, 5, 1120, 1139 }, { 7, 6, 1150, 1169 },
        { 8, 7, 1170, 1189 } };
    // The sweep's bar arrays (mod-dpssim tools/mechanics_sweep.py DRILL_BARS["razorfen-downs-shapes"]).
    constexpr std::uint32_t kRfdBarTags[] = { 1060, 1061, 1062, 1065, 1066, 1068, 1069, 1074, 1075, 1076, 1084, 1085,
        1090, 1101, 1102, 1104, 1122, 1124, 1125, 1126, 1127, 1150, 1151, 1152, 1153, 1170, 1171, 1172 };
    constexpr std::uint32_t kRfdReferenceTags[] = { 1060, 1061, 1062, 1065, 1066, 1068, 1069, 1074, 1075, 1076, 1084,
        1085, 1090, 1101, 1102, 1104, 1122, 1124, 1125, 1126, 1127, 1150, 1151, 1152, 1153, 1170, 1171, 1172 };
    constexpr std::uint32_t kRfdGroupTags[] = { 1063, 1064, 1070, 1071, 1072, 1073, 1087, 1088, 1103, 1106, 1154,
        1155 };
    constexpr std::uint32_t kRfdReportedTags[] = { 1067, 1080, 1081, 1082, 1083, 1086, 1089, 1100, 1105, 1120, 1121,
        1123, 1173 };
    constexpr std::uint32_t kRfdCycleMs = 60000;
    constexpr std::uint32_t kRfdCycles = 8;             // 480 s: razorfen-downs-shapes:8 --duration 480
    // The rows' numbers (the Build specs; the drill's own choices marked).
    constexpr float kRfdIdolMouthAheadYd = 11.f;        // D1: the mouth fire 11.0 yd from the channel point (NM 5.1)
    constexpr float kRfdBreathLengthYd = 40.f;          // §7 #20 A
    constexpr float kRfdBreathAngleDeg = 30.f;
    constexpr float kRfdStrandWidthYd = 2.f;            // D2
    constexpr float kRfdPounceYd = 5.f;
    constexpr float kRfdRampWidthYd = 14.f;             // drill: a ramp 14 yd wide (spec 8-21, NM 8.5-25.5)
    constexpr float kRfdRampNovaYd = 10.f;              // D6H: a ramp nova spans it
    // Row 4's meet point and its three fixed strands (the drill's own, run frame <ahead>:<left> from the stand-in):
    // each strand's ends; all three cross at kRfdMeet.
    struct RfdPoint
    {
        float ahead;
        float left;
    };
    constexpr RfdPoint kRfdMeet = { -18.f, 12.f };
    struct RfdSegment
    {
        RfdPoint a;
        RfdPoint b;
    };
    constexpr RfdSegment kRfdMeetStrands[] = { { { -36.f, 12.f }, { 0.f, 12.f } }, { { -18.f, -6.f }, { -18.f, 30.f } },
        { { -30.f, 0.f }, { -6.f, 24.f } } };
    // Row 5's four clusters of three (the drill's own); the last one registered is the one he steps to (at=prev).
    constexpr RfdPoint kRfdClusters[] = { { -10.f, 14.f }, { -10.f, -14.f }, { -24.f, 8.f }, { -24.f, -8.f } };
    constexpr float kRfdClusterSpreadYd = 1.5f;
    // Row 6's corpses in a row 12 yd apart (the drill's own) and the park spot beside the best (the second).
    constexpr RfdPoint kRfdCorpses[] = { { 6.f, 16.f }, { -6.f, 16.f }, { -18.f, 16.f }, { -30.f, 16.f },
        { -42.f, 16.f } };
    constexpr RfdPoint kRfdGluttonPark = { -6.f, 10.f };
    // The park's circle: GluttonLogic.h Tune::kParkRadiusYd (2.5 yd since F-1d, R-1-B M2), so the drill asks the tank
    // for the live fight's precision; every point of it stays nearer the best corpse than any other.
    constexpr float kRfdGluttonParkYd = 2.5f;
    // Row 7's spectre spots round the group's side (the drill's own; away=3 moves each nova up to 3 yd).
    constexpr RfdPoint kRfdSpectreSpots[] = { { -8.f, 12.f }, { -8.f, -12.f }, { -22.f, 6.f }, { -22.f, -6.f },
        { -15.f, 18.f }, { -15.f, -18.f }, { -30.f, 12.f }, { -30.f, -12.f } };

    // ---- the 256-cap measure (HANDOFF §3.5 rule 118, §6 risk 3; FF F37, F58, flag 16) ----------------------------
    // BossMechanics.MaxActivePerMap (256) caps live mechanics per map, not markers. The three uncapped heroic loads,
    // counted at the worst case the Build specs allow (nothing snapped, kicked, killed or faded early), at a fight
    // time t (ms) of a kill at killMs, with the rule 20 basis (§3.6: 1,776 effective group DPS).
    constexpr std::uint32_t kRfdMaxActivePerMap = 256;
    constexpr std::uint64_t kRfdBasisEffectiveDps = 1776;
    constexpr std::uint32_t RfdKillMs(std::uint64_t health)
    {
        return static_cast<std::uint32_t>(health * 1000 / kRfdBasisEffectiveDps);
    }
    // Ticks of a timer that first fires at firstMs and every everyMs after it, up to and including t.
    constexpr std::uint32_t RfdFired(std::uint32_t t, std::uint32_t firstMs, std::uint32_t everyMs)
    {
        return t < firstMs ? 0u : (t - firstMs) / everyMs + 1;
    }
    // Tuten'kash heroic (S:435-462): a strand every 12 s from 12 s, Web Spray's 5 every 20 s from 20 s, three Reavers'
    // Spin every 10 s from his 60% (linear health: 40% of the kill time), each a persistent registry Line; plus
    // Pounce, the Spray cone and the bait's carried circle live at once.
    constexpr std::uint32_t RfdTutenkashStrandsAt(std::uint32_t t, std::uint32_t killMs)
    {
        std::uint32_t const spinFrom = killMs / 5 * 2;
        return RfdFired(t, 12000, 12000) + 5 * RfdFired(t, 20000, 20000) + 3 * RfdFired(t, spinFrom, 10000);
    }
    constexpr std::uint32_t RfdTutenkashPeak(std::uint32_t killMs)
    {
        return RfdTutenkashStrandsAt(killMs, killMs) + 3;
    }
    // Mordresh heroic (S:578-600): 12 skeletons, Rise every 30 s adds 2 more than it replaces (no deaths: 2 a Rise);
    // worst case every skeleton lit and parked (a Park each) and all bursting at once (a Bone Burst each), plus two
    // Fireballs and the Nova.
    constexpr std::uint32_t RfdMordreshSkeletonsAt(std::uint32_t t)
    {
        return 12 + 2 * (t / 30000);
    }
    constexpr std::uint32_t RfdMordreshPeak(std::uint32_t killMs)
    {
        return 2 * RfdMordreshSkeletonsAt(killMs) + 3;
    }
    // Amnennar heroic (S:1003-1038): spectres 3 at 55%, 6 at 30%, then one more every 20 s (linear health: 45% and
    // 70% of the kill time), each counted as a live circle (a hidden keep-clear one, the worst case); storms one every
    // 20 s from 10 s drifting for the fight; one Death and Decay (20 s every 25 s) and one Shadow Nova.
    constexpr std::uint32_t RfdAmnennarSpectresAt(std::uint32_t t, std::uint32_t killMs)
    {
        std::uint32_t const at55 = killMs / 20 * 9;
        std::uint32_t const at30 = killMs / 10 * 7;
        return t < at55 ? 0u : t < at30 ? 3u : 6u + (t - at30) / 20000;
    }
    constexpr std::uint32_t RfdAmnennarStormsAt(std::uint32_t t)
    {
        return RfdFired(t, 10000, 20000);
    }
    constexpr std::uint32_t RfdAmnennarPeak(std::uint32_t killMs)
    {
        return RfdAmnennarSpectresAt(killMs, killMs) + RfdAmnennarStormsAt(killMs) + 2;
    }
    // The Long Cold (S:909-972): about 187 s; the summit's spectres fill from 30% (about 115 s) through both climbs,
    // its storms drift, Death and Decay never fades (every 25 s from 70%, about 36 s), and a climb's ramp storms (10)
    // and ramp spectres (5) are live while a climb runs (both climbs' storms kept: 17, the worst case).
    constexpr std::uint32_t kRfdLongColdMs = 187000;
    constexpr std::uint32_t RfdLongColdPeak(std::uint32_t t)
    {
        std::uint32_t const spectres = t < 115000 ? 3u : 6u + (t - 115000) / 20000;
        return spectres + RfdAmnennarStormsAt(t) + 17 + 5 + RfdFired(t, 36000, 25000) + 2;
    }

    // ---- Maraudon shapes (Maraudon build G1, HANDOFF §3.9 rows 1-10) ------------------------------------------------
    // Tags 1200-1399 (WP-0: free in every worktree and pending SQL), 20 a boss in §3.9 order as MaraudonRework.h's
    // kDrillTags* slices: Noxxion 1200-1219, Razorlash 1220-1239, Lord Vyletongue 1240-1259, Meshlok the Harvester
    // 1260-1279, Celebras the Cursed 1280-1299, Rotgrip 1300-1319, Landslide 1320-1339, Tinkerer Gizlock 1340-1359,
    // Princess Theradras 1360-1379, Mother of the Centaur 1380-1399 (the hard mode: a GM drill only). No shared or
    // spare block. ONE TAG PER MECHANIC ON BOTH DIFFICULTIES (not RFD's heroic halves): a heroic-only mechanic has its
    // own tag. Every tag below is G1's proposal until the boss WP registers the same number for the same mechanic in
    // its Logic header (LESSONS rule 29; G1-TAGS-READY.txt).
    //
    // Two drills. `maraudon-shapes`: rows 1-9 on flat ground, one 60 s cycle a row (the sweep: `maraudon-shapes:9
    // --duration 540`), each row's normal shapes first and its heroic ones after at the heroic numbers (the sign-off
    // is at 60). `maraudon-mother`: row 10, the hard mode's five Khans compressed into one 60 s cycle, a GM drill only
    // (bots never fight the hard mode: no sweep bar). The sweep cannot stand on map 349 (mod-dpssim makes one instance
    // a member, as RFD's G1 found for map 129), so Landslide's room frame, Gizlock's ledge and Theradras's bond ring
    // are the boss WPs' host tests plus `.dbtest mara` GM stands; every shape here is relative to the stand-in (run
    // frame <ahead>:<left>, the group on the negative-ahead side as RFD's rows).
    // Grammar added (MechanicCommand.cpp, opt-in): `lanes ... count=<n> open=<i>[+<j>..] [crossopen=..]`
    // (LaneBuilder::Pattern, F66), `soak ... window=<lead>:<stay> lift=near` (ClaimWindow and LiftForClaimer, F39),
    // `circle ... drop=prefer ally=1` (DropSpotRule::PreferUnit on the crusted ally, F87). What no drill line can
    // draw is named on each row (the Spawns' speed ramp, a kill order by role, a count gate, mines set off by the
    // cone, a gaze from a fixed pillar): the boss WPs' host tests and the clears prove those.
    // row 1, Noxxion (D1; cycle 0)
    constexpr std::uint32_t kMaraTagNxShed = 1200;      // Shed landing, 5 yd at a member (35%; heroic 60%)
    constexpr std::uint32_t kMaraTagNxRupture = 1201;   // Rupture, five 5 yd circles on a 20 yd ring (35%; 60%)
    constexpr std::uint32_t kMaraTagNxPuddle = 1202;    // Slime Puddle, 4 yd lasting (5% a second; heroic 20%)
    constexpr std::uint32_t kMaraTagNxSpawn = 1203;     // a Spawn reaching Noxxion (a crawl nobody met; group)
    constexpr std::uint32_t kMaraTagNxReform = 1204;    // heroic: a re-formed Spawn reaching him (group)
    constexpr std::uint32_t kMaraTagNxVolley = 1205;    // Toxic Volley: live-only (no drill line)
    // row 2, Razorlash (D2; cycle 1)
    constexpr std::uint32_t kMaraTagRzLash = 1220;      // Lash, a 3 x 45 yd line through a member (40%; 70%)
    constexpr std::uint32_t kMaraTagRzHedge = 1221;     // Razor Hedge, a lasting not-Crossable line (Lacerated)
    constexpr std::uint32_t kMaraTagRzReap = 1222;      // Reap, a 120 degree 25 yd cone at a member (50%; 90%)
    constexpr std::uint32_t kMaraTagRzRoot = 1223;      // heroic: a Hedgeroot standing while 5+ hedges live (group)
    constexpr std::uint32_t kMaraTagRzBristle = 1224;   // Bristle: live-only
    // row 3, Lord Vyletongue (D3; cycle 2)
    constexpr std::uint32_t kMaraTagVySmoke = 1240;     // a Smoke cloud, 6 yd lasting (Choking)
    constexpr std::uint32_t kMaraTagVyBarrage = 1241;   // Barrage: a cloud's shelter soak short of its fill (group)
    constexpr std::uint32_t kMaraTagVyPop = 1242;       // Image pop, a 5 yd stun on the image (anchor=twin)
    constexpr std::uint32_t kMaraTagVyAmbush = 1243;    // heroic Ambush: still inside a cloud past 2 s (80%)
    constexpr std::uint32_t kMaraTagVyBackstab = 1244;  // heroic Backstab, 15 yd round a cloud outside the window
    constexpr std::uint32_t kMaraTagVyImage = 1245;     // an Image still standing at the next Vanish (group)
    constexpr std::uint32_t kMaraTagVyShots = 1246;     // Multi-Shot and Image Shoot: live-only
    // row 4, Meshlok the Harvester (D4; cycle 3)
    constexpr std::uint32_t kMaraTagMsSow = 1260;       // Sow, the seed RunOut 15 yd from him (spores 8%; 15%)
    constexpr std::uint32_t kMaraTagMsTankSeed = 1261;  // the tank's seed: a tank-only 17 yd hidden zone (reported)
    constexpr std::uint32_t kMaraTagMsCrop = 1262;      // heroic Bumper Crop: every carrier on one stack 16 yd out
    constexpr std::uint32_t kMaraTagMsPod = 1263;       // a Bog Pod still standing when ripe (Harvest; group)
    constexpr std::uint32_t kMaraTagMsStomp = 1264;     // War Stomp, 8 yd round him (35%; 60%)
    constexpr std::uint32_t kMaraTagMsPulse = 1265;     // Pod pulse: live-only
    // row 5, Celebras the Cursed (D5; cycle 4)
    constexpr std::uint32_t kMaraTagCeKeeper = 1280;    // the Keeper Within's 8 yd heal circle (pct=0; reported)
    constexpr std::uint32_t kMaraTagCeTranq = 1281;     // Twisted Tranquility (the body) nobody kicked (group)
    constexpr std::uint32_t kMaraTagCeShade = 1282;     // heroic: the Shade's channel (and the body's) not stopped
    constexpr std::uint32_t kMaraTagCeTreant = 1283;    // a treant reaching the spirit (a crawl nobody met; group)
    constexpr std::uint32_t kMaraTagCeRoots = 1284;     // Entangling Roots: live-only
    constexpr std::uint32_t kMaraTagCeTorn = 1285;      // Spirit torn down: live-only
    constexpr std::uint32_t kMaraTagCeWrath = 1286;     // Wrath and Curse of Theradras: live-only
    // row 6, Rotgrip (D6; cycle 5)
    constexpr std::uint32_t kMaraTagRgSlick = 1300;     // Blood Slick, 4 yd lasting (heroic forever, +1 yd a Thrash)
    constexpr std::uint32_t kMaraTagRgSnap = 1301;      // Snap, a 90 degree 12 yd cone at a member (40%; 70%)
    constexpr std::uint32_t kMaraTagRgRotjaw = 1302;    // heroic: a Young Rotjaw still standing (group)
    constexpr std::uint32_t kMaraTagRgScent = 1303;     // Blood Scent and Fatal Bite: live-only
    // row 7, Landslide (D7; cycle 6)
    constexpr std::uint32_t kMaraTagLsLane = 1320;      // Avalanche, 14.0 yd lanes, 3 of 5 from a pattern (40%)
    constexpr std::uint32_t kMaraTagLsCross = 1321;     // heroic From Every Wall: both axes and their cells (80%)
    constexpr std::uint32_t kMaraTagLsShard = 1322;     // a Shardling still standing (group)
    constexpr std::uint32_t kMaraTagLsTrample = 1323;   // Trample, an 8 yd line to a member beyond 15 yd (35%; 70%)
    constexpr std::uint32_t kMaraTagLsTrampleIn = 1324; // Trample in place, 10 yd round him (35%; 70%)
    constexpr std::uint32_t kMaraTagLsTremor = 1325;    // Tremor and Knock Away: live-only
    // row 8, Tinkerer Gizlock (D8; cycle 7)
    constexpr std::uint32_t kMaraTagGzBomb = 1340;      // Bomb, 5 yd at a member (30%; 60%)
    constexpr std::uint32_t kMaraTagGzMine = 1341;      // a normal Hypertech Mine, 3 yd (35%; a mound shows)
    constexpr std::uint32_t kMaraTagGzField = 1342;     // heroic: the unseen mine field (one ZoneSet; 70%)
    constexpr std::uint32_t kMaraTagGzGun = 1343;       // Goblin Dragon Gun, a 20 yd 30 degree turning cone (Spotted)
    constexpr std::uint32_t kMaraTagGzGunFloor = 1344;  // the Gun's swept floor (DrillLights tag + 1; reported)
    constexpr std::uint32_t kMaraTagGzDig = 1345;       // heroic Mine, Not Yours: a mine digging at the beacon (70%)
    constexpr std::uint32_t kMaraTagGzReward = 1346;    // Mine near him and Flash Bomb: live-only
    // row 9, Princess Theradras (D9; cycle 8)
    constexpr std::uint32_t kMaraTagThBoulder = 1360;   // Boulder, a 6 yd carried circle onto the bond's foot (40%)
    constexpr std::uint32_t kMaraTagThBoulderJudge = 1361;  // its carrier off the foot (DropJudgeTag(1360); reported)
    constexpr std::uint32_t kMaraTagThFoot = 1362;      // a bond's foot (pct=0 lasting point circle; reported)
    constexpr std::uint32_t kMaraTagThDust = 1363;      // Dust Field, a lasting circle on her (6%; heroic 8%)
    constexpr std::uint32_t kMaraTagThGaze = 1364;      // Repulsive Gaze, a look-away within 40 yd (30%; 60%)
    constexpr std::uint32_t kMaraTagThDevil = 1365;     // heroic Dust Devil, 5 yd on a roaming unit (20%)
    constexpr std::uint32_t kMaraTagThCrust = 1366;     // heroic Stone Crust: the crusted ally (pct=0; reported)
    constexpr std::uint32_t kMaraTagThCrustBurst = 1367;    // heroic: the crust's 10 yd burst nobody freed (30%)
    constexpr std::uint32_t kMaraTagThStump = 1368;     // heroic Gaze of the Stump: live-only (a gaze needs a unit)
    constexpr std::uint32_t kMaraTagThGrief = 1369;     // Grief and Stoneskin: live-only
    // Live use (D9 report): 1360, 1363-1365, 1367 and 1368 are posted live; 1361 is a log judge only, 1362 drill only
    // (the live drop spot is AssignCarriers plus PreferUnit), 1366 a live Decoy; 1370-1372 are D9's BarLatch ids.
    // Live-only ids beside the drill's: Vyletongue 1247-1250 (D3), Meshlok 1266-1269 (D4), Mother 1387-1389 (D9H
    // BarLatch ids).
    // row 10, Mother of the Centaur (D9H; `maraudon-mother`, a GM drill only)
    constexpr std::uint32_t kMaraTagMoMending = 1380;   // Gelk's Mother's Mending nobody kicked (group)
    constexpr std::uint32_t kMaraTagMoStampede = 1381;  // Kolk's Stampede, a 6 yd line at a far member (80%)
    constexpr std::uint32_t kMaraTagMoSweep = 1382;     // Magra's Reaping Sweep, a frontal on the Khan (80%)
    constexpr std::uint32_t kMaraTagMoStandard = 1383;  // Maraudos's War Standard still standing (group)
    constexpr std::uint32_t kMaraTagMoVolley = 1384;    // Veng's Volley, three 8 yd circles under members (60%)
    constexpr std::uint32_t kMaraTagMoKhan = 1385;      // a fight Khan still standing (group)
    constexpr std::uint32_t kMaraTagMoBlood = 1386;     // Blood of the Khans, Grief, Zaetar's root and heal: live-only

    constexpr std::uint32_t kMaraFirstTag = 1200;
    constexpr std::uint32_t kMaraLastTag = 1399;
    static_assert(kMaraFirstTag > kRfdLastTag, "Maraudon's rows follow Razorfen Downs'");
    constexpr std::uint32_t kMaraBlockSize = 20;        // MaraudonRework.h kDrillTags*: 20 a boss
    struct MaraRowBlock
    {
        std::uint32_t row;
        std::uint32_t cycle;            // its cycle of `maraudon-shapes` (cycle=<k>/kMaraCycles); row 10: 0, the
                                        // only cycle of `maraudon-mother`
        std::uint32_t firstTag;
        std::uint32_t lastTag;
    };
    constexpr MaraRowBlock kMaraRowBlocks[] = { { 1, 0, 1200, 1219 }, { 2, 1, 1220, 1239 }, { 3, 2, 1240, 1259 },
        { 4, 3, 1260, 1279 }, { 5, 4, 1280, 1299 }, { 6, 5, 1300, 1319 }, { 7, 6, 1320, 1339 },
        { 8, 7, 1340, 1359 }, { 9, 8, 1360, 1379 }, { 10, 0, 1380, 1399 } };
    // The sweep's bar arrays (mod-dpssim tools/mechanics_sweep.py DRILL_BARS["maraudon-shapes"]); row 10 has none.
    constexpr std::uint32_t kMaraBarTags[] = { 1200, 1201, 1202, 1220, 1221, 1222, 1240, 1242, 1243, 1244, 1260,
        1262, 1264, 1300, 1301, 1320, 1321, 1323, 1324, 1340, 1341, 1342, 1343, 1345, 1360, 1363, 1364, 1365, 1367 };
    constexpr std::uint32_t kMaraReferenceTags[] = { 1200, 1201, 1202, 1220, 1221, 1222, 1240, 1242, 1243, 1244,
        1260, 1262, 1264, 1300, 1301, 1320, 1321, 1323, 1324, 1340, 1341, 1342, 1343, 1345, 1360, 1363, 1364, 1365,
        1367 };
    constexpr std::uint32_t kMaraGroupTags[] = { 1203, 1204, 1223, 1241, 1245, 1263, 1281, 1282, 1283, 1302, 1322 };
    constexpr std::uint32_t kMaraReportedTags[] = { 1261, 1280, 1344, 1361, 1362, 1366 };
    // Lasting zones: two ticks a run under the sweep's bar (the RFD convention; DRILL_BARS "gated" value 2).
    constexpr std::uint32_t kMaraTickedTags[] = { 1202, 1221, 1240, 1244, 1300, 1363 };
    // Row 10's tags (`maraudon-mother`; no bar).
    constexpr std::uint32_t kMaraMotherTags[] = { 1380, 1381, 1382, 1383, 1384, 1385 };
    // The live-only numbers G1 named (no drill line; the boss WPs' own registry tags).
    constexpr std::uint32_t kMaraLiveOnlyTags[] = { 1205, 1224, 1246, 1265, 1284, 1285, 1286, 1303, 1325, 1346, 1368,
        1369, 1386 };
    constexpr std::uint32_t kMaraCycleMs = 60000;
    constexpr std::uint32_t kMaraCycles = 9;            // 540 s: maraudon-shapes:9 --duration 540
    constexpr std::uint32_t kMaraHeroicFromMs = 30000;  // each row's heroic half starts here

    // The rows' numbers (the Build specs; the drill's own choices marked).
    constexpr float kMaraShedYd = 5.f;                  // D1
    constexpr float kMaraRuptureRingYd = 20.f;
    constexpr std::uint32_t kMaraRuptureCount = 5;
    constexpr float kMaraPuddleYd = 4.f;
    constexpr float kMaraLashLengthYd = 45.f;           // D2
    constexpr float kMaraLashWidthYd = 3.f;
    constexpr float kMaraHedgeStartYd = 6.f;            // the hedge from 6 yd out along the line
    constexpr float kMaraHedgeLengthYd = 39.f;
    constexpr float kMaraReapYd = 25.f;
    constexpr float kMaraReapAngleDeg = 120.f;
    constexpr float kMaraCloudYd = 6.f;                 // D3
    constexpr float kMaraBackstabYd = 15.f;
    constexpr std::uint32_t kMaraClaimLeadMs = 1500;    // the get-in: bots in for the last 1.5 s (§7 #6 A)
    constexpr std::uint32_t kMaraHeroicClaimLeadMs = 1200;  // D3's heroic lead (Tune::kBarrageLeadMs): under Ambush
    constexpr std::uint32_t kMaraClaimStayMs = 100;     // BM-MA1: stay 0-100 ms for the heroic Ambush (> 2 s)
    constexpr std::uint32_t kMaraAmbushInsideMs = 2000; // heroic Ambush: on whoever stays in a cloud past 2 s
    constexpr float kMaraBarrageSoakYd = 5.f;           // D3 kBarrageSoakRadiusYd: the get-in soak a yard inside
    constexpr std::uint32_t kMaraCloudEdgeLeadMs = 150; // the yard from cloud edge to soak at 7 yd/s (R-1-BOT Minor 3)
    constexpr float kMaraSowYd = 15.f;                  // D4: the 12 yd reach plus D4's 3 yd bot margin
    constexpr float kMaraCropYd = 16.f;                 // D4: the heroic pile 16 yd out
    constexpr float kMaraTankSeedYd = 17.f;
    constexpr float kMaraStompYd = 8.f;
    constexpr float kMaraKeeperYd = 8.f;                // D5: the heal circle, the spirit 15 yd from him
    constexpr float kMaraSpiritAheadYd = -15.f;
    constexpr float kMaraTreantFromYd = 33.f;           // 18 yd beyond the spirit
    constexpr float kMaraSlickYd = 4.f;                 // D6
    constexpr float kMaraSnapYd = 12.f;
    constexpr float kMaraLaneYd = 14.f;                 // D7: five 14.0 yd lanes (§10 D7 Q1 A: the whole floor)
    constexpr float kMaraRowYd = 14.2f;                 // D7: five 14.2 yd heroic rows (crosswidth=)
    constexpr std::uint32_t kMaraLaneCount = 5;
    constexpr float kMaraFrameAlongYd = 71.f;           // the frame along the lanes, 5 x 14.2 (the rows tile it)
    constexpr float kMaraFrameAcrossYd = 70.f;          // the frame across the lanes, 5 x 14.0
    constexpr float kMaraTrampleWidthYd = 8.f;
    constexpr float kMaraTrampleInYd = 10.f;
    constexpr float kMaraBombYd = 5.f;                  // D8
    constexpr float kMaraMineYd = 3.f;
    constexpr std::uint32_t kMaraNormalMineCap = 16;
    constexpr float kMaraGunYd = 20.f;
    constexpr float kMaraGunAngleDeg = 30.f;
    constexpr float kMaraGunDegPerSec = 30.f;
    constexpr std::uint32_t kMaraGunMs = 8000;
    constexpr float kMaraBoulderYd = 6.f;               // D9
    constexpr float kMaraBondRingYd = 20.f;             // bonds 20 yd from the Remains, 120 degrees apart
    constexpr float kMaraDevilYd = 5.f;
    constexpr float kMaraCrustBurstYd = 10.f;
    struct MaraPoint
    {
        float ahead;
        float left;
    };
    // Row 3's clouds (the drill's own): three normal ones, two heroic ones far enough apart that their 15 yd Backstab
    // rings leave the stand-in and the gap between them clear.
    constexpr MaraPoint kMaraClouds[] = { { -12.f, 10.f }, { -12.f, -10.f }, { -24.f, 0.f } };
    constexpr MaraPoint kMaraHeroicClouds[] = { { -20.f, 16.f }, { -20.f, -16.f } };
    // Row 1's heroic puddles (the drill's own) and the re-formed Spawns' starts on them (polar, run frame).
    constexpr MaraPoint kMaraHeroicPuddles[] = { { -16.f, 8.f }, { -16.f, -8.f } };
    // Row 9: the Remains 20 yd behind her (her stock spawn 20 yd from it, §7 #24 B; the drill's own frame) and the
    // three bond feet 20 yd from it, 120 degrees apart at bearings 60, 180 and 300 from the run's facing (Stone, Dust,
    // Sight): Stone's and Sight's 20 yd from her, Dust's 40 yd behind.
    constexpr MaraPoint kMaraRemains = { -20.f, 0.f };
    constexpr MaraPoint kMaraBondFeet[] = { { -10.f, 17.32f }, { -40.f, 0.f }, { -10.f, -17.32f } };
    // Row 2's hedge bearings (the drill's own, toward the group's side) and their sources 6 yd out.
    constexpr float kMaraHedgeBearings[] = { 135.f, 225.f, 160.f, 200.f, 110.f };

    // ---- the 256-cap measure (HANDOFF §3.5 rule 137, §6; FF F80, §7 #8 A) -------------------------------------------
    // BossMechanics.MaxActivePerMap (256) caps live mechanics per map; a ZoneSet counts once however many circles it
    // holds. The uncapped heroic loads at the worst case the Build specs allow (nothing set off, cut or faded early),
    // at fight time t (ms), with the pinned rule 20 basis (§3.6: about 3,930 effective group DPS).
    constexpr std::uint32_t kMaraMaxActivePerMap = 256;
    constexpr std::uint64_t kMaraBasisEffectiveDps = 3930;
    constexpr std::uint32_t MaraKillMs(std::uint64_t health)
    {
        return static_cast<std::uint32_t>(health * 1000 / kMaraBasisEffectiveDps);
    }
    constexpr std::uint32_t MaraFired(std::uint32_t t, std::uint32_t firstMs, std::uint32_t everyMs)
    {
        return t < firstMs ? 0u : (t - firstMs) / everyMs + 1;
    }
    // Gizlock (S:1565-1599): Bomb at 6 s then every 12 s, two Bombs a cast, 2 mines a Bomb (heroic 3), normal capped
    // at 16. Normal mines are TwoRingMines (a trigger and a ring: two registry mechanics each); the heroic field is
    // one ZoneSet (the digging mines move inside it). Plus the two Bombs, the Gun's cone and the beacon live at once.
    constexpr std::uint32_t MaraGizlockMinesAt(std::uint32_t t, bool heroic)
    {
        std::uint32_t const mines = MaraFired(t, 6000, 12000) * 2 * (heroic ? 3u : 2u);
        return heroic ? mines : std::min(mines, kMaraNormalMineCap);
    }
    constexpr std::uint32_t MaraGizlockPeak(std::uint32_t t, bool heroic)
    {
        return (heroic ? 1u : 2u * MaraGizlockMinesAt(t, false)) + 2 + 1 + (heroic ? 1u : 0u);
    }
    // The same heroic field had it been one Zone per mine (the fallback §7 #8 A ruled out): two each.
    constexpr std::uint32_t MaraGizlockPeakPerMine(std::uint32_t t)
    {
        return 2u * MaraGizlockMinesAt(t, true) + 2 + 1 + 1;
    }
    // Razorlash heroic (S:523-554): a hedge per Lash (6 s, then every 10 s) never wilts; plus the Lash and Reap.
    constexpr std::uint32_t MaraRazorlashPeak(std::uint32_t t)
    {
        return MaraFired(t, 6000, 10000) + 2;
    }
    // Rotgrip heroic (S:1200-1236): a slick per Puncture (every 6 s) and per Snap victim (8 s, then every 12 s), all
    // forever; plus Snap's cone. Young Rotjaws are units, not mechanics.
    constexpr std::uint32_t MaraRotgripPeak(std::uint32_t t)
    {
        return MaraFired(t, 6000, 6000) + MaraFired(t, 8000, 12000) + 1;
    }

    // ---- Sunken Temple shapes (Sunken Temple build G1, HANDOFF §3.9 rows 1-8; FF §11 shapes 1-8) -----------------
    // Tags 1400-1599 (WP-0: free in every worktree and pending SQL), the SunkenTempleRework.h kDrillTag* slices:
    // shared 1400-1409, Dreamscythe 1410-1429, Weaver 1430-1449, Morphaz and Hazzas 1450-1469, Jammal'an and Ogom
    // 1470-1489, the Avatar of Hakkar 1490-1509, the Shade of Eranikus 1510-1529, Wake the Dreamer (the Shade's hard
    // mode) 1530-1539, Atal'alarion 1540-1559, The Wardens Return (his hard mode) 1560-1569, the six Defenders
    // 1570-1589, spare 1590-1599. ONE TAG PER MECHANIC ON BOTH DIFFICULTIES (Maraudon's convention); a heroic-only or
    // hard-mode-only mechanic has its own tag. The Defenders' powers are one tag each wherever they run (the statue
    // Defenders, the pit Defenders and Atal'alarion's taken powers: KT-ST's DefenderKit values carry the D8 numbers).
    // Every tag below is G1's proposal until the boss WP registers the same number for the same mechanic in its
    // Logic header (LESSONS rule 29; G1-TAGS-READY.txt).
    //
    // Two drills. `sunken-temple-shapes`: rows 1-7 on flat ground, one 60 s cycle a row (the sweep:
    // `sunken-temple-shapes:7 --duration 420`), each row's normal shapes in 0-30 s and its heroic ones in 30-60 s at
    // the heroic numbers (the sign-off is at 60). `sunken-temple-wardens`: row 8, The Wardens Return's pit (a held pit
    // Defender on his seal while the tank walks the boss in, the AoE clip measured, the Defenders' powers), a GM drill
    // only (bots never arm a hard mode: no sweep bar). The sweep cannot stand on map 109 (mod-dpssim makes one
    // instance a member, as Maraudon's and RFD's G1 found): every shape is relative to the stand-in (run frame
    // <ahead>:<left>, the group on the negative-ahead side). Rows 1 and 7 lean on the boss WPs' host tests and
    // `.dbtest sunk` GM stands for the real hall and the pit's water (HANDOFF §3.9). No new grammar: row 1 uses
    // BM-ST1's `knock`, row 3 the WC phased bot's `dream`.
    // What no drill line can draw (the boss WPs' host tests and the clears prove it): the Driven Out teleport past
    // the mist line, a kill body in the dream (Eternal Slumber's shell: `clone` has no phase), the Bloodkeepers'
    // walk (a rooted kill body here), Divine Storm's grip, the throws on a hit (Acid Breath 8 yd, Wing Buffet 15 yd,
    // Tail Sweep 10 yd, Sweeping Slam 20 yd: `knock` throws every member, not the ones hit), holds at 20%
    // (HoldEntry), the dispels (DispelEntry) and the pit's water.
    // shared (rule 146, the two worlds' side combinations; row 3 only, no boss registers them)
    constexpr std::uint32_t kSunkTagSideDreamOnAwake = 1400;    // a dream-only circle under an awake member (0)
    constexpr std::uint32_t kSunkTagSideAwakeOnDream = 1401;    // an awake-only circle under a dreamer (0)
    constexpr std::uint32_t kSunkTagSideBoth = 1402;    // a both-world circle (phasemask=3), dreamer or awake
    // row 1, Dreamscythe (D1; cycle 0)
    constexpr std::uint32_t kSunkTagDsBath = 1410;      // Acid Bath, the full-width strip behind him (25%; 50% a s)
    constexpr std::uint32_t kSunkTagDsBreath = 1411;    // Acid Breath, a 7 x 15 yd line on the tank's half (40%; 50%)
    constexpr std::uint32_t kSunkTagDsLane = 1412;      // the breath's lane lingering 6 s (5%; heroic 25% a s)
    constexpr std::uint32_t kSunkTagDsTurnBack = 1413;  // Turn Back, a 5 yd Stack on the tank
    constexpr std::uint32_t kSunkTagDsTurnAlone = 1414; // Turn Back's throw on a member alone (knock alone=1)
    constexpr std::uint32_t kSunkTagDsGale = 1415;      // Gale, a 10 yd Stack on him through four gusts
    constexpr std::uint32_t kSunkTagDsGaleFar = 1416;   // Gale's gusts: past 10 yd of him at the end (knock far=10)
    constexpr std::uint32_t kSunkTagDsPool = 1417;      // heroic Acid Pool, 3 yd behind the group (ONE ZoneSet; 25%)
    constexpr std::uint32_t kSunkTagDsDrivenOut = 1418; // Driven Out (the mist line): live-only
    constexpr std::uint32_t kSunkTagDsAdvance = 1419;   // the advance and No Way Back: live-only
    // row 2, Weaver (D2; cycle 1)
    constexpr std::uint32_t kSunkTagWvSpit = 1430;      // Acid Spit, two 5 yd Spreads on the pair (40%; 50%)
    constexpr std::uint32_t kSunkTagWvPool = 1431;      // the Spit's pool, 4 yd lasting (5% a s; ONE ZoneSet live)
    constexpr std::uint32_t kSunkTagWvLance = 1432;     // Dream Lance, a count-1 helper Soak short (group)
    constexpr std::uint32_t kSunkTagWvBuffet = 1433;    // Wing Buffet, two 8 yd Spreads on the pair (40%; 50%)
    constexpr std::uint32_t kSunkTagWvCrossed = 1434;   // heroic Crossed Threads: the other pair's helper (group)
    constexpr std::uint32_t kSunkTagWvBound = 1435;     // Bound Fates (beam, echo): live-only
    constexpr std::uint32_t kSunkTagWvLanced = 1436;    // Lanced: live-only
    // row 3, Morphaz and Hazzas (D3; cycle 2)
    constexpr std::uint32_t kSunkTagPrBreath = 1450;    // Corrupted Breath, a cone on the tank (40%; 50%)
    constexpr std::uint32_t kSunkTagPrFlame = 1451;     // Animate Flame, 5 yd, its fire 40 s (5% a s; ONE ZoneSet live)
    constexpr std::uint32_t kSunkTagPrFireSoak = 1452;  // Lucid Dreaming's fire Soak for the awake (group)
    constexpr std::uint32_t kSunkTagPrRocks = 1453;     // Falling Rocks, a dream-only circle on a dreamer (40%; 50%)
    constexpr std::uint32_t kSunkTagPrShell = 1454;     // Eternal Slumber's shell (a dream kill body): live-only
    constexpr std::uint32_t kSunkTagPrBurst = 1455;     // the Slumber burst (HitBothWorlds): live-only
    constexpr std::uint32_t kSunkTagPrNobody = 1456;    // nobody awake: live-only, D3's log lines (its hit is 1457)
    constexpr std::uint32_t kSunkTagPrSleeperBreath = 1457; // the breath on the sleepers (1456's hit): live-only
    constexpr std::uint32_t kSunkTagPrDream = 1458;     // Lucid Dreaming, a named bot not through (dream tag=)
    constexpr std::uint32_t kSunkTagPrFury = 1459;      // Nightmare's Fury and Wake Up: live-only
    // row 4, Jammal'an and Ogom (D4; cycle 3)
    constexpr std::uint32_t kSunkTagJoNova = 1470;      // Holy Nova, 6 yd lasting, a burst every 2 s (10%)
    constexpr std::uint32_t kSunkTagJoSmite = 1471;     // Smite nobody kicked (group)
    constexpr std::uint32_t kSunkTagJoScream = 1472;    // Psychic Scream, out of 15 yd round Jammal'an (2.5 s)
    constexpr std::uint32_t kSunkTagJoConsecration = 1473;  // Consecration, 10 yd under Ogom (10% / 20% a s)
    constexpr std::uint32_t kSunkTagJoStorm = 1474;     // Divine Storm (the grip): live-only
    constexpr std::uint32_t kSunkTagJoOrder = 1475;     // the kill order (partner: Ogom first, flipped; reported)
    constexpr std::uint32_t kSunkTagJoDispels = 1476;   // Holy Fire, Sermon, Hammers, Weakness: live-only
    constexpr std::uint32_t kSunkTagJoOther = 1477;     // Mass Penance, Holy Strike, Shadow Bolt: live-only
    constexpr std::uint32_t kSunkTagJoDevoured = 1478;  // heroic Devoured: live-only
    // row 5, the Avatar of Hakkar (D5; cycle 4)
    constexpr std::uint32_t kSunkTagAvBlood = 1490;     // Corrupted Blood, 5 / 8 yd lasting Spread on the carriers
    constexpr std::uint32_t kSunkTagAvDrain = 1491;     // Drain Blood, a 20 yd cone on the tank, clean members out
    constexpr std::uint32_t kSunkTagAvDrink = 1492;     // the carriers' Soak in the cone short (group)
    constexpr std::uint32_t kSunkTagAvKeeper = 1493;    // a Bloodkeeper still standing at its flame (group)
    constexpr std::uint32_t kSunkTagAvSpat = 1494;      // heroic spat pool, 4 / 5 yd lasting (20% a s; one ZoneSet)
    constexpr std::uint32_t kSunkTagAvAim = 1495;       // heroic: the tank's quarter turn (FrontalAimEntry): live-only
    constexpr std::uint32_t kSunkTagAvOther = 1496;     // Blood Nova, the dispels, the fed flames: live-only
    // row 6, the Shade of Eranikus (D6; cycle 5)
    constexpr std::uint32_t kSunkTagShCloud = 1510;     // a Deep Slumber cloud, 5 yd lasting (5% a s)
    constexpr std::uint32_t kSunkTagShNightmare = 1511; // Waking Nightmare: a cloud's Soak short (group)
    constexpr std::uint32_t kSunkTagShRoar = 1512;      // Bellowing Roar nobody kicked (group)
    constexpr std::uint32_t kSunkTagShBreath = 1513;    // Corrosive Breath, a cone on the tank (40%; 50%)
    constexpr std::uint32_t kSunkTagShTail = 1514;      // Tail Sweep, the rear cone (40%; 50%)
    constexpr std::uint32_t kSunkTagShDreamwalker = 1515;   // the Dreamwalker still standing at the wake (group)
    constexpr std::uint32_t kSunkTagShWhelp = 1516;     // heroic: a whelp reaching the group (group)
    constexpr std::uint32_t kSunkTagShPersonal = 1517;  // heroic: a personal Nightmare catching its sleeper (40%;
                                                        // live, D6 logs it only: the chaser's onArrive)
    constexpr std::uint32_t kSunkTagShOther = 1518;     // Lethargic Poison, Sleep, Restless: live-only
    // row 6's heroic half at the hard mode's numbers, Wake the Dreamer (D6H)
    constexpr std::uint32_t kSunkTagHmBed = 1530;       // a stage 2 bed where an add died, short (group)
    constexpr std::uint32_t kSunkTagHmLull = 1531;      // a Wyrmkin's Lull nobody kicked (group)
    constexpr std::uint32_t kSunkTagHmCleave = 1532;    // a Scalebane's Cleave, a frontal on its tank (50%)
    constexpr std::uint32_t kSunkTagHmWanderer = 1533;  // a Wanderer reaching a cloud (group)
    constexpr std::uint32_t kSunkTagHmBrood = 1534;     // a brood add still standing (group)
    constexpr std::uint32_t kSunkTagHmHolds = 1535;     // the held kills at 20%, the waves: live-only
    // row 7, Atal'alarion (D7; cycle 6)
    constexpr std::uint32_t kSunkTagAtChain = 1540;     // a seal's Park circle, the boss walked in (pct=0; reported)
    constexpr std::uint32_t kSunkTagAtMissed = 1541;    // the chain missed (Unbound): live-only
    constexpr std::uint32_t kSunkTagAtTremor = 1542;    // Ground Tremor, out of 20 yd round him (50%; 75%)
    constexpr std::uint32_t kSunkTagAtSlam = 1543;      // Sweeping Slam, a 10 yd cone, tank exempt (40%; 50%)
    constexpr std::uint32_t kSunkTagAtSpot = 1544;      // the tank's Spot toward the next seal (reported)
    constexpr std::uint32_t kSunkTagAtOther = 1545;     // Let the Blood Flow, Fury, the bind's roar: live-only
    // row 8, The Wardens Return (D7H; `sunken-temple-wardens`, a GM drill only)
    constexpr std::uint32_t kSunkTagWrSeal = 1560;      // the pit Defender's seal, the boss walked in (pct=0)
    constexpr std::uint32_t kSunkTagWrDefender = 1561;  // a pit Defender still standing (the held kill body)
    constexpr std::uint32_t kSunkTagWrClip = 1562;      // the AoE clip measure: members within 8 yd of him (pct=0)
    constexpr std::uint32_t kSunkTagWrFury = 1563;      // Fury and the taken-power feathers: live-only
    // the six Defenders' powers (D8; everywhere: the statue pulls, the pit, Atal'alarion's taken powers)
    constexpr std::uint32_t kSunkTagDfRending = 1570;   // Gasher's Rending Strikes: live-only
    constexpr std::uint32_t kSunkTagDfFrailty = 1571;   // Zul'Lor's Frailty: live-only
    constexpr std::uint32_t kSunkTagDfCleave = 1572;    // Zul'Lor's Cleave, a frontal on his tank (40%)
    constexpr std::uint32_t kSunkTagDfFork = 1573;      // Zolo's Forked Lightning, an 8 yd Spread (20%; 30%)
    constexpr std::uint32_t kSunkTagDfTotem = 1574;     // Zolo's Skeleton Totem still standing (group)
    constexpr std::uint32_t kSunkTagDfShieldWall = 1575;    // Loro's Shield Wall: the front-half judge (pct=0)
    constexpr std::uint32_t kSunkTagDfVolley = 1576;    // Hukku's Shadow Bolt Volley nobody kicked (group)
    constexpr std::uint32_t kSunkTagDfGuardians = 1577; // Hukku's Guardians still standing (group)
    constexpr std::uint32_t kSunkTagDfWard = 1578;      // Mijan's Healing Ward still standing (group)
    constexpr std::uint32_t kSunkTagDfOther = 1579;     // Healing Wave, Shield Slam, Renew: live-only

    constexpr std::uint32_t kSunkFirstTag = 1400;
    constexpr std::uint32_t kSunkLastTag = 1599;
    static_assert(kSunkFirstTag > kMaraLastTag, "Sunken Temple's rows follow Maraudon's");
    struct SunkTagBlock
    {
        std::uint32_t firstTag;
        std::uint32_t lastTag;
        std::uint32_t row;              // its §3.9 row (0: the shared block and the spare)
        std::uint32_t cycle;            // its cycle of `sunken-temple-shapes` (kSunkNoCycle: none)
        bool wardens;                   // may appear in `sunken-temple-wardens`
    };
    constexpr std::uint32_t kSunkNoCycle = 99;
    // SunkenTempleRework.h kDrillTagBlocks, in order. The Defenders' powers run in row 7 (Atal'alarion's taken Shield
    // Wall: the front-half judge) and in the GM drill; the shared block in row 3 (the side combinations).
    constexpr SunkTagBlock kSunkTagBlocks[] = { { 1400, 1409, 0, 2, false }, { 1410, 1429, 1, 0, false },
        { 1430, 1449, 2, 1, false }, { 1450, 1469, 3, 2, false }, { 1470, 1489, 4, 3, false },
        { 1490, 1509, 5, 4, false }, { 1510, 1529, 6, 5, false }, { 1530, 1539, 6, 5, false },
        { 1540, 1559, 7, 6, false }, { 1560, 1569, 8, kSunkNoCycle, true }, { 1570, 1589, 0, 6, true },
        { 1590, 1599, 0, kSunkNoCycle, false } };
    // The sweep's bar arrays (mod-dpssim tools/mechanics_sweep.py DRILL_BARS["sunken-temple-shapes"]); row 8 has none.
    // F-1b (R-1 BOT N1, M1): the wrong-side circles 1400 and 1401 are gated at 0 (a hit is the rule 146 leak), and so
    // are the dream step's fixed judges 646 (a helpful cast check across the worlds), 647 (combat lost on a dungeon
    // map) and 649 (a wrong taker), as WC's row 1; 645 and 648 always post on open ground (the dreamer DPS keep
    // casting at the phase-1 stand-in; the core's 15 s range check ends their combat): reported.
    constexpr std::uint32_t kSunkBarTags[] = { 646, 647, 649, 1400, 1401, 1402, 1410, 1411, 1412, 1413, 1414, 1415,
        1416, 1417, 1430, 1431, 1433, 1450, 1451, 1453, 1470, 1472, 1473, 1490, 1491, 1494, 1510, 1513, 1514, 1517,
        1532, 1542, 1543, 1575 };
    constexpr std::uint32_t kSunkReferenceTags[] = { 646, 647, 649, 1400, 1401, 1402, 1410, 1411, 1412, 1413, 1414,
        1415, 1416, 1417, 1430, 1431, 1433, 1450, 1451, 1453, 1470, 1472, 1473, 1490, 1491, 1494, 1510, 1513, 1514,
        1517, 1532, 1542, 1543, 1575 };
    constexpr std::uint32_t kSunkGroupTags[] = { 1432, 1434, 1452, 1458, 1471, 1492, 1493, 1511, 1512, 1515, 1516,
        1530, 1531, 1533, 1534 };
    constexpr std::uint32_t kSunkReportedTags[] = { 645, 648, 1475, 1540, 1544 };
    // Lasting zones: two ticks a run under the sweep's bar (the RFD convention; DRILL_BARS "gated" value 2).
    constexpr std::uint32_t kSunkTickedTags[] = { 1410, 1412, 1417, 1431, 1451, 1470, 1473, 1490, 1494, 1510 };
    // Row 8's tags (`sunken-temple-wardens`; no bar).
    constexpr std::uint32_t kSunkWardensTags[] = { 1560, 1561, 1562, 1572, 1573, 1574, 1575, 1576, 1577, 1578 };
    // The live-only numbers G1 named (no drill line; the boss WPs' own registry or BarLatch tags), with the boss WPs'
    // own live-only numbers listed in G1-TAGS-READY: D2's bars 1437-1439, D5's 1497-1499, D6's 1519-1521 and the
    // Dreamwalker's pulse 1522, D6H's Lull bar 1536, D7's bars 1546-1547, Bound 1548 and the tank's Slam 1549, D7H's
    // landing 1564, D8's bars 1580-1581.
    constexpr std::uint32_t kSunkLiveOnlyTags[] = { 1418, 1419, 1435, 1436, 1437, 1438, 1439, 1454, 1455, 1456, 1457,
        1459, 1474, 1476, 1477, 1478, 1495, 1496, 1497, 1498, 1499, 1518, 1519, 1520, 1521, 1522, 1535, 1536, 1541,
        1545, 1546, 1547, 1548, 1549, 1563, 1564, 1570, 1571, 1579, 1580, 1581 };
    constexpr std::uint32_t kSunkCycleMs = 60000;
    constexpr std::uint32_t kSunkCycles = 7;            // 420 s: sunken-temple-shapes:7 --duration 420
    constexpr std::uint32_t kSunkHeroicFromMs = 30000;  // each row's heroic half starts here
    constexpr std::uint32_t kSunkDreamingAura = 219440; // the WC dream kit's Dreaming (phase 2), as WC's and BFD's rows

    // The rows' numbers (the Build specs and the HANDOFF digests; the drill's own choices marked).
    constexpr float kSunkBathDepthYd = 30.f;            // D1: Acid Bath, 30 yd deep
    constexpr float kSunkBathWidthYd = 16.f;            // the hall's 15.5 yd (NM 5.1), rounded up
    constexpr float kSunkBreathLengthYd = 15.f;         // Acid Breath 7 x 15
    constexpr float kSunkBreathWidthYd = 7.f;
    constexpr float kSunkBreathHalfYd = 3.5f;           // the lane's center off the axis: the tank's half
    constexpr float kSunkTurnBackStackYd = 5.f;
    constexpr float kSunkTurnBackThrows[] = { 15.f, 11.f, 7.f, 4.f, 2.f };  // alone, 2, 3, 4, 5 together
    constexpr float kSunkGaleGustYd = 5.f;
    constexpr std::uint32_t kSunkGaleGusts = 4;
    constexpr std::uint32_t kSunkGaleGapMs = 1500;
    constexpr std::uint32_t kSunkGaleChannelMs = 6000;
    constexpr float kSunkGaleFarYd = 10.f;              // he advances per player past 10 yd at the end
    constexpr float kSunkNoWayBack = 1.5f;              // heroic: every throw x1.5 per 30 s cycle (the first)
    constexpr float kSunkAcidPoolYd = 3.f;
    constexpr float kSunkSpitYd = 5.f;                  // D2
    constexpr float kSunkSpitPoolYd = 4.f;
    constexpr float kSunkLanceYd = 5.f;
    constexpr float kSunkBuffetYd = 8.f;
    constexpr std::uint32_t kSunkEchoMs = 2000;         // her spells echo on the partner 2 s after they land
    constexpr std::uint32_t kSunkThreadMs = 15000;      // Bound Fates
    constexpr float kSunkFlameYd = 5.f;                 // D3
    constexpr float kSunkRocksYd = 5.f;
    constexpr std::uint32_t kSunkRocksEveryMs = 4000;
    constexpr std::uint32_t kSunkDreamMs = 15000;       // Lucid Dreaming's dream
    constexpr float kSunkNovaYd = 6.f;                  // D4
    constexpr std::uint32_t kSunkNovaTickMs = 2000;
    constexpr float kSunkScreamYd = 15.f;
    constexpr float kSunkConsecrationYd = 10.f;
    constexpr float kSunkBloodYd = 5.f;                 // D5: Corrupted Blood 5 / 8 yd
    constexpr float kSunkHeroicBloodYd = 8.f;
    constexpr float kSunkDrainYd = 20.f;
    constexpr std::uint32_t kSunkBloodkeeperHp = 12000;
    constexpr std::uint32_t kSunkHeroicBloodkeeperHp = 20000;
    constexpr float kSunkCloudYd = 5.f;                 // D6
    constexpr std::uint32_t kSunkNightmareWindowMs = 2000;  // the timed Soak in the last 2 s
    constexpr std::uint32_t kSunkDreamwalkerHp = 12000;
    constexpr float kSunkSealYd = 6.f;                  // D7: a seal circle 6 yd, 25 yd from the pit's center
    constexpr float kSunkSealRingYd = 25.f;
    constexpr float kSunkTremorYd = 20.f;
    constexpr float kSunkSlamYd = 10.f;
    constexpr float kSunkForkYd = 8.f;                  // D8 (KT-ST ForkValues.forkYd)
    constexpr std::uint32_t kSunkPitDefenderHp = 40000; // D7H
    constexpr float kSunkClipYd = 8.f;                  // the AoE clip measure: a melee cleave or 8 yd AoE round him
    struct SunkPoint
    {
        float ahead;
        float left;
    };
    // Row 7's seals in the run frame (the stand-in starts on the pit's center): 25 yd out at bearings 180, 240 and
    // 300 (normal, round the ring, 25 yd apart), then 120 and 0 (heroic, across the pit: 50 and 43.3 yd).
    constexpr SunkPoint kSunkSeals[] = { { -25.f, 0.f }, { -12.5f, -21.65f }, { 12.5f, -21.65f }, { -12.5f, 21.65f },
        { 25.f, 0.f } };
    // Row 6's clouds (the drill's own fixed spots, so each get-in Soak can sit on its cloud): three normal, four
    // heroic (a set, one sleeper each).
    constexpr SunkPoint kSunkClouds[] = { { -12.f, 8.f }, { -12.f, -8.f }, { -20.f, 0.f } };
    constexpr SunkPoint kSunkHeroicClouds[] = { { -12.f, 10.f }, { -12.f, -10.f }, { -24.f, 8.f }, { -24.f, -8.f } };
    // Row 3's fires for Lucid Dreaming's awake Soak (the drill's own).
    constexpr SunkPoint kSunkFires[] = { { -12.f, 8.f }, { -12.f, -8.f } };

    // ---- the two worlds' side combinations (HANDOFF §3.5 rule 146; KT-ST's SideTakes, DungeonKitDreamLogic.h) ------
    // A shape's phase mask takes a member on its side: 1 the waking world, 2 the dream, 3 both. Row 3 drills every
    // combination: a dream-only shape on a dreamer (Falling Rocks, 1453) and under an awake member (1400: nobody
    // eligible there), an awake-only shape on the awake (Animate Flame's heroic awake-only fire, 1451) and under a
    // dreamer (1401: nobody), a both-world shape on either (1402), and the cast watch (WC's kDreamTagCrossPick 646: a
    // healer bot picking a dreamer across the worlds; kDreamTagStaleCast 645).
    constexpr bool SunkSideTakes(std::uint32_t phaseMask, bool dreaming)
    {
        return (phaseMask & (dreaming ? 2u : 1u)) != 0;
    }
    struct SunkSideCombo
    {
        std::uint32_t phaseMask;
        bool onDreamer;                 // the shape lands under a dreamer (pick=marked) or an awake member (unmarked)
        std::uint32_t tag;
    };
    constexpr SunkSideCombo kSunkSideCombos[] = { { 2, true, 1453 }, { 2, false, 1400 }, { 1, false, 1451 },
        { 1, true, 1401 }, { 3, true, 1402 }, { 3, false, 1402 } };

    // ---- the 256-cap measure (HANDOFF §3.5 rule 154; FF F120) -------------------------------------------------------
    // BossMechanics.MaxActivePerMap (256) caps live mechanics per map; a ZoneSet counts once however many circles it
    // holds. The heroic fields at the worst case the Build specs allow (nothing faded, cut or set off early), at fight
    // time t (ms), on the spec's tuning model: heroic group 4,625 x 0.85 = 3,930 effective (Maraudon's basis), hard
    // mode 5,550 x 0.85 = 4,720. A field's pools and every other live shape of the fight are counted; the "per zone"
    // figure is the same field had each pool been its own Zone (rule 154 rules that out).
    constexpr std::uint32_t kSunkMaxActivePerMap = 256;
    constexpr std::uint64_t kSunkBasisEffectiveDps = 3930;
    constexpr std::uint64_t kSunkHardModeEffectiveDps = 4720;
    constexpr std::uint32_t SunkKillMs(std::uint64_t health, std::uint64_t dps = kSunkBasisEffectiveDps)
    {
        return static_cast<std::uint32_t>(health * 1000 / dps);
    }
    constexpr std::uint32_t SunkFired(std::uint32_t t, std::uint32_t firstMs, std::uint32_t everyMs)
    {
        return t < firstMs ? 0u : (t - firstMs) / everyMs + 1;
    }
    // Dreamscythe heroic (S:579-596): an Acid Pool with each breath (3 s and 10 s of each 30 s cycle), the fight.
    constexpr std::uint32_t SunkDreamscythePools(std::uint32_t t)
    {
        return SunkFired(t, 5000, 30000) + SunkFired(t, 12000, 30000);
    }
    // Plus the Bath, a breath, its lane, the Turn Back or Gale stack: four other live shapes at most.
    constexpr std::uint32_t kSunkDreamscytheOthers = 4;
    // Weaver heroic (S:741-755): casts at 3 s and 9 s of each 15 s thread rotate Spit, Lance, Buffet, so a Spit lands
    // every 22.5 s on average (the casts k = 0, 3, 6, ...); each heroic Spit leaves four pools (two pairs, the target
    // and the echo), the fight long; normal two, 45 s each.
    constexpr std::uint32_t SunkWeaverSpitCastMs(std::uint32_t k)   // the cast k's landing (2 s after its start)
    {
        return (k / 2) * kSunkThreadMs + (k % 2 == 0 ? 3000u : 9000u) + 2000u;
    }
    constexpr std::uint32_t SunkWeaverPools(std::uint32_t t, bool heroic)
    {
        std::uint32_t pools = 0;
        for (std::uint32_t k = 0; SunkWeaverSpitCastMs(k) <= t; k += 3)
            if (heroic || t < SunkWeaverSpitCastMs(k) + 45000u)
                pools += heroic ? 4u : 2u;
        return pools;
    }
    // Plus two Spreads, two Lances and the beam's echo: five others at most.
    constexpr std::uint32_t kSunkWeaverOthers = 5;
    // Morphaz and Hazzas (S:905-924): Animate Flame at 5 s, every 15, its fire 40 s.
    constexpr std::uint32_t SunkPairFires(std::uint32_t t)
    {
        std::uint32_t fires = 0;
        for (std::uint32_t at = 5000; at <= t; at += 15000)
            if (t < at + 40000u)
                ++fires;
        return fires;
    }
    // Plus the breath, the fire Soak, the rocks, the both-world hits and the stand-ins' touches: eight at most.
    constexpr std::uint32_t kSunkPairOthers = 8;
    // The Avatar heroic (S:1284-1302): a 4 yd pool where each of the three carriers drank (the drink at 20 s of each
    // 20 s cycle) and a 5 yd pool where each Bloodkeeper dies (two a wave, at 10 s then every 30; the worst case
    // kills each just before its flame, 15 s after it spawned), the fight long.
    constexpr std::uint32_t SunkAvatarPools(std::uint32_t t)
    {
        return 3u * SunkFired(t, 20000, 20000) + 2u * SunkFired(t, 25000, 30000);
    }
    // Plus three Spreads, the cone, the carriers' Soak and the aim: six others at most.
    constexpr std::uint32_t kSunkAvatarOthers = 6;
    // The Shade heroic (S:1516-1544): a set of clouds 15 s before each Waking Nightmare (lands at 26 s, every 30):
    // 5, 4, 3, 2, 1, 0 clouds, each 30 s; single persistent Circles (each `LiftForClaimer` names its own), plus each
    // cloud's Soak while its window is open.
    constexpr std::uint32_t SunkShadeClouds(std::uint32_t t, std::uint32_t cloudMs = 30000)
    {
        std::uint32_t clouds = 0;
        std::uint32_t set = 5;
        for (std::uint32_t at = 11000; at <= t && set > 0; at += 30000, --set)
            if (t < at + cloudMs)
                clouds += set;
        return clouds;
    }
    // Plus the breath, the tail, the whelps' and Nightmares' chases (two whelps, five Nightmares) and each cloud's
    // Soak: fifteen others at most; the hard mode's stage 2 beds (one per dead add, 15 s) at most eight more.
    constexpr std::uint32_t kSunkShadeOthers = 15;
    constexpr std::uint32_t kSunkShadeHardModeBeds = 8;
    // The peak of one heroic fight: its pools as ONE ZoneSet (rule 154) or one Zone each.
    constexpr std::uint32_t SunkPeak(std::uint32_t pools, std::uint32_t others, bool zoneSet)
    {
        return (zoneSet ? (pools > 0 ? 1u : 0u) : pools) + others;
    }

    // ---- Molten Core (build WP G0, HANDOFF section 4.4 row 1): the clean floor behind a player ---------------------
    // Three drills with the same floors and the same six flights, one a plan of section 7 #27: the solver's rule
    // (`molten-core-flight-rule`), spots handed out by the script (`-spots`) and no preparation (`-none`, the measure
    // the other two are read against). Swept together, one an iteration: `--programs 'molten-core-flight-rule;
    // molten-core-flight-spots;molten-core-flight-none' --group 20`. Tags and the other rows: MoltenCoreDrill.h.
    // The sweep's bars are a member's, over nine iterations (three a plan: fifteen runs and three throws); the plans
    // are compared on the `Drill flight` lines, which count the raid (G0-RUN-PLAN).
    constexpr std::uint32_t kMcoreRuleBarTags[] = { 1647, 1767 };
    constexpr std::uint32_t kMcoreSpotsBarTags[] = { 1648, 1768 };
    constexpr std::uint32_t kMcoreFlightReportedTags[] = { 1646 };
    constexpr std::uint32_t kMcoreNoneReportedTags[] = { 1646, 1649, 1769 };
    // Rows 2, 11 and 12 are program drills (MechanicDescriptorDrills.h): no Def, their arrays all the same.
    constexpr std::uint32_t kMcoreKiteAGroupTags[] = { 1674, 1675, 1676 };
    constexpr std::uint32_t kMcoreKiteBGroupTags[] = { 1677, 1678, 1679 };
    constexpr std::uint32_t kMcoreKiteReportedTags[] = { 1672, 1673 };
    constexpr std::uint32_t kMcorePackBarTags[] = { 1611, 1612, 1614 };
    constexpr std::uint32_t kMcorePackGroupTags[] = { 1613 };
    constexpr std::uint32_t kMcorePullsGroupTags[] = { 1617, 1618, 1619 };
    constexpr std::uint32_t kMcoreBrandBarTags[] = { 1601, 1603, 1604, 1605, 1606, 1607, 1609, 1610 };
    constexpr std::uint32_t kMcoreBrandGroupTags[] = { 1608, 1615, 1616 };
    constexpr std::uint32_t kMcoreUncuredGroupTags[] = { 1615, 1616 };
    constexpr std::uint32_t kMcoreBrandReportedTags[] = { 1600, 1602 };
    // Rows 3 to 10, program drills with a driver each: the bosses' own tags, and the drills' verdicts as group tags.
    constexpr std::uint32_t kMcoreShazBarTags[] = { 1681, 1682, 1683 };
    constexpr std::uint32_t kMcoreShazReportedTags[] = { 1680 };
    constexpr std::uint32_t kMcoreShazGroupTags[] = { 1690, 1691, 1692 };
    constexpr std::uint32_t kMcoreGedBarTags[] = { 1704 };
    constexpr std::uint32_t kMcoreGedReportedTags[] = { 1695, 1696, 1697, 1698 };
    constexpr std::uint32_t kMcoreGedGroupTags[] = { 1705, 1706, 1707, 1708 };
    constexpr std::uint32_t kMcoreRagBarTags[] = { 1762, 1764 };
    constexpr std::uint32_t kMcoreRagReportedTags[] = { 1757, 1759 };
    constexpr std::uint32_t kMcoreRagGroupTags[] = { 1776, 1777, 1778, 1779 };
    constexpr std::uint32_t kMcoreGolBarTags[] = { 1726 };
    constexpr std::uint32_t kMcoreGolReportedTags[] = { 1728, 1729, 1730 };
    constexpr std::uint32_t kMcoreGolGroupTags[] = { 1731, 1732, 1733, 1734 };
    constexpr std::uint32_t kMcoreMajReportedTags[] = { 1740, 1747, 1748, 1749 };
    constexpr std::uint32_t kMcoreMajGroupTags[] = { 1750, 1751, 1752, 1753 };
    constexpr std::uint32_t kMcoreGehBarTags[] = { 1650, 1652 };
    constexpr std::uint32_t kMcoreGehReportedTags[] = { 1651 };
    constexpr std::uint32_t kMcoreGehGroupTags[] = { 1660, 1661, 1662 };

    inline std::vector<Def> const& All()
    {
        static std::vector<Def> const drills = {
            // Deadmines, Smite (SM2, SM3, SM12): Sweeping Slash, front cone 90 deg / 8 yd, 2 s cast; Backswing, rear
            // cone 1.5 s later; Harpoon Volley, Spread 6 yd on every non-tank, 2.5 s cast.
            { "smite", "front cone 90/8 (2 s), rear cone 1.5 s later, Spread 6 on every non-tank (2.5 s)", 10000,
                false, {
                    { 0, "frontal 8 2000 angle=90 tag=1" },
                    { 1500, "frontal 8 2000 angle=90 rear=1 tag=2" },
                    { 5000, "spread 6 2500 role=nontank tag=3" },
                } },
            // Deadmines, Cookie (CK4-CK6), one dish per course on a random non-tank eater: Fire Pepper Chowder, a
            // 60 deg / 8 yd cone on the eater, 3 breaths 2 s apart from 2 s after the feed (look away); Gut Bomb,
            // RunOut 8 yd 5 s after the feed; Week-Old Fish Stew, RunOut 4 yd on the eater at each of 3 drops 2 s
            // apart, a 4 yd puddle under the eater at each drop (persistent 8 s, shortened from 30 s).
            { "cookie", "chowder cone 60/8 on a member (3 breaths), Gut Bomb RunOut 8, Fish Stew RunOut 4 + 3 "
                "puddles 4", 31000, false, {
                    { 0, "cone 8 2000 angle=60 anchor=member pick=nontank follow=1 persist=5000 tick=2000 tag=4" },
                    { 8000, "runout 8 5000 at=member pick=nontank tag=6" },
                    { 15000, "runout 4 2000 at=member pick=nontank tag=5" },
                    { 17000, "circle 4 1500 at=member pick=same persist=8000 tick=1000 tag=7" },
                    { 17000, "runout 4 2000 at=member pick=same tag=5" },
                    { 19000, "circle 4 1500 at=member pick=same persist=8000 tick=1000 tag=7" },
                    { 19000, "runout 4 2000 at=member pick=same tag=5" },
                    { 21000, "circle 4 1500 at=member pick=same persist=8000 tick=1000 tag=7" },
                } },
            // Shadowfang Keep, Fenrus (FN6): Shadow Leap, Bait on the fewest Baited stacks (205008, the drill's
            // stand-in for the rotation debuff), 6 yd landing circle, 2 s emote, everyone else within 10 yd of him.
            // The rider gives everyone hit a Baited stack, the baiter included, so the next pick rotates; the baiter
            // doing the job gets no Weakened, the others caught in the circle do (user ruling 2026-11-04).
            { "fenrus", "Bait every 10 s: fewest Baited stacks baits, landing r 6, others within 10, Weakened only "
                "for the others hit", 10000, true, {
                    { 0, "bait 10 2000 rule=fewest aura=205008 r=6 rider=205008 weak=1 tag=1" },
                } },
            // Scholomance, Alexei Barov (AB2-AB8): every rule alone (3 s warning, 6 s window), then every heroic pair
            // (4 s warning). Out of bounds: a 7 yd persistent circle on the group for the window. Line up: a 4 x 40 yd
            // lane (shifted 12 yd left when paired with Out of bounds). Desks: 3 yd spots on a 12 yd ring, clear of
            // the Out of bounds circle.
            { "alexei", "every rule, then every heroic pair: hold still, assembly, keep your distance, out of bounds, "
                "line up, desks", 13 * kAlexeiSlotMs, false, {
                    // singles (AB2-AB7)
                    { 0 * kAlexeiSlotMs, "holdstill 6 3000 tol=1 tag=2" },
                    { 1 * kAlexeiSlotMs, "stack 6 9000 cluster=2 tag=3" },
                    { 2 * kAlexeiSlotMs, "spread 8 9000 tag=4" },
                    { 3 * kAlexeiSlotMs, "circle 7 3000 at=group persist=6000 tick=1000 tag=5" },
                    { 4 * kAlexeiSlotMs, "stack 4 9000 shape=line length=40 at=group tag=6" },
                    { 5 * kAlexeiSlotMs, "spot 3 9000 ring=12 at=group tag=7" },
                    // heroic pairs (AB8): Out of bounds with each other rule
                    { 6 * kAlexeiSlotMs, "circle 7 4000 at=group persist=6000 tick=1000 tag=5" },
                    { 6 * kAlexeiSlotMs, "holdstill 6 4000 tol=1 tag=2" },
                    { 7 * kAlexeiSlotMs, "circle 7 4000 at=group persist=6000 tick=1000 tag=5" },
                    { 7 * kAlexeiSlotMs, "stack 6 10000 cluster=2 tag=3" },
                    { 8 * kAlexeiSlotMs, "circle 7 4000 at=group persist=6000 tick=1000 tag=5" },
                    { 8 * kAlexeiSlotMs, "spread 8 10000 tag=4" },
                    { 9 * kAlexeiSlotMs, "circle 7 4000 at=group persist=6000 tick=1000 tag=5" },
                    { 9 * kAlexeiSlotMs, "stack 4 10000 shape=line length=40 at=group shift=0:12 tag=6" },
                    { 10 * kAlexeiSlotMs, "circle 7 4000 at=group persist=6000 tick=1000 tag=5" },
                    { 10 * kAlexeiSlotMs, "spot 3 10000 ring=12 at=group tag=7" },
                    // Assembly with Line up; Line up with Keep your distance
                    { 11 * kAlexeiSlotMs, "stack 4 10000 shape=line length=40 at=group tag=6" },
                    { 11 * kAlexeiSlotMs, "stack 6 10000 cluster=2 tag=3" },
                    { 12 * kAlexeiSlotMs, "stack 4 10000 shape=line length=40 at=group tag=6" },
                    { 12 * kAlexeiSlotMs, "spread 8 10000 tag=4" },
                }, 1 },     // one cycle is 2.6 minutes
            // Soaks: Payday (Deadmines MJ1: 1 body, non-tank, 2 yd, 2.5 s flight, near a random non-tank member, so
            // one stands within reach); an ordered soak (fewest Marked (drill) stacks first, standing in for a boss's
            // soak debuff, players at 2 or more never claim; two members get 1 and 2 stacks first, so the rule
            // decides, not the guid); the Barov fortune (Scholomance AB10: count 0, nobody takes it, 10 yd off the
            // group); a lasting soak on the GM (Rattlegore RG2: 3 yd, 5 s, walk while it lasts).
            { "soaks", "Payday (1 non-tank, 2 yd), ordered soak (Marked asc, cap 2), fortune (need 0), lasting soak "
                "on you (walk)", 26000, false, {
                    { 0, "soak 2 2500 need=1 role=nontank at=member pick=nontank scatter=5 tag=1" },
                    { 2500, "marker 2 pick=nontank" },
                    { 3000, "marker 1 pick=nontank" },
                    { 4000, "soak 3 4000 need=1 order=205009:asc:cap=2 at=group shift=6:0 tag=2" },
                    { 9000, "marker 0" },
                    { 10000, "soak 2 4000 need=0 at=group shift=0:10 tag=3" },
                    { 16000, "soak 3 3000 need=1 anchor=me persist=5000 tick=1000 tag=4" },
                } },
            // Scholomance, Ras Frostwhisper (RF1, RF2, RF5): a member reaches 3 Marked (drill) stacks (standing in
            // for Chill) and runs out 8 yd (self-keyed RunOut) while the rest (0-2 stacks) hold a Stack 8 yd on Ras; a
            // second member reaches 3 stacks during the warning and joins the runners; everyone thaws (0) after.
            { "ras", "self-keyed RunOut 8 at Marked >= 3 while a Stack 8 on the creature holds the rest", 12000,
                false, {
                    { 0, "marker 3 pick=nontank" },
                    { 0, "stack 8 6000 anchor=target aura=205009:0:2 tag=2" },
                    { 0, "runout 8 6000 self=205009:3 tag=5" },
                    { 2000, "marker 3 pick=nontank" },
                    { 9000, "marker 0" },
                } },
            // Deadmines Pilot gap 8 (deadmines-pilot.HANDOFF §3.9): every heroic 1.5 s follow-up, after a 2 s first
            // shape, timed from the first one's resolve (after=). Smite SM4 H: a 3 yd dash line from the creature to a
            // non-tank at least 8 yd away (4 yd excluded at its start), then two more, each from where the last ended
            // (at=last) to a non-tank the chain has not hit (pick=other). SM7 + SM8: Shockwave, a 4 x 25 yd frontal
            // line, then two at 30 degrees either side. SM10 + SM11: Harpoon Sweep, donut 5 / 14, then Haft Slam,
            // circle 6 (in, then out). SN1 then SN2 / SN3 (alternating cycles): Saw Spin, circle 8 on the creature
            // (the tank out too), then Splinter Spray, frontal cone 90 deg / 10 yd, or Runaway, a 4 x 30 yd line
            // through a non-tank's spot (fix=1). RZ1 + RZ10: Cave In, circle 5 under every member (at=each), then
            // Lookout, circle 5 under every member where it stands as the first wave lands.
            { "deadmines-followups", "1.5 s follow-ups: dash chain, aftershock lines, donut then circle, saw then "
                "cone or line, two Cave In waves", 30000, false, {
                    { 0, "line 8 2000 width=3 exclude=4 anchor=target to=member pick=nontank min=8 reach=1 weak=1 "
                        "tag=1" },
                    { 0, "line 8 1500 width=3 exclude=4 at=last to=member pick=other min=8 reach=1 after=resolve "
                        "weak=1 tag=2" },
                    { 0, "line 8 1500 width=3 exclude=4 at=last to=member pick=other min=8 reach=1 after=resolve "
                        "weak=1 tag=3" },
                    { 8000, "frontal 25 2000 line=1 width=4 weak=1 tag=4" },
                    { 0, "frontal 25 1500 line=1 width=4 offset=30 after=resolve weak=1 tag=5" },
                    { 0, "frontal 25 1500 line=1 width=4 offset=-30 after=with weak=1 tag=5" },
                    { 14000, "donut 14 2000 inner=5 anchor=target weak=1 tag=6" },
                    { 0, "circle 6 1500 anchor=target after=resolve weak=1 tag=7" },
                    { 20000, "circle 8 2000 anchor=target weak=1 tag=8" },
                    { 0, "frontal 10 1500 angle=90 after=resolve cycle=even weak=1 tag=9" },
                    { 0, "line 30 1500 width=4 exclude=4 anchor=target to=member pick=nontank fix=1 after=resolve "
                        "cycle=odd weak=1 tag=10" },
                    { 25000, "circle 5 2000 at=each weak=1 tag=11" },
                    { 0, "circle 5 1500 at=each after=resolve weak=1 tag=12" },
                }, 2 },     // two cycles: the cone and the line once each
            // Shadowfang Keep build §3.9 (the chase): Odo's Hunt (OD1), the alarm bell (OD3) and its landing (OD4),
            // and the Echo of Odo (BS5). 0 s: a chaser starts at the creature and fixates a random non-tank; a 3 yd
            // circle on it, eligible = that player only, stands through a 2 s howl, then the chaser walks at the
            // player for 10 s at 80% of player run speed (passes every 200 ms; the first one that holds the player is
            // a catch and ends the hunt). 0.5 s: a bell, a 1-body Soak 2 yd on one of three points 19 yd apart (the
            // room's bells, section 7 #24) around the creature, not the hunted player, not the tank; filled at its 5 s
            // resolve (the walk plus the 1 s ring), it ends the hunt and the chaser bounds to the bell, landing 2 s
            // later with a 6 yd circle (tag 3 for the others, 4 for the ringer). 15 s: the heroic hunt, 95% speed and no bell (spent).
            { "sfk-hunt", "Odo's Hunt: a 3 yd chaser at 80% for 10 s, a bell soak that ends it (6 yd landing), "
                "then a 95% hunt with no bell", 30000, false, {
                    { 0, "hunt 3 2000 speed=0.8 persist=10000 tick=200 pick=nontank pct=35 tag=1" },
                    { 500, "soak 2 5000 need=1 role=nontank bell=3 apart=19 land=6 jump=2000 pct=35 weak=1 tag=2" },
                    { 15000, "hunt 3 2000 speed=0.95 persist=10000 tick=200 pick=nontank pct=35 tag=5" },
                }, 2 },     // two cycles a run; the sweep runs sfk-hunt:4 (120 s)
            // Scholomance build §3.9: the short warnings, heroic numbers (pct= in the percent mode). 0 s, Polkelt PK2:
            // a 6 yd fuse ring 3 yd off a non-tank (2 s), then two chained rings, each 4 yd off the last one's centre
            // (the next specimen inside it), 1 s each. 5 s, Malicia MA6: three waves 1 s apart, a 4 yd circle 2 yd
            // off every member (1.5 s). 10 s, Illucia IB1: a 4 yd marker on any member (1.5 s), then four more, each
            // where that member will be 1.5 s later (at its heading and speed) as the last one lands. 19 s,
            // Rattlegore RG4: rings 0-6, 6-12, 12-18 yd on the creature (2 s, then 1.5 s apart), then back inward
            // 12-18, 6-12, 0-6 (1 s apart). 28 s, Jandice JB1 heroic: a 3 x 3 grid of 8 yd sigils 11 yd apart on the
            // group, one a decoy, and the room's edge (a donut from 17 yd), 6 s: the decoy's circle is the only safe
            // ground. 35 s, Gandling GD4 heroic: three 4 yd lanes from points 20 yd off the group, each through a
            // different non-tank and on 40 yd (2 s).
            { "scholomance-shapes", "chained fuse rings, offset barrage, Foresight chain, Ossuary rings out and in, "
                "decoy sigil grid, portal lanes", 40000, false, {
                    { 0, "circle 6 2000 at=member pick=nontank away=3 school=nature pct=40 weak=1 tag=1" },
                    { 0, "circle 6 1000 at=prev away=4 after=resolve school=nature pct=40 weak=1 tag=2" },
                    { 0, "circle 6 1000 at=prev away=4 after=resolve school=nature pct=40 weak=1 tag=2" },
                    { 5000, "circle 4 1500 at=each away=2 school=shadow pct=30 tag=3" },
                    { 1000, "circle 4 1500 at=each away=2 after=with school=shadow pct=30 tag=3" },
                    { 1000, "circle 4 1500 at=each away=2 after=with school=shadow pct=30 tag=3" },
                    { 10000, "circle 4 1500 at=member pick=any school=shadow pct=40 weak=1 tag=4" },
                    { 0, "circle 4 1500 at=predict pick=same lead=1500 after=resolve school=shadow pct=40 weak=1 "
                        "tag=5" },
                    { 0, "circle 4 1500 at=predict pick=same lead=1500 after=resolve school=shadow pct=40 weak=1 "
                        "tag=5" },
                    { 0, "circle 4 1500 at=predict pick=same lead=1500 after=resolve school=shadow pct=40 weak=1 "
                        "tag=5" },
                    { 0, "circle 4 1500 at=predict pick=same lead=1500 after=resolve school=shadow pct=40 weak=1 "
                        "tag=5" },
                    { 19000, "circle 6 2000 anchor=target pct=50 tag=6" },
                    { 0, "donut 12 1500 inner=6 anchor=target after=resolve pct=50 tag=7" },
                    { 0, "donut 18 1500 inner=12.06 anchor=target after=resolve pct=50 tag=7" },
                    { 0, "donut 18 1000 inner=12.06 anchor=target after=resolve pct=50 tag=8" },
                    { 0, "donut 12 1000 inner=6 anchor=target after=resolve pct=50 tag=8" },
                    { 0, "circle 6 1000 anchor=target after=resolve pct=50 tag=8" },
                    { 28000, "circle 8 6000 at=group grid=3 apart=11 decoys=1 school=shadow pct=60 tag=9" },
                    { 0, "donut 68 6000 inner=17 at=group after=with school=shadow pct=60 tag=9" },
                    { 35000, "line 40 2000 width=4 at=group away=20 to=member pick=nontank fix=1 school=arcane "
                        "pct=40 weak=1 tag=10" },
                    { 0, "line 40 2000 width=4 at=group away=20 to=member pick=other fix=1 after=with "
                        "school=arcane pct=40 weak=1 tag=10" },
                    { 0, "line 40 2000 width=4 at=group away=20 to=member pick=other fix=1 after=with "
                        "school=arcane pct=40 weak=1 tag=10" },
                } },        // three cycles a run (120 s): the sweep runs scholomance-shapes:3
            // Stratholme build §3.9: the chained follow-ups and the hidden Barrage, heroic numbers (pct= in the
            // percent mode). 0 s, The Unforgiven UF1 heroic: a 30 x 10 rank across the frame through the owner (3 s),
            // then the crossing rank on the other axis through the same center, 1.5 s after the first passes. 7 s,
            // Malor MZ7 + MZ8 heroic: circle 8 on the owner, tank included (2 s), then a donut 8 / 14 (1.5 s): out,
            // then back in. 13 s, Baroness BA4 + BA5 heroic: circle 12 on her (3 s), then the echo beyond 8 yd (2 s;
            // kEchoOuter). 20 s, Balnazzar BZ1 heroic: a 60 degree / 30 yd cone from him aimed at a non-tank and
            // tracking it (2.5 s), that player exempt, and a second at another non-tank 1.5 s after the first starts.
            // 25 s, Willey WY9 heroic: five half-hall lines with no marker, all registered at the call, resolving 3 s
            // later and then 1.5 s apart, 3 on one half and 2 on the other (even cycles L R L L R, odd R L R R L).
            // MZ7's 1 s stun and BA4/BA5's Terrified are left out (the bar counts hits; no drill rider stuns).
            { "stratholme-followups", "crossing ranks, smash then aftershock, wail then echo, two tracking cones, the "
                "hidden Barrage", 40000, false, {
                    { 0, "lanes 10 3000 count=1 axis=x frame=30x10 school=shadow pct=45 weak=1 tag=1" },
                    { 0, "lanes 10 1500 count=1 axis=y frame=10x30 after=resolve school=shadow pct=45 weak=1 tag=2" },
                    { 7000, "circle 8 2000 anchor=target pct=30 weak=1 tag=3" },
                    { 0, "donut 14 1500 inner=8 anchor=target after=resolve pct=30 weak=1 tag=4" },
                    { 13000, "circle 12 3000 anchor=target school=shadow pct=50 tag=5" },
                    { 0, "donut 32 2000 inner=8 anchor=target after=resolve school=shadow pct=40 tag=6" },
                    { 20000, "cone 30 2500 angle=60 anchor=target to=member pick=nontank exempt=target school=shadow "
                        "pct=40 tag=7" },
                    { 1500, "cone 30 2500 angle=60 anchor=target to=member pick=other exempt=target after=with "
                        "school=shadow pct=40 tag=8" },
                    { 25000, "line 58 3000 width=10 shift=-29:5 tele=0 cycle=even school=fire pct=30 weak=1 tag=9" },
                    { 0, "line 58 4500 width=10 shift=-29:-5 tele=0 after=with cycle=even school=fire pct=30 weak=1 "
                        "tag=9" },
                    { 0, "line 58 6000 width=10 shift=-29:5 tele=0 after=with cycle=even school=fire pct=30 weak=1 "
                        "tag=9" },
                    { 0, "line 58 7500 width=10 shift=-29:5 tele=0 after=with cycle=even school=fire pct=30 weak=1 "
                        "tag=9" },
                    { 0, "line 58 9000 width=10 shift=-29:-5 tele=0 after=with cycle=even school=fire pct=30 weak=1 "
                        "tag=9" },
                    { 25000, "line 58 3000 width=10 shift=-29:-5 tele=0 cycle=odd school=fire pct=30 weak=1 tag=9" },
                    { 0, "line 58 4500 width=10 shift=-29:5 tele=0 after=with cycle=odd school=fire pct=30 weak=1 "
                        "tag=9" },
                    { 0, "line 58 6000 width=10 shift=-29:-5 tele=0 after=with cycle=odd school=fire pct=30 weak=1 "
                        "tag=9" },
                    { 0, "line 58 7500 width=10 shift=-29:-5 tele=0 after=with cycle=odd school=fire pct=30 weak=1 "
                        "tag=9" },
                    { 0, "line 58 9000 width=10 shift=-29:5 tele=0 after=with cycle=odd school=fire pct=30 weak=1 "
                        "tag=9" },
                } },        // three cycles a run (120 s): the sweep runs stratholme-followups:3
            // Stratholme build X2: the drop spot rule (heroic numbers, pct= in the percent mode). 0 s: two old webs
            // (Nerub'enkan NE3), 5 yd persistent circles 10 yd off the group. 2 s, NE1: a 5 yd glob on a non-tank
            // (3 s), carried onto an old web (it may step in 0.8 s before the landing), else to the room's edge away
            // from the group. 10 s, the Baron BR3: a 6 yd Death and Decay on a non-tank (3 s) to the edge, away from
            // the group. 16 s, the Ultimatum HM3 (S15's rule: Edge + Away + avoid the bone piles, the old webs
            // standing in for them): a 6 yd lane from the creature to a non-tank (3 s), the target exempt, missing
            // everyone else. 22 s, Galford GF1: a 4 yd Holy Fire on a non-tank (6 s), behind the group (your
            // facing is its travel) and at the edge. The room is a 25 yd circle around the creature.
            { "stratholme-drops", "drop spots: a glob onto an old web, rot to the edge, a lane missing the group, "
                "holy fire behind it", 30000, false, {
                    { 0, "circle 5 1000 at=group away=10 persist=24000 tick=1000 school=nature pct=2 tag=1" },
                    { 0, "circle 5 1000 at=group away=10 persist=24000 tick=1000 after=with school=nature pct=2 "
                        "tag=1" },
                    { 2000, "circle 5 3000 anchor=member pick=nontank drop=prefer,edge,away room=25 dwell=800 "
                        "school=nature pct=30 weak=1 tag=2" },
                    { 10000, "circle 6 3000 anchor=member pick=nontank drop=edge,away room=25 school=shadow pct=25 "
                        "weak=1 tag=3" },
                    { 16000, "line 30 3000 width=6 anchor=target to=member pick=nontank exempt=target "
                        "drop=edge,away,avoid room=25 pct=50 weak=1 tag=4" },
                    { 22000, "circle 4 6000 anchor=member pick=nontank drop=behind,edge room=25 school=holy pct=30 "
                        "weak=1 tag=5" },
                }, 4 },     // four cycles a run (120 s): the sweep runs stratholme-drops:4
            // Stratholme build X3: the Jump kind (heroic numbers, pct= in the percent mode). 0 s, Timmy TC8: Jump Rope,
            // three 2 s skips back to back over the square (a 40 yd circle on the creature), each trip 25% plus
            // Weakened. 3.5 s, heroic Freeze Tag beside it (TC2): a 6 yd RunOut on a non-tank (2 s) that resolves in
            // the third skip's hop. 10 s, the heroic fallback Double Dutch: five skips of 2, 2, 1.5, 1.5, 1.5 s.
            { "stratholme-jump", "jump rope: three 2 s skips with a freeze tag beside them, then double dutch",
                20000, false, {
                    { 0, "jump 40 2000 anchor=target pct=25 weak=1 tag=1" },
                    { 2000, "jump 40 2000 anchor=target pct=25 weak=1 tag=1" },
                    { 3500, "runout 6 2000 at=member pick=nontank pct=30 weak=1 tag=2" },
                    { 4000, "jump 40 2000 anchor=target pct=25 weak=1 tag=1" },
                    { 10000, "jump 40 2000 anchor=target pct=25 weak=1 tag=3" },
                    { 12000, "jump 40 2000 anchor=target pct=25 weak=1 tag=3" },
                    { 14000, "jump 40 1500 anchor=target pct=25 weak=1 tag=4" },
                    { 15500, "jump 40 1500 anchor=target pct=25 weak=1 tag=4" },
                    { 17000, "jump 40 1500 anchor=target pct=25 weak=1 tag=4" },
                }, 6 },     // six cycles a run (120 s): the sweep runs stratholme-jump:6
            // Blackrock Spire build §3.9 (WP-G1, wave 1 rows 0-12), heroic numbers (pct= in the percent mode). 0 s,
            // Omokk OM2 heroic one-two: a 5 x 30 yd line from the creature toward a non-tank's spot, frozen there (2.5
            // s), then a second toward where that player stands as the first lands (1.5 s). 6 s, Gizrul and Halycon HG2
            // + HG3 heroic: two charges 1 s apart, 5 x 30 yd lines from the creature through the farthest non-tanks
            // (min=15, else the farthest; reach=1 so a farther one is still reached), 3 s, and an 8 yd pounce at each
            // line's far end, shown with its line (as B7 builds HG3) and landing 1.5 s after its charge: 4.5 s (at=last
            // right after its own charge, ties run in list order). 12 s, the axe chains (WT11 hard mode, VO11 heroic):
            // a 2 yd chain from the creature to the spot of each of two non-tanks (their stuck axes), 8 s (2 s, then 6
            // s with a 10% crossing every 2 s); as they end, a 1.5 s warning and a line along each chain: even cycles
            // the haul (WT11: 3 yd, 35%), odd cycles War Cry's recall (VO12 -> VO7: 4 yd, the creature's 5 yd excluded,
            // 40%). OM2's knockback, HG2's Rabies and VO12's Berserking are left out (the bar counts hits).
            // WP-G2 (wave 2 rows 18-30, one per cycle from 22 s: "Blackrock Spire follow-ups, wave 2" above). Cycles
            // 0/3, Emberseer EM2 + EM3 heroic at 16 stacks: ring 1 shown 5 s ahead from the nova's edge, the nova 2.5 s
            // in, rings 2-4 1.5 s apart from the apex at the nova (at=prev), each turned 60 degrees and carrying the
            // next turn; the hall as inside=29. Cycles 1/3, Rend RG6 heroic: two 68 yd walls 3 s apart over 86 yd, the
            // gaps in the 40 yd strip on opposite sides within 20 yd; the room as inside=20. Cycles 2/3, Drakkisath
            // DR17 + DR18: the Call (a spot on a 7 yd ring for everyone), then a non-tank's Challenge: the lethal ring
            // 11-13 yd and six blows 2 s apart (1.5 s each), all eligible to the challenger only and the blows
            // inside=10.
            { "blackrock-spire-followups", "one-two punch, two charges and their pounces, axe chains then the haul "
                "or the recall; then by turns Emberseer's rings, Rend's two walls, Drakkisath's Challenge", 40000,
                false, {
                    { 0, "line 30 2500 width=5 anchor=target to=member pick=nontank fix=1 pct=50 tag=1" },
                    { 0, "line 30 1500 width=5 anchor=target to=member pick=same fix=1 after=resolve pct=50 tag=2" },
                    { 6000, "line 30 3000 width=5 anchor=target to=member pick=nontank min=15 reach=1 pct=40 weak=1 "
                        "tag=3" },
                    { 6000, "circle 8 4500 at=last pct=30 weak=1 tag=4" },
                    { 7000, "line 30 3000 width=5 anchor=target to=member pick=other min=15 reach=1 pct=40 weak=1 "
                        "tag=3" },
                    { 7000, "circle 8 4500 at=last pct=30 weak=1 tag=4" },
                    { 12000, "line 5 2000 width=2 anchor=target to=member pick=nontank reach=1 persist=6000 "
                        "tick=2000 pct=10 weak=1 tag=5" },
                    { 12000, "line 5 2000 width=2 anchor=target to=member pick=other reach=1 persist=6000 tick=2000 "
                        "pct=10 weak=1 tag=5" },
                    { 20000, "line 5 1500 width=3 anchor=target to=last:1 reach=1 cycle=even pct=35 weak=1 tag=6" },
                    { 20000, "line 5 1500 width=3 anchor=target to=last reach=1 cycle=even pct=35 weak=1 tag=6" },
                    { 20000, "line 5 1500 width=4 exclude=5 anchor=target to=last:1 reach=1 cycle=odd pct=40 weak=1 "
                        "tag=7" },
                    { 20000, "line 5 1500 width=4 exclude=5 anchor=target to=last reach=1 cycle=odd pct=40 weak=1 "
                        "tag=7" },
                    // row 18: Emberseer (cycle=0/3)
                    { 22000, "conefront 45 5000 slice=45 start=11.8 next=60 park=1 until=23.8 inside=29 school=fire "
                        "pct=49.2 weak=1 cycle=0/3 tag=9" },
                    { 24500, "circle 11.8 2500 inside=29 school=fire pct=49.2 weak=1 cycle=0/3 tag=8" },
                    { 27000, "conefront 45 1500 at=prev slice=45 turn=60 start=0 next=60 park=1 until=23.8 "
                        "inside=29 school=fire pct=49.2 weak=1 cycle=0/3 tag=10" },
                    { 28500, "conefront 45 1500 at=prev slice=45 turn=60 start=0 next=60 park=1 until=23.8 "
                        "inside=29 school=fire pct=49.2 weak=1 cycle=0/3 tag=10" },
                    { 30000, "conefront 45 1500 at=prev slice=45 turn=60 start=0 park=1 until=23.8 inside=29 "
                        "school=fire pct=49.2 weak=1 cycle=0/3 tag=10" },
                    // row 24: Rend (cycle=1/3)
                    { 22000, "linefront 86 3000 width=68 gap=8 edge=15 inside=20 school=frost pct=25 weak=1 "
                        "cycle=1/3 tag=11" },
                    { 22000, "linefront 86 6000 width=68 gap=8 edge=15 side=other apart=20 inside=20 school=frost "
                        "pct=25 weak=1 cycle=1/3 tag=12" },
                    // row 30: Drakkisath's Challenge (cycle=2/3)
                    { 22000, "spot 2 4000 ring=7 cycle=2/3 tag=13" },
                    { 26000, "donut 13 1500 inner=11 anchor=target only=member pick=nontank lethal=1 persist=10500 "
                        "tick=250 pct=50 weak=1 cycle=2/3 tag=14" },
                    { 26000, "circle 8 1500 anchor=target only=member pick=same inside=10 pct=40 weak=1 cycle=2/3 "
                        "tag=19" },
                    { 28000, "donut 12 1500 inner=4 anchor=target only=member pick=same inside=10 school=fire "
                        "pct=40 weak=1 cycle=2/3 tag=18" },
                    { 30000, "cone 10 1500 angle=180 anchor=target to=member pick=same fix=1 only=member inside=10 "
                        "pct=40 weak=1 cycle=2/3 tag=15" },
                    { 32000, "circle 4 1500 at=member pick=same only=member inside=10 school=fire pct=30 weak=1 "
                        "cycle=2/3 tag=17" },
                    { 32000, "circle 4 1500 at=member pick=same shift=0:5 only=member inside=10 school=fire pct=30 "
                        "weak=1 cycle=2/3 tag=17" },
                    { 32000, "circle 4 1500 at=member pick=same shift=0:-5 only=member inside=10 school=fire pct=30 "
                        "weak=1 cycle=2/3 tag=17" },
                    { 34000, "cone 15 1500 angle=60 anchor=target to=member pick=same fix=1 only=member inside=10 "
                        "pct=50 cycle=2/3 tag=16" },
                    { 36000, "donut 12 1500 inner=4 anchor=target only=member pick=same inside=10 school=fire "
                        "pct=40 weak=1 cycle=2/3 tag=18" },
                }, 3 },     // three cycles a run (120 s): the sweep runs blackrock-spire-followups:3

            // Blackrock Spire WP-PS (the `pass` descriptor drill): the Rookery's egg clutches as 40 small persistent
            // circles, 2 yd, scattered within 25 yd of the selected unit, laid 50 ms apart and kept 16 s; three 20 s
            // cycles lay them again elsewhere. pct=0 (flat 1 in the dummy's flat mode): no harm, but each tick inside
            // is a ledger hit on tag 60 (DrillPresets::kPassEggTag), so the sweep counts egg contacts. No marker.
            { "pass-eggs", "40 egg circles (2 yd, within 25 yd), 16 s, laid again every 20 s: the pass drill's eggs",
                20000, false, {
                    { 0, "circle 2 500 pct=0 persist=16000 tick=1000 repeat=40 every=50 scatter=25 tele=0 tag=60" },
                } },

            // Blackrock Spire build WP-RF: the rolling fronts (see kFrontTagNova above).
            { "rolling-fronts", "Emberseer's nova and rings, normal then heroic, then Rend's wall and its heroic "
                "second wall", 40000, false, {
                    // normal, 7 stacks
                    { 0, "conefront 45 5000 slice=60 start=9.1 next=45 park=1 until=21.1 school=fire pct=30 weak=1 "
                        "tag=2" },
                    { 2500, "circle 9.1 2500 school=fire pct=30 weak=1 tag=1" },
                    { 5000, "conefront 45 2000 at=prev slice=60 turn=45 start=0 park=1 until=21.1 school=fire pct=30 "
                        "weak=1 tag=3" },
                    // heroic, 14 stacks
                    { 12000, "conefront 45 5000 slice=45 start=11.2 next=60 park=1 until=23.2 school=fire pct=30 "
                        "weak=1 tag=5" },
                    { 14500, "circle 11.2 2500 school=fire pct=30 weak=1 tag=4" },
                    { 17000, "conefront 45 1500 at=prev slice=45 turn=60 start=0 next=60 park=1 until=23.2 "
                        "school=fire pct=30 weak=1 tag=6" },
                    { 18500, "conefront 45 1500 at=prev slice=45 turn=60 start=0 next=60 park=1 until=23.2 "
                        "school=fire pct=30 weak=1 tag=6" },
                    { 20000, "conefront 45 1500 at=prev slice=45 turn=60 start=0 park=1 until=23.2 school=fire "
                        "pct=30 weak=1 tag=6" },
                    // Rend
                    { 27500, "linefront 50 3000 width=30 gap=8 school=frost pct=25 weak=1 tag=7" },
                    { 27500, "linefront 50 6000 width=30 gap=8 side=other apart=20 school=frost pct=25 weak=1 tag=8" },
                }, 3 },     // three cycles a run (120 s): the sweep runs rolling-fronts:3

            // Blackrock Depths build §3.9 (WP-G1, wave 1): see kBrdTagRampage above. Cycle 0 (0/2): Roccor walks 30
            // yd out and back (Rampage lanes at the route ends, on each leg the tank's leash and tag 3's two: the
            // non-healers on him, the healers on the tank, ruling 2026-11-18), then
            // Grebmar's two Sic 'em leaps. Cycle 1 (1/2): Gorosh's Returning Axe, Ok'thor's Arcane Rupture normal and
            // heroic, Loregrain's three Fire Tides round a moving ward, Incendius's edge bands, crumble and Arm Sweeps.
            { "blackrock-depths-shapes", "a walking boss with leashes, hound leap lines, axe and its locked return, "
                "rupture donuts, tides round a moving ward, lethal edge bands and an arm sweep", 60000, false, {
                    // walk: Roccor RO1 + RO3 heroic
                    { 0, "line 20 2500 width=8 anchor=target cycle=0/2 pct=60 tag=1" },
                    { 2500, "walk 30 20000 cycle=0/2" },
                    { 2500, "leash 8 20000 role=tank cycle=0/2 tag=2" },
                    { 2500, "leash 40 20000 role=nonhealer cycle=0/2 tag=3" },
                    { 2500, "leash 40 20000 role=healer anchor=tank cycle=0/2 tag=3" },
                    { 22500, "line 20 2500 width=8 anchor=target offset=180 cycle=0/2 pct=60 tag=1" },
                    { 25000, "walk 30 20000 offset=180 cycle=0/2" },
                    { 25000, "leash 8 20000 role=tank cycle=0/2 tag=2" },
                    { 25000, "leash 40 20000 role=nonhealer cycle=0/2 tag=3" },
                    { 25000, "leash 40 20000 role=healer anchor=tank cycle=0/2 tag=3" },
                    // leap: Grebmar GR3 + GR4 heroic (the first on anyone, the second on a non-tank)
                    { 47000, "line 1 1500 width=3 away=10 to=member pick=any reach=1 pct=25 weak=1 cycle=0/2 tag=4" },
                    { 47000, "line 1 1500 width=3 away=10 to=member pick=same reach=1 pct=25 weak=1 cycle=0/2 tag=4" },
                    { 47000, "line 1 1500 width=3 away=10 to=member pick=same reach=1 pct=25 weak=1 cycle=0/2 tag=4" },
                    { 47000, "circle 5 1500 at=last pct=45 weak=1 cycle=0/2 tag=5" },
                    { 50000, "line 1 1500 width=3 away=10 to=member pick=nontank reach=1 pct=25 weak=1 cycle=0/2 "
                        "tag=4" },
                    { 50000, "line 1 1500 width=3 away=10 to=member pick=same reach=1 pct=25 weak=1 cycle=0/2 tag=4" },
                    { 50000, "line 1 1500 width=3 away=10 to=member pick=same reach=1 pct=25 weak=1 cycle=0/2 tag=4" },
                    { 50000, "circle 5 1500 at=last pct=45 weak=1 cycle=0/2 tag=5" },
                    // hide (WP-HK): Bael'Gar BG4 heroic, the Molten Furnace: three Boulders (display 3711) 10 yd round
                    // him, a 5 s cast, everyone he sees within 40 yd hit for 95%; the Boulders gone by 59.5 s
                    { 52500, "hide 40 5000 blockers=3 apart=10 linger=2000 school=fire pct=95 cycle=0/2 tag=16" },
                    // axe-return: Gorosh GO2 heroic
                    { 0, "circle 3 2000 at=member pick=any pct=25 weak=1 cycle=1/2 tag=6" },
                    { 2000, "line 1 4000 width=4 at=prev to=target reach=1 pct=0 cycle=1/2 tag=7" },
                    { 6000, "line 1 2000 width=4 at=prev to=target reach=1 pct=35 weak=1 cycle=1/2 tag=8" },
                    // rupture: Ok'thor OK1, normal then heroic
                    { 10000, "donut 45 3000 inner=8 anchor=target school=arcane pct=30 weak=1 cycle=1/2 tag=9" },
                    { 15000, "donut 45 3000 inner=6 anchor=target school=arcane pct=45 weak=1 cycle=1/2 tag=10" },
                    // ward: Loregrain LG1-LG3 heroic, the ward moved and its radius locked per tide
                    { 20000, "stack 5 4000 anchor=point shift=0:6 cycle=1/2 tag=11" },
                    { 20000, "donut 45 4000 inner=5 shift=0:6 school=fire pct=45 weak=1 cycle=1/2 tag=12" },
                    { 26000, "stack 3 4000 anchor=point shift=0:-4 cycle=1/2 tag=11" },
                    { 26000, "donut 45 4000 inner=3 shift=0:-4 school=fire pct=45 weak=1 cycle=1/2 tag=12" },
                    { 32000, "stack 4 4000 anchor=point shift=-5:0 cycle=1/2 tag=11" },
                    { 32000, "donut 45 4000 inner=4 shift=-5:0 school=fire pct=45 weak=1 cycle=1/2 tag=12" },
                    // bands: Incendius IN8 (4 yd, all four edges), IN13 (the next 2 yd of the long edges), IN11
                    { 38000, "line 48 5000 width=4 shift=-24:9 lethal=1 persist=15000 tick=500 school=fire pct=50 "
                        "weak=1 cycle=1/2 tag=13" },
                    { 38000, "line 48 5000 width=4 shift=-24:-9 lethal=1 persist=15000 tick=500 school=fire pct=50 "
                        "weak=1 cycle=1/2 tag=13" },
                    { 38000, "line 22 5000 width=4 offset=90 shift=-11:-22 lethal=1 persist=15000 tick=500 "
                        "school=fire pct=50 weak=1 cycle=1/2 tag=13" },
                    { 38000, "line 22 5000 width=4 offset=90 shift=-11:22 lethal=1 persist=15000 tick=500 "
                        "school=fire pct=50 weak=1 cycle=1/2 tag=13" },
                    { 44000, "line 48 5000 width=2 shift=-24:6 lethal=1 persist=9000 tick=500 school=fire pct=50 "
                        "weak=1 cycle=1/2 tag=14" },
                    { 44000, "line 48 5000 width=2 shift=-24:-6 lethal=1 persist=9000 tick=500 school=fire pct=50 "
                        "weak=1 cycle=1/2 tag=14" },
                    { 49000, "line 22 4000 width=10 offset=90 shift=-11:0 lethal=1 school=fire pct=30 cycle=1/2 "
                        "tag=15" },
                    { 54000, "line 22 4000 width=10 offset=90 shift=-11:12 lethal=1 school=fire pct=30 cycle=1/2 "
                        "tag=15" },
                }, 2 },     // two cycles a run (120 s): the sweep runs blackrock-depths-shapes:2

            // Blackrock Depths build §3.9 (WP-G2, wave 2): see kBrd2TagBeam above. Cycle 0 (0/2): the Emperor's
            // Nemesis beam from Moira's fixed spot to him, drifting out, drifting back, standing. Cycle 1 (1/2): the
            // Seven's Seething Cold, Argelmach's Livewire, Magmus's Crossfire (walked out), Flame Wall, Crossfire.
            { "blackrock-depths-shapes-2", "a beam soak to a drifting boss, an anchorless loner stack, a carrier "
                "ring and its burst, crossfire lanes at a walking boss's spot and a wall strip", 60000, false, {
                    // beam-block: the Emperor EM2 heroic (8 s channel: 3 s to step in, judged every second for 5 s)
                    { 0, "soak 2 3000 shape=line to=target shift=0:15 need=1 persist=5000 tick=1000 cycle=0/2 "
                        "tag=21" },
                    { 0, "walk 6 8000 cycle=0/2" },
                    { 20000, "soak 2 3000 shape=line to=target shift=0:15 need=1 persist=5000 tick=1000 cycle=0/2 "
                        "tag=21" },
                    { 20000, "walk 6 8000 offset=180 cycle=0/2" },
                    { 40000, "soak 2 3000 shape=line to=target shift=0:15 need=1 persist=5000 tick=1000 cycle=0/2 "
                        "tag=21" },
                    // loner: the Seven TS4 heroic, Seething Cold (3 s mood cast, 10 s)
                    { 0, "stack 6 3000 cluster=2 persist=10000 tick=1000 cycle=1/2 tag=22" },
                    // Livewire: Argelmach AR8 heroic (12 s on a non-tank, 4% every 2 s round it, the burst at the end)
                    { 15000, "circle 8 2000 anchor=member pick=nontank persist=10000 tick=2000 school=nature pct=4 "
                        "cycle=1/2 tag=23" },
                    { 26000, "circle 8 1000 anchor=member pick=same school=nature pct=30 cycle=1/2 tag=24" },
                    // crossfire: Magmus MG3 + MG4 heroic, the hall's axis along the run's facing through his start
                    { 30000, "line 39 3000 width=10 offset=90 at=target shift=-19.5:0 school=fire pct=45 weak=1 "
                        "cycle=1/2 tag=25" },
                    { 30000, "line 39 4000 width=10 offset=90 at=target shift=-19.5:0 persist=5000 tick=1000 "
                        "school=fire pct=15 cycle=1/2 tag=26" },
                    { 30000, "walk 12 3000 cycle=1/2" },
                    { 38000, "line 40 3000 width=12 at=target shift=-20:13.5 persist=8000 tick=1000 school=fire "
                        "pct=15 cycle=1/2 tag=27" },
                    { 42000, "line 39 3000 width=10 offset=90 at=target shift=-19.5:0 school=fire pct=45 weak=1 "
                        "cycle=1/2 tag=25" },
                    { 42000, "line 39 4000 width=10 offset=90 at=target shift=-19.5:0 persist=5000 tick=1000 "
                        "school=fire pct=15 cycle=1/2 tag=26" },
                    { 42000, "walk 12 3000 offset=180 cycle=1/2" },
                }, 2 },     // two cycles a run (120 s): the sweep runs blackrock-depths-shapes-2:2

            // Scarlet Monastery build §3.9 (WP-G1, wave 1): see kSmTagTorment above. Cycle 0 (0/3): Vishas's Torment
            // on the tank, then on a non-tank; Loksey's Mark twice. Cycle 1 (1/3): Ironspine's growing rot, eye pools
            // and Glares; Doan's Mark of Righteous Fire to the wall and its pool. Cycle 2 (2/3, F-1b): Thalnos's crypt,
            // Galvar's banner dragged off and two Flame Spikes carried to the edge.
            { "scarlet-monastery-shapes", "a beam soak to a player whose tank end backs off, a scent trail behind a "
                "carrier, a growing rot with pools under players, a gaze, marks carried to the wall, a tank-only "
                "banner dragged off, flame spikes carried to the edge", 60000, true, {
                    // torment: Vishas VI4 heroic, the 9.5 s channel (1.5 s to step in, 8 judged seconds; D1's
                    // kTormentWarnMs / kTormentMs) on the tank (he backs off 10 yd), then a non-tank
                    { 0, "soak 3 1500 shape=line anchor=target to=member pick=tank exempt=target need=4 persist=8000 "
                        "tick=1000 backoff=10 tanknear=4 cycle=0/3 tag=1" },
                    { 1500, "leash 8.5 8000 role=tank near=1 cycle=0/3 tag=2" },
                    { 10000, "soak 3 1500 shape=line anchor=target to=member pick=nontank exempt=target need=4 "
                        "persist=8000 tick=1000 backoff=10 tanknear=4 cycle=0/3 tag=1" },
                    // mark-trail: Loksey LK3 heroic, a non-tank carrier (D5's kScentTankExempt) scented 5 s, walking
                    // 22 yd off him (kScentFarYd), then nine markers; the others' circle (tag 4) and the carrier's
                    // (tag 5) lie on the same spot (at=prev)
                    { 20000, "marker 1 pick=nontank cycle=0/3" },
                    { 20000, "bait 22 5000 aura=205009:1 r=1 pct=0 cycle=0/3 tag=3" },
                    { 25000, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 25000, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 25500, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 25500, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 26000, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 26000, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 26500, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 26500, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 27000, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 27000, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 27500, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 27500, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 28000, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 28000, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 28500, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 28500, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 29000, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 29000, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 31000, "marker 0 cycle=0/3" },
                    { 32000, "marker 1 pick=nontank cycle=0/3" },
                    { 32000, "bait 22 5000 aura=205009:1 r=1 pct=0 cycle=0/3 tag=3" },
                    { 37000, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 37000, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 37500, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 37500, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 38000, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 38000, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 38500, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 38500, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 39000, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 39000, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 39500, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 39500, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 40000, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 40000, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 40500, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 40500, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 41000, "circle 5 1500 at=member pick=same scatter=2 aura=205009:0:0 pct=45 weak=1 "
                        "cycle=0/3 tag=4" },
                    { 41000, "circle 5 1500 at=prev aura=205009:1 pct=45 weak=1 cycle=0/3 tag=5" },
                    { 43000, "marker 0 cycle=0/3" },
                    // rot-grow: Ironspine IR1 heroic under him (7, 8, 9, 10 yd, each step warned 1 s ahead and live
                    // as the last one ends), IR5 two eye pools with each rot (the first on anyone; live they last 60 s
                    // and grow like his, so here they stay to the rot's end at 41.5 s, 7 yd: the drill has no growing
                    // pool on a member's spot), IR6 a Glare every 6 s; he chases the tank that drags him off the rot,
                    // and goes home before Doan
                    { 0, "circle 7 1500 persist=10000 tick=1000 school=nature pct=8 cycle=1/3 tag=7" },
                    { 0, "circle 7 2000 at=member pick=any persist=39500 tick=1000 school=nature pct=8 cycle=1/3 "
                        "tag=8" },
                    { 0, "circle 7 2000 at=member pick=other persist=39500 tick=1000 school=nature pct=8 cycle=1/3 "
                        "tag=8" },
                    { 0, "chase 20 42000 home=1 cycle=1/3" },
                    { 4000, "gaze 40 2000 pct=0 cycle=1/3 tag=9" },
                    { 10000, "gaze 40 2000 pct=0 cycle=1/3 tag=9" },
                    { 10500, "circle 8 1000 persist=10000 tick=1000 school=nature pct=8 cycle=1/3 tag=7" },
                    { 14000, "circle 7 2000 at=member pick=any persist=25500 tick=1000 school=nature pct=8 cycle=1/3 "
                        "tag=8" },
                    { 14000, "circle 7 2000 at=member pick=other persist=25500 tick=1000 school=nature pct=8 "
                        "cycle=1/3 tag=8" },
                    { 16000, "gaze 40 2000 pct=0 cycle=1/3 tag=9" },
                    { 20500, "circle 9 1000 persist=10000 tick=1000 school=nature pct=8 cycle=1/3 tag=7" },
                    { 22000, "gaze 40 2000 pct=0 cycle=1/3 tag=9" },
                    { 28000, "gaze 40 2000 pct=0 cycle=1/3 tag=9" },
                    { 30500, "circle 10 1000 persist=10000 tick=1000 school=nature pct=8 cycle=1/3 tag=7" },
                    // wall-mark: Doan DN3 heroic, three non-tanks carry 8 yd to the edge of a 19 yd chamber; DN3a
                    // the 3 yd pool 1 s after the burst (the last carrier's: pick=same remembers one member)
                    { 43000, "circle 8 5000 anchor=member pick=nontank drop=edge,away room=19 school=fire pct=45 "
                        "weak=1 cycle=1/3 tag=10" },
                    { 43000, "circle 8 5000 anchor=member pick=other drop=edge,away room=19 school=fire pct=45 "
                        "weak=1 cycle=1/3 tag=10" },
                    { 43000, "circle 8 5000 anchor=member pick=other drop=edge,away room=19 school=fire pct=45 "
                        "weak=1 cycle=1/3 tag=10" },
                    { 48000, "circle 3 1000 at=member pick=same persist=10000 tick=1000 school=fire pct=10 "
                        "cycle=1/3 tag=11" },
                    // banner-drag: Galvar RH1 (Thalnos hard mode, from 5 s), a 10 yd zone only the tank sees at his
                    // feet for 30 s (3 s warned, 27 s judged: ThalnosHardModeLogic.h kBannerMs); he chases the tank off
                    // and goes home after it
                    { 5000, "circle 10 3000 at=target role=tank persist=27000 tick=1000 pct=0 cycle=2/3 tag=6" },
                    { 5000, "chase 20 30500 home=1 cycle=2/3" },
                    // spike-carry: Thalnos TH3 heroic (from 6 s, every 15 s), a random carrier (tank included) walks a
                    // 4 yd marker for the 2 s bar to the crypt's edge away from the group, off the live pools (the
                    // crypt, 18 x 33 yd: a 14 yd circle of its area); it lands where the carrier stands, the pillar
                    // 1.5 s later (45%, Weakened, the carrier included), then the 4 yd pool 30 s
                    { 6000, "circle 4 2000 anchor=member pick=any drop=edge,away,avoid room=14 pct=0 cycle=2/3 "
                        "tag=12" },
                    { 8000, "circle 4 1500 at=member pick=same school=fire pct=45 weak=1 cycle=2/3 tag=13" },
                    { 8000, "circle 4 2500 at=prev persist=29000 tick=1000 school=fire pct=8 cycle=2/3 tag=14" },
                    { 21000, "circle 4 2000 anchor=member pick=any drop=edge,away,avoid room=14 pct=0 cycle=2/3 "
                        "tag=12" },
                    { 23000, "circle 4 1500 at=member pick=same school=fire pct=45 weak=1 cycle=2/3 tag=13" },
                    { 23000, "circle 4 2500 at=prev persist=29000 tick=1000 school=fire pct=8 cycle=2/3 tag=14" },
                }, 3 },     // three cycles a run (180 s): the sweep runs scarlet-monastery-shapes:3

            // Scarlet Monastery build §3.9 (WP-G2, wave 2): see kSm2TagFurrow above. Cycle 0 (0/3): Thorne's Sow and
            // Prune with the facing hold, Holy Water and the blessed ground, the missed Bless the Harvest; Halden's
            // Close Ranks. Cycle 1 (1/3): Whitemane's Vigil Flame loop; Crell's Blade window. Cycle 2 (2/3): Herod's
            // lap; Ravager's Beacon with the hard mode lap at its flip.
            { "scarlet-monastery-shapes-2", "Spots in a held frontal, a tank-only ground under the boss, a 1-body soak "
                "passed round with the tank last, a lasting spread with a dash chain, a band on a stepping boss, a "
                "ledge lap with lanes into the pit, two turning beams", 60000, false, {
                    // sow-prune: Thorne GD1a heroic, the Prune every 10 s (120 deg, 8 yd, 2 s wind-up; the tank exempt)
                    { 0, "frontal 8 2000 angle=120 pct=45 weak=1 cycle=0/3 tag=22" },
                    // GD1 heroic: three carriers (non-tanks here, so the hold's judge reads the tank alone), the furrow
                    // 5 yd ahead of him; the tank holds his facing from the Sow to the Prune that cuts and stays on its
                    // spot (anchor=self)
                    { 3000, "marker 1 pick=nontank cycle=0/3" },
                    { 3000, "marker 1 pick=nontank cycle=0/3" },
                    { 3000, "marker 1 pick=nontank cycle=0/3" },
                    { 3000, "spot 3 5000 ring=0 at=target along=target shift=5:0 aura=205009:1 cycle=0/3 tag=21" },
                    { 3000, "holdfacing 9000 cycle=0/3" },
                    { 3000, "leash 4 9000 role=tank anchor=self cycle=0/3 tag=23" },
                    { 10000, "frontal 8 2000 angle=120 pct=45 weak=1 cycle=0/3 tag=22" },
                    { 12000, "marker 0 cycle=0/3" },
                    // blessed-ground: GD2 heroic Holy Water, then GD2a, 8 yd under him for 8 s that only the tank sees;
                    // he chases the tank off it (and stays dragged through the second Sow, home at 40 s)
                    { 14000, "circle 12 2500 at=target school=holy pct=45 weak=1 cycle=0/3 tag=24" },
                    { 16500, "circle 8 500 at=target role=tank persist=8000 tick=1000 pct=0 cycle=0/3 tag=25" },
                    { 16500, "chase 20 23500 home=1 cycle=0/3" },
                    { 20000, "frontal 8 2000 angle=120 pct=45 weak=1 cycle=0/3 tag=22" },
                    // the second Sow, carriers tank included; Bless the Harvest missed: every seed blooms as it is
                    // planted (6 yd, 2 s), the step-out ring inside the hold
                    { 23000, "marker 1 cycle=0/3" },
                    { 23000, "marker 1 cycle=0/3" },
                    { 23000, "marker 1 cycle=0/3" },
                    { 23000, "spot 3 5000 ring=0 at=target along=target shift=5:0 aura=205009:1 cycle=0/3 tag=21" },
                    { 23000, "holdfacing 9000 cycle=0/3" },
                    { 28000, "circle 6 2000 at=target along=target shift=5:0 school=holy pct=30 weak=1 cycle=0/3 "
                        "tag=26" },
                    { 30000, "frontal 8 2000 angle=120 pct=45 weak=1 cycle=0/3 tag=22" },
                    { 32000, "marker 0 cycle=0/3" },
                    // close-ranks: Halden MA4 heroic, the 5-11 yd band round him (§7 #30 A) for 8 s while he steps 4 yd
                    // out and back
                    { 42000, "donut 11 2500 inner=5 anchor=target persist=8000 tick=1000 pct=12 cycle=0/3 tag=27" },
                    { 46500, "walk 4 2000 cycle=0/3" },
                    { 49500, "walk 4 2000 offset=180 cycle=0/3" },
                    // vigil-flame: Whitemane WM5 heroic, a flare every 10 s on the next non-tank carrier (Marked
                    // (drill) 205009 is the flame and Seared both); 1-body soak, the unmarked eligible, the tank last;
                    // the Seared kept off it. Live (D14 RegisterFlameSoak) registers each soak at the pass with the
                    // whole time to the next flare as its warning, 10 s; the drill's 9.5 s is that lead less the
                    // kFlameRegisterLagMs that keeps each mark after the last resolve, so it is 0.5 s harsher. Live
                    // Seared lasts 19 s (kSearedMs, fades before the second flare after); the drill's Marked never
                    // fades in the cycle, also harsher (G2 Q2). A short lead is where Ordering::roleLast matters
                    // (STAGE-R-1-FW M-1)
                    { 500, "marker 1 pick=nontank cycle=1/3" },
                    { 500, "soak 6 9500 anchor=member pick=same need=1 aura=205009:0:0 last=tank cycle=1/3 tag=29" },
                    { 500, "circle 6 9500 anchor=member pick=same aura=205009:1 pct=0 cycle=1/3 tag=30" },
                    { 500, "leash 8 29500 role=tank cycle=1/3 tag=31" },
                    { 10500, "marker 1 pick=nontank cycle=1/3" },
                    { 10500, "soak 6 9500 anchor=member pick=same need=1 aura=205009:0:0 last=tank cycle=1/3 tag=29" },
                    { 10500, "circle 6 9500 anchor=member pick=same aura=205009:1 pct=0 cycle=1/3 tag=30" },
                    { 20500, "marker 1 pick=nontank cycle=1/3" },
                    { 20500, "soak 6 9500 anchor=member pick=same need=1 aura=205009:0:0 last=tank cycle=1/3 tag=29" },
                    { 20500, "circle 6 9500 anchor=member pick=same aura=205009:1 pct=0 cycle=1/3 tag=30" },
                    { 30500, "marker 1 pick=nontank cycle=1/3" },
                    { 30500, "soak 6 9500 anchor=member pick=same need=1 aura=205009:0:0 last=tank cycle=1/3 tag=29" },
                    { 30500, "circle 6 9500 anchor=member pick=same aura=205009:1 pct=0 cycle=1/3 tag=30" },
                    { 40500, "marker 0 cycle=1/3" },
                    // blade-window: Crell AR7 heroic, the Blade's lasting 6 yd spread (F15) and a five-dash chain at 2
                    // s and 12 s
                    { 41000, "spread 6 2000 persist=13000 tick=1000 pct=0 cycle=1/3 tag=32" },
                    { 43000, "line 5 2000 width=3 anchor=target to=member pick=nontank reach=1 past=5 pct=45 weak=1 "
                        "cycle=1/3 tag=33" },
                    { 0, "line 5 1000 width=3 at=last to=member pick=other reach=1 past=5 after=resolve pct=30 weak=1 "
                        "cycle=1/3 tag=34" },
                    { 0, "line 5 1000 width=3 at=last to=member pick=other reach=1 past=5 after=resolve pct=30 weak=1 "
                        "cycle=1/3 tag=34" },
                    { 0, "line 5 1000 width=3 at=last to=member pick=other reach=1 past=5 after=resolve pct=30 weak=1 "
                        "cycle=1/3 tag=34" },
                    { 0, "line 5 1000 width=3 at=last to=member pick=tank reach=1 past=5 after=resolve pct=30 weak=1 "
                        "cycle=1/3 tag=34" },
                    { 53000, "line 5 2000 width=3 anchor=target to=member pick=nontank reach=1 past=5 pct=45 weak=1 "
                        "cycle=1/3 tag=33" },
                    { 0, "line 5 1000 width=3 at=last to=member pick=other reach=1 past=5 after=resolve pct=30 weak=1 "
                        "cycle=1/3 tag=34" },
                    { 0, "line 5 1000 width=3 at=last to=member pick=other reach=1 past=5 after=resolve pct=30 weak=1 "
                        "cycle=1/3 tag=34" },
                    { 0, "line 5 1000 width=3 at=last to=member pick=other reach=1 past=5 after=resolve pct=30 weak=1 "
                        "cycle=1/3 tag=34" },
                    { 0, "line 5 1000 width=3 at=last to=member pick=tank reach=1 past=5 after=resolve pct=30 weak=1 "
                        "cycle=1/3 tag=34" },
                    // herod-lap: Herod HB1 heroic round the pit's center (3 yd past him): the ledge band closed from
                    // the yell to the lap's end, the lane out, six blades thrown from the lap (12 yd/s on r 19.3) at
                    // players, the lane home
                    { 0, "donut 40 2500 inner=13 shift=3:0 persist=10100 tick=1000 pct=15 once=1 cycle=2/3 tag=36" },
                    { 0, "line 19.3 2500 width=10 offset=90 shift=0:-3 pct=45 weak=1 cycle=2/3 tag=35" },
                    { 2500, "line 32 1500 width=4 shift=3:19.3 to=member pick=any fix=1 school=holy pct=45 weak=1 "
                        "cycle=2/3 tag=37" },
                    { 4000, "line 32 1500 width=4 shift=-12.5:11.5 to=member pick=any fix=1 school=holy pct=45 weak=1 "
                        "cycle=2/3 tag=37" },
                    { 5500, "line 32 1500 width=4 shift=-15.47:-5.6 to=member pick=any fix=1 school=holy pct=45 weak=1 "
                        "cycle=2/3 tag=37" },
                    { 7000, "line 32 1500 width=4 shift=-3.5:-18.17 to=member pick=any fix=1 school=holy pct=45 weak=1 "
                        "cycle=2/3 tag=37" },
                    { 8500, "line 32 1500 width=4 shift=13.72:-16.05 to=member pick=any fix=1 school=holy pct=45 "
                        "weak=1 cycle=2/3 tag=37" },
                    { 10000, "line 32 1500 width=4 shift=22.28:-0.95 to=member pick=any fix=1 school=holy pct=45 "
                        "weak=1 cycle=2/3 tag=37" },
                    { 12600, "line 19.3 1500 width=10 offset=270 shift=-19.3:3 pct=45 weak=1 cycle=2/3 tag=38" },
                    // turning-beams: Herod HM3, two 4 x 10 yd beams round the planted axe, 30 deg every 1.5 s (each
                    // step marked 1.5 s ahead), 12 steps counterclockwise, the hard mode lap at the flip (14 yd/s, two
                    // blades at once, 60%), 12 back; the tank walks him round the pit ahead of them (chase)
                    { 16000, "line 10 1500 width=4 offset=90 shift=3:-3 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 16000, "line 10 1500 width=4 offset=270 shift=3:3 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 16000, "chase 12 36000 home=1 cycle=2/3" },
                    { 17500, "line 10 1500 width=4 offset=120 shift=1.5:-2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 17500, "line 10 1500 width=4 offset=300 shift=4.5:2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 19000, "line 10 1500 width=4 offset=150 shift=0.4:-1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 19000, "line 10 1500 width=4 offset=330 shift=5.6:1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 20500, "line 10 1500 width=4 offset=180 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 20500, "line 10 1500 width=4 shift=6:0 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 22000, "line 10 1500 width=4 offset=210 shift=0.4:1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 22000, "line 10 1500 width=4 offset=30 shift=5.6:-1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 23500, "line 10 1500 width=4 offset=240 shift=1.5:2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 23500, "line 10 1500 width=4 offset=60 shift=4.5:-2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 25000, "line 10 1500 width=4 offset=270 shift=3:3 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 25000, "line 10 1500 width=4 offset=90 shift=3:-3 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 26500, "line 10 1500 width=4 offset=300 shift=4.5:2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 26500, "line 10 1500 width=4 offset=120 shift=1.5:-2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 28000, "line 10 1500 width=4 offset=330 shift=5.6:1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 28000, "line 10 1500 width=4 offset=150 shift=0.4:-1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 29500, "line 10 1500 width=4 shift=6:0 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 29500, "line 10 1500 width=4 offset=180 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 31000, "line 10 1500 width=4 offset=30 shift=5.6:-1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 31000, "line 10 1500 width=4 offset=210 shift=0.4:1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 32500, "line 10 1500 width=4 offset=60 shift=4.5:-2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 32500, "line 10 1500 width=4 offset=240 shift=1.5:2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 34000, "line 10 1500 width=4 offset=30 shift=5.6:-1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 34000, "line 10 1500 width=4 offset=210 shift=0.4:1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 34000, "donut 40 2500 inner=13 shift=3:0 persist=8700 tick=1000 pct=20 once=1 cycle=2/3 tag=36" },
                    { 34000, "line 19.3 2500 width=10 offset=270 shift=0:3 pct=60 weak=1 cycle=2/3 tag=35" },
                    { 35500, "line 10 1500 width=4 shift=6:0 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 35500, "line 10 1500 width=4 offset=180 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 36500, "line 32 1500 width=4 shift=3:-19.3 to=member pick=any fix=1 school=holy pct=60 weak=1 "
                        "cycle=2/3 tag=40" },
                    { 36500, "line 32 1500 width=4 shift=3:-19.3 to=member pick=other fix=1 school=holy pct=60 weak=1 "
                        "cycle=2/3 tag=40" },
                    { 37000, "line 10 1500 width=4 offset=330 shift=5.6:1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 37000, "line 10 1500 width=4 offset=150 shift=0.4:-1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 38000, "line 32 1500 width=4 shift=-14.09:-8.96 to=member pick=any fix=1 school=holy pct=60 "
                        "weak=1 cycle=2/3 tag=40" },
                    { 38000, "line 32 1500 width=4 shift=-14.09:-8.96 to=member pick=other fix=1 school=holy pct=60 "
                        "weak=1 cycle=2/3 tag=40" },
                    { 38500, "line 10 1500 width=4 offset=300 shift=4.5:2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 38500, "line 10 1500 width=4 offset=120 shift=1.5:-2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 39500, "line 32 1500 width=4 shift=-12.87:10.98 to=member pick=any fix=1 school=holy pct=60 "
                        "weak=1 cycle=2/3 tag=40" },
                    { 39500, "line 32 1500 width=4 shift=-12.87:10.98 to=member pick=other fix=1 school=holy pct=60 "
                        "weak=1 cycle=2/3 tag=40" },
                    { 40000, "line 10 1500 width=4 offset=270 shift=3:3 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 40000, "line 10 1500 width=4 offset=90 shift=3:-3 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 41000, "line 32 1500 width=4 shift=5.36:19.16 to=member pick=any fix=1 school=holy pct=60 weak=1 "
                        "cycle=2/3 tag=40" },
                    { 41000, "line 32 1500 width=4 shift=5.36:19.16 to=member pick=other fix=1 school=holy pct=60 "
                        "weak=1 cycle=2/3 tag=40" },
                    { 41500, "line 10 1500 width=4 offset=240 shift=1.5:2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 41500, "line 10 1500 width=4 offset=60 shift=4.5:-2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 42500, "line 32 1500 width=4 shift=21.06:6.8 to=member pick=any fix=1 school=holy pct=60 weak=1 "
                        "cycle=2/3 tag=40" },
                    { 42500, "line 32 1500 width=4 shift=21.06:6.8 to=member pick=other fix=1 school=holy pct=60 "
                        "weak=1 cycle=2/3 tag=40" },
                    { 43000, "line 10 1500 width=4 offset=210 shift=0.4:1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 43000, "line 10 1500 width=4 offset=30 shift=5.6:-1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 44500, "line 10 1500 width=4 offset=180 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 44500, "line 10 1500 width=4 shift=6:0 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 45200, "line 19.3 1500 width=10 offset=90 shift=-19.3:-3 pct=60 weak=1 cycle=2/3 tag=38" },
                    { 46000, "line 10 1500 width=4 offset=150 shift=0.4:-1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 46000, "line 10 1500 width=4 offset=330 shift=5.6:1.5 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 47500, "line 10 1500 width=4 offset=120 shift=1.5:-2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 47500, "line 10 1500 width=4 offset=300 shift=4.5:2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 49000, "line 10 1500 width=4 offset=90 shift=3:-3 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 49000, "line 10 1500 width=4 offset=270 shift=3:3 school=holy pct=45 weak=1 cycle=2/3 tag=39" },
                    { 50500, "line 10 1500 width=4 offset=60 shift=4.5:-2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                    { 50500, "line 10 1500 width=4 offset=240 shift=1.5:2.6 school=holy pct=45 weak=1 cycle=2/3 "
                        "tag=39" },
                }, 3 },     // three cycles a run (180 s): the sweep runs scarlet-monastery-shapes-2:3

            // Ragefire Chasm build §3.9 (WP-G1): see kRfcTagChase above.
            { "ragefire-chasm-shapes", "mounds hunting distinct players with eruptions, a chained beating, a spread on "
                "burning carriers, crawling wisps to catch, a kickable channel with must-play bars, spins after "
                "teleports, a ring with aimed spots, hides behind spikes", 60000, false, {
                    // borer-den: Oggleflint OG1 + OG2 heroic
                    { 0, "chase 8 33000 home=1 cycle=0/3" },
                    { 0, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=any inside=13:-8 pct=45 tankpct=45 "
                        "weak=1 cycle=0/3 tag=1" },
                    { 0, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=fresh inside=13:-8 pct=45 tankpct=45 "
                        "weak=1 cycle=0/3 tag=1" },
                    { 12000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=any inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=1" },
                    { 12000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=fresh inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=1" },
                    { 12000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=fresh inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=1" },
                    // a 2 s kick window (kick-lockout's short half) between two hunts
                    { 19000, "cast 205010 2000 kick=1 cycle=0/3 tag=21" },
                    { 24000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=any inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=1" },
                    { 24000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=fresh inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=1" },
                    { 24000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=fresh inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=1" },
                    { 24000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=fresh inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=1" },
                    // beating-chain: OG4 heroic, the unit landing on each blow, then home
                    { 36000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=any inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=4" },
                    { 36500, "circle 3 1500 at=member pick=fresh inside=13:-8 pct=35 tankpct=35 weak=1 cycle=0/3 "
                        "tag=3" },
                    { 38000, "blink 0 0 at=prev cycle=0/3" },
                    { 38000, "circle 3 1500 at=member pick=same inside=13:-8 pct=35 tankpct=35 weak=1 cycle=0/3 "
                        "tag=3" },
                    { 39500, "blink 0 0 at=prev cycle=0/3" },
                    { 39500, "circle 3 1500 at=member pick=same inside=13:-8 pct=35 tankpct=35 weak=1 cycle=0/3 "
                        "tag=3" },
                    { 41000, "blink 0 0 at=prev cycle=0/3" },
                    { 42000, "blink 0 0 home=1 cycle=0/3" },
                    // a 3 s kick window between two Beatings
                    { 43000, "cast 205012 3000 kick=1 cycle=0/3 tag=20" },
                    { 48000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=any inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=4" },
                    { 48000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=fresh inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=4" },
                    { 48500, "circle 3 1500 at=member pick=fresh inside=13:-8 pct=35 tankpct=35 weak=1 cycle=0/3 "
                        "tag=3" },
                    { 50000, "blink 0 0 at=prev cycle=0/3" },
                    { 50000, "circle 3 1500 at=member pick=same inside=13:-8 pct=35 tankpct=35 weak=1 cycle=0/3 "
                        "tag=3" },
                    { 51500, "blink 0 0 at=prev cycle=0/3" },
                    { 51500, "circle 3 1500 at=member pick=same inside=13:-8 pct=35 tankpct=35 weak=1 cycle=0/3 "
                        "tag=3" },
                    { 53000, "blink 0 0 at=prev cycle=0/3" },
                    { 54000, "blink 0 0 home=1 cycle=0/3" },
                    // five mounds, every member hunted (reported)
                    { 54000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=any inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=18" },
                    { 54000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=fresh inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=18" },
                    { 54000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=fresh inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=18" },
                    { 54000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=fresh inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=18" },
                    { 54000, "mound 3 500 persist=3500 speed=5 erupt=4 boom=2000 pick=fresh inside=13:-8 pct=45 "
                        "tankpct=45 weak=1 cycle=0/3 tag=18" },
                    // burn-spread (JR2 heroic), wisp-soak (JR5) and kick-lockout over each other, as Jergosh runs them
                    // (0.5 s after cycle 0's last eruption: no two rows in one instant)
                    { 500, "marker 1 pick=any cycle=1/3" },
                    { 500, "marker 1 pick=any cycle=1/3" },
                    { 4000, "spread 6 2500 self=205009:1 school=fire pct=45 tankpct=45 weak=1 cycle=1/3 tag=6" },
                    { 7000, "marker 0 cycle=1/3" },
                    { 8000, "crawl 2 25000 yd=50 bearing=90 off=4 speed=3 need=1 last=healer pick=any cycle=1/3 "
                        "tag=7" },
                    { 9000, "cast 36224 5000 kick=1 every=15000 cycle=1/3 tag=14" },
                    { 14000, "marker 1 pick=any cycle=1/3" },
                    { 14000, "marker 1 pick=any cycle=1/3" },
                    { 14000, "marker 1 pick=any cycle=1/3" },
                    { 14500, "cast 50097 2000 cycle=1/3 tag=16" },
                    { 17000, "cast 18088 2000 cycle=1/3 tag=15" },
                    { 18000, "spread 6 2500 self=205009:1 school=fire pct=45 tankpct=45 weak=1 cycle=1/3 tag=6" },
                    { 19250, "marker 0 one=1 cycle=1/3" },
                    { 21000, "marker 0 cycle=1/3" },
                    { 24000, "cast 36224 5000 kick=1 every=15000 cycle=1/3 tag=14" },
                    { 25000, "crawl 2 25000 yd=50 bearing=270 off=4 speed=3 need=1 last=healer pick=any cycle=1/3 "
                        "tag=7" },
                    { 28000, "marker 1 pick=any cycle=1/3" },
                    { 28000, "marker 1 pick=any cycle=1/3" },
                    { 28000, "marker 1 pick=any cycle=1/3" },
                    { 28000, "marker 1 pick=any cycle=1/3" },
                    { 28000, "marker 1 pick=any cycle=1/3" },
                    { 29500, "cast 50097 2000 cycle=1/3 tag=16" },
                    { 32000, "spread 6 2500 self=205009:1 school=fire pct=45 tankpct=45 weak=1 cycle=1/3 tag=6" },
                    { 32000, "cast 18088 2000 cycle=1/3 tag=15" },
                    { 35000, "marker 0 cycle=1/3" },
                    { 39000, "cast 36224 5000 kick=1 cycle=1/3 tag=14" },
                    { 44500, "cast 50097 2000 cycle=1/3 tag=16" },
                    { 47000, "cast 18088 2000 cycle=1/3 tag=15" },
                    // shadowstep-fans: Bazzalan BZ5, then BZ7 heroic, a landing every 2.5 s (0.5 s after a resolve)
                    { 50000, "circle 8 2000 anchor=target inside=15:-6 pct=35 tankpct=35 weak=1 cycle=1/3 tag=8" },
                    { 52500, "blink 2 0 pick=any cycle=1/3" },
                    { 52500, "circle 6 2000 anchor=target inside=15:-6 pct=45 tankpct=45 weak=1 cycle=1/3 tag=9" },
                    { 55000, "blink 2 0 pick=fresh cycle=1/3" },
                    { 55000, "circle 6 2000 anchor=target inside=15:-6 pct=45 tankpct=45 weak=1 cycle=1/3 tag=9" },
                    { 57500, "blink 2 0 pick=fresh cycle=1/3" },
                    { 57500, "circle 6 2000 anchor=target inside=15:-6 pct=45 tankpct=45 weak=1 cycle=1/3 tag=9" },
                    { 59750, "blink 0 0 home=1 cycle=1/3" },
                    // felstorm-spots: Taragaman TG3 + TG5 heroic
                    { 0, "circle 10 2000 anchor=target persist=5000 tick=1000 inside=18:0 pct=20 tankpct=20 cycle=2/3 "
                        "tag=10" },
                    { 2000, "circle 4 1500 at=member pick=fresh scatter=4 repeat=10 every=500 inside=18:0 school=fire "
                        "pct=35 tankpct=35 weak=1 cycle=2/3 tag=11" },
                    // spike-hide: TG6 with three spikes (normal's count), then heroic's opposite pair
                    { 11500, "hide 60 4000 blockers=3 of=4 apart=10 r=2 eye=3.05 display=5073 scale=2 linger=500 "
                        "school=fire pct=75 tankpct=75 cycle=2/3 tag=12" },
                    // a 2 s kick window, the group coming back from the spikes; the 3 s one below
                    { 17000, "cast 205010 2000 kick=1 cycle=2/3 tag=21" },
                    { 20000, "circle 10 2000 anchor=target persist=5000 tick=1000 inside=18:0 pct=20 tankpct=20 "
                        "cycle=2/3 tag=10" },
                    { 22000, "circle 4 1500 at=member pick=fresh scatter=4 repeat=10 every=500 inside=18:0 school=fire "
                        "pct=35 tankpct=35 weak=1 cycle=2/3 tag=11" },
                    { 31500, "hide 60 4000 blockers=2 apart=10 r=2 eye=3.05 display=5073 scale=2 linger=500 "
                        "school=fire pct=75 tankpct=75 cycle=2/3 tag=13" },
                    { 37000, "cast 205012 3000 kick=1 cycle=2/3 tag=20" },
                    { 40000, "circle 10 2000 anchor=target persist=5000 tick=1000 inside=18:0 pct=20 tankpct=20 "
                        "cycle=2/3 tag=10" },
                    { 42000, "circle 4 1500 at=member pick=fresh scatter=4 repeat=10 every=500 inside=18:0 school=fire "
                        "pct=35 tankpct=35 weak=1 cycle=2/3 tag=11" },
                    // globule-walkers, reported: TG9's bursts where the four die on their way in (the kill order itself
                    // is NearUnit on a TargetEntry, no row)
                    { 52000, "circle 6 1500 shift=12:0 school=shadow pct=30 weak=1 cycle=2/3 tag=17" },
                    { 53000, "circle 6 1500 shift=-12:0 school=shadow pct=30 weak=1 cycle=2/3 tag=17" },
                    { 54000, "circle 6 1500 shift=0:8 school=shadow pct=30 weak=1 cycle=2/3 tag=17" },
                    { 55000, "circle 6 1500 shift=0:-8 school=shadow pct=30 weak=1 cycle=2/3 tag=17" },
                }, 3 },     // three cycles a run (180 s): the sweep runs ragefire-chasm-shapes:3
            // Zul'Farrak build §3.9 (WP-G1): see kZfTagSwarm above.
            { "zul-farrak-shapes", "slow swarm lines turning after the boss, bolts in a trench with a lone-carrier "
                "dispel, souls for one walker, walker-only and living-only circles, a stack with a seed and an ambush, "
                "a shrinking soak rotation, a stair-wide lane, a flipping kill order under a walking storm, a closing "
                "donut, hot puddles with a carried freeze, the hard mode's gather, floes and twin casts", 60000,
                false, {
                    // row 1, Theka TK1 + TK2 heroic: two swarms from rise points 30 yd out, him walking 6 yd meanwhile;
                    // each body turns after him at its end, TK2 lands with it; then normal's single line
                    { 0, "projectile 30 2000 width=4 speed=5 shift=15:26 to=target fix=1 school=nature pct=45 "
                        "tankpct=45 weak=1 cycle=0/5 tag=1" },
                    { 0, "projectile 30 2000 width=4 speed=5 shift=15:-26 to=target fix=1 school=nature pct=45 "
                        "tankpct=45 weak=1 cycle=0/5 tag=1" },
                    { 2000, "walk 6 4000 offset=90 cycle=0/5" },
                    { 8000, "projectile 1 1500 width=4 speed=5 at=last to=target reach=1 school=nature pct=45 "
                        "tankpct=45 weak=1 cycle=0/5 tag=2" },
                    { 8200, "circle 6 2500 anchor=target school=nature pct=60 tankpct=60 weak=1 cycle=0/5 tag=3" },
                    { 12000, "walk 6 4000 offset=270 cycle=0/5" },
                    { 16500, "projectile 30 2000 width=4 speed=4 shift=26:15 to=target fix=1 school=nature pct=30 "
                        "tankpct=30 weak=1 cycle=0/5 tag=4" },
                    { 23500, "circle 6 2500 anchor=target school=nature pct=40 tankpct=40 weak=1 cycle=0/5 tag=5" },
                    // row 2, Antu'sul AS6 / AS7 heroic in the trench, AS3's spacing rule on a 3-stack and then a
                    // 5-stack carrier, AS10 heroic: the 5-stack carrier's Stack on him
                    { 28000, "circle 6 2000 anchor=member pick=any inbox=10x42:-19 pct=27 tankpct=27 weak=1 "
                        "cycle=0/5 tag=6" },
                    { 30000, "marker 3 pick=any cycle=0/5" },
                    { 30000, "afflict 205014 10000 pick=same lone=6 burst=6 cycle=0/5 tag=7" },
                    { 37000, "circle 6 2000 anchor=member pick=any inbox=10x42:-19 pct=27 tankpct=27 weak=1 "
                        "cycle=0/5 tag=6" },
                    { 41000, "marker 0 cycle=0/5" },
                    { 43000, "marker 5 pick=any cycle=0/5" },
                    { 43000, "afflict 205014 13000 pick=same lone=6 burst=6 cycle=0/5 tag=7" },
                    { 43000, "stack 6 3000 anchor=target aura=205009:5 persist=9000 tick=1000 cycle=0/5 tag=8" },
                    { 46000, "circle 6 2000 anchor=member pick=any inbox=10x42:-19 pct=27 tankpct=27 weak=1 "
                        "cycle=0/5 tag=6" },
                    { 55000, "circle 6 2000 anchor=member pick=any inbox=10x42:-19 pct=27 tankpct=27 weak=1 "
                        "cycle=0/5 tag=6" },
                    { 57000, "marker 0 cycle=0/5" },
                    // rows 3 and 4, Zum'rah heroic: a walker (Marked 1), a soul every 2 s from graves 30 to 55 yd out
                    // crawling to the cauldron at 4 yd/s (each one taken a Marked stack), the delivery (3 stacks: two
                    // souls); walker-only wails and graves (seen=11) and living-only echoes. Graves 45 to 58 yd
                    // out (§7 #29 A: 60 at most), so six souls crawl at once at the walk's peak
                    { 0, "marker 1 pick=any cycle=1/5" },
                    { 0, "crawl 2 16000 from=50:150 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 cycle=1/5 tag=9" },
                    { 2000, "crawl 2 16000 from=55:200 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 cycle=1/5 "
                        "tag=9" },
                    { 2000, "circle 6 1500 at=member pick=marked away=7 aura=205009:1 seen=11 school=shadow pct=40 "
                        "tankpct=40 weak=1 repeat=5 every=3000 cycle=1/5 tag=14" },
                    { 2000, "circle 6 1500 at=member pick=marked away=14 aura=205009:1 seen=11 school=shadow pct=40 "
                        "tankpct=40 weak=1 repeat=5 every=3000 cycle=1/5 tag=14" },
                    { 3000, "circle 6 1500 at=member pick=marked aura=205009:1 seen=11 school=shadow pct=40 "
                        "tankpct=40 weak=1 repeat=3 every=4000 cycle=1/5 tag=13" },
                    { 4000, "crawl 2 16000 from=45:120 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 cycle=1/5 "
                        "tag=9" },
                    { 4000, "circle 5 2000 at=member pick=unmarked aura=205009:0:0 school=shadow pct=35 tankpct=35 "
                        "weak=1 repeat=3 every=4000 cycle=1/5 tag=15" },
                    { 6000, "crawl 2 16000 from=58:240 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 cycle=1/5 "
                        "tag=9" },
                    { 6000, "soak 2 7000 need=1 at=target shift=-3:0 aura=205009:3 cycle=1/5 tag=10" },
                    { 8000, "crawl 2 16000 from=52:170 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 cycle=1/5 "
                        "tag=9" },
                    { 10000, "crawl 2 16000 from=48:210 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 cycle=1/5 "
                        "tag=9" },
                    { 12000, "crawl 2 16000 from=56:130 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 cycle=1/5 "
                        "tag=9" },
                    { 14000, "crawl 2 16000 from=50:190 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 cycle=1/5 "
                        "tag=9" },
                    { 15500, "marker 0 cycle=1/5" },
                    // row 3's healer walker (§7 #30 A), once walk 1's souls are all gone (25.3 s at the latest):
                    // healreach souls 45 to 55 yd out, the healer leashed to the tank
                    { 26000, "marker 1 pick=healer cycle=1/5" },
                    { 26000, "leash 36.5 15000 role=healer anchor=tank cycle=1/5 tag=12" },
                    { 26000, "crawl 2 16000 from=45:150 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 healreach=1 "
                        "cycle=1/5 tag=11" },
                    { 28000, "crawl 2 16000 from=55:200 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 healreach=1 "
                        "cycle=1/5 tag=11" },
                    { 30000, "crawl 2 16000 from=50:120 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 healreach=1 "
                        "cycle=1/5 tag=11" },
                    { 32000, "crawl 2 16000 from=55:240 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 healreach=1 "
                        "cycle=1/5 tag=11" },
                    { 34000, "crawl 2 16000 from=45:170 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 healreach=1 "
                        "cycle=1/5 tag=11" },
                    { 36000, "crawl 2 16000 from=50:210 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 healreach=1 "
                        "cycle=1/5 tag=11" },
                    { 38000, "crawl 2 16000 from=55:130 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 healreach=1 "
                        "cycle=1/5 tag=11" },
                    { 40000, "crawl 2 16000 from=45:190 yd=3 bearing=180 speed=4 aura=205009:1 mark=1 healreach=1 "
                        "cycle=1/5 tag=11" },
                    { 41500, "marker 0 cycle=1/5" },
                    // row 7, the crew heroic: Rain of Fire, then the Seed's RunOut, Gang Up on a fresh mark and the
                    // Ambush under that mark, all three landing together (inside 4 s); then the Ambush elsewhere
                    { 42000, "circle 8 1500 at=member pick=any persist=9000 tick=3000 school=fire pct=8 tankpct=8 "
                        "cycle=1/5 tag=19" },
                    { 44000, "runout 10 6000 at=member pick=any school=shadow pct=35 tankpct=35 cycle=1/5 tag=16" },
                    { 46000, "stack 6 4000 anchor=member pick=fresh cycle=1/5 tag=17" },
                    { 48500, "circle 3 1500 at=member pick=same pct=40 tankpct=40 weak=1 cycle=1/5 tag=18" },
                    { 53000, "circle 3 1500 at=member pick=fresh pct=40 tankpct=40 weak=1 cycle=1/5 tag=18" },
                    // row 5, the Block heroic: gaps 12, 10, 8, 6, 5 s (the floor, §7 #43); the soaker is wounded
                    // (Marked) and not eligible while it lasts; the healers clear it about two Blocks later
                    { 0, "soak 2 4000 need=1 at=target shift=-2.5:0 aura=205009:0:0 mark=1 cycle=2/5 tag=20" },
                    { 12000, "soak 2 4000 need=1 at=target shift=-2.5:0 aura=205009:0:0 mark=1 cycle=2/5 tag=20" },
                    { 19000, "marker 0 cycle=2/5" },
                    { 22000, "soak 2 4000 need=1 at=target shift=-2.5:0 aura=205009:0:0 mark=1 cycle=2/5 tag=20" },
                    { 30000, "soak 2 4000 need=1 at=target shift=-2.5:0 aura=205009:0:0 mark=1 cycle=2/5 tag=20" },
                    { 33000, "marker 0 cycle=2/5" },
                    { 36000, "soak 2 4000 need=1 at=target shift=-2.5:0 aura=205009:0:0 mark=1 cycle=2/5 tag=20" },
                    { 41000, "soak 2 4000 need=1 at=target shift=-2.5:0 aura=205009:0:0 mark=1 cycle=2/5 tag=20" },
                    // row 6, the stair heroic (§7 #31 A): the barrel lane over the stair's whole width below the
                    // landing (the landing's 10 yd as bounds), the Berserkers' Trampling lanes up to the landing
                    { 45000, "line 35 3000 width=28 offset=180 shift=11:0 inside=10:0 school=fire pct=50 tankpct=50 "
                        "weak=1 cycle=2/5 tag=21" },
                    { 45500, "marker 0 cycle=2/5" },
                    { 49000, "line 8 1500 width=4 shift=-14:6 to=member pick=any exempt=target reach=1 inside=10:0 "
                        "pct=30 tankpct=30 weak=1 cycle=2/5 tag=22" },
                    { 51000, "line 8 1500 width=4 shift=-14:-6 to=member pick=any exempt=target reach=1 inside=10:0 "
                        "pct=30 tankpct=30 weak=1 cycle=2/5 tag=22" },
                    { 54000, "line 35 3000 width=28 offset=180 shift=11:0 inside=10:0 school=fire pct=50 tankpct=50 "
                        "weak=1 cycle=2/5 tag=21" },
                    // row 8, Ukorz UK1 + UK3 + UK4 heroic: the kill order flips every 7.5 s between him and a partner;
                    // two Bladestorms walking at a new player every 2 s, sand trails behind
                    { 0, "partner 300405 28000 every=7500 grace=3000 apart=6 cycle=3/5 tag=23" },
                    { 2000, "circle 8 2000 anchor=target persist=8000 tick=1000 pct=15 tankpct=15 cycle=3/5 tag=24" },
                    { 4000, "stalk 5 8000 every=2000 trail=4 trailms=15000 trailtag=25 home=1 cycle=3/5" },
                    { 16000, "circle 8 2000 anchor=target persist=8000 tick=1000 pct=15 tankpct=15 cycle=3/5 "
                        "tag=24" },
                    { 18000, "stalk 5 8000 every=2000 trail=4 trailms=15000 trailtag=25 home=1 cycle=3/5" },
                    // row 12, the Creeping Sands heroic: 30 to 10 yd, a step every 6 s (live 20 s), three Lashes and
                    // two pairs of pits inside the ring's room
                    { 30000, "donut 60 2000 inner=30 at=target persist=6000 tick=1000 school=shadow pct=8 tankpct=8 "
                        "cycle=3/5 tag=26" },
                    { 34000, "spread 8 2000 inside=30 school=shadow pct=25 tankpct=25 cycle=3/5 tag=28" },
                    { 36000, "donut 60 2000 inner=25 at=target persist=6000 tick=1000 school=shadow pct=8 tankpct=8 "
                        "cycle=3/5 tag=26" },
                    { 38000, "circle 6 1500 at=member pick=fresh inside=25 pct=0 cycle=3/5 tag=29" },
                    { 38000, "circle 6 1500 at=prev persist=15000 tick=1000 pct=0 cycle=3/5 tag=30" },
                    { 38000, "circle 6 1500 at=member pick=fresh inside=25 pct=0 cycle=3/5 tag=29" },
                    { 38000, "circle 6 1500 at=prev persist=15000 tick=1000 pct=0 cycle=3/5 tag=30" },
                    { 42000, "donut 60 2000 inner=20 at=target persist=6000 tick=1000 school=shadow pct=8 tankpct=8 "
                        "cycle=3/5 tag=26" },
                    { 42000, "spread 8 2000 inside=20 school=shadow pct=25 tankpct=25 cycle=3/5 tag=28" },
                    { 47000, "circle 6 1500 at=member pick=fresh inside=20 pct=0 cycle=3/5 tag=29" },
                    { 47000, "circle 6 1500 at=prev persist=10000 tick=1000 pct=0 cycle=3/5 tag=30" },
                    { 47000, "circle 6 1500 at=member pick=fresh inside=20 pct=0 cycle=3/5 tag=29" },
                    { 47000, "circle 6 1500 at=prev persist=10000 tick=1000 pct=0 cycle=3/5 tag=30" },
                    { 48000, "donut 60 2000 inner=15 at=target persist=6000 tick=1000 school=shadow pct=8 tankpct=8 "
                        "cycle=3/5 tag=26" },
                    { 50000, "spread 8 2000 inside=15 school=shadow pct=25 tankpct=25 cycle=3/5 tag=28" },
                    { 54000, "donut 60 2000 inner=10 at=target persist=4000 tick=1000 school=shadow pct=8 tankpct=8 "
                        "cycle=3/5 tag=27" },
                    // row 11, the pool heroic: eleven 14 yd puddles round him and the pool (water, reported), two 3 s
                    // Discharges over all of it, two Icicles (2.5 s, §10) whose target drops into a puddle
                    { 0, "circle 14 1000 around=30:11 persist=24000 tick=1000 school=nature pct=0 cycle=4/5 tag=31" },
                    { 0, "line 57 1000 width=15 offset=90 shift=-28.5:-12 persist=24000 tick=1000 school=nature pct=0 "
                        "cycle=4/5 tag=31" },
                    { 6000, "circle 14 3000 around=30:11 school=nature pct=40 tankpct=40 cycle=4/5 tag=32" },
                    { 6000, "line 57 3000 width=15 offset=90 shift=-28.5:-12 school=nature pct=40 tankpct=40 "
                        "cycle=4/5 tag=32" },
                    { 10000, "circle 1 2500 anchor=member pick=any drop=prefer room=45 judge=prefer pct=0 cycle=4/5 "
                        "tag=33" },
                    { 14500, "circle 1 2500 anchor=member pick=any drop=prefer room=45 judge=prefer pct=0 cycle=4/5 "
                        "tag=33" },
                    { 19000, "circle 14 3000 around=30:11 school=nature pct=40 tankpct=40 cycle=4/5 tag=32" },
                    { 19000, "line 57 3000 width=15 offset=90 shift=-28.5:-12 school=nature pct=40 tankpct=40 "
                        "cycle=4/5 tag=32" },
                    // rows 9, 10, 13, the hard mode (reported, §7 #58 A): the loose gather on a walking anchor, Twin
                    // Call three times, then two sets of floes under Storm Strikes with Storm's Chosen Stacks
                    { 26000, "walk 10 12000 offset=90 cycle=4/5" },
                    { 26000, "stack 15 2000 anchor=target persist=12000 tick=1000 cycle=4/5 tag=35" },
                    { 26000, "spread 6 2000 persist=12000 tick=2000 school=nature pct=25 tankpct=25 cycle=4/5 "
                        "tag=36" },
                    { 30000, "cast 205010 2000 kick=1 twin=1 cycle=4/5 tag=40" },
                    { 40000, "walk 10 3000 offset=270 cycle=4/5" },
                    { 42000, "cast 205010 2000 kick=1 twin=1 cycle=4/5 tag=40" },
                    { 44000, "floes 8 7000 n=4 ring=18 center=1 inset=1 cycle=4/5 tag=37" },
                    { 45000, "circle 3 1500 at=member pick=any scatter=10 repeat=39 every=333 school=nature pct=30 "
                        "weak=1 cycle=4/5 tag=38" },
                    { 46000, "stack 5 4000 anchor=member pick=any cycle=4/5 tag=39" },
                    { 51000, "floes 8 7000 n=4 ring=17 center=1 inset=1 cycle=4/5 tag=37" },
                    { 53000, "stack 5 4000 anchor=member pick=any cycle=4/5 tag=39" },
                    { 54000, "cast 205010 2000 kick=1 twin=1 cycle=4/5 tag=40" },
                }, 5 },     // five cycles a run (300 s): the sweep runs zul-farrak-shapes:5
            // Gnomeregan build §3.9 (WP-G1): see kGnTagLagSpike above.
            { "gnomeregan-shapes", "point spikes and two rubber bands with save points for everyone else, "
                "duplicating twins and kick or never-kick patches, a drag-out from growing pools, a dose stack and "
                "meltdown spread, a donut and circle in turn under a move cost and a ranged band, turning lights, "
                "called punch chains, plates with a lockout, walking bombs and mines, a stack on a walking bomb, the "
                "hard mode's load", 60000,
                false, {
                    // row 1, Techbot TB1 normal: two Lag Spikes where a picked player stood
                    { 0, "circle 5 2000 at=member pick=any pct=40 tankpct=40 weak=1 cycle=0/6 tag=1" },
                    { 3000, "circle 5 2000 at=member pick=any pct=40 tankpct=40 weak=1 cycle=0/6 tag=1" },
                    // row 1, TB6 + TB7 heroic: two owners (1 and 2 Marked stacks) run out; at 2 s each one's save
                    // point (everyone else) and spike; the second spike 1.5 s later; 12 bug echoes on each spike
                    { 7000, "marker 1 pick=any cycle=0/6" },
                    { 7000, "marker 2 pick=unmarked cycle=0/6" },
                    { 7000, "runout 6 2000 at=member pick=marked:1 pct=0 cycle=0/6 tag=2" },
                    { 7000, "runout 6 2000 at=member pick=marked:2 pct=0 cycle=0/6 tag=2" },
                    { 9000, "circle 6 3000 at=member pick=marked:1 exempt=member school=arcane pct=60 tankpct=60 "
                        "cycle=0/6 tag=3" },
                    { 9000, "circle 6 3000 at=member pick=marked:2 exempt=member school=arcane pct=60 tankpct=60 "
                        "cycle=0/6 tag=3" },
                    { 9000, "circle 5 1500 at=member pick=marked:1 school=arcane pct=60 tankpct=60 weak=1 cycle=0/6 "
                        "tag=4" },
                    { 9000, "circle 5 1500 at=member pick=marked:2 school=arcane pct=60 tankpct=60 weak=1 cycle=0/6 "
                        "tag=4" },
                    { 9000, "circle 4 2000 at=member pick=any scatter=4 repeat=12 every=50 pct=40 tankpct=40 weak=1 "
                        "cycle=0/6 tag=5" },
                    { 10500, "circle 5 1500 at=member pick=marked:1 school=arcane pct=60 tankpct=60 weak=1 cycle=0/6 "
                        "tag=4" },
                    { 10500, "circle 5 1500 at=member pick=marked:2 school=arcane pct=60 tankpct=60 weak=1 cycle=0/6 "
                        "tag=4" },
                    { 10500, "circle 4 2000 at=member pick=any scatter=4 repeat=12 every=50 pct=40 tankpct=40 weak=1 "
                        "cycle=0/6 tag=5" },
                    { 13500, "marker 0 cycle=0/6" },
                    // row 1, TB8 heroic: Battle Net twice
                    { 15000, "circle 8 1500 at=member pick=any pct=20 tankpct=20 weak=1 cycle=0/6 tag=6" },
                    { 20000, "circle 8 1500 at=member pick=any pct=20 tankpct=20 weak=1 cycle=0/6 tag=6" },
                    // row 2, TB3 + TB4: a duplicating twin (a kill target while it casts), Patch kicked while a bug
                    // lives (205011), Patch never kicked with none (205013, a do-not-kick entry)
                    { 26000, "cast 205010 2000 kick=1 twin=1 kill=5 cycle=0/6 tag=10" },
                    { 31000, "cast 205011 2500 kick=1 cycle=0/6 tag=11" },
                    { 36000, "cast 205010 2000 kick=1 twin=1 kill=5 cycle=0/6 tag=10" },
                    { 41000, "cast 205013 2500 nokick=1 cycle=0/6 tag=12" },
                    { 46000, "cast 205010 2000 kick=1 twin=1 kill=5 cycle=0/6 tag=10" },
                    { 51000, "cast 205011 2500 kick=1 cycle=0/6 tag=11" },
                    { 55500, "cast 205013 2500 nokick=1 cycle=0/6 tag=12" },
                    // row 3, Viscous Fallout heroic: he follows his tank for 36 s (the drag-out, L47); Saturated
                    // judged on armed pools; six Sloughs (7 to 9 yd) under him, two globs and their pools, Volley pools
                    // under everyone twice, Leaking pools under everyone every 3 s (30)
                    { 0, "chase 25 36000 home=1 cycle=1/6" },
                    { 0, "saturated 1000 36000 cycle=1/6 tag=21" },
                    { 0, "circle 7 2000 at=target persist=34000 tick=1000 school=nature pct=8 tankpct=8 cycle=1/6 "
                        "tag=20" },
                    { 3000, "circle 4 1500 at=each persist=20000 tick=1000 school=nature pct=8 tankpct=8 cycle=1/6 "
                        "tag=22" },
                    { 6000, "circle 7 2000 at=target persist=28000 tick=1000 school=nature pct=8 tankpct=8 cycle=1/6 "
                        "tag=20" },
                    { 9000, "circle 5 2000 at=member pick=fresh school=nature pct=60 tankpct=60 weak=1 cycle=1/6 "
                        "tag=23" },
                    { 9000, "circle 5 2000 at=prev persist=25000 tick=1000 school=nature pct=8 tankpct=8 cycle=1/6 "
                        "tag=20" },
                    { 9000, "circle 5 2000 at=member pick=fresh school=nature pct=60 tankpct=60 weak=1 cycle=1/6 "
                        "tag=23" },
                    { 9000, "circle 5 2000 at=prev persist=25000 tick=1000 school=nature pct=8 tankpct=8 cycle=1/6 "
                        "tag=20" },
                    { 12000, "circle 8 2000 at=target persist=22000 tick=1000 school=nature pct=8 tankpct=8 cycle=1/6 "
                        "tag=20" },
                    { 15000, "circle 4 1500 at=each persist=19500 tick=1000 school=nature pct=8 tankpct=8 cycle=1/6 "
                        "tag=22" },
                    { 16000, "circle 4 1500 at=each persist=8000 tick=1000 school=nature pct=8 tankpct=8 repeat=6 "
                        "every=3000 cycle=1/6 tag=24" },
                    { 18000, "circle 8 2000 at=target persist=16000 tick=1000 school=nature pct=8 tankpct=8 cycle=1/6 "
                        "tag=20" },
                    { 24000, "circle 9 2000 at=target persist=10000 tick=1000 school=nature pct=8 tankpct=8 cycle=1/6 "
                        "tag=20" },
                    { 30000, "circle 9 2000 at=target persist=4000 tick=1000 school=nature pct=8 tankpct=8 cycle=1/6 "
                        "tag=20" },
                    // row 4, VF8 + VF9 heroic: two 20+ carriers (Marked 10) and a 4+ one (Marked 4); the carriers'
                    // lasting 6 yd spread, Half-Life twice: a Stack on him for 4+ and a keep-out for the rest
                    { 38000, "marker 10 pick=any cycle=1/6" },
                    { 38000, "marker 10 pick=any cycle=1/6" },
                    { 38000, "marker 4 pick=any cycle=1/6" },
                    { 40000, "spread 6 2000 self=205009:10 persist=14000 tick=1000 school=nature pct=5 tankpct=5 "
                        "cycle=1/6 tag=25" },
                    { 42000, "stack 10 3000 anchor=target aura=205009:4 cycle=1/6 tag=26" },
                    { 42000, "circle 10 3000 anchor=target aura=205009:0:3 school=nature pct=0 cycle=1/6 tag=27" },
                    { 50000, "stack 10 3000 anchor=target aura=205009:4 cycle=1/6 tag=26" },
                    { 50000, "circle 10 3000 anchor=target aura=205009:0:3 school=nature pct=0 cycle=1/6 tag=27" },
                    { 57000, "marker 0 cycle=1/6" },
                    // row 5, Electrocutioner 6000 heroic: the move cost above 4 Marked (Static above 12 live) and
                    // the 11-12 yd band for 56 s; two carriers, then two more; the donut and the 15 yd circle in turn;
                    // Megavolt pairs; Chain Bolt kicks with the heroic 10 yd and normal 6 yd spreads; discharges;
                    // a circle on a carrier (the dodge still goes); the healer's band reported
                    { 0, "movecost 4 56000 band=11:12 cycle=2/6" },
                    { 0, "leash 13 56000 role=healer tick=1000 cycle=2/6 tag=47" },
                    { 1000, "marker 6 pick=any cycle=2/6" },
                    { 1000, "marker 6 pick=any cycle=2/6" },
                    { 4000, "donut 48.6 4000 inner=8 at=target pct=75 tankpct=75 cycle=2/6 tag=40" },
                    { 9000, "circle 6 1500 at=member pick=marked pct=60 tankpct=60 weak=1 cycle=2/6 tag=48" },
                    { 11000, "cone 30 2000 angle=40 anchor=target to=member pick=any fix=1 pct=60 tankpct=60 weak=1 "
                        "cycle=2/6 tag=42" },
                    { 11000, "cone 30 2000 angle=40 anchor=target to=member pick=fresh fix=1 pct=60 tankpct=60 "
                        "weak=1 cycle=2/6 tag=42" },
                    { 15000, "cast 205011 2500 kick=1 cycle=2/6 tag=43" },
                    { 15000, "spread 10 2500 school=nature pct=40 tankpct=40 cycle=2/6 tag=44" },
                    { 19000, "spread 10 2000 self=205009:6 school=nature pct=40 tankpct=40 weak=1 cycle=2/6 tag=46" },
                    { 22000, "circle 15 4000 at=target pct=75 tankpct=75 cycle=2/6 tag=41" },
                    { 27000, "marker 0 cycle=2/6" },
                    { 28000, "marker 6 pick=any cycle=2/6" },
                    { 28000, "marker 6 pick=any cycle=2/6" },
                    { 30000, "cone 30 2000 angle=40 anchor=target to=member pick=any fix=1 pct=60 tankpct=60 weak=1 "
                        "cycle=2/6 tag=42" },
                    { 30000, "cone 30 2000 angle=40 anchor=target to=member pick=fresh fix=1 pct=60 tankpct=60 "
                        "weak=1 cycle=2/6 tag=42" },
                    { 33000, "circle 6 1500 at=member pick=marked pct=60 tankpct=60 weak=1 cycle=2/6 tag=48" },
                    { 36000, "cast 205011 2500 kick=1 cycle=2/6 tag=43" },
                    { 36000, "spread 6 2500 school=nature pct=20 tankpct=20 cycle=2/6 tag=45" },
                    { 40000, "donut 48.6 4000 inner=8 at=target pct=75 tankpct=75 cycle=2/6 tag=40" },
                    { 45000, "spread 10 2000 self=205009:6 school=nature pct=40 tankpct=40 weak=1 cycle=2/6 tag=46" },
                    { 48000, "circle 15 4000 at=target pct=75 tankpct=75 cycle=2/6 tag=41" },
                    { 53000, "cone 30 2000 angle=40 anchor=target to=member pick=any fix=1 pct=60 tankpct=60 weak=1 "
                        "cycle=2/6 tag=42" },
                    { 53000, "cone 30 2000 angle=40 anchor=target to=member pick=fresh fix=1 pct=60 tankpct=60 "
                        "weak=1 cycle=2/6 tag=42" },
                    { 56000, "marker 0 cycle=2/6" },
                    // row 6, the Mobile Alert System: MA1 normal twice (a 40 degree light locked on a member, dark
                    // 2 s, then 60 degrees clockwise in 3 s); MA2-MA4 heroic (two opposite 30 degree lights, dark 3 s,
                    // 12 degrees a second, reversing every 15 s with a 2 s stop, +10% per Spotted); §7 #21's 30 yd rule
                    { 0, "lights 40 5000 n=1 len=30 speed=20 dir=-1 pick=any lit=2000 ahead=5000 cycle=3/6 tag=50" },
                    { 7000, "lights 40 5000 n=1 len=30 speed=20 dir=-1 pick=any lit=2000 ahead=5000 cycle=3/6 tag=50" },
                    { 14000, "lights 30 42000 n=2 len=30 speed=12 lit=3000 reverse=15000 stop=2000 faster=10 "
                        "cycle=3/6 tag=52" },
                    { 14000, "leash 30 42000 tick=3000 cycle=3/6 tag=54" },
                    // row 7, Crowd Pummeler 9-60 heroic: three combinations of 3, 5 and 8 punches on the frame (the
                    // stand-in at the origin, the run's facing the pocket's south), the whole chain registered at the
                    // call (strikes at n x 1 s + 0.8 s, then 1.2 s apart), One-Two pairs from the fourth punch
                    { 0, "line 60 3800 width=30 at=target shift=-30:15 pct=60 tankpct=60 weak=1 cycle=4/6 tag=60" },
                    { 0, "circle 12 5000 at=target pct=60 tankpct=60 weak=1 cycle=4/6 tag=62" },
                    { 0, "line 60 6200 width=30 at=target shift=-30:-15 pct=60 tankpct=60 weak=1 cycle=4/6 tag=61" },
                    { 9000, "line 25 5800 width=8 at=target pct=60 tankpct=60 weak=1 cycle=4/6 tag=64" },
                    { 9000, "line 60 7000 width=30 at=target shift=-30:-15 pct=60 tankpct=60 weak=1 cycle=4/6 tag=61" },
                    { 9000, "donut 40 8200 inner=12 at=target pct=60 tankpct=60 weak=1 cycle=4/6 tag=63" },
                    { 9000, "line 60 9400 width=30 at=target shift=-30:15 pct=60 tankpct=60 weak=1 cycle=4/6 tag=60" },
                    { 9000, "circle 12 9400 at=target pct=60 tankpct=60 weak=1 cycle=4/6 tag=62" },
                    { 9000, "line 60 10600 width=30 at=target shift=-30:-15 pct=60 tankpct=60 weak=1 cycle=4/6 "
                        "tag=61" },
                    { 9000, "donut 40 10600 inner=12 at=target pct=60 tankpct=60 weak=1 cycle=4/6 tag=63" },
                    { 21000, "line 60 8800 width=30 at=target shift=-30:15 pct=60 tankpct=60 weak=1 cycle=4/6 tag=60" },
                    { 21000, "line 60 10000 width=30 at=target shift=-30:-15 pct=60 tankpct=60 weak=1 cycle=4/6 "
                        "tag=61" },
                    { 21000, "circle 12 11200 at=target pct=60 tankpct=60 weak=1 cycle=4/6 tag=62" },
                    { 21000, "line 60 12400 width=30 at=target shift=-30:15 pct=60 tankpct=60 weak=1 cycle=4/6 "
                        "tag=60" },
                    { 21000, "donut 40 12400 inner=12 at=target pct=60 tankpct=60 weak=1 cycle=4/6 tag=63" },
                    { 21000, "line 25 13600 width=8 at=target pct=60 tankpct=60 weak=1 cycle=4/6 tag=64" },
                    { 21000, "line 60 14800 width=30 at=target shift=-30:-15 pct=60 tankpct=60 weak=1 cycle=4/6 "
                        "tag=61" },
                    { 21000, "circle 12 14800 at=target pct=60 tankpct=60 weak=1 cycle=4/6 tag=62" },
                    { 21000, "donut 40 16000 inner=12 at=target pct=60 tankpct=60 weak=1 cycle=4/6 tag=63" },
                    { 21000, "line 60 17200 width=30 at=target shift=-30:15 pct=60 tankpct=60 weak=1 cycle=4/6 "
                        "tag=60" },
                    { 21000, "circle 12 17200 at=target pct=60 tankpct=60 weak=1 cycle=4/6 tag=62" },
                    // row 9, The Big One heroic (MT13): the stand-in steps back 15 yd, then walks to its spot (the
                    // center) at 3 yd/s under an 8 yd Stack that lands on the arrival; twice. No damage value: a drill
                    // `stack` takes none (a get-in kind, like crawl and holdstill), so the live "nobody within 8 yd:
                    // everyone takes 100%" is not swept here; the Stack's tag 70 still reports who was in (RF-1 Nit-4)
                    { 41000, "walk 15 1500 offset=180 cycle=4/6" },
                    { 43000, "walk 15 5000 cycle=4/6" },
                    { 43000, "stack 8 5000 anchor=target cycle=4/6 tag=70" },
                    { 50000, "walk 15 1500 offset=180 cycle=4/6" },
                    { 52000, "walk 15 5000 cycle=4/6" },
                    { 52000, "stack 8 5000 anchor=target cycle=4/6 tag=70" },
                    // row 8, Mekgineer Thermaplugg heroic: two plates 25 yd out on the face bearings (the first to
                    // resolve first: face priority), the soaker Locked Out (Marked) and the tank last; two walking
                    // bombs at 4.6 yd/s with a RunOut on the mark; mines under everyone (the 3 yd trigger and the
                    // 6 yd ring); three plates after an Override; the Detonator kick. The Whole Workshop's Fallout
                    // plate plan (the plates as one exclusive group, one claim a bot, ordered by the dose) has no row:
                    // a drill soak has no one-claim-per-bot key and the drill gives nobody the dose stacks, so an
                    // `order=` row would test the parse only; MDB gnomer_plate_plan_bm_test models it against BM's
                    // own claim rule (RF-1 Nit-3)
                    { 0, "soak 3 6000 need=1 at=target shift=22.56:10.76 aura=205009:0:0 mark=1 last=tank cycle=5/6 "
                        "tag=71" },
                    { 0, "soak 3 7000 need=1 at=target shift=5.84:24.31 aura=205009:0:0 mark=1 last=tank cycle=5/6 "
                        "tag=71" },
                    { 3000, "mound 3 2000 persist=4000 speed=4.6 erupt=8 boom=1000 pick=any pct=60 tankpct=60 weak=1 "
                        "cycle=5/6 tag=72" },
                    { 3000, "runout 8 7000 at=member pick=same pct=60 tankpct=60 weak=1 cycle=5/6 tag=74" },
                    { 9000, "mound 3 2000 persist=4000 speed=4.6 erupt=8 boom=1000 pick=any pct=60 tankpct=60 weak=1 "
                        "cycle=5/6 tag=72" },
                    { 9000, "runout 8 7000 at=member pick=same pct=60 tankpct=60 weak=1 cycle=5/6 tag=74" },
                    { 12000, "soak 3 6000 need=1 at=target shift=-15.22:19.83 aura=205009:0:0 mark=1 last=tank "
                        "cycle=5/6 tag=71" },
                    { 12000, "soak 3 7000 need=1 at=target shift=22.56:-10.76 aura=205009:0:0 mark=1 last=tank "
                        "cycle=5/6 tag=71" },
                    { 12000, "soak 3 8000 need=1 at=target shift=5.84:-24.31 aura=205009:0:0 mark=1 last=tank "
                        "cycle=5/6 tag=71" },
                    { 14000, "mine 3 3000 at=each life=18000 pct=60 tankpct=60 weak=1 cycle=5/6 tag=75" },
                    { 14000, "circle 6 3000 at=each persist=18000 tick=1000 pct=0 cycle=5/6 tag=76" },
                    { 24000, "cast 205012 3000 kick=1 cycle=5/6 tag=77" },
                    { 33000, "marker 0 cycle=5/6" },
                    // row 10, the Whole Workshop (reported, §3.9): 20 mines, 45 moving puddles at 2 yd/s, two lights
                    // on the boss walking 10 yd, two fist combinations from a face 50 yd out (all three shapes at once,
                    // 2.5 s apart after a 4 s wind-up), Electric Justice's donut
                    { 36000, "mine 3 3000 at=member pick=any scatter=15 repeat=20 every=100 life=16000 pct=70 "
                        "tankpct=70 weak=1 cycle=5/6 tag=80" },
                    { 36000, "projectile 30 1500 width=4 speed=2 at=group away=15 school=nature pct=8 repeat=45 "
                        "every=100 cycle=5/6 tag=81" },
                    { 36000, "walk 10 18000 offset=90 cycle=5/6" },
                    { 36000, "lights 30 20000 n=2 len=40 speed=12 cycle=5/6 tag=82" },
                    { 40000, "line 145 4000 width=140 offset=180 at=target shift=-55:70 pct=60 tankpct=60 weak=1 "
                        "cycle=5/6 tag=84" },
                    { 40000, "circle 50 6500 at=target shift=50:0 pct=60 tankpct=60 weak=1 cycle=5/6 tag=84" },
                    { 40000, "donut 150 9000 inner=50 at=target shift=50:0 pct=60 tankpct=60 weak=1 cycle=5/6 "
                        "tag=84" },
                    { 49500, "line 145 4000 width=140 offset=180 at=target shift=-55:-70 pct=60 tankpct=60 weak=1 "
                        "cycle=5/6 tag=84" },
                    { 49500, "donut 150 6500 inner=50 at=target shift=50:0 pct=60 tankpct=60 weak=1 cycle=5/6 "
                        "tag=84" },
                    { 49500, "line 145 9000 width=140 offset=180 at=target shift=-55:70 pct=60 tankpct=60 weak=1 "
                        "cycle=5/6 tag=84" },
                    { 52000, "donut 60 4000 inner=8 at=target pct=75 tankpct=75 cycle=5/6 tag=85" },
                    { 56500, "walk 10 3000 offset=270 cycle=5/6" },
                }, 6 },     // six cycles a run (360 s): the sweep runs gnomeregan-shapes:6
            { "uldaman-shapes", "surges among 25-40 drifting sparks and an ordered soak capped by stacks, a swap the "
                "tank follows under a cone turning in steps toward the most players with laps, volleys and a shadow "
                "stack, colored soaks with their other-color zones, four runes by carrier sets, a colored spread "
                "and an add left alone, lasting marks cancelled on a timer and mirror lines from moving shards, two "
                "to four Hides in turn with storms sliding into the lees, crawling fuses with their cave-ins, a "
                "drag out of tank-only fields with arcs between totems, sequential Keepers and pedestal echoes, "
                "marching lanes with timed crossings, Guardians and Warders, and the hard mode's colored load",
                60000,
                false, {
                    // row 2, Revelosh RV8 heroic: 25 Wild Sparks drifting from the start (the backlog of earlier
                    // surges), 3 yd at walk speed through the group and back, the whole cycle (ruling 36: no cap)
                    { 0, "projectile 65 1500 width=6 speed=2.5 back=1 at=group away=12 to=member pick=any fix=1 "
                        "school=nature pct=35 tankpct=35 weak=1 repeat=25 every=100 cycle=0/9 tag=4" },
                    // row 1, RV2 Blue alone (a 3 s cast, registered at its start); a spark for the color at its end
                    { 8000, "spread 7 3000 school=nature pct=40 tankpct=40 weak=1 cycle=0/9 tag=1" },
                    { 11000, "projectile 50 1500 width=6 speed=2.5 back=1 at=group away=12 to=member pick=any fix=1 "
                        "school=nature pct=35 tankpct=35 weak=1 cycle=0/9 tag=4" },
                    // row 1, RV5: Command the Shaft (3 s), kicked or a group failure
                    { 15000, "cast 205012 3000 kick=1 cycle=0/9 tag=5" },
                    // row 1, RV3 Gold and RV4 Red at once (Red 70%: no Weakened); a spark per color at the end
                    { 22000, "circle 4 3000 at=each school=arcane pct=45 tankpct=45 weak=1 cycle=0/9 tag=2" },
                    { 22000, "circle 10 3000 at=target school=fire pct=70 tankpct=70 cycle=0/9 tag=3" },
                    { 25000, "projectile 40 1500 width=6 speed=2.5 back=1 at=group away=12 to=member pick=any fix=1 "
                        "school=arcane pct=35 tankpct=35 weak=1 cycle=0/9 tag=4" },
                    { 25000, "projectile 40 1500 width=6 speed=2.5 back=1 at=group away=12 to=member pick=any fix=1 "
                        "school=fire pct=35 tankpct=35 weak=1 cycle=0/9 tag=4" },
                    // row 1, RV6 + RV7: the Grounded Shaft 12 yd off, six arcs 2 s apart (each a Soak of 10, one
                    // claimer by Static ascending, capped at 3; the arc hands its soaker a stack); surges and Commands
                    // pause while it stands
                    { 30000, "soak 10 1500 need=1 at=target shift=12:0 order=205009:asc:cap=3 mark=1 repeat=6 "
                        "every=2000 cycle=0/9 tag=6" },
                    { 44000, "marker 0 cycle=0/9" },
                    // row 1, a missed Command (Overcharged, heroic): all three colors at once, a spark per color
                    { 44000, "cast 205012 3000 kick=1 cycle=0/9 tag=5" },
                    { 47000, "spread 7 3000 school=nature pct=40 tankpct=40 weak=1 cycle=0/9 tag=1" },
                    { 47000, "circle 4 3000 at=each school=arcane pct=45 tankpct=45 weak=1 cycle=0/9 tag=2" },
                    { 47000, "circle 10 3000 at=target school=fire pct=70 tankpct=70 cycle=0/9 tag=3" },
                    { 50000, "projectile 10 1500 width=6 speed=2.5 back=1 at=group away=12 to=member pick=any fix=1 "
                        "school=nature pct=35 tankpct=35 weak=1 cycle=0/9 tag=4" },
                    { 50000, "projectile 10 1500 width=6 speed=2.5 back=1 at=group away=12 to=member pick=any fix=1 "
                        "school=arcane pct=35 tankpct=35 weak=1 cycle=0/9 tag=4" },
                    { 50000, "projectile 10 1500 width=6 speed=2.5 back=1 at=group away=12 to=member pick=any fix=1 "
                        "school=fire pct=35 tankpct=35 weak=1 cycle=0/9 tag=4" },
                    // row 3, the Lost Dwarves heroic: the active unit swaps every 15 s (a twin beside the stand-in;
                    // the tank follows, F11); Olaf's Guard 6 yd to its right, 120 degrees, 10 yd, turning every 8 s
                    // in 2 s toward the most players (KT-U TurnTo), a Shield Bash every 2 s inside
                    { 0, "partner 300405 58000 every=15000 grace=3000 apart=6 who=tank cycle=1/9 tag=20" },
                    { 0, "lights 120 58000 n=1 len=10 src=0:-6 turn=8000:2000 latch=2000 pick=any ahead=2000 "
                        "cycle=1/9 tag=22" },
                    // LD2: Arrow Volley, two 5 yd circles under two players
                    { 3000, "circle 5 2000 at=member pick=any pct=45 tankpct=45 weak=1 cycle=1/9 tag=24" },
                    { 3000, "circle 5 2000 at=member pick=fresh pct=45 tankpct=45 weak=1 cycle=1/9 tag=24" },
                    { 9000, "circle 5 2000 at=member pick=any pct=45 tankpct=45 weak=1 cycle=1/9 tag=24" },
                    { 9000, "circle 5 2000 at=member pick=fresh pct=45 tankpct=45 weak=1 cycle=1/9 tag=24" },
                    // LD5: a play call (2 s), then LD6 Shield Bounce: three 8 yd bursts round Olaf, 2 s apart
                    { 12000, "cast 205010 2000 kick=1 cycle=1/9 tag=26" },
                    { 15000, "circle 8 1500 at=target shift=0:-6 pct=45 tankpct=45 weak=1 repeat=3 every=2000 "
                        "cycle=1/9 tag=27" },
                    // LD3: Headbutt Laps from Eric at either room end through a player, 30 yd (to the wall)
                    { 22000, "line 30 1500 width=3 at=target shift=0:8 to=member pick=any fix=1 pct=45 tankpct=45 "
                        "weak=1 cycle=1/9 tag=25" },
                    { 27000, "line 30 1500 width=3 at=target shift=0:-8 to=member pick=any fix=1 pct=45 tankpct=45 "
                        "weak=1 cycle=1/9 tag=25" },
                    { 32000, "line 30 1500 width=3 at=target shift=0:8 to=member pick=any fix=1 pct=45 tankpct=45 "
                        "weak=1 cycle=1/9 tag=25" },
                    // LD5 again, then LD7 Over the Top (§7 #11): a Stack on the 6 yd shadow 5 yd behind Olaf, 60%
                    // outside it (no Weakened: over 50%)
                    { 37000, "cast 205010 2000 kick=1 cycle=1/9 tag=26" },
                    { 40000, "stack 6 3000 at=target shift=-5:-6 cycle=1/9 tag=28" },
                    { 40000, "donut 50 3000 inner=6 at=target shift=-5:-6 pct=60 tankpct=60 cycle=1/9 tag=29" },
                    { 46000, "circle 5 2000 at=member pick=any pct=45 tankpct=45 weak=1 cycle=1/9 tag=24" },
                    { 46000, "circle 5 2000 at=member pick=fresh pct=45 tankpct=45 weak=1 cycle=1/9 tag=24" },
                    { 49000, "line 30 1500 width=3 at=target shift=0:-8 to=member pick=any fix=1 pct=45 tankpct=45 "
                        "weak=1 cycle=1/9 tag=25" },
                    { 52000, "circle 5 2000 at=member pick=any pct=45 tankpct=45 weak=1 cycle=1/9 tag=24" },
                    { 52000, "circle 5 2000 at=member pick=fresh pct=45 tankpct=45 weak=1 cycle=1/9 tag=24" },
                    { 55000, "line 30 1500 width=3 at=target shift=0:8 to=member pick=any fix=1 pct=45 tankpct=45 "
                        "weak=1 cycle=1/9 tag=25" },
                    // row 4, Ironaya heroic, IR1: the colors as Marked stacks (Holy 1-2, Arcane 3-4), tank Arcane,
                    // healer Holy, split 2 and 3; each stack value one rune's carriers
                    { 0, "marker 3 pick=tank cycle=2/9" },
                    { 0, "marker 1 pick=healer cycle=2/9" },
                    { 0, "marker 2 pick=unmarked cycle=2/9" },
                    { 0, "marker 4 pick=unmarked cycle=2/9" },
                    { 0, "marker 4 pick=unmarked cycle=2/9" },
                    // IR2: the first hammer, Holy: a Soak of 8 for the two Holy players at a player's spot, the
                    // Arcane players kept out by the same circle
                    { 4000, "soak 8 3000 need=2 at=member pick=any aura=205009:1:2 cycle=2/9 tag=40" },
                    { 4000, "circle 8 3000 at=member pick=same aura=205009:3:4 school=holy pct=45 tankpct=45 weak=1 "
                        "cycle=2/9 tag=41" },
                    // IR5: Wrath of Light, an 8 yd spread (ruling 36: double to the other color, not modeled)
                    { 10000, "spread 8 2000 school=holy pct=30 tankpct=30 weak=1 cycle=2/9 tag=44" },
                    // IR2 heroic from the second hammer: both colors at once, each with its other-color zone
                    { 16000, "soak 8 3000 need=2 at=member pick=any aura=205009:1:2 cycle=2/9 tag=40" },
                    { 16000, "circle 8 3000 at=member pick=same aura=205009:3:4 school=holy pct=45 tankpct=45 weak=1 "
                        "cycle=2/9 tag=41" },
                    { 16000, "soak 8 3000 need=3 at=member pick=fresh aura=205009:3:4 cycle=2/9 tag=40" },
                    { 16000, "circle 8 3000 at=member pick=same aura=205009:1:2 school=arcane pct=45 tankpct=45 "
                        "weak=1 cycle=2/9 tag=41" },
                    { 22000, "spread 8 2000 school=holy pct=30 tankpct=30 weak=1 cycle=2/9 tag=44" },
                    // IR3 heroic: Judgment's four 4 yd runes, one Stack per rune for its carriers (Holy runes 1 and 2
                    // on one diagonal, Arcane 3 and 4 on the other), the stone at 3 s for a carrier outside its own
                    // rune (reported: the Stack judges it); IR6: the Conduit beside her for the 12 s channel, an add
                    // the DPS leave alone (never-flipping partner: the twin is ignored by the DPS bots)
                    { 26000, "stack 4 3000 at=target shift=6.6:5 aura=205009:1:1 cycle=2/9 tag=42" },
                    { 26000, "stack 4 3000 at=target shift=-6.6:-5 aura=205009:2:2 cycle=2/9 tag=42" },
                    { 26000, "stack 4 3000 at=target shift=6.6:-5 aura=205009:3:3 cycle=2/9 tag=42" },
                    { 26000, "stack 4 3000 at=target shift=-6.6:5 aura=205009:4:4 cycle=2/9 tag=42" },
                    { 26000, "donut 40 3000 inner=4 at=target shift=6.6:5 aura=205009:1:1 school=holy pct=45 "
                        "tankpct=45 weak=1 cycle=2/9 tag=43" },
                    { 26000, "donut 40 3000 inner=4 at=target shift=-6.6:-5 aura=205009:2:2 school=holy pct=45 "
                        "tankpct=45 weak=1 cycle=2/9 tag=43" },
                    { 26000, "donut 40 3000 inner=4 at=target shift=6.6:-5 aura=205009:3:3 school=arcane pct=45 "
                        "tankpct=45 weak=1 cycle=2/9 tag=43" },
                    { 26000, "donut 40 3000 inner=4 at=target shift=-6.6:5 aura=205009:4:4 school=arcane pct=45 "
                        "tankpct=45 weak=1 cycle=2/9 tag=43" },
                    { 26000, "partner 300405 12000 every=60000 grace=2000 apart=12 cycle=2/9 tag=45" },
                    { 33000, "spread 8 2000 school=holy pct=30 tankpct=30 weak=1 cycle=2/9 tag=44" },
                    { 41000, "soak 8 3000 need=2 at=member pick=any aura=205009:1:2 cycle=2/9 tag=40" },
                    { 41000, "circle 8 3000 at=member pick=same aura=205009:3:4 school=holy pct=45 tankpct=45 weak=1 "
                        "cycle=2/9 tag=41" },
                    { 41000, "soak 8 3000 need=3 at=member pick=fresh aura=205009:3:4 cycle=2/9 tag=40" },
                    { 41000, "circle 8 3000 at=member pick=same aura=205009:1:2 school=arcane pct=45 tankpct=45 "
                        "weak=1 cycle=2/9 tag=41" },
                    { 47000, "spread 8 2000 school=holy pct=30 tankpct=30 weak=1 cycle=2/9 tag=44" },
                    { 53000, "soak 8 3000 need=2 at=member pick=any aura=205009:1:2 cycle=2/9 tag=40" },
                    { 53000, "circle 8 3000 at=member pick=same aura=205009:3:4 school=holy pct=45 tankpct=45 weak=1 "
                        "cycle=2/9 tag=41" },
                    { 53000, "soak 8 3000 need=3 at=member pick=fresh aura=205009:3:4 cycle=2/9 tag=40" },
                    { 53000, "circle 8 3000 at=member pick=same aura=205009:1:2 school=arcane pct=45 tankpct=45 "
                        "weak=1 cycle=2/9 tag=41" },
                    { 59000, "marker 0 cycle=2/9" },
                    // row 5, the Obsidian Sentinel heroic (OS1-OS6): a shard left from an earlier Destruction stands
                    // from the start (a twin beside the stand-in on its tank, left alone by the DPS: tag 67 reported);
                    // the stand-in follows its tank off the Rubble through Excavation
                    { 0, "partner 300405 58000 every=60000 grace=2000 apart=8 cycle=3/9 tag=67" },
                    { 0, "chase 20 19000 home=1 cycle=3/9" },
                    // Excavation (0-20 s): Slam 6 yd and its Rubble, Splinter's landing and its Pit, the 4 yd Lance and
                    // its Trench, one Obsidian Mirror from the living shard; every mark gone at the switch to
                    // Destruction (19.5 s)
                    { 3000, "circle 6 2500 at=target pct=45 tankpct=45 weak=1 cycle=3/9 tag=60" },
                    { 3000, "circle 6 2500 at=target persist=14000 tick=1000 pct=8 tankpct=8 cycle=3/9 tag=61" },
                    { 11000, "circle 6 2500 at=member pick=any pct=45 tankpct=45 weak=1 cycle=3/9 tag=60" },
                    { 11000, "circle 5 2500 at=prev persist=6000 tick=1000 pct=8 tankpct=8 cycle=3/9 tag=61" },
                    { 15000, "line 30 2500 width=4 at=target to=member pick=any fix=1 pct=45 tankpct=45 weak=1 "
                        "cycle=3/9 tag=60" },
                    { 15000, "line 30 2500 width=4 at=target to=member pick=same fix=1 persist=2000 tick=1000 pct=8 "
                        "tankpct=8 cycle=3/9 tag=61" },
                    { 15000, "line 30 2500 width=4 anchor=twin to=member pick=tank pct=45 tankpct=45 weak=1 cycle=3/9 "
                        "tag=65" },
                    // Destruction (20-40 s): Slam 15 yd, Splinter's 6 yd landing and a second shard, the Lance to the
                    // wall with a mirror from each living shard (two)
                    { 23000, "circle 15 2500 at=target pct=60 tankpct=60 cycle=3/9 tag=62" },
                    { 31000, "circle 6 2500 at=member pick=any pct=55 tankpct=55 cycle=3/9 tag=63" },
                    { 33500, "partner 300405 24000 every=60000 grace=2000 apart=8 cycle=3/9 tag=67" },
                    { 35000, "line 40 2500 width=5 at=target to=member pick=any fix=1 pct=60 tankpct=60 cycle=3/9 "
                        "tag=64" },
                    { 35000, "line 40 2500 width=5 anchor=twin to=member pick=tank pct=60 tankpct=60 cycle=3/9 "
                        "tag=65" },
                    { 35000, "line 40 2500 width=5 anchor=twin:1 to=member pick=tank pct=60 tankpct=60 cycle=3/9 "
                        "tag=65" },
                    // Preservation (40-60 s): the 6-20 yd donut, Reconstitute to kick
                    { 43000, "donut 20 2500 inner=6 at=target pct=60 tankpct=60 cycle=3/9 tag=62" },
                    { 49000, "cast 205012 3000 kick=1 cycle=3/9 tag=66" },
                    // row 6, the Ancient Stone Keeper heroic (AK1-AK3, ruling 36): gales of two, three and four Hides,
                    // each from a point source 90 degrees on from the last and 3 s later, all registered at the gale's
                    // start, round six pillars 11 yd out (BM-U: inturn=1 takes them in turn, watch=1 re-places a spot a
                    // storm comes to); two storms slide downwind into the first source's lees during the first and the
                    // last gale and stay
                    { 0, "projectile 6 1500 width=10 speed=2 shift=-6.6:-12 offset=180 pct=5 tankpct=5 cycle=4/9 "
                        "tag=72" },
                    { 0, "projectile 6 1500 width=10 speed=2 shift=-6.6:12 offset=180 pct=5 tankpct=5 cycle=4/9 "
                        "tag=72" },
                    { 0, "hide 60 5000 blockers=6 apart=11 from=24:0 inturn=1 watch=1 pct=90 tankpct=90 cycle=4/9 "
                        "tag=70" },
                    { 0, "hide 60 8000 blockers=6 apart=11 from=21:90 inturn=1 watch=1 pct=90 tankpct=90 cycle=4/9 "
                        "tag=71" },
                    { 2500, "circle 5 1500 shift=0.6:12 persist=30000 tick=1000 pct=5 tankpct=5 cycle=4/9 tag=72" },
                    { 2500, "circle 5 1500 shift=0.6:-12 persist=30000 tick=1000 pct=5 tankpct=5 cycle=4/9 tag=72" },
                    { 12000, "frontal 10 2000 angle=60 pct=60 tankpct=60 cycle=4/9 tag=73" },
                    { 18000, "hide 60 5000 blockers=6 apart=11 from=21:270 inturn=1 watch=1 pct=90 tankpct=90 "
                        "cycle=4/9 tag=70" },
                    { 18000, "hide 60 8000 blockers=6 apart=11 from=24:0 inturn=1 watch=1 pct=90 tankpct=90 cycle=4/9 "
                        "tag=71" },
                    { 18000, "hide 60 11000 blockers=6 apart=11 from=21:90 inturn=1 watch=1 pct=90 tankpct=90 "
                        "cycle=4/9 tag=71" },
                    { 31000, "frontal 10 2000 angle=60 pct=60 tankpct=60 cycle=4/9 tag=73" },
                    { 36000, "projectile 6 1500 width=10 speed=2 shift=4.7:11.2 pct=5 tankpct=5 cycle=4/9 tag=72" },
                    { 36000, "projectile 6 1500 width=10 speed=2 shift=4.7:-11.2 pct=5 tankpct=5 cycle=4/9 tag=72" },
                    { 36000, "hide 60 5000 blockers=6 apart=11 from=24:180 inturn=1 watch=1 pct=90 tankpct=90 "
                        "cycle=4/9 tag=70" },
                    { 36000, "hide 60 8000 blockers=6 apart=11 from=21:270 inturn=1 watch=1 pct=90 tankpct=90 "
                        "cycle=4/9 tag=71" },
                    { 36000, "hide 60 11000 blockers=6 apart=11 from=24:0 inturn=1 watch=1 pct=90 tankpct=90 cycle=4/9 "
                        "tag=71" },
                    { 36000, "hide 60 14000 blockers=6 apart=11 from=21:90 inturn=1 watch=1 pct=90 tankpct=90 "
                        "cycle=4/9 tag=71" },
                    { 38500, "circle 5 1500 shift=10.7:11.2 persist=19500 tick=1000 pct=5 tankpct=5 cycle=4/9 tag=72" },
                    { 38500, "circle 5 1500 shift=10.7:-11.2 persist=19500 tick=1000 pct=5 tankpct=5 cycle=4/9 "
                        "tag=72" },
                    { 54000, "frontal 10 2000 angle=60 pct=60 tankpct=60 cycle=4/9 tag=73" },
                    // row 7, Galgann Firehammer heroic (GF1-GF4): an Amplify Flames carrier (1 Marked) never takes a
                    // fuse; a charge blown before the cycle burns all cycle; each fuse crawls from him at 4 yd/s to a
                    // charge 16 yd out (3.5 s) with the cave-in's 8 yd half circle at the charge, facing away from the
                    // wall; firebombs under everyone
                    { 0, "marker 1 pick=any cycle=5/9" },
                    { 0, "cone 8 1500 angle=180 shift=8:-13.9 offset=120 persist=58000 tick=1000 school=fire pct=20 "
                        "tankpct=20 cycle=5/9 tag=83" },
                    { 2000, "crawl 2 3500 yd=16 bearing=30 from=2:30 speed=4 need=1 aura=205009:0:0 cycle=5/9 tag=80" },
                    { 2000, "cone 8 3500 angle=180 shift=13.9:8 offset=210 school=fire pct=75 tankpct=75 cycle=5/9 "
                        "tag=81" },
                    { 10000, "circle 5 2000 at=each school=fire pct=45 tankpct=45 weak=1 cycle=5/9 tag=84" },
                    { 24000, "crawl 2 3500 yd=16 bearing=120 from=2:120 speed=4 need=1 aura=205009:0:0 cycle=5/9 "
                        "tag=80" },
                    { 24000, "cone 8 3500 angle=180 shift=-8:13.9 offset=300 school=fire pct=75 tankpct=75 cycle=5/9 "
                        "tag=81" },
                    { 24000, "crawl 2 3500 yd=16 bearing=210 from=2:210 speed=4 need=1 aura=205009:0:0 cycle=5/9 "
                        "tag=80" },
                    { 24000, "cone 8 3500 angle=180 shift=-13.9:-8 offset=30 school=fire pct=75 tankpct=75 cycle=5/9 "
                        "tag=81" },
                    { 30000, "marker 0 cycle=5/9" },
                    { 30000, "marker 1 pick=any cycle=5/9" },
                    { 34000, "circle 5 2000 at=each school=fire pct=45 tankpct=45 weak=1 cycle=5/9 tag=84" },
                    { 46000, "crawl 2 3500 yd=16 bearing=30 from=2:30 speed=4 need=1 aura=205009:0:0 cycle=5/9 "
                        "tag=80" },
                    { 46000, "cone 8 3500 angle=180 shift=13.9:8 offset=210 school=fire pct=75 tankpct=75 cycle=5/9 "
                        "tag=81" },
                    { 46000, "crawl 2 3500 yd=16 bearing=120 from=2:120 speed=4 need=1 aura=205009:0:0 cycle=5/9 "
                        "tag=80" },
                    { 46000, "cone 8 3500 angle=180 shift=-8:13.9 offset=300 school=fire pct=75 tankpct=75 cycle=5/9 "
                        "tag=81" },
                    { 56000, "circle 5 2000 at=each school=fire pct=45 tankpct=45 weak=1 cycle=5/9 tag=84" },
                    { 59000, "marker 0 cycle=5/9" },
                    // row 8, Grimlok heroic (GK1-GK6): the stand-in follows its tank's drag (chase) and fails the tank
                    // while it stands in a field (Saturated); the basilisk is a twin beside it on the same tank, left
                    // alone by the DPS (tag 99 reported); each plant puts a tank-only field (no damage) at his feet and
                    // throws a Magma totem to a fixed spot (the totems on a fixed frame: H1 at the start, M1 9:7, H2
                    // -6:-10, M2 -3:12); the first field is Windfury, a Stack for the ranged and the healer (BM-U
                    // role=rangedheal); every pair of standing totems is linked by an arc
                    { 0, "partner 300405 58000 every=60000 grace=2000 apart=4 cycle=6/9 tag=99" },
                    { 0, "chase 25 58000 home=1 cycle=6/9" },
                    { 0, "saturated 1000 58000 cycle=6/9 tag=91" },
                    { 2000, "circle 8 1500 at=target persist=36000 tick=1000 role=tank pct=0 tankpct=0 cycle=6/9 "
                        "tag=90" },
                    { 2000, "stack 8 1500 at=target persist=36000 tick=1000 role=rangedheal cycle=6/9 tag=94" },
                    { 2000, "circle 6 2000 shift=9:7 school=fire pct=45 tankpct=45 weak=1 cycle=6/9 tag=92" },
                    { 2000, "circle 6 2000 shift=9:7 persist=36000 tick=1000 school=fire pct=12 tankpct=12 cycle=6/9 "
                        "tag=93" },
                    { 4000, "line 11.4 1500 width=2 offset=37.9 persist=34500 tick=1000 school=nature pct=15 "
                        "tankpct=15 cycle=6/9 tag=95" },
                    { 5000, "cast 205011 2500 kick=1 cycle=6/9 tag=96" },
                    { 5000, "spread 10 2500 school=nature pct=25 tankpct=25 cycle=6/9 tag=97" },
                    { 12000, "circle 5 2000 at=member pick=any school=nature pct=45 tankpct=45 weak=1 cycle=6/9 "
                        "tag=98" },
                    { 12000, "circle 5 2000 at=member pick=fresh school=nature pct=45 tankpct=45 weak=1 cycle=6/9 "
                        "tag=98" },
                    { 12000, "circle 5 2000 at=member pick=fresh school=nature pct=45 tankpct=45 weak=1 cycle=6/9 "
                        "tag=98" },
                    { 20000, "circle 8 1500 at=target persist=36000 tick=1000 role=tank pct=0 tankpct=0 cycle=6/9 "
                        "tag=90" },
                    { 20000, "circle 6 2000 shift=-3:12 school=fire pct=45 tankpct=45 weak=1 cycle=6/9 tag=92" },
                    { 20000, "circle 6 2000 shift=-3:12 persist=36000 tick=1000 school=fire pct=12 tankpct=12 "
                        "cycle=6/9 tag=93" },
                    { 22000, "line 11.7 1500 width=2 offset=239 persist=16500 tick=1000 school=nature pct=15 "
                        "tankpct=15 cycle=6/9 tag=95" },
                    { 22000, "line 12.4 1500 width=2 offset=104 persist=16500 tick=1000 school=nature pct=15 "
                        "tankpct=15 cycle=6/9 tag=95" },
                    { 22000, "line 22.7 1500 width=2 shift=-11.2:2.1 offset=228.6 persist=16500 tick=1000 "
                        "school=nature pct=15 tankpct=15 cycle=6/9 tag=95" },
                    { 22000, "line 13 1500 width=2 shift=-5.6:-9.9 offset=157.4 persist=16500 tick=1000 school=nature "
                        "pct=15 tankpct=15 cycle=6/9 tag=95" },
                    { 22000, "line 22.2 1500 width=2 shift=-10.7:4.6 offset=82.2 persist=34500 tick=1000 school=nature "
                        "pct=15 tankpct=15 cycle=6/9 tag=95" },
                    { 26000, "circle 5 2000 at=member pick=any school=nature pct=45 tankpct=45 weak=1 cycle=6/9 "
                        "tag=98" },
                    { 26000, "circle 5 2000 at=member pick=fresh school=nature pct=45 tankpct=45 weak=1 cycle=6/9 "
                        "tag=98" },
                    { 26000, "circle 5 2000 at=member pick=fresh school=nature pct=45 tankpct=45 weak=1 cycle=6/9 "
                        "tag=98" },
                    { 30000, "cast 205011 2500 kick=1 cycle=6/9 tag=96" },
                    { 30000, "spread 10 2500 school=nature pct=25 tankpct=25 cycle=6/9 tag=97" },
                    { 38000, "circle 8 1500 at=target persist=18000 tick=1000 role=tank pct=0 tankpct=0 cycle=6/9 "
                        "tag=90" },
                    { 44000, "circle 5 2000 at=member pick=any school=nature pct=45 tankpct=45 weak=1 cycle=6/9 "
                        "tag=98" },
                    { 44000, "circle 5 2000 at=member pick=fresh school=nature pct=45 tankpct=45 weak=1 cycle=6/9 "
                        "tag=98" },
                    { 44000, "circle 5 2000 at=member pick=fresh school=nature pct=45 tankpct=45 weak=1 cycle=6/9 "
                        "tag=98" },
                    { 55000, "cast 205011 2500 kick=1 cycle=6/9 tag=96" },
                    { 55000, "spread 10 2500 school=nature pct=25 tankpct=25 cycle=6/9 tag=97" },
                    // row 9, the Stone Keepers heroic (SK0-SK6, rulings 28-29): the stand-in is the awake Keeper on
                    // pedestal 0 (the start), then each heir (+15% per Inherited Core); the altar is 14 yd behind it
                    // and the other pedestals 14 yd round the altar (P1 -14:14, P2 -28:0, P3 -14:-14). The sleepers'
                    // Restless Ring casts from their pedestals (P1 Fault Line, P2 Boulder, P3 the Shell: no shape);
                    // once a Keeper has died its pedestal keeps casting (the echo). A pedestal's cast is tagged by its
                    // power, sleeper and echo alike (StoneKeepersLogic.h: 104 Trample, 105 Fault Line, 106 Boulder).
                    // The heirs stay on the stand-in, so the first Keeper's echo stands one pedestal round the ring
                    // from it (the free P3 spot, about 20 yd off as live), not on the fight
                    { 4000, "circle 8 2000 at=target pct=60 tankpct=60 cycle=7/9 tag=100" },
                    { 7000, "line 30 2500 width=4 shift=-14:14 to=member pick=any fix=1 pct=60 tankpct=60 cycle=7/9 "
                        "tag=105" },
                    { 10000, "stack 8 3000 at=member pick=any cycle=7/9 tag=106" },
                    { 14000, "circle 8 2000 at=target pct=60 tankpct=60 cycle=7/9 tag=100" },
                    { 18000, "circle 8 3000 at=target pct=60 tankpct=60 cycle=7/9 tag=103" },
                    { 22000, "line 30 2500 width=4 at=target to=member pick=any fix=1 pct=69 tankpct=69 cycle=7/9 "
                        "tag=101" },
                    { 26000, "circle 8 2000 shift=-14:-14 pct=60 tankpct=60 cycle=7/9 tag=104" },
                    { 28000, "circle 8 2000 at=target pct=69 tankpct=69 cycle=7/9 tag=100" },
                    { 30000, "stack 8 3000 at=member pick=any cycle=7/9 tag=106" },
                    { 34000, "line 30 2500 width=4 at=target to=member pick=any fix=1 pct=69 tankpct=69 cycle=7/9 "
                        "tag=101" },
                    { 38000, "circle 8 3000 at=target pct=60 tankpct=60 cycle=7/9 tag=103" },
                    { 42000, "stack 8 3000 at=member pick=any cycle=7/9 tag=102" },
                    { 46000, "circle 8 2000 shift=-14:-14 pct=60 tankpct=60 cycle=7/9 tag=104" },
                    { 47000, "line 30 2500 width=4 shift=-14:14 to=member pick=any fix=1 pct=60 tankpct=60 cycle=7/9 "
                        "tag=105" },
                    { 50000, "circle 8 2000 at=target pct=78 tankpct=78 cycle=7/9 tag=100" },
                    { 53000, "line 30 2500 width=4 at=target to=member pick=any fix=1 pct=78 tankpct=78 cycle=7/9 "
                        "tag=101" },
                    { 55000, "stack 8 3000 at=member pick=any cycle=7/9 tag=102" },
                    // row 10, Archaedas heroic (AR1-AR4, ruling 36): three wakes of three marchers on chords of the 31
                    // yd ring (the lane drawn 3 s, then 4 yd/s, the body 3 yd wide), each wake's mirrored pair crossing
                    // on a Shatterpoint timed to the meeting; the six Guardians out and back on the star chords of
                    // their 17.85 yd posts (6 yd whirl, 3 yd/s); the four Warders from the door gaps and alcoves at 2
                    // yd/s (6 yd), each leg's crack in three 15 yd lengths that last 8 s from the Warder's leaving
                    // them; Tremor
                    { 0, "projectile 53.7 3000 width=3 speed=4 shift=-26.8:15.5 offset=310 pct=60 tankpct=60 cycle=8/9 "
                        "tag=110" },
                    { 0, "projectile 53.7 3000 width=3 speed=4 shift=-26.8:-15.5 offset=50 pct=60 tankpct=60 cycle=8/9 "
                        "tag=110" },
                    { 0, "projectile 53.7 3000 width=3 speed=4 shift=-26.8:15.5 offset=30 pct=60 tankpct=60 cycle=8/9 "
                        "tag=110" },
                    { 0, "circle 10 12963 shift=20.2:0 pct=70 tankpct=70 cycle=8/9 tag=111" },
                    { 6000, "projectile 30.9 2000 width=12 speed=3 back=1 shift=-15.5:-8.9 offset=150 pct=25 "
                        "tankpct=25 cycle=8/9 tag=112" },
                    { 6000, "projectile 30.9 2000 width=12 speed=3 back=1 shift=-15.5:-8.9 offset=210 pct=25 "
                        "tankpct=25 cycle=8/9 tag=112" },
                    { 6000, "projectile 30.9 2000 width=12 speed=3 back=1 shift=-15.5:-8.9 offset=270 pct=25 "
                        "tankpct=25 cycle=8/9 tag=112" },
                    { 6000, "projectile 30.9 2000 width=12 speed=3 back=1 shift=-15.5:-8.9 offset=330 pct=25 "
                        "tankpct=25 cycle=8/9 tag=112" },
                    { 6000, "projectile 30.9 2000 width=12 speed=3 back=1 shift=-15.5:-8.9 offset=30 pct=25 tankpct=25 "
                        "cycle=8/9 tag=112" },
                    { 6000, "projectile 30.9 2000 width=12 speed=3 back=1 shift=-15.5:-8.9 offset=90 pct=25 tankpct=25 "
                        "cycle=8/9 tag=112" },
                    { 8000, "projectile 53.7 3000 width=3 speed=4 shift=-26.8:15.5 offset=70 pct=60 tankpct=60 "
                        "cycle=8/9 tag=110" },
                    { 8000, "projectile 53.7 3000 width=3 speed=4 shift=-26.8:-15.5 offset=170 pct=60 tankpct=60 "
                        "cycle=8/9 tag=110" },
                    { 8000, "projectile 53.7 3000 width=3 speed=4 shift=-26.8:15.5 offset=150 pct=60 tankpct=60 "
                        "cycle=8/9 tag=110" },
                    { 8000, "circle 10 12963 shift=-10.1:17.5 pct=70 tankpct=70 cycle=8/9 tag=111" },
                    { 10000, "projectile 44.7 2000 width=12 speed=2 shift=-23.8:-22.9 offset=162.1 pct=75 tankpct=75 "
                        "cycle=8/9 tag=113" },
                    { 10000, "projectile 45.3 2000 width=12 speed=2 shift=-21.2:-22.6 offset=247.7 pct=75 tankpct=75 "
                        "cycle=8/9 tag=113" },
                    { 10000, "projectile 45.7 2000 width=12 speed=2 shift=-24.2:-22.4 offset=341.8 pct=75 tankpct=75 "
                        "cycle=8/9 tag=113" },
                    { 10000, "projectile 45.5 2000 width=12 speed=2 shift=-21.3:-22.5 offset=69 pct=75 tankpct=75 "
                        "cycle=8/9 tag=113" },
                    { 10000, "line 15 9500 width=6 shift=-23.8:-22.9 offset=162.1 persist=8000 tick=1000 pct=12 "
                        "tankpct=12 cycle=8/9 tag=114" },
                    { 10000, "line 15 17000 width=6 shift=-8.8:-22.9 offset=162.1 persist=8000 tick=1000 pct=12 "
                        "tankpct=12 cycle=8/9 tag=114" },
                    { 10000, "line 14.7 24300 width=6 shift=6.2:-22.9 offset=162.1 persist=8000 tick=1000 pct=12 "
                        "tankpct=12 cycle=8/9 tag=114" },
                    { 10000, "line 15 9500 width=6 shift=-21.2:-22.6 offset=247.7 persist=8000 tick=1000 pct=12 "
                        "tankpct=12 cycle=8/9 tag=114" },
                    { 10000, "line 15 17000 width=6 shift=-6.2:-22.6 offset=247.7 persist=8000 tick=1000 pct=12 "
                        "tankpct=12 cycle=8/9 tag=114" },
                    { 10000, "line 15 24500 width=6 shift=8.8:-22.6 offset=247.7 persist=8000 tick=1000 pct=12 "
                        "tankpct=12 cycle=8/9 tag=114" },
                    { 10000, "line 15 9500 width=6 shift=-24.2:-22.4 offset=341.8 persist=8000 tick=1000 pct=12 "
                        "tankpct=12 cycle=8/9 tag=114" },
                    { 10000, "line 15 17000 width=6 shift=-9.2:-22.4 offset=341.8 persist=8000 tick=1000 pct=12 "
                        "tankpct=12 cycle=8/9 tag=114" },
                    { 10000, "line 15 24500 width=6 shift=5.8:-22.4 offset=341.8 persist=8000 tick=1000 pct=12 "
                        "tankpct=12 cycle=8/9 tag=114" },
                    { 10000, "line 15 9500 width=6 shift=-21.3:-22.5 offset=69 persist=8000 tick=1000 pct=12 "
                        "tankpct=12 cycle=8/9 tag=114" },
                    { 10000, "line 15 17000 width=6 shift=-6.3:-22.5 offset=69 persist=8000 tick=1000 pct=12 "
                        "tankpct=12 cycle=8/9 tag=114" },
                    { 10000, "line 15 24500 width=6 shift=8.7:-22.5 offset=69 persist=8000 tick=1000 pct=12 tankpct=12 "
                        "cycle=8/9 tag=114" },
                    { 12000, "circle 12 2500 at=target pct=60 tankpct=60 cycle=8/9 tag=115" },
                    { 16000, "projectile 53.7 3000 width=3 speed=4 shift=-26.8:15.5 offset=190 pct=60 tankpct=60 "
                        "cycle=8/9 tag=110" },
                    { 16000, "projectile 53.7 3000 width=3 speed=4 shift=-26.8:-15.5 offset=290 pct=60 tankpct=60 "
                        "cycle=8/9 tag=110" },
                    { 16000, "projectile 53.7 3000 width=3 speed=4 shift=-26.8:15.5 offset=270 pct=60 tankpct=60 "
                        "cycle=8/9 tag=110" },
                    { 16000, "circle 10 12963 shift=-10.1:-17.5 pct=70 tankpct=70 cycle=8/9 tag=111" },
                    { 27000, "circle 12 2500 at=target pct=60 tankpct=60 cycle=8/9 tag=115" },
                    // row 11, the Makers' Lights' load (HM1-HM4, ruling 37; reported): the colors as Ironaya's (Holy
                    // 1-2 Marked, Arcane 3-4; tank Arcane, healer Holy); the pull's wake of six colored marchers, then
                    // the 20% wake of fourteen between the walls (F-2e: twice heroic's count, the colors alternating so
                    // each player's other color is heroic's count), on 90 degree chords (a Holy lane hits the Arcane
                    // players, an Arcane lane the Holy); a hammer of each
                    // color with the other color's zone; the Wall of Stone twice, 8 s apart from opposite sides, each
                    // as live (archaedas_hard_mode.cpp RaiseWall, KT-U's colored wall): 70 yd across, from 35 yd
                    // behind the middle over 70 yd at 10 yd/s, Physical, cut into 4 yd Holy and Arcane pieces (a
                    // random first color and phase): two linefronts on one cut (segments=4, the second side=other),
                    // the Arcane players' front with a gap at every Arcane piece, the Holy players' at every Holy one
                    { 34000, "marker 3 pick=tank cycle=8/9" },
                    { 34000, "marker 1 pick=healer cycle=8/9" },
                    { 34000, "marker 2 pick=unmarked cycle=8/9" },
                    { 34000, "marker 4 pick=unmarked cycle=8/9" },
                    { 34000, "marker 4 pick=unmarked cycle=8/9" },
                    { 36000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:-21.9 offset=145 aura=205009:3:4 "
                        "school=holy pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 36000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:21.9 offset=307 aura=205009:1:2 "
                        "school=arcane pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 36000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:-21.9 offset=289 aura=205009:3:4 "
                        "school=holy pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 36000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:21.9 offset=91 aura=205009:1:2 "
                        "school=arcane pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 36000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:-21.9 offset=73 aura=205009:3:4 "
                        "school=holy pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 36000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:21.9 offset=235 aura=205009:1:2 "
                        "school=arcane pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 38000, "soak 8 3000 need=2 at=member pick=any aura=205009:1:2 cycle=8/9 tag=121" },
                    { 38000, "circle 8 3000 at=member pick=same aura=205009:3:4 school=holy pct=45 tankpct=45 weak=1 "
                        "cycle=8/9 tag=122" },
                    { 38000, "soak 8 3000 need=3 at=member pick=fresh aura=205009:3:4 cycle=8/9 tag=121" },
                    { 38000, "circle 8 3000 at=member pick=same aura=205009:1:2 school=arcane pct=45 tankpct=45 weak=1 "
                        "cycle=8/9 tag=122" },
                    { 41000, "linefront 70 3000 width=70 segments=4 speed=10 aura=205009:3:4 school=physical pct=80 "
                        "tankpct=80 cycle=8/9 tag=123" },
                    { 41000, "linefront 70 3000 width=70 segments=4 side=other speed=10 aura=205009:1:2 "
                        "school=physical pct=80 tankpct=80 cycle=8/9 tag=123" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:-21.9 offset=5 aura=205009:3:4 "
                        "school=holy pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:21.9 offset=31 aura=205009:1:2 "
                        "school=arcane pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:-21.9 offset=57 aura=205009:3:4 "
                        "school=holy pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:21.9 offset=82 aura=205009:1:2 "
                        "school=arcane pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:-21.9 offset=108 aura=205009:3:4 "
                        "school=holy pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:21.9 offset=134 aura=205009:1:2 "
                        "school=arcane pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:-21.9 offset=159 aura=205009:3:4 "
                        "school=holy pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:21.9 offset=185 aura=205009:1:2 "
                        "school=arcane pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:-21.9 offset=211 aura=205009:3:4 "
                        "school=holy pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:21.9 offset=236 aura=205009:1:2 "
                        "school=arcane pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:-21.9 offset=262 aura=205009:3:4 "
                        "school=holy pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:21.9 offset=288 aura=205009:1:2 "
                        "school=arcane pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:-21.9 offset=313 aura=205009:3:4 "
                        "school=holy pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 45000, "projectile 43.8 3000 width=3 speed=4 shift=-21.9:21.9 offset=339 aura=205009:1:2 "
                        "school=arcane pct=60 tankpct=60 cycle=8/9 tag=120" },
                    { 49000, "linefront 70 3000 width=70 segments=4 speed=10 facing=180 aura=205009:3:4 "
                        "school=physical pct=80 tankpct=80 cycle=8/9 tag=123" },
                    { 49000, "linefront 70 3000 width=70 segments=4 side=other speed=10 facing=180 aura=205009:1:2 "
                        "school=physical pct=80 tankpct=80 cycle=8/9 tag=123" },
                    { 59000, "marker 0 cycle=8/9" },
                }, 9 },     // nine cycles a run (540 s, rows 1-11): the sweep runs uldaman-shapes:9
            { "world-bosses-shapes", "at 20 bots: a Vacuum ring then one of three answers never twice running, "
                "storms and Living Bombs in a crowd, eight Arcane Blasts to kick late, a baseline spread, Kazzak's "
                "shuffle of four Mark run-outs and two Brand Soaks of three others with an eligibility band, and fel "
                "rift landings with an Immolation zone for the ranged and the healers",
                60000,
                false, {
                    // row 2 (AZ1, AZ3): the Vacuum's ring (an 8 yd Stack on him, reported), then the Fire answer, Flame
                    // Nova, 15 yd on him
                    { 0, "stack 8 4000 cycle=0/4 tag=10" },
                    { 4500, "circle 15 3000 at=target school=fire pct=50 tankpct=50 cycle=0/4 tag=12" },
                    // row 3 (AZ5): two storms 10 and 22 s after the Vacuum (the 20-player count), 20 s each
                    { 10000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=0/4 tag=14" },
                    { 10000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=0/4 tag=14" },
                    // row 3 (AZ9): two Living Bombs 8 and 18 s after the Fire answer among the storms, never the
                    // current tank (Marked 1); the bystanders 40% and Weakened
                    { 14500, "marker 0 cycle=0/4" },
                    { 15000, "marker 1 pick=nontank cycle=0/4" },
                    { 15000, "marker 1 pick=nontank cycle=0/4" },
                    { 15500, "runout 10 6000 self=205009:1 school=fire pct=40 tankpct=40 weak=1 cycle=0/4 tag=15" },
                    { 22000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=0/4 tag=14" },
                    { 22000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=0/4 tag=14" },
                    { 24500, "marker 0 cycle=0/4" },
                    { 25000, "marker 1 pick=nontank cycle=0/4" },
                    { 25000, "marker 1 pick=nontank cycle=0/4" },
                    { 25500, "runout 10 6000 self=205009:1 school=fire pct=40 tankpct=40 weak=1 cycle=0/4 tag=15" },
                    // row 2 (AZ2): the second Vacuum, then the Frost answer, Frost Breath, 120 / 30, the tank exempt
                    { 30000, "stack 8 4000 cycle=0/4 tag=10" },
                    // the bombs' Marked clears once the second has burst (the carriers are read live)
                    { 32000, "marker 0 cycle=0/4" },
                    { 34500, "frontal 30 3000 angle=120 school=frost pct=50 tankpct=50 cycle=0/4 tag=11" },
                    // row 2 (AZ4): the Arcane answer, Implosion, a 10 / 50 donut on him (§7 #22: the 0.20 ring)
                    { 0, "stack 8 4000 cycle=1/4 tag=10" },
                    { 4500, "donut 50 3000 inner=10 at=target school=arcane pct=50 tankpct=50 cycle=1/4 tag=13" },
                    // row 4 (AZ10): eight 2 s Arcane Blasts, one every 3 s until the next Vacuum, kicked or a group
                    // failure (bots claim one each, late in the bar); row 3: four storms a wave (the 40-player count,
                    // eight live at 24-32 s)
                    { 8000, "cast 205010 2000 kick=1 cycle=1/4 tag=16" },
                    { 10000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=1/4 tag=14" },
                    { 10000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=1/4 tag=14" },
                    { 10000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=1/4 tag=14" },
                    { 10000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=1/4 tag=14" },
                    { 11000, "cast 205010 2000 kick=1 cycle=1/4 tag=16" },
                    { 14000, "cast 205010 2000 kick=1 cycle=1/4 tag=16" },
                    { 17000, "cast 205010 2000 kick=1 cycle=1/4 tag=16" },
                    { 20000, "cast 205010 2000 kick=1 cycle=1/4 tag=16" },
                    { 22000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=1/4 tag=14" },
                    { 22000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=1/4 tag=14" },
                    { 22000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=1/4 tag=14" },
                    { 22000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=1/4 tag=14" },
                    { 23000, "cast 205010 2000 kick=1 cycle=1/4 tag=16" },
                    { 26000, "cast 205010 2000 kick=1 cycle=1/4 tag=16" },
                    { 29000, "cast 205010 2000 kick=1 cycle=1/4 tag=16" },
                    // row 2 (AZ2): the next Vacuum after the last Blast, Frost Breath (never twice running)
                    { 31000, "stack 8 4000 cycle=1/4 tag=10" },
                    { 35500, "frontal 30 3000 angle=120 school=frost pct=50 tankpct=50 cycle=1/4 tag=11" },
                    // row 1: the baseline at 20 bots, everyone spread 6 yd, then a circle under one member
                    { 0, "spread 6 3000 pct=10 tankpct=10 cycle=2/4 tag=1" },
                    { 4000, "circle 6 2000 at=member pick=any pct=30 tankpct=30 cycle=2/4 tag=2" },
                    // row 6 (KZ5-KZ7): the shuffle every 20 s from 0:10: Brand bearers the tank (Marked 1) and one more
                    // (2), four Twisted Reflection bearers (3), four Mark carriers (4, never the tank); the Marks run
                    // out 10 yd (others 50%) while three of the rest join each Brand (a Soak of 8 on its bearer, need
                    // 3 others, as live: fewer inside is the clock penalty; eligible: Marked 0 only, so the bearers,
                    // Reflection and Mark carriers are out; keepout=1 sends those out of the other Brands)
                    { 9500, "marker 0 cycle=2/4" },
                    { 9500, "marker 1 pick=tank cycle=2/4" },
                    { 9500, "marker 2 pick=unmarked cycle=2/4" },
                    { 9500, "marker 3 pick=unmarked cycle=2/4" },
                    { 9500, "marker 3 pick=unmarked cycle=2/4" },
                    { 9500, "marker 3 pick=unmarked cycle=2/4" },
                    { 9500, "marker 3 pick=unmarked cycle=2/4" },
                    { 9500, "marker 4 pick=unmarked cycle=2/4" },
                    { 9500, "marker 4 pick=unmarked cycle=2/4" },
                    { 9500, "marker 4 pick=unmarked cycle=2/4" },
                    { 9500, "marker 4 pick=unmarked cycle=2/4" },
                    { 10000, "runout 10 8000 self=205009:4 school=shadow pct=50 tankpct=50 cycle=2/4 tag=50" },
                    { 10000, "soak 8 8000 need=3 anchor=member pick=marked:1 aura=205009:0:0 oneclaim=1 keepout=1 "
                        "cycle=2/4 tag=51" },
                    { 10000, "soak 8 8000 need=3 anchor=member pick=marked:2 aura=205009:0:0 oneclaim=1 keepout=1 "
                        "cycle=2/4 tag=51" },
                    { 29500, "marker 0 cycle=2/4" },
                    { 29500, "marker 1 pick=tank cycle=2/4" },
                    { 29500, "marker 2 pick=unmarked cycle=2/4" },
                    { 29500, "marker 3 pick=unmarked cycle=2/4" },
                    { 29500, "marker 3 pick=unmarked cycle=2/4" },
                    { 29500, "marker 3 pick=unmarked cycle=2/4" },
                    { 29500, "marker 3 pick=unmarked cycle=2/4" },
                    { 29500, "marker 4 pick=unmarked cycle=2/4" },
                    { 29500, "marker 4 pick=unmarked cycle=2/4" },
                    { 29500, "marker 4 pick=unmarked cycle=2/4" },
                    { 29500, "marker 4 pick=unmarked cycle=2/4" },
                    { 30000, "runout 10 8000 self=205009:4 school=shadow pct=50 tankpct=50 cycle=2/4 tag=50" },
                    { 30000, "soak 8 8000 need=3 anchor=member pick=marked:1 aura=205009:0:0 oneclaim=1 keepout=1 "
                        "cycle=2/4 tag=51" },
                    { 30000, "soak 8 8000 need=3 anchor=member pick=marked:2 aura=205009:0:0 oneclaim=1 keepout=1 "
                        "cycle=2/4 tag=51" },
                    { 49500, "marker 0 cycle=2/4" },
                    { 49500, "marker 1 pick=tank cycle=2/4" },
                    { 49500, "marker 2 pick=unmarked cycle=2/4" },
                    { 49500, "marker 3 pick=unmarked cycle=2/4" },
                    { 49500, "marker 3 pick=unmarked cycle=2/4" },
                    { 49500, "marker 3 pick=unmarked cycle=2/4" },
                    { 49500, "marker 3 pick=unmarked cycle=2/4" },
                    { 49500, "marker 4 pick=unmarked cycle=2/4" },
                    { 49500, "marker 4 pick=unmarked cycle=2/4" },
                    { 49500, "marker 4 pick=unmarked cycle=2/4" },
                    { 49500, "marker 4 pick=unmarked cycle=2/4" },
                    { 50000, "runout 10 8000 self=205009:4 school=shadow pct=50 tankpct=50 cycle=2/4 tag=50" },
                    { 50000, "soak 8 8000 need=3 anchor=member pick=marked:1 aura=205009:0:0 oneclaim=1 keepout=1 "
                        "cycle=2/4 tag=51" },
                    { 50000, "soak 8 8000 need=3 anchor=member pick=marked:2 aura=205009:0:0 oneclaim=1 keepout=1 "
                        "cycle=2/4 tag=51" },
                    { 59000, "marker 0 cycle=2/4" },
                    // row 7 (KZ9, KZ10): a Frenzy's two rifts 25 yd out, each infernal landing 5 s later (8 yd, 50%),
                    // then its Immolation, 8 yd every 2 s for the ranged and the healers (§7 #11; the landing stands in
                    // for the off-tanked infernal); at=prev reads the landing just before it, so the two land 5.5 s
                    // apart
                    { 2000, "circle 8 5000 at=target away=25 school=fire pct=50 tankpct=50 cycle=3/4 tag=52" },
                    { 7000, "circle 8 2000 at=prev persist=25000 tick=2000 role=rangedheal school=fire pct=10 "
                        "tankpct=10 cycle=3/4 tag=53" },
                    { 7500, "circle 8 5000 at=target away=25 school=fire pct=50 tankpct=50 cycle=3/4 tag=52" },
                    { 12500, "circle 8 2000 at=prev persist=25000 tick=2000 role=rangedheal school=fire pct=10 "
                        "tankpct=10 cycle=3/4 tag=53" },
                    { 32000, "circle 8 5000 at=target away=25 school=fire pct=50 tankpct=50 cycle=3/4 tag=52" },
                    { 37000, "circle 8 2000 at=prev persist=15000 tick=2000 role=rangedheal school=fire pct=10 "
                        "tankpct=10 cycle=3/4 tag=53" },
                    { 37500, "circle 8 5000 at=target away=25 school=fire pct=50 tankpct=50 cycle=3/4 tag=52" },
                    { 42500, "circle 8 2000 at=prev persist=15000 tick=2000 role=rangedheal school=fire pct=10 "
                        "tankpct=10 cycle=3/4 tag=53" },
                }, 4 },     // four cycles a run (240 s): the sweep runs world-bosses-shapes:4 --group 20
            { "world-bosses-shapes-10", "the world bosses' counts at 10 bots: a Vacuum ring, Flame Nova, one "
                "storm a wave, one Living Bomb, Implosion and seven Blasts; one Brand Soak beside two Mark "
                "run-outs, one rift per Frenzy",
                60000,
                false, {
                    // rows 2-3 at 10 players: the Vacuum's ring, Flame Nova, one storm a wave, one Living Bomb 8 and 18
                    // s after the Fire answer
                    { 0, "stack 8 4000 cycle=0/2 tag=10" },
                    { 4500, "circle 15 3000 at=target school=fire pct=50 tankpct=50 cycle=0/2 tag=12" },
                    { 10000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=0/2 tag=14" },
                    { 14500, "marker 0 cycle=0/2" },
                    { 15000, "marker 1 pick=nontank cycle=0/2" },
                    { 15500, "runout 10 6000 self=205009:1 school=fire pct=40 tankpct=40 weak=1 cycle=0/2 tag=15" },
                    { 22000, "circle 8 2000 at=member pick=fresh persist=20000 tick=1000 school=arcane pct=10 "
                        "tankpct=10 cycle=0/2 tag=14" },
                    { 24500, "marker 0 cycle=0/2" },
                    { 25000, "marker 1 pick=nontank cycle=0/2" },
                    { 25500, "runout 10 6000 self=205009:1 school=fire pct=40 tankpct=40 weak=1 cycle=0/2 tag=15" },
                    // rows 2 and 4 at 10 players: Implosion, then seven Blasts for the raid's kickers
                    { 30000, "stack 8 4000 cycle=0/2 tag=10" },
                    { 32000, "marker 0 cycle=0/2" },       // the bomb's Marked clears once it has burst
                    { 34500, "donut 50 3000 inner=10 at=target school=arcane pct=50 tankpct=50 cycle=0/2 tag=13" },
                    { 38000, "cast 205010 2000 kick=1 cycle=0/2 tag=16" },
                    { 41000, "cast 205010 2000 kick=1 cycle=0/2 tag=16" },
                    { 44000, "cast 205010 2000 kick=1 cycle=0/2 tag=16" },
                    { 47000, "cast 205010 2000 kick=1 cycle=0/2 tag=16" },
                    { 50000, "cast 205010 2000 kick=1 cycle=0/2 tag=16" },
                    { 53000, "cast 205010 2000 kick=1 cycle=0/2 tag=16" },
                    { 56000, "cast 205010 2000 kick=1 cycle=0/2 tag=16" },
                    // row 7 at 10 players: one rift per Frenzy, its landing and Immolation
                    { 2000, "circle 8 5000 at=target away=25 school=fire pct=50 tankpct=50 cycle=1/2 tag=52" },
                    { 7000, "circle 8 2000 at=prev persist=25000 tick=2000 role=rangedheal school=fire pct=10 "
                        "tankpct=10 cycle=1/2 tag=53" },
                    // row 6 at 10 players: the tank bears the Brand (Marked 1), two Reflection bearers (3), two Mark
                    // carriers (4); one Brand Soak
                    { 9500, "marker 0 cycle=1/2" },
                    { 9500, "marker 1 pick=tank cycle=1/2" },
                    { 9500, "marker 3 pick=unmarked cycle=1/2" },
                    { 9500, "marker 3 pick=unmarked cycle=1/2" },
                    { 9500, "marker 4 pick=unmarked cycle=1/2" },
                    { 9500, "marker 4 pick=unmarked cycle=1/2" },
                    { 10000, "runout 10 8000 self=205009:4 school=shadow pct=50 tankpct=50 cycle=1/2 tag=50" },
                    { 10000, "soak 8 8000 need=3 anchor=member pick=marked:1 aura=205009:0:0 oneclaim=1 keepout=1 "
                        "cycle=1/2 tag=51" },
                    { 29500, "marker 0 cycle=1/2" },
                    { 29500, "marker 1 pick=tank cycle=1/2" },
                    { 29500, "marker 3 pick=unmarked cycle=1/2" },
                    { 29500, "marker 3 pick=unmarked cycle=1/2" },
                    { 29500, "marker 4 pick=unmarked cycle=1/2" },
                    { 29500, "marker 4 pick=unmarked cycle=1/2" },
                    { 30000, "runout 10 8000 self=205009:4 school=shadow pct=50 tankpct=50 cycle=1/2 tag=50" },
                    { 30000, "soak 8 8000 need=3 anchor=member pick=marked:1 aura=205009:0:0 oneclaim=1 keepout=1 "
                        "cycle=1/2 tag=51" },
                    { 32000, "circle 8 5000 at=target away=25 school=fire pct=50 tankpct=50 cycle=1/2 tag=52" },
                    { 37000, "circle 8 2000 at=prev persist=20000 tick=2000 role=rangedheal school=fire pct=10 "
                        "tankpct=10 cycle=1/2 tag=53" },
                    { 49500, "marker 0 cycle=1/2" },
                    { 49500, "marker 1 pick=tank cycle=1/2" },
                    { 49500, "marker 3 pick=unmarked cycle=1/2" },
                    { 49500, "marker 3 pick=unmarked cycle=1/2" },
                    { 49500, "marker 4 pick=unmarked cycle=1/2" },
                    { 49500, "marker 4 pick=unmarked cycle=1/2" },
                    { 50000, "runout 10 8000 self=205009:4 school=shadow pct=50 tankpct=50 cycle=1/2 tag=50" },
                    { 50000, "soak 8 8000 need=3 anchor=member pick=marked:1 aura=205009:0:0 oneclaim=1 keepout=1 "
                        "cycle=1/2 tag=51" },
                    { 59000, "marker 0 cycle=1/2" },
                }, 2 },     // two cycles a run (120 s): the sweep runs world-bosses-shapes-10:2 --group 10
            { "zul-gurub-shapes", "at 20 bots: a baseline spread, Shriek and Gaze quiet windows, three hunts that "
                "sweep a 50 by 55 room's points and then Ravage, Scatter the Herd or Pounce on the Mark, a screen "
                "ring round a moving Mark, an egg ring with Spreads and a ZoneSet of 390 fire patches",
                60000,
                false, {
                    // row 1: the baseline at 20 bots, everyone spread 6 yd, then a circle under one member
                    { 0, "spread 6 3000 pct=10 tankpct=10 cycle=0/4 tag=200" },
                    { 4000, "circle 6 2000 at=member pick=any pct=30 tankpct=30 cycle=0/4 tag=201" },
                    // row 2 (JK2): the Shriek, no cast may still run at the end of its 2.5 s bar (the whole room, a 0 s
                    // window)
                    { 10000, "quiet 0 2500 cycle=0/4 tag=211" },
                    // row 2 (MK5): the Gaze, 2 watched (1 per 10) do nothing but move for 6 s after a 3 s warning
                    { 18000, "quiet 6 3000 count=2 noattack=1 allowmove=1 cycle=0/4 tag=314" },
                    { 30000, "quiet 0 2500 cycle=0/4 tag=211" },
                    { 38000, "quiet 6 3000 count=2 noattack=1 allowmove=1 cycle=0/4 tag=314" },
                    // row 2 (HK9): Hir'eek's Shriek, the same window on Hakkar's tag
                    { 52000, "quiet 0 2500 cycle=0/4 tag=408" },
                    // row 3 (AR1-AR2): a new Mark (never the tank), then the hunt: everyone else sweeps the room's
                    // cover grid for 15 s; Ravage (AR3): a Stack of 8 on the Mark (as live D5), shown at 7 s,
                    // landing at 15 s
                    { 0, "marker 0 cycle=1/4" },
                    { 0, "marker 1 pick=nontank cycle=1/4" },
                    { 500, "search 15 0 exclude=205009 cycle=1/4 tag=291" },
                    { 7500, "stack 8 8000 anchor=member pick=marked:1 cycle=1/4 tag=206" },
                    // row 3 (AR1-AR2): a new Mark (never the tank), then the hunt: everyone else sweeps the room's
                    // cover grid for 15 s; Scatter the Herd (AR4): RunOut 10 on the Mark, others 60%, shown at 7 s,
                    // landing at 15 s
                    { 20000, "marker 0 cycle=1/4" },
                    { 20000, "marker 1 pick=nontank cycle=1/4" },
                    { 20500, "search 15 0 exclude=205009 cycle=1/4 tag=291" },
                    { 27500, "runout 10 8000 self=205009:1 school=physical pct=60 tankpct=60 cycle=1/4 tag=207" },
                    // row 3 (AR1-AR2): a new Mark (never the tank), then the hunt: everyone else sweeps the room's
                    // cover grid for 15 s; Pounce (AR5): an 8 yd lane from the stand-in through the Mark and 10 yd past
                    // it, the Mark exempt, shown at 7 s, landing at 15 s
                    { 40000, "marker 0 cycle=1/4" },
                    { 40000, "marker 1 pick=nontank cycle=1/4" },
                    { 40500, "search 15 0 exclude=205009 cycle=1/4 tag=291" },
                    { 47500, "line 40 8000 width=8 anchor=target to=member pick=marked:1 reach=1 past=10 "
                        "exempt=target school=physical pct=70 tankpct=70 cycle=1/4 tag=208" },
                    { 59000, "marker 0 cycle=1/4" },
                    // row 4 (AR6): a Mark, 5 nearest it ring it at 4 yd for 28 s while 5 prowler stand-ins (3 yd catch
                    // on the Mark, at a walk) come for it one after another
                    { 0, "marker 0 cycle=2/4" },
                    { 0, "marker 1 pick=nontank cycle=2/4" },
                    { 500, "screen 28 0 anchor=member pick=marked:1 slots=5 cycle=2/4 tag=209" },
                    { 2000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 6500, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 11000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 15500, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 20000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    // row 4 (AR6): a Mark, 5 nearest it ring it at 4 yd for 28 s while 6 prowler stand-ins (3 yd catch
                    // on the Mark, at a walk) come for it one after another
                    { 30000, "marker 0 cycle=2/4" },
                    { 30000, "marker 1 pick=nontank cycle=2/4" },
                    { 30500, "screen 28 0 anchor=member pick=marked:1 slots=5 cycle=2/4 tag=209" },
                    { 32000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 36500, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 41000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 45500, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 50000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 52000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 59000, "marker 0 cycle=2/4" },
                    // row 12 (ML18-ML19): the egg ring (31 eggs of 3 yd on a 20 yd ring) and 10 loose eggs inside it,
                    // then the nest's Poison Shock, Spreads of 10 on 4 (1 per 5) clear of the eggs
                    { 0, "zoneset 3 2000 ring=20 count=31 life=26000 tick=1000 at=target school=nature pct=10 "
                        "tankpct=10 cycle=3/4 tag=267" },
                    { 0, "zoneset 3 2000 ring=12 count=10 life=26000 tick=1000 at=target school=nature pct=10 "
                        "tankpct=10 cycle=3/4 tag=267" },
                    { 6000, "spread 10 3000 count=4 school=nature pct=25 tankpct=25 cycle=3/4 tag=255" },
                    { 14000, "spread 10 3000 count=4 school=nature pct=25 tankpct=25 cycle=3/4 tag=255" },
                    { 22000, "spread 10 3000 count=4 school=nature pct=25 tankpct=25 cycle=3/4 tag=255" },
                    // row 12 (JK5 hard mode): one ZoneSet of 390 fire patches of 6 yd, 14 yd apart (a 3.9 yd pocket in
                    // every cell), with Spreads of 6 among them
                    { 30000, "zoneset 6 2000 count=390 spacing=14 life=26000 tick=1000 at=target school=fire pct=20 "
                        "tankpct=20 cycle=3/4 tag=214" },
                    { 36000, "spread 6 3000 count=4 pct=10 tankpct=10 cycle=3/4 tag=204" },
                    { 44000, "spread 6 3000 count=4 pct=10 tankpct=10 cycle=3/4 tag=204" },
                    { 52000, "spread 6 3000 count=4 pct=10 tankpct=10 cycle=3/4 tag=204" },
                }, 4 },     // four cycles a run (240 s): the sweep runs zul-gurub-shapes:4 --group 20
            { "zul-gurub-shapes-10", "the Zul'Gurub rows' counts at 10 bots: Shriek and Gaze quiet windows, three "
                "hunts and their strikes, a screen of three, an egg ring with five loose eggs, a ZoneSet of 98 fire "
                "patches",
                60000,
                false, {
                    // row 2 (JK2): the Shriek, no cast may still run at the end of its 2.5 s bar (the whole room, a 0 s
                    // window)
                    { 10000, "quiet 0 2500 cycle=0/4 tag=211" },
                    // row 2 (MK5): the Gaze, 1 watched (1 per 10) do nothing but move for 6 s after a 3 s warning
                    { 18000, "quiet 6 3000 count=1 noattack=1 allowmove=1 cycle=0/4 tag=314" },
                    { 30000, "quiet 0 2500 cycle=0/4 tag=211" },
                    { 38000, "quiet 6 3000 count=1 noattack=1 allowmove=1 cycle=0/4 tag=314" },
                    // row 2 (HK9): Hir'eek's Shriek, the same window on Hakkar's tag
                    { 52000, "quiet 0 2500 cycle=0/4 tag=408" },
                    // row 3 (AR1-AR2): a new Mark (never the tank), then the hunt: everyone else sweeps the room's
                    // cover grid for 15 s; Ravage (AR3): a Stack of 8 on the Mark (as live D5), shown at 7 s,
                    // landing at 15 s
                    { 0, "marker 0 cycle=1/4" },
                    { 0, "marker 1 pick=nontank cycle=1/4" },
                    { 500, "search 15 0 exclude=205009 cycle=1/4 tag=291" },
                    { 7500, "stack 8 8000 anchor=member pick=marked:1 cycle=1/4 tag=206" },
                    // row 3 (AR1-AR2): a new Mark (never the tank), then the hunt: everyone else sweeps the room's
                    // cover grid for 15 s; Scatter the Herd (AR4): RunOut 10 on the Mark, others 60%, shown at 7 s,
                    // landing at 15 s
                    { 20000, "marker 0 cycle=1/4" },
                    { 20000, "marker 1 pick=nontank cycle=1/4" },
                    { 20500, "search 15 0 exclude=205009 cycle=1/4 tag=291" },
                    { 27500, "runout 10 8000 self=205009:1 school=physical pct=60 tankpct=60 cycle=1/4 tag=207" },
                    // row 3 (AR1-AR2): a new Mark (never the tank), then the hunt: everyone else sweeps the room's
                    // cover grid for 15 s; Pounce (AR5): an 8 yd lane from the stand-in through the Mark and 10 yd past
                    // it, the Mark exempt, shown at 7 s, landing at 15 s
                    { 40000, "marker 0 cycle=1/4" },
                    { 40000, "marker 1 pick=nontank cycle=1/4" },
                    { 40500, "search 15 0 exclude=205009 cycle=1/4 tag=291" },
                    { 47500, "line 40 8000 width=8 anchor=target to=member pick=marked:1 reach=1 past=10 "
                        "exempt=target school=physical pct=70 tankpct=70 cycle=1/4 tag=208" },
                    { 59000, "marker 0 cycle=1/4" },
                    // row 4 (AR6): a Mark, 3 nearest it ring it at 4 yd for 28 s while 3 prowler stand-ins (3 yd catch
                    // on the Mark, at a walk) come for it one after another
                    { 0, "marker 0 cycle=2/4" },
                    { 0, "marker 1 pick=nontank cycle=2/4" },
                    { 500, "screen 28 0 anchor=member pick=marked:1 slots=3 cycle=2/4 tag=209" },
                    { 2000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 9000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 16000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    // row 4 (AR6): a Mark, 3 nearest it ring it at 4 yd for 28 s while 4 prowler stand-ins (3 yd catch
                    // on the Mark, at a walk) come for it one after another
                    { 30000, "marker 0 cycle=2/4" },
                    { 30000, "marker 1 pick=nontank cycle=2/4" },
                    { 30500, "screen 28 0 anchor=member pick=marked:1 slots=3 cycle=2/4 tag=209" },
                    { 32000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 38000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 44000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 50000, "hunt 3 2000 speed=0.5 persist=6000 tick=200 pick=marked:1 school=physical pct=50 "
                        "tankpct=50 cycle=2/4 tag=209" },
                    { 59000, "marker 0 cycle=2/4" },
                    // row 12 (ML18-ML19): the egg ring (31 eggs of 3 yd on a 20 yd ring) and 5 loose eggs inside it,
                    // then the nest's Poison Shock, Spreads of 10 on 2 (1 per 5) clear of the eggs
                    { 0, "zoneset 3 2000 ring=20 count=31 life=26000 tick=1000 at=target school=nature pct=10 "
                        "tankpct=10 cycle=3/4 tag=267" },
                    { 0, "zoneset 3 2000 ring=12 count=5 life=26000 tick=1000 at=target school=nature pct=10 "
                        "tankpct=10 cycle=3/4 tag=267" },
                    { 6000, "spread 10 3000 count=2 school=nature pct=25 tankpct=25 cycle=3/4 tag=255" },
                    { 14000, "spread 10 3000 count=2 school=nature pct=25 tankpct=25 cycle=3/4 tag=255" },
                    { 22000, "spread 10 3000 count=2 school=nature pct=25 tankpct=25 cycle=3/4 tag=255" },
                    // row 12 (JK5 hard mode): one ZoneSet of 98 fire patches of 6 yd, 14 yd apart (a 3.9 yd pocket in
                    // every cell), with Spreads of 6 among them
                    { 30000, "zoneset 6 2000 count=98 spacing=14 life=26000 tick=1000 at=target school=fire pct=20 "
                        "tankpct=20 cycle=3/4 tag=214" },
                    { 36000, "spread 6 3000 count=2 pct=10 tankpct=10 cycle=3/4 tag=204" },
                    { 44000, "spread 6 3000 count=2 pct=10 tankpct=10 cycle=3/4 tag=204" },
                    { 52000, "spread 6 3000 count=2 pct=10 tankpct=10 cycle=3/4 tag=204" },
                }, 4 },     // four cycles a run (240 s): zul-gurub-shapes-10:4 --group 10
            { "zul-gurub-shapes-2", "wave 2 at 20 bots: a timed pool Soak with Marks holding pools, the pledge, "
                "Lucid visits to three sleepers, a flood with a cone floe, a ghost runner through moving circles",
                60000,
                false, {
                    // row 5 (HK1, HK3, HK18): 2 Marks (Marked 1) hold a pool through the drinks; 4 pools of 8 yd
                    // 20 yd apart round the stand-in; three drinks 16 s apart, everyone else into a pool in each
                    // 8 s window and out at the drink; the ledger ends at 58.5 s
                    { 0, "marker 0 cycle=0/3" },
                    { 0, "marker 1 pick=unmarked cycle=0/3" },
                    { 0, "marker 1 pick=unmarked cycle=0/3" },
                    { 500, "pools 8 12000 count=4 spacing=20 holder=205009 stay=1 drinks=3 apart=16000 "
                        "life=58000 cycle=0/3 tag=396" },
                    { 59000, "marker 0 cycle=0/3" },
                    // row 15 (HK5): the pledge, the members' buff cancelled at 3 owner stacks (one every 2 s)
                    { 2000, "pledge 3 2000 cycle=1/3 tag=432" },
                    // row 11 (EM6): 4 Lucid (Marked 1) visit 3 sleepers (Marked 2, 3, 4) in turn: a Stack of 3 on each
                    // for the Lucid only, 10 s apart
                    { 20000, "marker 0 cycle=1/3" },
                    { 20000, "marker 1 pick=unmarked cycle=1/3" },
                    { 20000, "marker 1 pick=unmarked cycle=1/3" },
                    { 20000, "marker 1 pick=unmarked cycle=1/3" },
                    { 20000, "marker 1 pick=unmarked cycle=1/3" },
                    { 20000, "marker 2 pick=unmarked cycle=1/3" },
                    { 20000, "marker 3 pick=unmarked cycle=1/3" },
                    { 20000, "marker 4 pick=unmarked cycle=1/3" },
                    { 21000, "stack 3 8000 anchor=member pick=marked:2 aura=205009:1:1 cycle=1/3 tag=355" },
                    { 31000, "stack 3 8000 anchor=member pick=marked:3 aura=205009:1:1 cycle=1/3 tag=355" },
                    { 41000, "stack 3 8000 anchor=member pick=marked:4 aura=205009:1:1 cycle=1/3 tag=355" },
                    { 59000, "marker 0 cycle=1/3" },
                    // row 13 (GZ10): two floods of 10 s, the one safe floor a cone of 20 yd and 48 degrees from the
                    // stand-in along its facing (the tank's side)
                    { 2000, "floes 20 10000 cone=48 grace=3000 cycle=2/3 tag=433" },
                    { 16000, "floes 20 10000 cone=48 grace=3000 cycle=2/3 tag=433" },
                    // row 14 (MK14): the runner (Marked 5, never the tank) walks to a spot 30 yd behind the stand-in
                    // while four 3 yd chasers (the evil spirits' stand-ins, at half speed) come at it
                    { 30000, "marker 0 cycle=2/3" },
                    { 30000, "marker 5 pick=nontank cycle=2/3" },
                    { 30500, "spot 3 20000 ring=0 at=target shift=-30:0 aura=205009:5:5 cycle=2/3 tag=323" },
                    { 33000, "hunt 3 2000 speed=0.5 persist=8000 tick=200 pick=marked:5 aura=205009:5:5 "
                        "school=shadow pct=20 tankpct=20 cycle=2/3 tag=431" },
                    { 36000, "hunt 3 2000 speed=0.5 persist=8000 tick=200 pick=marked:5 aura=205009:5:5 "
                        "school=shadow pct=20 tankpct=20 cycle=2/3 tag=431" },
                    { 39000, "hunt 3 2000 speed=0.5 persist=8000 tick=200 pick=marked:5 aura=205009:5:5 "
                        "school=shadow pct=20 tankpct=20 cycle=2/3 tag=431" },
                    { 42000, "hunt 3 2000 speed=0.5 persist=8000 tick=200 pick=marked:5 aura=205009:5:5 "
                        "school=shadow pct=20 tankpct=20 cycle=2/3 tag=431" },
                    { 59000, "marker 0 cycle=2/3" },
                }, 3 },     // three cycles a run (180 s): zul-gurub-shapes-2:3 --group 20
            { "zul-gurub-shapes-2-10", "wave 2 at 10 bots: the pool Soak with one Mark and two pools, the pledge, "
                "Lucid visits to two sleepers, the cone floe, the ghost runner",
                60000,
                false, {
                    // row 5 (HK1, HK3, HK18): 1 Mark (Marked 1) holds a pool through the drinks; 2 pools of 8 yd
                    // 20 yd apart round the stand-in; three drinks 16 s apart, everyone else into a pool in each
                    // 8 s window and out at the drink; the ledger ends at 58.5 s
                    { 0, "marker 0 cycle=0/3" },
                    { 0, "marker 1 pick=unmarked cycle=0/3" },
                    { 500, "pools 8 12000 count=2 spacing=20 holder=205009 stay=1 drinks=3 apart=16000 "
                        "life=58000 cycle=0/3 tag=396" },
                    { 59000, "marker 0 cycle=0/3" },
                    // row 15 (HK5): the pledge, the members' buff cancelled at 3 owner stacks (one every 2 s)
                    { 2000, "pledge 3 2000 cycle=1/3 tag=432" },
                    // row 11 (EM6): 2 Lucid (Marked 1) visit 2 sleepers (Marked 2, 3) in turn: a Stack of 3 on each
                    // for the Lucid only, 10 s apart
                    { 20000, "marker 0 cycle=1/3" },
                    { 20000, "marker 1 pick=unmarked cycle=1/3" },
                    { 20000, "marker 1 pick=unmarked cycle=1/3" },
                    { 20000, "marker 2 pick=unmarked cycle=1/3" },
                    { 20000, "marker 3 pick=unmarked cycle=1/3" },
                    { 21000, "stack 3 8000 anchor=member pick=marked:2 aura=205009:1:1 cycle=1/3 tag=355" },
                    { 31000, "stack 3 8000 anchor=member pick=marked:3 aura=205009:1:1 cycle=1/3 tag=355" },
                    { 59000, "marker 0 cycle=1/3" },
                    // row 13 (GZ10): two floods of 10 s, the one safe floor a cone of 20 yd and 48 degrees from the
                    // stand-in along its facing (the tank's side)
                    { 2000, "floes 20 10000 cone=48 grace=3000 cycle=2/3 tag=433" },
                    { 16000, "floes 20 10000 cone=48 grace=3000 cycle=2/3 tag=433" },
                    // row 14 (MK14): the runner (Marked 5, never the tank) walks to a spot 30 yd behind the stand-in
                    // while four 3 yd chasers (the evil spirits' stand-ins, at half speed) come at it
                    { 30000, "marker 0 cycle=2/3" },
                    { 30000, "marker 5 pick=nontank cycle=2/3" },
                    { 30500, "spot 3 20000 ring=0 at=target shift=-30:0 aura=205009:5:5 cycle=2/3 tag=323" },
                    { 33000, "hunt 3 2000 speed=0.5 persist=8000 tick=200 pick=marked:5 aura=205009:5:5 "
                        "school=shadow pct=20 tankpct=20 cycle=2/3 tag=431" },
                    { 36000, "hunt 3 2000 speed=0.5 persist=8000 tick=200 pick=marked:5 aura=205009:5:5 "
                        "school=shadow pct=20 tankpct=20 cycle=2/3 tag=431" },
                    { 39000, "hunt 3 2000 speed=0.5 persist=8000 tick=200 pick=marked:5 aura=205009:5:5 "
                        "school=shadow pct=20 tankpct=20 cycle=2/3 tag=431" },
                    { 42000, "hunt 3 2000 speed=0.5 persist=8000 tick=200 pick=marked:5 aura=205009:5:5 "
                        "school=shadow pct=20 tankpct=20 cycle=2/3 tag=431" },
                    { 59000, "marker 0 cycle=2/3" },
                }, 3 },     // three cycles a run (180 s): zul-gurub-shapes-2-10:3 --group 10
            // Zul'Gurub G2 (§3.9 rows 6 and 7): the steps of the program drills `zul-gurub-killspot` and
            // `zul-gurub-pass` (MechanicDescriptorDrills.h), which add the units and the descriptor around them and
            // run one cycle (`:1`).
            // Row 6 (HK2): every live Drill Add of the program parked on its own clean kill spot 14-30 yd from the
            // stand-in (a circle of 4), the bots' attacks held at 40% while it stands off it; the killspot's own
            // ledger posts a group Pools/396 OffSpot for each one that dies off its spot (D10's live key).
            { "zul-gurub-killspot-steps", "row 6's kill spots for the program's adds", 36000, false, {
                    { 1000, "killspot 4 0 add=300405 auto=1 near=14 far=30 floor=40 life=33000 tag=396" },
                } },
            // Row 7 (JD2, JD6): whoever holds Marked (the Delusions' stand-in) walks to a named spot three times,
            // 12 s apart (a Shade's, the vanished Jin'do's, a Shade's), each 3 yd, warned 8 s.
            { "zul-gurub-pass-spots", "row 7's carrier spots", 40000, false, {
                    { 4000, "spot 3 8000 ring=0 at=target shift=15:12 aura=205009:1:1 tag=371" },
                    { 16000, "spot 3 8000 ring=0 at=target shift=-12:-15 aura=205009:1:1 tag=375" },
                    { 28000, "spot 3 8000 ring=0 at=target shift=15:-12 aura=205009:1:1 tag=371" },
                } },
            // Stormwind Stockade build §3.9 (WP-G1): see kStkTagChop above. Seven 60 s cycles, one boss a cycle.
            { "stockade-shapes", "a Chop lane at a fresh member, a shielded channel then its kick, carried Cuffed "
                "Stacks with a Haymaker on the carrier, a five-link chain shrinking 8 to 4 yd, Risen walking to the "
                "guards and a cone, sparks crawling straight trails beside lanes and a bomb lighting one, a gold "
                "catch and bodies under a per-player Spread, smoke the tank drags the boss out of with marks and a "
                "Flurry", 60000,
                false, {
                    // row 1, Targorr TG1-TG4 heroic: the Chop lane every 12 s from him through a fresh member's spot
                    // (tank included); three Executions 20 s apart: the shielded part (a kick is a do-not-kick
                    // violation), the break (kick it), the three chained Chops inside
                    { 0, "line 20 2000 width=5 to=member pick=fresh fix=1 inbox=15x26.4:0.4 pct=60 tankpct=60 weak=1 "
                        "cycle=0/7 tag=450" },
                    { 6000, "cast 205013 2500 nokick=1 cycle=0/7 tag=452" },
                    { 6500, "line 20 2000 width=5 to=member pick=fresh fix=1 repeat=3 every=1500 inbox=15x26.4:0.4 "
                        "pct=60 tankpct=60 weak=1 cycle=0/7 tag=451" },
                    { 8750, "cast 205012 3000 kick=1 cycle=0/7 tag=453" },
                    { 12000, "line 20 2000 width=5 to=member pick=fresh fix=1 inbox=15x26.4:0.4 pct=60 tankpct=60 "
                        "weak=1 cycle=0/7 tag=450" },
                    { 24000, "line 20 2000 width=5 to=member pick=fresh fix=1 inbox=15x26.4:0.4 pct=60 tankpct=60 "
                        "weak=1 cycle=0/7 tag=450" },
                    { 26000, "cast 205013 2500 nokick=1 cycle=0/7 tag=452" },
                    { 26500, "line 20 2000 width=5 to=member pick=fresh fix=1 repeat=3 every=1500 inbox=15x26.4:0.4 "
                        "pct=60 tankpct=60 weak=1 cycle=0/7 tag=451" },
                    { 28750, "cast 205012 3000 kick=1 cycle=0/7 tag=453" },
                    { 36000, "line 20 2000 width=5 to=member pick=fresh fix=1 inbox=15x26.4:0.4 pct=60 tankpct=60 "
                        "weak=1 cycle=0/7 tag=450" },
                    { 46000, "cast 205013 2500 nokick=1 cycle=0/7 tag=452" },
                    { 46500, "line 20 2000 width=5 to=member pick=fresh fix=1 repeat=3 every=1500 inbox=15x26.4:0.4 "
                        "pct=60 tankpct=60 weak=1 cycle=0/7 tag=451" },
                    { 48000, "line 20 2000 width=5 to=member pick=fresh fix=1 inbox=15x26.4:0.4 pct=60 tankpct=60 "
                        "weak=1 cycle=0/7 tag=450" },
                    { 48750, "cast 205012 3000 kick=1 cycle=0/7 tag=453" },
                    // row 2, Bruegal BR1 + BR2: the carrier (Marked 1) cuffed to an anchor by a carried 8 yd Stack (4.5
                    // s to close, held to 12 s), the Haymaker on the carrier's spot 2 s after it closed; random pairs,
                    // the tank as the anchor, the tank as the carrier
                    { 0, "marker 1 pick=any cycle=1/7" },
                    { 0, "stack 8 4500 anchor=member pick=unmarked aura=205009:1:1 persist=7500 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=1/7 tag=454" },
                    { 6500, "circle 5 2000 at=member pick=marked inbox=15.4x26.6:3 pct=60 tankpct=60 weak=1 cycle=1/7 "
                        "tag=455" },
                    { 13000, "marker 0 cycle=1/7" },
                    { 15000, "marker 1 pick=any cycle=1/7" },
                    { 15000, "stack 8 4500 anchor=member pick=unmarked aura=205009:1:1 persist=7500 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=1/7 tag=454" },
                    { 21500, "circle 5 2000 at=member pick=marked inbox=15.4x26.6:3 pct=60 tankpct=60 weak=1 cycle=1/7 "
                        "tag=455" },
                    { 28000, "marker 0 cycle=1/7" },
                    { 30000, "marker 1 pick=nontank cycle=1/7" },
                    { 30000, "stack 8 4500 anchor=member pick=tank aura=205009:1:1 persist=7500 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=1/7 tag=454" },
                    { 36500, "circle 5 2000 at=member pick=marked inbox=15.4x26.6:3 pct=60 tankpct=60 weak=1 cycle=1/7 "
                        "tag=455" },
                    { 43000, "marker 0 cycle=1/7" },
                    { 45000, "marker 1 pick=tank cycle=1/7" },
                    { 45000, "stack 8 4500 anchor=member pick=unmarked aura=205009:1:1 persist=7500 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=1/7 tag=454" },
                    { 51500, "circle 5 2000 at=member pick=marked inbox=15.4x26.6:3 pct=60 tankpct=60 weak=1 cycle=1/7 "
                        "tag=455" },
                    { 58000, "marker 0 cycle=1/7" },
                    // row 3, Bruegal BR1 + BR2 heroic: five chained members (Marked 1-5), link k a Stack on the holder
                    // of k stacks for the holder of k + 1, re-registered at 8, 6, 5 and 4 yd; two Haymakers 1.5 s apart
                    // on chained members at 8, 6 and 4 yd (4 yd reported)
                    { 0, "marker 1 pick=unmarked cycle=2/7" },
                    { 0, "marker 2 pick=unmarked cycle=2/7" },
                    { 0, "marker 3 pick=unmarked cycle=2/7" },
                    { 0, "marker 4 pick=unmarked cycle=2/7" },
                    { 0, "marker 5 pick=unmarked cycle=2/7" },
                    { 0, "stack 8 3000 anchor=member pick=marked:1 aura=205009:2:2 persist=13000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=456" },
                    { 0, "stack 8 3000 anchor=member pick=marked:2 aura=205009:3:3 persist=13000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=456" },
                    { 0, "stack 8 3000 anchor=member pick=marked:3 aura=205009:4:4 persist=13000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=456" },
                    { 0, "stack 8 3000 anchor=member pick=marked:4 aura=205009:5:5 persist=13000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=456" },
                    { 8000, "circle 5 2000 at=member pick=marked inbox=15.4x26.6:3 pct=60 tankpct=60 weak=1 cycle=2/7 "
                        "tag=458" },
                    { 9500, "circle 5 2000 at=member pick=marked inbox=15.4x26.6:3 pct=60 tankpct=60 weak=1 cycle=2/7 "
                        "tag=458" },
                    { 15000, "stack 6 1000 anchor=member pick=marked:1 aura=205009:2:2 persist=15000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=456" },
                    { 15000, "stack 6 1000 anchor=member pick=marked:2 aura=205009:3:3 persist=15000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=456" },
                    { 15000, "stack 6 1000 anchor=member pick=marked:3 aura=205009:4:4 persist=15000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=456" },
                    { 15000, "stack 6 1000 anchor=member pick=marked:4 aura=205009:5:5 persist=15000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=456" },
                    { 22000, "circle 5 2000 at=member pick=marked inbox=15.4x26.6:3 pct=60 tankpct=60 weak=1 cycle=2/7 "
                        "tag=458" },
                    { 23500, "circle 5 2000 at=member pick=marked inbox=15.4x26.6:3 pct=60 tankpct=60 weak=1 cycle=2/7 "
                        "tag=458" },
                    { 30000, "stack 5 1000 anchor=member pick=marked:1 aura=205009:2:2 persist=12000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=456" },
                    { 30000, "stack 5 1000 anchor=member pick=marked:2 aura=205009:3:3 persist=12000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=456" },
                    { 30000, "stack 5 1000 anchor=member pick=marked:3 aura=205009:4:4 persist=12000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=456" },
                    { 30000, "stack 5 1000 anchor=member pick=marked:4 aura=205009:5:5 persist=12000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=456" },
                    { 42000, "stack 4 1000 anchor=member pick=marked:1 aura=205009:2:2 persist=14000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=457" },
                    { 42000, "stack 4 1000 anchor=member pick=marked:2 aura=205009:3:3 persist=14000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=457" },
                    { 42000, "stack 4 1000 anchor=member pick=marked:3 aura=205009:4:4 persist=14000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=457" },
                    { 42000, "stack 4 1000 anchor=member pick=marked:4 aura=205009:5:5 persist=14000 tick=1000 "
                        "inbox=15.4x26.6:3 cycle=2/7 tag=457" },
                    { 48000, "circle 5 2000 at=member pick=marked inbox=15.4x26.6:3 pct=60 tankpct=60 weak=1 cycle=2/7 "
                        "tag=459" },
                    { 49500, "circle 5 2000 at=member pick=marked inbox=15.4x26.6:3 pct=60 tankpct=60 weak=1 cycle=2/7 "
                        "tag=459" },
                    { 58000, "marker 0 cycle=2/7" },
                    // row 4, Dextren DW1 + DW4 heroic: Risen rising at the six body spots and walking at 3 yd/s to the
                    // guards' corner 7.2 yd from him (2, 3, then 4 at once, 20 s apart); Grave Dust aimed once at a
                    // fresh member, 6 s then 12 s
                    { 2000, "crawl 3 12000 from=26.37:249.7 yd=7.21 bearing=193.5 speed=3 need=1 cycle=3/7 tag=460" },
                    { 2000, "crawl 3 12000 from=25.1:242.4 yd=7.21 bearing=193.5 speed=3 need=1 cycle=3/7 tag=460" },
                    { 6000, "cone 15 2000 angle=60 to=member pick=fresh fix=1 school=shadow pct=50 tankpct=50 weak=1 "
                        "cycle=3/7 tag=461" },
                    { 18000, "cone 15 2000 angle=60 to=member pick=fresh fix=1 school=shadow pct=50 tankpct=50 weak=1 "
                        "cycle=3/7 tag=461" },
                    { 22000, "crawl 3 12000 from=27.59:237.1 yd=7.21 bearing=193.5 speed=3 need=1 cycle=3/7 tag=460" },
                    { 22000, "crawl 3 12000 from=30.94:239.1 yd=7.21 bearing=193.5 speed=3 need=1 cycle=3/7 tag=460" },
                    { 22000, "crawl 3 12000 from=31.96:245.2 yd=7.21 bearing=193.5 speed=3 need=1 cycle=3/7 tag=460" },
                    { 30000, "cone 15 2000 angle=60 to=member pick=fresh fix=1 school=shadow pct=50 tankpct=50 weak=1 "
                        "cycle=3/7 tag=461" },
                    { 42000, "crawl 3 12000 from=29.85:250.3 yd=7.21 bearing=193.5 speed=3 need=1 cycle=3/7 tag=460" },
                    { 42000, "crawl 3 12000 from=26.37:249.7 yd=7.21 bearing=193.5 speed=3 need=1 cycle=3/7 tag=460" },
                    { 42000, "crawl 3 12000 from=25.1:242.4 yd=7.21 bearing=193.5 speed=3 need=1 cycle=3/7 tag=460" },
                    { 42000, "crawl 3 12000 from=27.59:237.1 yd=7.21 bearing=193.5 speed=3 need=1 cycle=3/7 tag=460" },
                    { 42000, "cone 15 2000 angle=60 to=member pick=fresh fix=1 school=shadow pct=50 tankpct=50 weak=1 "
                        "cycle=3/7 tag=461" },
                    { 54000, "cone 15 2000 angle=60 to=member pick=fresh fix=1 school=shadow pct=50 tankpct=50 weak=1 "
                        "cycle=3/7 tag=461" },
                    // row 5, Kam KD1-KD3 heroic: the three trails as persistent 2 yd lanes (a judge for every member,
                    // pct 0), a volley of three sparks every 20 s in 8, 7 and 6 s (the stamper Singed: Marked 1, out of
                    // the next claim; cleared before each volley), two bombs every 3 s, a bomb on trail 2 and on trail
                    // 3 lighting a spark there; every spark's 8 yd keg blast (KD2) lit with it, the run plus 0.5 s
                    { 0, "marker 0 cycle=4/7" },
                    { 0, "line 20.6 1500 width=2 shift=-8.31:0.52 offset=349.2 persist=56000 tick=1000 color=white "
                        "inbox=24x27.6:1.4 pct=0 cycle=4/7 tag=463" },
                    { 0, "line 22.6 1500 width=2 shift=-9.88:-6.44 offset=336.9 persist=56000 tick=1000 color=white "
                        "inbox=24x27.6:1.4 pct=0 cycle=4/7 tag=463" },
                    { 0, "line 18.3 1500 width=2 shift=-5.75:8.27 offset=347.4 persist=56000 tick=1000 color=white "
                        "inbox=24x27.6:1.4 pct=0 cycle=4/7 tag=463" },
                    { 1500, "crawl 2 10000 from=8.33:165.7 yd=12.33 bearing=351.7 speed=2.58 need=1 mark=1 "
                        "aura=205009:0:0 inbox=24x27.6:1.4 cycle=4/7 tag=462" },
                    { 1500, "crawl 2 10000 from=11.79:190.0 yd=14.24 bearing=310.0 speed=2.82 need=1 mark=1 "
                        "aura=205009:0:0 inbox=24x27.6:1.4 cycle=4/7 tag=462" },
                    { 1500, "crawl 2 10000 from=10.07:112.2 yd=15.01 bearing=20.8 speed=2.29 need=1 mark=1 "
                        "aura=205009:0:0 inbox=24x27.6:1.4 cycle=4/7 tag=462" },
                    { 1500, "circle 8 8500 shift=12.2:-1.78 inbox=24x27.6:1.4 school=fire pct=60 tankpct=60 weak=1 "
                        "cycle=4/7 tag=479" },
                    { 1500, "circle 8 8500 shift=9.15:-10.91 inbox=24x27.6:1.4 school=fire pct=60 tankpct=60 weak=1 "
                        "cycle=4/7 tag=479" },
                    { 1500, "circle 8 8500 shift=14.03:5.33 inbox=24x27.6:1.4 school=fire pct=60 tankpct=60 weak=1 "
                        "cycle=4/7 tag=479" },
                    { 3000, "circle 3 1500 at=member pick=fresh repeat=17 every=3000 inbox=24x27.6:1.4 school=fire "
                        "pct=40 tankpct=40 weak=1 cycle=4/7 tag=464" },
                    { 3000, "circle 3 1500 at=member pick=fresh repeat=17 every=3000 inbox=24x27.6:1.4 school=fire "
                        "pct=40 tankpct=40 weak=1 cycle=4/7 tag=464" },
                    { 12000, "circle 3 1500 shift=-1.22:-6.48 inbox=24x27.6:1.4 school=fire pct=40 tankpct=40 weak=1 "
                        "cycle=4/7 tag=464" },
                    { 13500, "crawl 2 6000 from=6.59:259.3 yd=14.24 bearing=310 speed=2.82 need=1 mark=1 "
                        "aura=205009:0:0 inbox=24x27.6:1.4 cycle=4/7 tag=465" },
                    { 13500, "circle 8 4500 shift=9.15:-10.91 inbox=24x27.6:1.4 school=fire pct=60 tankpct=60 weak=1 "
                        "cycle=4/7 tag=479" },
                    { 20500, "marker 0 cycle=4/7" },
                    { 21500, "crawl 2 9000 from=8.33:165.7 yd=12.33 bearing=351.7 speed=2.95 need=1 mark=1 "
                        "aura=205009:0:0 inbox=24x27.6:1.4 cycle=4/7 tag=462" },
                    { 21500, "crawl 2 9000 from=11.79:190.0 yd=14.24 bearing=310.0 speed=3.23 need=1 mark=1 "
                        "aura=205009:0:0 inbox=24x27.6:1.4 cycle=4/7 tag=462" },
                    { 21500, "crawl 2 9000 from=10.07:112.2 yd=15.01 bearing=20.8 speed=2.61 need=1 mark=1 "
                        "aura=205009:0:0 inbox=24x27.6:1.4 cycle=4/7 tag=462" },
                    { 21500, "circle 8 7500 shift=12.2:-1.78 inbox=24x27.6:1.4 school=fire pct=60 tankpct=60 weak=1 "
                        "cycle=4/7 tag=479" },
                    { 21500, "circle 8 7500 shift=9.15:-10.91 inbox=24x27.6:1.4 school=fire pct=60 tankpct=60 weak=1 "
                        "cycle=4/7 tag=479" },
                    { 21500, "circle 8 7500 shift=14.03:5.33 inbox=24x27.6:1.4 school=fire pct=60 tankpct=60 weak=1 "
                        "cycle=4/7 tag=479" },
                    { 32000, "circle 3 1500 shift=5.11:7.33 inbox=24x27.6:1.4 school=fire pct=40 tankpct=40 weak=1 "
                        "cycle=4/7 tag=464" },
                    { 33500, "crawl 2 6000 from=8.94:55.1 yd=15.01 bearing=20.8 speed=2.28 need=1 mark=1 "
                        "aura=205009:0:0 inbox=24x27.6:1.4 cycle=4/7 tag=465" },
                    { 33500, "circle 8 4500 shift=14.03:5.33 inbox=24x27.6:1.4 school=fire pct=60 tankpct=60 weak=1 "
                        "cycle=4/7 tag=479" },
                    { 40500, "marker 0 cycle=4/7" },
                    { 41500, "crawl 2 8000 from=8.33:165.7 yd=12.33 bearing=351.7 speed=3.44 need=1 mark=1 "
                        "aura=205009:0:0 inbox=24x27.6:1.4 cycle=4/7 tag=462" },
                    { 41500, "crawl 2 8000 from=11.79:190.0 yd=14.24 bearing=310.0 speed=3.76 need=1 mark=1 "
                        "aura=205009:0:0 inbox=24x27.6:1.4 cycle=4/7 tag=462" },
                    { 41500, "crawl 2 8000 from=10.07:112.2 yd=15.01 bearing=20.8 speed=3.05 need=1 mark=1 "
                        "aura=205009:0:0 inbox=24x27.6:1.4 cycle=4/7 tag=462" },
                    { 41500, "circle 8 6500 shift=12.2:-1.78 inbox=24x27.6:1.4 school=fire pct=60 tankpct=60 weak=1 "
                        "cycle=4/7 tag=479" },
                    { 41500, "circle 8 6500 shift=9.15:-10.91 inbox=24x27.6:1.4 school=fire pct=60 tankpct=60 weak=1 "
                        "cycle=4/7 tag=479" },
                    { 41500, "circle 8 6500 shift=14.03:5.33 inbox=24x27.6:1.4 school=fire pct=60 tankpct=60 weak=1 "
                        "cycle=4/7 tag=479" },
                    // row 6, Hamhock HH1 + HH3: a persistent 8 yd Spread, two gold catches 10 yd off the group (the
                    // catcher Winded: Marked 1, out of the next) and a body beside the second; then heroic: Static as
                    // Marked 1, 2 and 4 stacks, the Spread per player (8 + 1.2 a stack), two catches and one then two
                    // bodies 12 s apart
                    { 0, "marker 0 cycle=5/7" },
                    { 0, "spread 8 2000 persist=26000 tick=1000 inside=15.5 school=nature pct=0 cycle=5/7 tag=468" },
                    { 4000, "soak 3 3500 need=1 at=group away=10 color=yellow mark=1 aura=205009:0:0 inside=15.5 "
                        "cycle=5/7 tag=466" },
                    { 16000, "soak 3 3500 need=1 at=group away=10 color=yellow mark=1 aura=205009:0:0 inside=15.5 "
                        "cycle=5/7 tag=466" },
                    { 16000, "circle 6 3500 at=group away=10 inside=15.5 pct=60 tankpct=60 weak=1 cycle=5/7 tag=467" },
                    { 28000, "marker 0 cycle=5/7" },
                    { 29000, "marker 2 pick=unmarked cycle=5/7" },
                    { 29000, "marker 4 pick=unmarked cycle=5/7" },
                    { 29000, "marker 1 pick=unmarked cycle=5/7" },
                    { 30000, "spread 8 2000 perstack=205009:1.2 persist=27000 tick=1000 inside=15.5 school=nature "
                        "pct=0 cycle=5/7 tag=469" },
                    { 34000, "soak 3 3500 need=1 at=group away=10 color=yellow inside=15.5 cycle=5/7 tag=466" },
                    { 34000, "soak 3 3500 need=1 at=group away=10 color=yellow inside=15.5 cycle=5/7 tag=466" },
                    { 34000, "circle 6 3500 at=group away=10 inside=15.5 pct=60 tankpct=60 weak=1 cycle=5/7 tag=467" },
                    { 46000, "soak 3 3500 need=1 at=group away=10 color=yellow inside=15.5 cycle=5/7 tag=466" },
                    { 46000, "soak 3 3500 need=1 at=group away=10 color=yellow inside=15.5 cycle=5/7 tag=466" },
                    { 46000, "circle 6 3500 at=group away=10 inside=15.5 pct=60 tankpct=60 weak=1 cycle=5/7 tag=467" },
                    { 46000, "circle 6 3500 at=group away=10 inside=15.5 pct=60 tankpct=60 weak=1 cycle=5/7 tag=467" },
                    { 59500, "marker 0 cycle=5/7" },
                    // row 7, Bazil BT2-BT4 + BT6 heroic in Hamhock's hall: smoke at his feet every 15 s that never
                    // fades, the stand-in following its tank (the drag-out) and judged in a cloud, a dash into the
                    // newest cloud twice, marks 2, 3, then 4 at 1.5 s steps, the 90 degree Flurry
                    { 0, "chase 12 58000 home=1 cycle=6/7" },
                    { 0, "saturated 1000 58000 cycle=6/7 tag=471" },
                    { 5000, "circle 5 1500 at=target persist=53000 tick=2000 inside=15.5 school=nature pct=20 "
                        "tankpct=20 cycle=6/7 tag=470" },
                    { 12000, "circle 4 2000 at=member pick=fresh repeat=2 every=1500 inside=15.5 pct=60 tankpct=60 "
                        "weak=1 cycle=6/7 tag=472" },
                    { 15000, "frontal 8 1500 angle=90 persist=3000 tick=500 inside=15.5 pct=15 tankpct=15 cycle=6/7 "
                        "tag=473" },
                    { 20000, "circle 5 1500 at=target persist=38000 tick=2000 inside=15.5 school=nature pct=20 "
                        "tankpct=20 cycle=6/7 tag=470" },
                    { 22000, "blink 0 0 at=prev cycle=6/7" },
                    { 28000, "circle 4 2000 at=member pick=fresh repeat=3 every=1500 inside=15.5 pct=60 tankpct=60 "
                        "weak=1 cycle=6/7 tag=472" },
                    { 35000, "circle 5 1500 at=target persist=23000 tick=2000 inside=15.5 school=nature pct=20 "
                        "tankpct=20 cycle=6/7 tag=470" },
                    { 37000, "blink 0 0 at=prev cycle=6/7" },
                    { 40000, "frontal 8 1500 angle=90 persist=3000 tick=500 inside=15.5 pct=15 tankpct=15 cycle=6/7 "
                        "tag=473" },
                    { 43000, "circle 4 2000 at=member pick=fresh repeat=4 every=1500 inside=15.5 pct=60 tankpct=60 "
                        "weak=1 cycle=6/7 tag=472" },
                    { 50000, "circle 5 1500 at=target persist=8000 tick=2000 inside=15.5 school=nature pct=20 "
                        "tankpct=20 cycle=6/7 tag=470" },
                    { 55000, "frontal 8 1500 angle=90 persist=3000 tick=500 inside=15.5 pct=15 tankpct=15 cycle=6/7 "
                        "tag=473" },
                }, 7 },     // seven cycles a run (420 s): the sweep runs stockade-shapes:7 --duration 420
            // Stormwind Stockade G1 (§3.9 row 8): the Lights Out steps of the program drill `stockade-duels`
            // (MechanicDescriptorDrills.h), which adds the stream, the Drill Copies and the frontal protect list around
            // them and runs one cycle (`:1`).
            { "stockade-lights", "row 8's lanterns and Flurry for the program's Drill Copies", 30000, false, {
                    // HM8 Lights Out: one lantern a player, four non-tanks on points of a 10 yd ring (the ring's four
                    // diagonals), the tank's 3 yd ahead of the stand-in, held 26 s; the Flurry twice (the frontal
                    // protect list spares the program's Drill Copies; pct 0: a program drill on the Descriptor
                    // Training Dummy deals no drill damage, drill_plan_test)
                    { 0, "stack 5 1500 anchor=point shift=7.07:7.07 only=member pick=other persist=26000 tick=1000 "
                        "color=yellow inside=15.5 tag=474" },
                    { 0, "stack 5 1500 anchor=point shift=-7.07:7.07 only=member pick=other persist=26000 tick=1000 "
                        "color=yellow inside=15.5 tag=474" },
                    { 0, "stack 5 1500 anchor=point shift=-7.07:-7.07 only=member pick=other persist=26000 tick=1000 "
                        "color=yellow inside=15.5 tag=474" },
                    { 0, "stack 5 1500 anchor=point shift=7.07:-7.07 only=member pick=other persist=26000 tick=1000 "
                        "color=yellow inside=15.5 tag=474" },
                    { 0, "stack 5 1500 anchor=point shift=3:0 only=member pick=tank persist=26000 tick=1000 "
                        "color=yellow inside=15.5 tag=474" },
                    { 6000, "frontal 8 1500 angle=90 persist=3000 tick=500 inside=15.5 pct=0 tag=475" },
                    { 16000, "frontal 8 1500 angle=90 persist=3000 tick=500 inside=15.5 pct=0 tag=475" },
                } },
            // Dire Maul build §3.9 rows 1-4 (WP G1-E): see kDmeTagPool above. Five 60 s cycles: Zevrim, Hydrospawn,
            // Lethtendris, then Alzzin's hard mode twice.
            { "dire-maul-east-shapes", "Zevrim's growing pools and the tank's parked root lanes with walls, "
                "Hydrospawn's 2-seat spouts then one-seat wave sets rising as the last erupts with riders in the air, "
                "Lethtendris parked 15 yd off the Web with a ranged Spread, eight tendrils with chained runs, a Dream "
                "by most stacks, a Meteor by fewest, Thorn Blades between a held pair and Bonds", 60000,
                false, {
                    // row 1, Zevrim ZT1-ZT3, ZT5 heroic (F18): four Sacrifices 12.5 s apart, the stand-in chasing its
                    // tank between them and going home (the altar, its start) at each; each Sacrifice's pool 10-18 yd
                    // off the altar growing 4, 5.5, 7 yd (at=prev) and staying; Roots at 16 s and 41 s: a lane through
                    // the tank (Park + ParkClear) and one through a non-tank, each leaving a Bloodroot wall as its 3 s
                    // root would end; `saturated` judges him fed
                    { 0, "chase 25 9750 home=1 cycle=0/5" },
                    { 10000, "circle 4 2000 away=14 persist=1900 tick=1000 school=shadow pct=25 tankpct=25 "
                        "cycle=0/5 tag=480" },
                    { 12000, "chase 25 10250 home=1 cycle=0/5" },
                    { 12000, "saturated 1000 47000 tag=484 cycle=0/5" },
                    { 13000, "circle 5.5 1000 at=prev persist=1900 tick=1000 school=shadow pct=25 tankpct=25 "
                        "cycle=0/5 tag=480" },
                    { 15000, "circle 7 1000 at=prev persist=43500 tick=1000 school=shadow pct=25 tankpct=25 "
                        "cycle=0/5 tag=480" },
                    { 16000, "line 40 2000 width=3 to=member pick=tank fix=1 park=1 parkclear=1 school=nature "
                        "pct=60 tankpct=60 cycle=0/5 tag=482" },
                    { 16000, "line 40 5000 width=3 to=member pick=same fix=1 persist=38000 tick=1000 school=nature "
                        "pct=30 tankpct=30 cycle=0/5 tag=483" },
                    { 16000, "line 40 2000 width=3 to=member pick=nontank fix=1 school=nature pct=60 tankpct=60 "
                        "cycle=0/5 tag=481" },
                    { 16000, "line 40 5000 width=3 to=member pick=same fix=1 persist=38000 tick=1000 school=nature "
                        "pct=30 tankpct=30 cycle=0/5 tag=483" },
                    { 22500, "circle 4 2000 away=10 persist=1900 tick=1000 school=shadow pct=25 tankpct=25 "
                        "cycle=0/5 tag=480" },
                    { 24500, "chase 25 10250 home=1 cycle=0/5" },
                    { 25500, "circle 5.5 1000 at=prev persist=1900 tick=1000 school=shadow pct=25 tankpct=25 "
                        "cycle=0/5 tag=480" },
                    { 27500, "circle 7 1000 at=prev persist=31000 tick=1000 school=shadow pct=25 tankpct=25 "
                        "cycle=0/5 tag=480" },
                    { 35000, "circle 4 2000 away=18 persist=1900 tick=1000 school=shadow pct=25 tankpct=25 "
                        "cycle=0/5 tag=480" },
                    { 37000, "chase 25 10250 home=1 cycle=0/5" },
                    { 38000, "circle 5.5 1000 at=prev persist=1900 tick=1000 school=shadow pct=25 tankpct=25 "
                        "cycle=0/5 tag=480" },
                    { 40000, "circle 7 1000 at=prev persist=18500 tick=1000 school=shadow pct=25 tankpct=25 "
                        "cycle=0/5 tag=480" },
                    { 41000, "line 40 2000 width=3 to=member pick=tank fix=1 park=1 parkclear=1 school=nature "
                        "pct=60 tankpct=60 cycle=0/5 tag=482" },
                    { 41000, "line 40 5000 width=3 to=member pick=same fix=1 persist=13000 tick=1000 school=nature "
                        "pct=30 tankpct=30 cycle=0/5 tag=483" },
                    { 41000, "line 40 2000 width=3 to=member pick=nontank fix=1 school=nature pct=60 tankpct=60 "
                        "cycle=0/5 tag=481" },
                    { 41000, "line 40 5000 width=3 to=member pick=same fix=1 persist=13000 tick=1000 school=nature "
                        "pct=30 tankpct=30 cycle=0/5 tag=483" },
                    { 47500, "circle 4 2000 away=12 persist=1900 tick=1000 school=shadow pct=25 tankpct=25 "
                        "cycle=0/5 tag=480" },
                    { 49500, "chase 25 9500 home=1 cycle=0/5" },
                    { 50500, "circle 5.5 1000 at=prev persist=1900 tick=1000 school=shadow pct=25 tankpct=25 "
                        "cycle=0/5 tag=480" },
                    { 52500, "circle 7 1000 at=prev persist=6000 tick=1000 school=shadow pct=25 tankpct=25 "
                        "cycle=0/5 tag=480" },
                    // row 2, Hydrospawn HS1-HS3, HS5: a normal flood (spouts asking 2, 2, 1), then a two-wave and a
                    // three-wave heroic flood (five one-seat spouts a set on a 10 yd ring, turned 36 degrees a set; a
                    // filled spout marks its riders, the wave hits the unmarked, the riders hold still 2 s and land
                    // unmarked); geysers, Riptide
                    { 2000, "soak 4 4500 need=2 shift=12:0 oneclaim=1 mark=1 cycle=1/5 tag=486" },
                    { 2000, "soak 4 4500 need=2 shift=-6:10.39 oneclaim=1 mark=1 cycle=1/5 tag=486" },
                    { 2000, "soak 4 4500 need=1 shift=-6:-10.39 oneclaim=1 mark=1 cycle=1/5 tag=486" },
                    { 3000, "circle 5 2000 at=member pick=any school=frost pct=50 tankpct=50 cycle=1/5 tag=488" },
                    { 3000, "circle 5 2000 at=member pick=other school=frost pct=50 tankpct=50 cycle=1/5 tag=488" },
                    { 6500, "circle 60 500 tele=0 aura=205009:0:0 school=frost pct=75 tankpct=75 cycle=1/5 tag=487" },
                    { 6600, "holdstill 2 100 aura=205009:1 cycle=1/5 tag=492" },
                    { 8700, "marker 0 cycle=1/5" },
                    { 12000, "circle 10 2000 school=frost pct=70 tankpct=70 cycle=1/5 tag=489" },
                    { 15000, "soak 4 4500 need=1 shift=10:0 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 15000, "soak 4 4500 need=1 shift=3.09:9.51 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 15000, "soak 4 4500 need=1 shift=-8.09:5.88 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 15000, "soak 4 4500 need=1 shift=-8.09:-5.88 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 15000, "soak 4 4500 need=1 shift=3.09:-9.51 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 16000, "circle 5 2000 at=member pick=any school=frost pct=70 tankpct=70 cycle=1/5 tag=488" },
                    { 16000, "circle 5 2000 at=member pick=other school=frost pct=70 tankpct=70 cycle=1/5 tag=488" },
                    { 19500, "circle 60 500 tele=0 aura=205009:0:0 school=frost pct=75 tankpct=75 cycle=1/5 tag=491" },
                    { 19600, "holdstill 2 100 aura=205009:1 cycle=1/5 tag=492" },
                    { 20000, "soak 4 3500 need=1 shift=8.09:5.88 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 20000, "soak 4 3500 need=1 shift=-3.09:9.51 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 20000, "soak 4 3500 need=1 shift=-10:0 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 20000, "soak 4 3500 need=1 shift=-3.09:-9.51 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 20000, "soak 4 3500 need=1 shift=8.09:-5.88 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 21700, "marker 0 cycle=1/5" },
                    { 23500, "circle 60 500 tele=0 aura=205009:0:0 school=frost pct=75 tankpct=75 cycle=1/5 tag=491" },
                    { 23600, "holdstill 2 100 aura=205009:1 cycle=1/5 tag=492" },
                    { 25700, "marker 0 cycle=1/5" },
                    { 28000, "circle 10 2000 school=frost pct=70 tankpct=70 cycle=1/5 tag=489" },
                    { 28000, "circle 5 2000 at=member pick=any school=frost pct=70 tankpct=70 cycle=1/5 tag=488" },
                    { 28000, "circle 5 2000 at=member pick=other school=frost pct=70 tankpct=70 cycle=1/5 tag=488" },
                    { 33000, "soak 4 4500 need=1 shift=10:0 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 33000, "soak 4 4500 need=1 shift=3.09:9.51 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 33000, "soak 4 4500 need=1 shift=-8.09:5.88 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 33000, "soak 4 4500 need=1 shift=-8.09:-5.88 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 33000, "soak 4 4500 need=1 shift=3.09:-9.51 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 37500, "circle 60 500 tele=0 aura=205009:0:0 school=frost pct=75 tankpct=75 cycle=1/5 tag=491" },
                    { 37600, "holdstill 2 100 aura=205009:1 cycle=1/5 tag=492" },
                    { 38000, "soak 4 3500 need=1 shift=8.09:5.88 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 38000, "soak 4 3500 need=1 shift=-3.09:9.51 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 38000, "soak 4 3500 need=1 shift=-10:0 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 38000, "soak 4 3500 need=1 shift=-3.09:-9.51 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 38000, "soak 4 3500 need=1 shift=8.09:-5.88 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 39700, "marker 0 cycle=1/5" },
                    { 40000, "circle 5 2000 at=member pick=any school=frost pct=70 tankpct=70 cycle=1/5 tag=488" },
                    { 40000, "circle 5 2000 at=member pick=other school=frost pct=70 tankpct=70 cycle=1/5 tag=488" },
                    { 41500, "circle 60 500 tele=0 aura=205009:0:0 school=frost pct=75 tankpct=75 cycle=1/5 tag=491" },
                    { 41600, "holdstill 2 100 aura=205009:1 cycle=1/5 tag=492" },
                    { 42000, "soak 4 3500 need=1 shift=10:0 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 42000, "soak 4 3500 need=1 shift=3.09:9.51 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 42000, "soak 4 3500 need=1 shift=-8.09:5.88 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 42000, "soak 4 3500 need=1 shift=-8.09:-5.88 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 42000, "soak 4 3500 need=1 shift=3.09:-9.51 oneclaim=1 mark=1 cycle=1/5 tag=490" },
                    { 43700, "marker 0 cycle=1/5" },
                    { 45500, "circle 60 500 tele=0 aura=205009:0:0 school=frost pct=75 tankpct=75 cycle=1/5 tag=491" },
                    { 45600, "holdstill 2 100 aura=205009:1 cycle=1/5 tag=492" },
                    { 47700, "marker 0 cycle=1/5" },
                    { 50000, "circle 10 2000 school=frost pct=70 tankpct=70 cycle=1/5 tag=489" },
                    { 52000, "circle 5 2000 at=member pick=any school=frost pct=70 tankpct=70 cycle=1/5 tag=488" },
                    { 52000, "circle 5 2000 at=member pick=other school=frost pct=70 tankpct=70 cycle=1/5 tag=488" },
                    // row 3, Lethtendris LT3, LT6, the tank spot: the Web 10 yd behind her start; the Park donut 15-40
                    // yd round it (nobody eligible: the tank's parking target), `saturated` on the 15 yd circle round
                    // it (nobody eligible), the 10 yd ranged Spread (a judge), Blast Wave at the Web every 12 s; the
                    // kill order is `dire-maul-pimgib`
                    { 0, "chase 30 58000 home=1 cycle=2/5" },
                    { 0, "donut 40 1000 inner=15 shift=-10:0 park=1 aura=205009:9:9 tele=0 persist=57000 tick=1000 "
                        "pct=0 cycle=2/5 tag=496" },
                    { 0, "circle 15 1000 shift=-10:0 aura=205009:9:9 tele=0 persist=57000 tick=1000 pct=0 cycle=2/5 "
                        "tag=495" },
                    { 2000, "spread 10 2000 role=rangedheal persist=54000 tick=1000 pct=0 cycle=2/5 tag=493" },
                    { 6000, "saturated 1000 52000 tag=495 cycle=2/5" },
                    { 10000, "circle 10 2000 shift=-10:0 school=fire pct=70 tankpct=70 cycle=2/5 tag=494" },
                    { 22000, "circle 10 2000 shift=-10:0 school=fire pct=70 tankpct=70 cycle=2/5 tag=494" },
                    { 34000, "circle 10 2000 shift=-10:0 school=fire pct=70 tankpct=70 cycle=2/5 tag=494" },
                    { 46000, "circle 10 2000 shift=-10:0 school=fire pct=70 tankpct=70 cycle=2/5 tag=494" },
                    // row 4 (reported), Alzzin hard mode AZ2, AZ6, AZ15, AZ18: tendrils from the Vine (15 yd behind his
                    // start) toward fresh members, 2 + 2 + 4 = 8 that stay; Run the Vine along all eight, 1.5 s apart,
                    // 10 yd past each tip; Corruption as Marked 1-5, the Dream (3 seats, most first) and a Fel Meteor
                    // (3 bodies, fewest first)
                    { 0, "chase 25 55000 home=1 cycle=3/5" },
                    { 0, "line 40 2000 width=3 shift=-15:0 to=member pick=fresh fix=1 persist=53000 tick=1000 "
                        "school=nature pct=30 tankpct=30 cycle=3/5 tag=498" },
                    { 0, "line 40 2000 width=3 shift=-15:0 to=member pick=fresh fix=1 persist=53000 tick=1000 "
                        "school=nature pct=30 tankpct=30 cycle=3/5 tag=498" },
                    { 10000, "line 40 2000 width=3 shift=-15:0 to=member pick=fresh fix=1 persist=43000 tick=1000 "
                        "school=nature pct=30 tankpct=30 cycle=3/5 tag=498" },
                    { 10000, "line 40 2000 width=3 shift=-15:0 to=member pick=fresh fix=1 persist=43000 tick=1000 "
                        "school=nature pct=30 tankpct=30 cycle=3/5 tag=498" },
                    { 20000, "line 40 2000 width=3 shift=-15:0 to=member pick=fresh fix=1 persist=33000 tick=1000 "
                        "school=nature pct=30 tankpct=30 cycle=3/5 tag=498" },
                    { 20000, "line 40 2000 width=3 shift=-15:0 to=member pick=fresh fix=1 persist=33000 tick=1000 "
                        "school=nature pct=30 tankpct=30 cycle=3/5 tag=498" },
                    { 20000, "line 40 2000 width=3 shift=-15:0 to=member pick=fresh fix=1 persist=33000 tick=1000 "
                        "school=nature pct=30 tankpct=30 cycle=3/5 tag=498" },
                    { 20000, "line 40 2000 width=3 shift=-15:0 to=member pick=fresh fix=1 persist=33000 tick=1000 "
                        "school=nature pct=30 tankpct=30 cycle=3/5 tag=498" },
                    { 25000, "line 50 1500 width=3 shift=-15:0 to=last:0 school=physical pct=90 tankpct=90 "
                        "cycle=3/5 tag=499" },
                    { 26500, "line 50 1500 width=3 shift=-15:0 to=last:1 school=physical pct=90 tankpct=90 "
                        "cycle=3/5 tag=499" },
                    { 28000, "line 50 1500 width=3 shift=-15:0 to=last:2 school=physical pct=90 tankpct=90 "
                        "cycle=3/5 tag=499" },
                    { 29500, "line 50 1500 width=3 shift=-15:0 to=last:3 school=physical pct=90 tankpct=90 "
                        "cycle=3/5 tag=499" },
                    { 31000, "line 50 1500 width=3 shift=-15:0 to=last:4 school=physical pct=90 tankpct=90 "
                        "cycle=3/5 tag=499" },
                    { 32500, "line 50 1500 width=3 shift=-15:0 to=last:5 school=physical pct=90 tankpct=90 "
                        "cycle=3/5 tag=499" },
                    { 34000, "line 50 1500 width=3 shift=-15:0 to=last:6 school=physical pct=90 tankpct=90 "
                        "cycle=3/5 tag=499" },
                    { 35500, "line 50 1500 width=3 shift=-15:0 to=last:7 school=physical pct=90 tankpct=90 "
                        "cycle=3/5 tag=499" },
                    { 39000, "marker 0 cycle=3/5" },
                    { 39000, "marker 1 pick=unmarked cycle=3/5" },
                    { 39000, "marker 2 pick=unmarked cycle=3/5" },
                    { 39000, "marker 3 pick=unmarked cycle=3/5" },
                    { 39000, "marker 4 pick=unmarked cycle=3/5" },
                    { 39000, "marker 5 pick=unmarked cycle=3/5" },
                    { 40000, "soak 6 5000 need=3 order=205009:desc shift=0:14 cycle=3/5 tag=500" },
                    { 46000, "soak 8 4000 need=3 order=205009:asc at=member pick=any cycle=3/5 tag=501" },
                    { 52000, "marker 0 cycle=3/5" },
                    // row 4 (reported), Alzzin hard mode AZ16, AZ17: two tendrils; Thorn Blades twice (a pair Marked 1
                    // and 2 holds still 3 s, then a hidden decoy line ends on the first and the 3 yd blades run from
                    // there through the second and 10 yd past it, 1.5 s); Bonds twice (the tank anchoring Marked 2,
                    // then a random pair)
                    { 0, "chase 25 55000 home=1 cycle=4/5" },
                    { 0, "line 40 2000 width=3 shift=-15:0 to=member pick=fresh fix=1 persist=53000 tick=1000 "
                        "school=nature pct=30 tankpct=30 cycle=4/5 tag=498" },
                    { 0, "line 40 2000 width=3 shift=-15:0 to=member pick=fresh fix=1 persist=53000 tick=1000 "
                        "school=nature pct=30 tankpct=30 cycle=4/5 tag=498" },
                    { 5000, "marker 0 cycle=4/5" },
                    { 5000, "marker 1 pick=unmarked cycle=4/5" },
                    { 5000, "marker 2 pick=unmarked cycle=4/5" },
                    { 5000, "holdstill 3 100 aura=205009:1:2 cycle=4/5 tag=502" },
                    { 8000, "line 1 1500 to=member pick=marked:1 reach=1 decoy=1 tele=0 cycle=4/5 tag=503" },
                    { 8000, "line 1 1500 width=3 at=last to=member pick=marked:2 reach=1 past=10 school=physical "
                        "pct=90 tankpct=90 cycle=4/5 tag=503" },
                    { 10000, "marker 0 cycle=4/5" },
                    { 15000, "marker 1 pick=tank cycle=4/5" },
                    { 15000, "marker 2 pick=unmarked cycle=4/5" },
                    { 15000, "stack 5 3000 anchor=member pick=marked:1 aura=205009:2:2 persist=7000 tick=1000 "
                        "cycle=4/5 tag=504" },
                    { 26000, "marker 0 cycle=4/5" },
                    { 30000, "marker 0 cycle=4/5" },
                    { 30000, "marker 1 pick=unmarked cycle=4/5" },
                    { 30000, "marker 2 pick=unmarked cycle=4/5" },
                    { 30000, "holdstill 3 100 aura=205009:1:2 cycle=4/5 tag=502" },
                    { 33000, "line 1 1500 to=member pick=marked:1 reach=1 decoy=1 tele=0 cycle=4/5 tag=503" },
                    { 33000, "line 1 1500 width=3 at=last to=member pick=marked:2 reach=1 past=10 school=physical "
                        "pct=90 tankpct=90 cycle=4/5 tag=503" },
                    { 35000, "marker 0 cycle=4/5" },
                    { 40000, "marker 1 pick=unmarked cycle=4/5" },
                    { 40000, "marker 2 pick=unmarked cycle=4/5" },
                    { 40000, "stack 5 3000 anchor=member pick=marked:1 aura=205009:2:2 persist=7000 tick=1000 "
                        "cycle=4/5 tag=504" },
                    { 51000, "marker 0 cycle=4/5" },
                }, 5 },     // five cycles a run (300 s): the sweep runs dire-maul-east-shapes:5 --duration 300
            // Dire Maul build §3.9 rows 5-9 (WP G1-W): see kDmwTagBedPark above. Five 60 s cycles: Tendris, Illyanna
            // and Ferra, Kalendris, the Prince, then Immol'thar's hard mode.
            { "dire-maul-west-shapes", "Tendris parked on each new bed until his Trample with eight one-seat seeds "
                "the tank never takes, Illyanna's traps, lanes and volleys then Ferra's charges, Kalendris's Pain "
                "spreading and its carriers walking to him, the Prince's one-seat streams nobody Overcharged takes "
                "with Counterspell windows, and Immol'thar's forge job at a named pylon under a Portal", 60000, false, {
                    // row 5, Tendris TW1, TW2, TW4-TW6 heroic (F39, F40): the stand-in chases its tank; four beds,
                    // each a Park circle nobody is eligible for until his next Trample starts casting; Trample on
                    // him every 14 s from 10 s; Entangle under two fresh members every 15 s; the Protector's Trample
                    // on the first bed every 10 s from 25 s; eight one-seat seeds 16 yd round him as the first
                    // Trample lands (two sets of four), four at the third, each held 2 s, never the tank
                    { 0, "chase 25 58000 home=1 cycle=0/5" },
                    { 0, "circle 6 2000 shift=0:18 park=1 aura=205009:9:9 tele=0 persist=8000 tick=1000 pct=0 "
                        "cycle=0/5 tag=510" },
                    { 10000, "circle 12 3000 anchor=target school=physical pct=90 tankpct=90 cycle=0/5 tag=511" },
                    { 10000, "circle 4 2000 at=member pick=fresh school=nature pct=70 tankpct=70 cycle=0/5 tag=512" },
                    { 10000, "circle 4 2000 at=member pick=fresh school=nature pct=70 tankpct=70 cycle=0/5 tag=512" },
                    { 13000, "soak 2 5000 at=target shift=16:0 need=1 role=nontank oneclaim=1 persist=2000 tick=1000 "
                        "cycle=0/5 tag=514" },
                    { 13000, "soak 2 5000 at=target shift=0:16 need=1 role=nontank oneclaim=1 persist=2000 tick=1000 "
                        "cycle=0/5 tag=514" },
                    { 13000, "soak 2 5000 at=target shift=-16:0 need=1 role=nontank oneclaim=1 persist=2000 "
                        "tick=1000 cycle=0/5 tag=514" },
                    { 13000, "soak 2 5000 at=target shift=0:-16 need=1 role=nontank oneclaim=1 persist=2000 "
                        "tick=1000 cycle=0/5 tag=514" },
                    { 13000, "soak 2 9000 at=target shift=11.31:11.31 need=1 role=nontank oneclaim=1 persist=2000 "
                        "tick=1000 cycle=0/5 tag=514" },
                    { 13000, "soak 2 9000 at=target shift=-11.31:11.31 need=1 role=nontank oneclaim=1 persist=2000 "
                        "tick=1000 cycle=0/5 tag=514" },
                    { 13000, "soak 2 9000 at=target shift=-11.31:-11.31 need=1 role=nontank oneclaim=1 persist=2000 "
                        "tick=1000 cycle=0/5 tag=514" },
                    { 13000, "soak 2 9000 at=target shift=11.31:-11.31 need=1 role=nontank oneclaim=1 persist=2000 "
                        "tick=1000 cycle=0/5 tag=514" },
                    { 15000, "circle 6 2000 shift=-15:12 park=1 aura=205009:9:9 tele=0 persist=7000 tick=1000 pct=0 "
                        "cycle=0/5 tag=510" },
                    { 24000, "circle 12 3000 anchor=target school=physical pct=90 tankpct=90 cycle=0/5 tag=511" },
                    { 25000, "circle 8 2000 shift=0:18 school=physical pct=60 tankpct=60 cycle=0/5 tag=513" },
                    { 25000, "circle 4 2000 at=member pick=fresh school=nature pct=70 tankpct=70 cycle=0/5 tag=512" },
                    { 25000, "circle 4 2000 at=member pick=fresh school=nature pct=70 tankpct=70 cycle=0/5 tag=512" },
                    { 30000, "circle 6 2000 shift=16:-14 park=1 aura=205009:9:9 tele=0 persist=6000 tick=1000 pct=0 "
                        "cycle=0/5 tag=510" },
                    { 35000, "circle 8 2000 shift=0:18 school=physical pct=60 tankpct=60 cycle=0/5 tag=513" },
                    { 38000, "circle 12 3000 anchor=target school=physical pct=90 tankpct=90 cycle=0/5 tag=511" },
                    { 40000, "circle 4 2000 at=member pick=fresh school=nature pct=70 tankpct=70 cycle=0/5 tag=512" },
                    { 40000, "circle 4 2000 at=member pick=fresh school=nature pct=70 tankpct=70 cycle=0/5 tag=512" },
                    { 41000, "soak 2 5000 at=target shift=16:0 need=1 role=nontank oneclaim=1 persist=2000 tick=1000 "
                        "cycle=0/5 tag=514" },
                    { 41000, "soak 2 5000 at=target shift=0:16 need=1 role=nontank oneclaim=1 persist=2000 tick=1000 "
                        "cycle=0/5 tag=514" },
                    { 41000, "soak 2 5000 at=target shift=-16:0 need=1 role=nontank oneclaim=1 persist=2000 "
                        "tick=1000 cycle=0/5 tag=514" },
                    { 41000, "soak 2 5000 at=target shift=0:-16 need=1 role=nontank oneclaim=1 persist=2000 "
                        "tick=1000 cycle=0/5 tag=514" },
                    { 45000, "circle 6 2000 shift=-20:-8 park=1 aura=205009:9:9 tele=0 persist=5000 tick=1000 pct=0 "
                        "cycle=0/5 tag=510" },
                    { 45000, "circle 8 2000 shift=0:18 school=physical pct=60 tankpct=60 cycle=0/5 tag=513" },
                    { 52000, "circle 12 3000 anchor=target school=physical pct=90 tankpct=90 cycle=0/5 tag=511" },
                    { 55000, "circle 8 2000 shift=0:18 school=physical pct=60 tankpct=60 cycle=0/5 tag=513" },
                    { 55000, "circle 4 2000 at=member pick=fresh school=nature pct=70 tankpct=70 cycle=0/5 tag=512" },
                    { 55000, "circle 4 2000 at=member pick=fresh school=nature pct=70 tankpct=70 cycle=0/5 tag=512" },
                    // row 6's shapes, Illyanna IR1, IR5, IR7, IR10 heroic: the stand-in is Ferra, chasing her tank;
                    // a thrown trap every 6 s (a 3 yd mine 6 yd off a random member, armed 2 s, gone by 58 s); Sic
                    // 'Em at 12 s and 28 s; Volley at 15 s and 35 s; Illyanna dies at 36 s: Ferra charges any member
                    // (her tank too) every 8 s. The kill order is `dire-maul-die-together`
                    { 0, "chase 25 58000 home=1 cycle=1/5" },
                    { 4000, "mine 3 2000 at=member pick=any away=6 life=52000 school=fire pct=70 tankpct=70 cycle=1/5 "
                        "tag=520" },
                    { 10000, "mine 3 2000 at=member pick=any away=6 life=46000 school=fire pct=70 tankpct=70 "
                        "cycle=1/5 tag=520" },
                    { 12000, "line 1 2500 width=4 at=target to=member pick=nontank reach=1 past=5 "
                        "school=physical pct=90 tankpct=90 cycle=1/5 tag=521" },
                    { 15000, "circle 8 2000 at=member pick=any persist=6000 tick=1000 school=arcane pct=30 tankpct=30 "
                        "cycle=1/5 tag=522" },
                    { 16000, "mine 3 2000 at=member pick=any away=6 life=40000 school=fire pct=70 tankpct=70 "
                        "cycle=1/5 tag=520" },
                    { 22000, "mine 3 2000 at=member pick=any away=6 life=34000 school=fire pct=70 tankpct=70 "
                        "cycle=1/5 tag=520" },
                    { 28000, "mine 3 2000 at=member pick=any away=6 life=28000 school=fire pct=70 tankpct=70 "
                        "cycle=1/5 tag=520" },
                    { 28000, "line 1 2500 width=4 at=target to=member pick=nontank reach=1 past=5 "
                        "school=physical pct=90 tankpct=90 cycle=1/5 tag=521" },
                    { 34000, "mine 3 2000 at=member pick=any away=6 life=22000 school=fire pct=70 tankpct=70 "
                        "cycle=1/5 tag=520" },
                    { 35000, "circle 8 2000 at=member pick=any persist=6000 tick=1000 school=arcane pct=30 tankpct=30 "
                        "cycle=1/5 tag=522" },
                    { 38000, "line 1 1500 width=4 at=target to=member pick=any reach=1 past=5 school=physical "
                        "pct=70 tankpct=70 cycle=1/5 tag=523" },
                    { 46000, "line 1 1500 width=4 at=target to=member pick=any reach=1 past=5 school=physical "
                        "pct=70 tankpct=70 cycle=1/5 tag=523" },
                    { 54000, "line 1 1500 width=4 at=target to=member pick=any reach=1 past=5 school=physical "
                        "pct=70 tankpct=70 cycle=1/5 tag=523" },
                    // row 7's shapes, Kalendris MK2-MK4 heroic: Pain (Marked) on a member; the 12 yd ranged Spread
                    // while it is out (a judge); a jump every 12 s to whoever stands within 12 yd of a carrier (the
                    // RunOut's hit adds a Marked stack); from 32 s (75%) the carriers walk to within 10 yd of him and
                    // are dispelled there; then a new Pain. The dispel hold is `dire-maul-kalendris`
                    { 2000, "marker 1 pick=any cycle=2/5" },
                    { 2000, "spread 12 2000 role=rangedheal persist=26000 tick=1000 pct=0 cycle=2/5 tag=528" },
                    { 12000, "runout 12 2000 self=205009:1 rider=205009 school=shadow pct=10 tankpct=10 cycle=2/5 "
                        "tag=529" },
                    { 24000, "runout 12 2000 self=205009:1 rider=205009 school=shadow pct=10 tankpct=10 cycle=2/5 "
                        "tag=529" },
                    { 32000, "stack 10 3000 anchor=target aura=205009:1 persist=6000 tick=1000 cycle=2/5 tag=530" },
                    { 41000, "marker 0 cycle=2/5" },
                    { 44000, "marker 1 pick=any cycle=2/5" },
                    { 44000, "spread 12 2000 role=rangedheal persist=12000 tick=1000 pct=0 cycle=2/5 tag=528" },
                    { 54000, "runout 12 2000 self=205009:1 rider=205009 school=shadow pct=10 tankpct=10 cycle=2/5 "
                        "tag=529" },
                    { 58000, "marker 0 cycle=2/5" },
                    // row 8, the Prince PT2-PT7 heroic (F48, F49): two opposite streams (one-seat beams 20 yd to him,
                    // held 5 s, the soaker Overcharged and never eligible again), twice; Overcharged ends; one normal
                    // stream (the healer last); Counterspell's Quiet every 20 s; Flame Sweep, Frost Lance, Arcane Step,
                    // then a second Sweep and Lance after a Borrowed Power
                    { 2000, "soak 3 2000 shape=line to=target shift=0:20 need=1 oneclaim=1 aura=205009:0:0 mark=1 "
                        "persist=5000 tick=1000 cycle=3/5 tag=536" },
                    { 2000, "soak 3 2000 shape=line to=target shift=0:-20 need=1 oneclaim=1 aura=205009:0:0 mark=1 "
                        "persist=5000 tick=1000 cycle=3/5 tag=536" },
                    { 12000, "cone 10 2000 angle=180 anchor=target follow=1 school=fire pct=90 tankpct=90 cycle=3/5 "
                        "tag=538" },
                    { 14000, "quiet 0 2000 cycle=3/5 tag=537" },
                    { 18000, "line 30 2000 width=4 to=member pick=tank fix=1 school=frost pct=80 tankpct=80 "
                        "cycle=3/5 tag=539" },
                    { 22000, "blink 2 0 pick=nontank cycle=3/5" },
                    { 22000, "circle 8 2000 anchor=target school=arcane pct=90 tankpct=90 cycle=3/5 tag=540" },
                    { 25000, "blink 0 0 home=1 cycle=3/5" },
                    { 27000, "soak 3 2000 shape=line to=target shift=0:20 need=1 oneclaim=1 aura=205009:0:0 mark=1 "
                        "persist=5000 tick=1000 cycle=3/5 tag=536" },
                    { 27000, "soak 3 2000 shape=line to=target shift=0:-20 need=1 oneclaim=1 aura=205009:0:0 mark=1 "
                        "persist=5000 tick=1000 cycle=3/5 tag=536" },
                    { 34000, "quiet 0 2000 cycle=3/5 tag=537" },
                    { 38000, "cone 10 2000 angle=180 anchor=target follow=1 school=fire pct=90 tankpct=90 cycle=3/5 "
                        "tag=538" },
                    { 40500, "cone 10 2000 angle=180 anchor=target follow=1 school=fire pct=90 tankpct=90 cycle=3/5 "
                        "tag=538" },
                    { 44000, "line 30 2000 width=4 to=member pick=tank fix=1 school=frost pct=80 tankpct=80 "
                        "cycle=3/5 tag=539" },
                    { 46000, "marker 0 cycle=3/5" },
                    { 46500, "line 30 2000 width=4 to=member pick=tank fix=1 school=frost pct=80 tankpct=80 "
                        "cycle=3/5 tag=539" },
                    { 50000, "soak 3 2000 shape=line to=target shift=0:20 need=1 oneclaim=1 aura=205009:0:0 mark=1 "
                        "last=healer persist=5000 tick=1000 cycle=3/5 tag=536" },
                    { 54000, "quiet 0 2000 cycle=3/5 tag=537" },
                    { 58000, "marker 0 cycle=3/5" },
                    // row 9 (reported), Immol'thar hard mode IM2, IM5, IM6, IM9: the gaze (Marked) on one member;
                    // forge jobs at named pylons on the 14 yd ring (a one-seat 3 yd soak held 5 s, DPS without the
                    // gaze); a Portal on the second pylon mid-dwell, its Trample (10, 13, 16 yd, 2 s apart) and the
                    // same pylon named again; a Portal under a random member and its Trample; Chain Snap from the
                    // first pylon 30 s after its forge; a third pylon
                    { 0, "marker 1 pick=any cycle=4/5" },
                    { 2000, "soak 3 2000 shift=14:0 need=1 role=dps aura=205009:0:0 persist=5000 tick=1000 cycle=4/5 "
                        "tag=544" },
                    { 12000, "soak 3 2000 shift=4.33:13.31 need=1 role=dps aura=205009:0:0 persist=5000 tick=1000 "
                        "cycle=4/5 tag=544" },
                    { 15000, "circle 6 2000 shift=4.33:13.31 school=shadow pct=80 tankpct=80 cycle=4/5 tag=545" },
                    { 21000, "circle 10 3000 anchor=target school=physical pct=90 tankpct=90 cycle=4/5 tag=546" },
                    { 23000, "circle 13 3000 anchor=target school=physical pct=90 tankpct=90 cycle=4/5 tag=546" },
                    { 25000, "circle 16 3000 anchor=target school=physical pct=90 tankpct=90 cycle=4/5 tag=546" },
                    { 30000, "soak 3 2000 shift=4.33:13.31 need=1 role=dps aura=205009:0:0 persist=5000 tick=1000 "
                        "cycle=4/5 tag=544" },
                    { 32000, "circle 6 2000 at=member pick=any school=shadow pct=80 tankpct=80 cycle=4/5 tag=545" },
                    { 38000, "circle 10 3000 anchor=target school=physical pct=90 tankpct=90 cycle=4/5 tag=546" },
                    { 39000, "line 14 3000 width=6 school=physical pct=70 tankpct=70 cycle=4/5 tag=547" },
                    { 40000, "circle 13 3000 anchor=target school=physical pct=90 tankpct=90 cycle=4/5 tag=546" },
                    { 42000, "circle 16 3000 anchor=target school=physical pct=90 tankpct=90 cycle=4/5 tag=546" },
                    { 46000, "soak 3 2000 shift=-11.33:8.23 need=1 role=dps aura=205009:0:0 persist=5000 tick=1000 "
                        "cycle=4/5 tag=544" },
                    { 55000, "marker 0 cycle=4/5" },
                }, 5 },     // five cycles a run (300 s): the sweep runs dire-maul-west-shapes:5 --duration 300
            { "dire-maul-north-shapes", "Mol'dar's Door and Shield Charges into a pillar's shadow with the Battering "
                "Ram chains, Kreeg's mugs, Rum and Firewater, Fengus's chases the controls slow, Slip'kik's wired "
                "traps and Yanks along a clear line, Kromcrush's squads and the little one's chaser, Gordok's tag "
                "teams, and Da Court's rounds", 60000, false, {
                    // row 10, Mol'dar GM1-GM4 heroic: the stand-in chases its tank; the Door (30 yd half circle in
                    // front, tank exempt, a judge) to 34 s; Shield Charge with a geometric Hide round him (six pillars
                    // 20 yd out) at 6 s, the Battering Ram chains of two at 20 s and three at 36 s (1.5 s apart, a new
                    // player each); Shield Bash after the Door breaks
                    { 0, "chase 25 58000 home=1 cycle=0/8" },
                    { 0, "frontal 30 2000 angle=180 persist=32000 tick=1000 pct=0 tag=550 cycle=0/8" },
                    { 6000, "hide 60 2000 geo=1 blockers=6 apart=20 r=1.5 linger=1000 only=member pick=nontank "
                        "school=physical pct=80 tankpct=80 tag=553 cycle=0/8" },
                    { 6000, "line 45 2000 width=6 anchor=target to=member pick=same exempt=target school=physical "
                        "pct=80 tankpct=80 tag=551 cycle=0/8" },
                    { 20000, "hide 60 2000 geo=1 blockers=6 apart=20 r=1.5 linger=1000 only=member pick=nontank "
                        "school=physical pct=80 tankpct=80 tag=553 cycle=0/8" },
                    { 20000, "line 45 2000 width=6 anchor=target to=member pick=same exempt=target school=physical "
                        "pct=80 tankpct=80 tag=552 cycle=0/8" },
                    { 21500, "hide 60 2000 geo=1 blockers=6 apart=20 r=1.5 linger=1000 only=member pick=other "
                        "school=physical pct=80 tankpct=80 tag=553 cycle=0/8" },
                    { 21500, "line 45 2000 width=6 anchor=target to=member pick=same exempt=target school=physical "
                        "pct=80 tankpct=80 tag=552 cycle=0/8" },
                    { 36000, "hide 60 2000 geo=1 blockers=6 apart=20 r=1.5 linger=1000 only=member pick=nontank "
                        "school=physical pct=80 tankpct=80 tag=553 cycle=0/8" },
                    { 36000, "line 45 2000 width=6 anchor=target to=member pick=same exempt=target school=physical "
                        "pct=80 tankpct=80 tag=552 cycle=0/8" },
                    { 37500, "hide 60 2000 geo=1 blockers=6 apart=20 r=1.5 linger=1000 only=member pick=other "
                        "school=physical pct=80 tankpct=80 tag=553 cycle=0/8" },
                    { 37500, "line 45 2000 width=6 anchor=target to=member pick=same exempt=target school=physical "
                        "pct=80 tankpct=80 tag=552 cycle=0/8" },
                    { 39000, "hide 60 2000 geo=1 blockers=6 apart=20 r=1.5 linger=1000 only=member pick=other "
                        "school=physical pct=80 tankpct=80 tag=553 cycle=0/8" },
                    { 39000, "line 45 2000 width=6 anchor=target to=member pick=same exempt=target school=physical "
                        "pct=80 tankpct=80 tag=552 cycle=0/8" },
                    { 44000, "frontal 8 2000 angle=180 school=physical pct=70 tankpct=70 tag=554 cycle=0/8" },
                    { 52000, "frontal 8 2000 angle=180 school=physical pct=70 tankpct=70 tag=554 cycle=0/8" },
                    // row 11, Kreeg SK2-SK5 heroic: the stand-in chases its tank; mug rounds of 1, 2 and 3 one-seat
                    // soaks (fewest Drunk first, the tank later, the healer last; the drinker Drunk +1), Booze Spit,
                    // Whirlwind; Volatile Rum (a mug, then RunOut 8 on its drinker); Molasses Firewater (a mug, then
                    // its 6 yd puddle dropped away) with the lit Spit
                    { 0, "chase 25 58000 home=1 cycle=1/8" },
                    { 2000, "soak 2 5000 at=target shift=6:0 need=1 oneclaim=1 order=205009:asc later=tank last=healer "
                        "mark=1 tag=558 cycle=1/8" },
                    { 10000, "cone 15 2000 angle=60 anchor=target to=member pick=any school=nature pct=70 tankpct=70 "
                        "tag=559 cycle=1/8" },
                    { 14000, "soak 2 5000 at=target shift=6:0 need=1 oneclaim=1 order=205009:asc later=tank "
                        "last=healer mark=1 tag=558 cycle=1/8" },
                    { 14000, "soak 2 5000 at=target shift=-6:0 need=1 oneclaim=1 order=205009:asc later=tank "
                        "last=healer mark=1 tag=558 cycle=1/8" },
                    { 20000, "circle 9 3000 anchor=target school=physical pct=80 tankpct=80 tag=560 cycle=1/8" },
                    { 26000, "soak 2 5000 at=target shift=6:0 need=1 oneclaim=1 order=205009:asc later=tank "
                        "last=healer mark=1 tag=558 cycle=1/8" },
                    { 26000, "soak 2 5000 at=target shift=0:6 need=1 oneclaim=1 order=205009:asc later=tank "
                        "last=healer mark=1 tag=558 cycle=1/8" },
                    { 26000, "soak 2 5000 at=target shift=0:-6 need=1 oneclaim=1 order=205009:asc later=tank "
                        "last=healer mark=1 tag=558 cycle=1/8" },
                    { 32000, "cone 15 2000 angle=60 anchor=target to=member pick=any school=nature pct=70 tankpct=70 "
                        "tag=559 cycle=1/8" },
                    { 36000, "marker 0 cycle=1/8" },
                    { 37000, "soak 2 5000 at=target shift=6:0 need=1 oneclaim=1 order=205009:asc later=tank "
                        "last=healer mark=1 tag=558 cycle=1/8" },
                    { 44000, "runout 8 2000 self=205009:1 school=fire pct=70 tankpct=70 tag=561 cycle=1/8" },
                    { 47000, "marker 0 cycle=1/8" },
                    { 47000, "soak 2 5000 at=target shift=6:0 need=1 oneclaim=1 order=205009:asc later=tank "
                        "last=healer mark=1 tag=558 cycle=1/8" },
                    { 52000, "circle 6 3000 anchor=member pick=marked drop=away persist=4000 tick=1000 school=nature "
                        "pct=30 tankpct=30 tag=562 cycle=1/8" },
                    { 52000, "cone 15 2000 angle=60 anchor=target to=member pick=any fix=1 persist=5000 tick=1000 "
                        "school=fire pct=30 tankpct=30 tag=563 cycle=1/8" },
                    { 59000, "marker 0 cycle=1/8" },
                    // row 12, Fengus GF1, GF4 heroic: controls all cycle (protect 8 round the chased); four chases (a
                    // non-tank, the healer, the tank, anyone Marked) at 5.6, 8.4, 9.8 and 10.5 yd/s, the stand-in
                    // stalking the Marked player and obeying players' controls, a 4 yd catch circle on it only the
                    // chased is eligible for (flee=1); Shield Charge at the chased mid-chase
                    { 0, "controls 58000 protect=8 cycle=2/8" },
                    { 2000, "marker 1 pick=nontank cycle=2/8" },
                    { 2500, "stalk 5.6 10000 mark=1 honor=1 cycle=2/8" },
                    { 2500, "circle 4 2000 anchor=target only=member pick=marked persist=8000 tick=1000 flee=1 "
                        "school=physical pct=40 tankpct=40 tag=568 cycle=2/8" },
                    { 6000, "line 30 2000 width=4 anchor=target to=member pick=marked school=physical pct=70 "
                        "tankpct=70 tag=569 cycle=2/8" },
                    { 13000, "marker 0 cycle=2/8" },
                    { 14000, "marker 1 pick=healer cycle=2/8" },
                    { 14500, "stalk 8.4 10000 mark=1 honor=1 cycle=2/8" },
                    { 14500, "circle 4 2000 anchor=target only=member pick=marked persist=8000 tick=1000 flee=1 "
                        "school=physical pct=40 tankpct=40 tag=568 cycle=2/8" },
                    { 18000, "line 30 2000 width=4 anchor=target to=member pick=marked school=physical pct=70 "
                        "tankpct=70 tag=569 cycle=2/8" },
                    { 25000, "marker 0 cycle=2/8" },
                    { 26000, "marker 1 pick=tank cycle=2/8" },
                    { 26500, "stalk 9.8 10000 mark=1 honor=1 cycle=2/8" },
                    { 26500, "circle 4 2000 anchor=target only=member pick=marked persist=8000 tick=1000 flee=1 "
                        "school=physical pct=40 tankpct=40 tag=568 cycle=2/8" },
                    { 30000, "line 30 2000 width=4 anchor=target to=member pick=marked school=physical pct=70 "
                        "tankpct=70 tag=569 cycle=2/8" },
                    { 37000, "marker 0 cycle=2/8" },
                    { 38000, "marker 1 pick=any cycle=2/8" },
                    { 38500, "stalk 10.5 18000 mark=1 honor=1 home=1 cycle=2/8" },
                    { 38500, "circle 4 2000 anchor=target only=member pick=marked persist=16000 tick=1000 flee=1 "
                        "school=physical pct=40 tankpct=40 tag=568 cycle=2/8" },
                    { 44000, "line 30 2000 width=4 anchor=target to=member pick=marked school=physical pct=70 "
                        "tankpct=70 tag=569 cycle=2/8" },
                    { 50000, "line 30 2000 width=4 anchor=target to=member pick=marked school=physical pct=70 "
                        "tankpct=70 tag=569 cycle=2/8" },
                    { 57000, "marker 0 cycle=2/8" },
                    // row 13, Slip'kik GS1-GS6 heroic: the stand-in stands still; Ice, Fire, Spring, Ice and Fire traps
                    // at fixed spots (4 yd mines to 58 s), each later one wired to an earlier trap (1 yd lasting lines:
                    // offset= turns the shift's axes too); the Fire trap's patch; Shield Charge twice; the Yank (2 yd
                    // line to the farthest, pct 0; its line through a trap or wire is judged under 583) three times;
                    // Gotcha on a Marked player
                    { 4000, "mine 4 2000 shift=10:10 life=52000 school=frost pct=70 tankpct=70 tag=576 cycle=3/8" },
                    { 10000, "mine 4 2000 shift=10:-10 life=46000 school=fire pct=70 tankpct=70 tag=577 cycle=3/8" },
                    { 10000, "line 20 2000 width=1 shift=-10:-10 offset=90 persist=46000 tick=1000 school=physical "
                        "pct=30 tankpct=30 tag=580 cycle=3/8" },
                    { 12000, "line 1 2000 width=6 anchor=target to=member pick=nontank reach=1 past=5 "
                        "school=physical pct=70 tankpct=70 tag=581 cycle=3/8" },
                    { 16000, "mine 4 2000 shift=22:0 life=40000 school=physical pct=70 tankpct=70 tag=579 cycle=3/8" },
                    { 16000, "line 15.62 2000 width=1 shift=-16.9:-14.08 offset=140.19 persist=40000 tick=1000 "
                        "school=physical pct=30 tankpct=30 tag=580 cycle=3/8" },
                    { 20000, "line 60 1500 width=2 anchor=target to=member min=100 exempt=target drop=clear,far "
                        "judge=clear pct=0 tag=582 cycle=3/8" },
                    { 22000, "mine 4 2000 shift=-4:14 life=34000 school=frost pct=70 tankpct=70 tag=576 cycle=3/8" },
                    { 22000, "line 14.56 2000 width=1 shift=-7.69:12.36 offset=344.05 persist=34000 tick=1000 "
                        "school=physical pct=30 tankpct=30 tag=580 cycle=3/8" },
                    { 28000, "mine 4 2000 shift=-4:-14 life=28000 school=fire pct=70 tankpct=70 tag=577 cycle=3/8" },
                    { 28000, "line 14.56 2000 width=1 shift=-7.69:-12.36 offset=15.95 persist=28000 tick=1000 "
                        "school=physical pct=30 tankpct=30 tag=580 cycle=3/8" },
                    { 30000, "circle 6 2000 shift=10:-10 persist=20000 tick=1000 school=fire pct=30 tankpct=30 tag=578 "
                        "cycle=3/8" },
                    { 38000, "line 60 1500 width=2 anchor=target to=member min=100 exempt=target drop=clear,far "
                        "judge=clear pct=0 tag=582 cycle=3/8" },
                    { 40000, "line 1 2000 width=6 anchor=target to=member pick=nontank reach=1 past=5 "
                        "school=physical pct=70 tankpct=70 tag=581 cycle=3/8" },
                    { 46000, "marker 1 pick=any cycle=3/8" },
                    { 46000, "circle 4 3000 anchor=member pick=marked exempt=member school=frost pct=90 tankpct=90 "
                        "tag=584 cycle=3/8" },
                    { 50000, "marker 0 cycle=3/8" },
                    { 54000, "line 60 1500 width=2 anchor=target to=member min=100 exempt=target drop=clear,far "
                        "judge=clear pct=0 tag=582 cycle=3/8" },
                    // row 14, Kromcrush CK3-CK6, CK9 heroic: the stand-in chases its tank; Smash 'Em on a Captain's and
                    // a Reaver's spot, Flamestrike and its lasting patch, Mortal Cleave, a Captain's Shout, a Reaver's
                    // Cleave, the orders (casts to kick); Get da little one at 30 s: a Marked non-tank, the stand-in
                    // stalking it at 10.5 yd/s under controls (slow, root, stun, knockback; protect 12) with its catch
                    // circle (flee=1). The ranks: `dire-maul-kromcrush`
                    { 0, "chase 25 29000 home=1 cycle=4/8" },
                    { 4000, "circle 8 2000 shift=12:8 school=physical pct=70 tankpct=70 tag=588 cycle=4/8" },
                    { 4000, "circle 8 2000 shift=12:-8 school=physical pct=70 tankpct=70 tag=588 cycle=4/8" },
                    { 6000, "circle 6 2000 at=member pick=any school=fire pct=60 tankpct=60 tag=589 cycle=4/8" },
                    { 8000, "frontal 8 2000 angle=90 school=physical pct=70 tankpct=70 tag=590 cycle=4/8" },
                    { 10000, "circle 10 2000 shift=12:8 school=physical pct=30 tankpct=30 tag=593 cycle=4/8" },
                    { 12000, "cast 205010 2000 kick=1 tag=595 cycle=4/8" },
                    { 14000, "cone 8 2000 angle=90 shift=12:-8 offset=180 school=physical pct=50 tankpct=50 tag=592 "
                        "cycle=4/8" },
                    { 16000, "circle 8 2000 shift=12:8 school=physical pct=70 tankpct=70 tag=588 cycle=4/8" },
                    { 16000, "circle 8 2000 shift=12:-8 school=physical pct=70 tankpct=70 tag=588 cycle=4/8" },
                    { 18000, "circle 6 2000 shift=-8:10 persist=15000 tick=1000 school=fire pct=20 tankpct=20 tag=594 "
                        "cycle=4/8" },
                    { 20000, "frontal 8 2000 angle=90 school=physical pct=70 tankpct=70 tag=590 cycle=4/8" },
                    { 24000, "cast 205010 2000 kick=1 tag=595 cycle=4/8" },
                    { 26000, "circle 6 2000 at=member pick=any school=fire pct=60 tankpct=60 tag=589 cycle=4/8" },
                    { 30000, "marker 1 pick=nontank cycle=4/8" },
                    { 30000, "controls 16500 kinds=slow,root,stun,knockback protect=12 cycle=4/8" },
                    { 30500, "stalk 10.5 16000 mark=1 honor=1 home=1 cycle=4/8" },
                    { 30500, "circle 4 2000 anchor=target only=member pick=marked persist=14000 tick=1000 flee=1 "
                        "school=physical pct=40 tankpct=40 tag=591 cycle=4/8" },
                    { 36000, "circle 6 2000 at=member pick=unmarked school=fire pct=60 tankpct=60 tag=589 cycle=4/8" },
                    { 40000, "circle 10 2000 shift=12:8 school=physical pct=30 tankpct=30 tag=593 cycle=4/8" },
                    { 47000, "marker 0 cycle=4/8" },
                    { 48000, "chase 25 10000 home=1 cycle=4/8" },
                    { 50000, "frontal 8 2000 angle=90 school=physical pct=70 tankpct=70 tag=590 cycle=4/8" },
                    { 52000, "cast 205010 2000 kick=1 tag=595 cycle=4/8" },
                    { 54000, "circle 8 2000 shift=12:8 school=physical pct=70 tankpct=70 tag=588 cycle=4/8" },
                    { 54000, "circle 8 2000 shift=12:-8 school=physical pct=70 tankpct=70 tag=588 cycle=4/8" },
                    { 56000, "cone 8 2000 angle=90 shift=12:-8 offset=180 school=physical pct=50 tankpct=50 tag=592 "
                        "cycle=4/8" },
                    // row 15, Gordok KG2-KG10 heroic: the stand-in chases its tank; Berserker Charge (tank included),
                    // War Stomp, the set-up casts, Flamestrike with its patch; tag team 1 from 28 s (6 beats 2 s apart:
                    // Thunder Stomp where a fresh player stood with two totems, then Burning Path lanes with
                    // Flamestrike under everyone and Arcane Explosion round the patch); tag team 2 from 44 s (7 beats:
                    // a Marked player Pained, the Spare charge to them and 10 past, their burst); the 6 yd Spread
                    // through both (a judge)
                    { 0, "chase 25 58000 home=1 cycle=5/8" },
                    { 4000, "line 1 2000 width=6 anchor=target to=member pick=any reach=1 school=physical pct=70 "
                        "tankpct=70 tag=600 cycle=5/8" },
                    { 10000, "circle 10 2000 anchor=target school=physical pct=70 tankpct=70 tag=601 cycle=5/8" },
                    { 14000, "cast 205010 2000 kick=1 tag=613 cycle=5/8" },
                    { 18000, "circle 6 2000 shift=-6:10 school=fire pct=60 tankpct=60 tag=602 cycle=5/8" },
                    { 18000, "circle 6 2000 shift=-6:10 persist=20000 tick=1000 school=fire pct=20 tankpct=20 tag=603 "
                        "cycle=5/8" },
                    { 22000, "cast 205010 2000 kick=1 tag=613 cycle=5/8" },
                    { 28000, "spread 6 2000 persist=28000 tick=1000 pct=0 tag=612 cycle=5/8" },
                    { 28000, "circle 10 2000 at=member pick=fresh school=nature pct=60 tankpct=60 tag=605 cycle=5/8" },
                    { 28000, "circle 8 2000 shift=10:-12 school=nature pct=40 tankpct=40 tag=604 cycle=5/8" },
                    { 28000, "circle 8 2000 shift=-10:-12 school=nature pct=40 tankpct=40 tag=604 cycle=5/8" },
                    { 30000, "line 1 2000 width=6 anchor=target to=member pick=fresh reach=1 past=20 school=fire "
                        "pct=60 tankpct=60 tag=606 cycle=5/8" },
                    { 30000, "circle 6 1500 at=each school=fire pct=30 tankpct=30 tag=607 cycle=5/8" },
                    { 30000, "circle 10 2000 shift=-6:10 school=arcane pct=40 tankpct=40 tag=608 cycle=5/8" },
                    { 32000, "circle 10 2000 at=member pick=fresh school=nature pct=60 tankpct=60 tag=605 cycle=5/8" },
                    { 32000, "circle 8 2000 shift=10:-12 school=nature pct=40 tankpct=40 tag=604 cycle=5/8" },
                    { 32000, "circle 8 2000 shift=-10:-12 school=nature pct=40 tankpct=40 tag=604 cycle=5/8" },
                    { 34000, "line 1 2000 width=6 anchor=target to=member pick=fresh reach=1 past=20 school=fire "
                        "pct=60 tankpct=60 tag=606 cycle=5/8" },
                    { 34000, "circle 6 1500 at=each school=fire pct=30 tankpct=30 tag=607 cycle=5/8" },
                    { 36000, "circle 10 2000 at=member pick=fresh school=nature pct=60 tankpct=60 tag=605 cycle=5/8" },
                    { 36000, "circle 8 2000 shift=10:-12 school=nature pct=40 tankpct=40 tag=604 cycle=5/8" },
                    { 36000, "circle 8 2000 shift=-10:-12 school=nature pct=40 tankpct=40 tag=604 cycle=5/8" },
                    { 38000, "line 1 2000 width=6 anchor=target to=member pick=fresh reach=1 past=20 school=fire "
                        "pct=60 tankpct=60 tag=606 cycle=5/8" },
                    { 38000, "circle 6 1500 at=each school=fire pct=30 tankpct=30 tag=607 cycle=5/8" },
                    { 38000, "circle 10 2000 shift=-6:10 school=arcane pct=40 tankpct=40 tag=608 cycle=5/8" },
                    { 44000, "marker 1 pick=nontank cycle=5/8" },
                    { 44000, "line 1 2000 width=6 anchor=target to=member pick=fresh reach=1 past=20 school=fire "
                        "pct=60 tankpct=60 tag=606 cycle=5/8" },
                    { 44000, "circle 6 1500 at=each school=fire pct=30 tankpct=30 tag=607 cycle=5/8" },
                    { 46000, "line 1 2000 width=6 anchor=target to=member pick=marked reach=1 past=10 "
                        "exempt=target school=physical pct=60 tankpct=60 tag=609 cycle=5/8" },
                    { 48000, "runout 8 2000 self=205009:1 school=shadow pct=40 tankpct=40 tag=611 cycle=5/8" },
                    { 50000, "line 1 2000 width=6 anchor=target to=member pick=marked reach=1 past=10 "
                        "exempt=target school=physical pct=60 tankpct=60 tag=609 cycle=5/8" },
                    { 52000, "line 1 2000 width=6 anchor=target to=member pick=fresh reach=1 past=20 school=fire "
                        "pct=60 tankpct=60 tag=606 cycle=5/8" },
                    { 52000, "circle 6 1500 at=each school=fire pct=30 tankpct=30 tag=607 cycle=5/8" },
                    { 54000, "line 1 2000 width=6 anchor=target to=member pick=marked reach=1 past=10 "
                        "exempt=target school=physical pct=60 tankpct=60 tag=609 cycle=5/8" },
                    { 56000, "runout 8 2000 self=205009:1 school=shadow pct=40 tankpct=40 tag=611 cycle=5/8" },
                    { 58500, "marker 0 cycle=5/8" },
                    // row 16 (reported), Da Court HM1-HM13: the burning donut outside 35 yd; round 1: Fengus's four 4 s
                    // chases at 10.5 yd/s (controls, his Whirlwinds), Mol'dar's 8 yd lanes through the farthest player,
                    // the King's leaps on unmarked players, the full Stomp with the gather in its 10 yd rear cone;
                    // round 2 from 27 s: two wired trap triangles, five mugs, Kreeg's 16 yd Whirlwind paths, three
                    // Yanks (judged under 632), two traps sprung; round 3's Triple Charge, the King's Stomp and its
                    // Aftershock
                    { 0, "donut 60 1000 inner=35 persist=58000 tick=1000 inside=34 school=fire pct=50 tankpct=50 "
                        "tag=616 cycle=6/8" },
                    { 0, "controls 23500 protect=8 cycle=6/8" },
                    { 1000, "marker 1 pick=nontank cycle=6/8" },
                    { 1500, "stalk 10.5 4000 mark=1 honor=1 cycle=6/8" },
                    { 1500, "circle 4 1000 anchor=target only=member pick=marked persist=3000 tick=1000 flee=1 "
                        "school=physical pct=40 tankpct=40 tag=620 cycle=6/8" },
                    { 3000, "line 1 2000 width=8 shift=-20:0 to=member min=100 reach=1 past=10 school=physical "
                        "pct=60 tankpct=60 tag=622 cycle=6/8" },
                    { 5000, "circle 10 2000 at=member pick=unmarked school=physical pct=60 tankpct=60 tag=623 "
                        "cycle=6/8" },
                    { 6000, "marker 0 cycle=6/8" },
                    { 6000, "circle 8 2000 anchor=target school=physical pct=60 tankpct=60 tag=621 cycle=6/8" },
                    { 7000, "marker 1 pick=any cycle=6/8" },
                    { 7500, "stalk 10.5 4000 mark=1 honor=1 cycle=6/8" },
                    { 7500, "circle 4 1000 anchor=target only=member pick=marked persist=3000 tick=1000 flee=1 "
                        "school=physical pct=40 tankpct=40 tag=620 cycle=6/8" },
                    { 9000, "line 1 2000 width=8 shift=-20:0 to=member min=100 reach=1 past=10 school=physical "
                        "pct=60 tankpct=60 tag=622 cycle=6/8" },
                    { 11000, "circle 10 2000 at=member pick=unmarked school=physical pct=60 tankpct=60 tag=623 "
                        "cycle=6/8" },
                    { 12000, "marker 0 cycle=6/8" },
                    { 12000, "circle 8 2000 anchor=target school=physical pct=60 tankpct=60 tag=621 cycle=6/8" },
                    { 13000, "marker 1 pick=healer cycle=6/8" },
                    { 13500, "stalk 10.5 4000 mark=1 honor=1 cycle=6/8" },
                    { 13500, "circle 4 1000 anchor=target only=member pick=marked persist=3000 tick=1000 flee=1 "
                        "school=physical pct=40 tankpct=40 tag=620 cycle=6/8" },
                    { 15000, "line 1 2000 width=8 shift=-20:0 to=member min=100 reach=1 past=10 school=physical "
                        "pct=60 tankpct=60 tag=622 cycle=6/8" },
                    { 17000, "circle 10 2000 at=member pick=unmarked school=physical pct=60 tankpct=60 tag=623 "
                        "cycle=6/8" },
                    { 18000, "marker 0 cycle=6/8" },
                    { 18000, "circle 8 2000 anchor=target school=physical pct=60 tankpct=60 tag=621 cycle=6/8" },
                    { 19000, "marker 1 pick=any cycle=6/8" },
                    { 19500, "stalk 10.5 4000 mark=1 honor=1 home=1 cycle=6/8" },
                    { 19500, "circle 4 1000 anchor=target only=member pick=marked persist=3000 tick=1000 flee=1 "
                        "school=physical pct=40 tankpct=40 tag=620 cycle=6/8" },
                    { 24000, "marker 0 cycle=6/8" },
                    { 24000, "cone 40 2500 angle=330 school=physical pct=70 tankpct=70 tag=624 cycle=6/8" },
                    { 24000, "donut 40 2500 inner=10 school=physical pct=70 tankpct=70 tag=624 cycle=6/8" },
                    { 24000, "stack 2 2500 anchor=point shift=-7:0 tag=625 cycle=6/8" },
                    { 27000, "mine 4 2000 shift=19.77:14 life=18000 school=frost pct=50 tankpct=50 tag=626 cycle=6/8" },
                    { 27000, "mine 4 2000 shift=11.11:19 life=18000 school=frost pct=50 tankpct=50 tag=626 cycle=6/8" },
                    { 27000, "mine 4 2000 shift=11.11:9 life=18000 school=frost pct=50 tankpct=50 tag=626 cycle=6/8" },
                    { 27000, "line 10 2000 width=1 shift=-10.12:-22.01 offset=150 persist=18000 tick=1000 "
                        "school=physical pct=30 tankpct=30 tag=627 cycle=6/8" },
                    { 27000, "line 10 2000 width=1 shift=-19:11.11 offset=270 persist=18000 tick=1000 school=physical "
                        "pct=30 tankpct=30 tag=627 cycle=6/8" },
                    { 27000, "line 10 2000 width=1 shift=14.12:2.24 offset=30 persist=18000 tick=1000 school=physical "
                        "pct=30 tankpct=30 tag=627 cycle=6/8" },
                    { 27000, "mine 4 2000 shift=19.77:-14 life=18000 school=frost pct=50 tankpct=50 tag=626 "
                        "cycle=6/8" },
                    { 27000, "mine 4 2000 shift=11.11:-9 life=18000 school=frost pct=50 tankpct=50 tag=626 cycle=6/8" },
                    { 27000, "mine 4 2000 shift=11.11:-19 life=18000 school=frost pct=50 tankpct=50 tag=626 "
                        "cycle=6/8" },
                    { 27000, "line 10 2000 width=1 shift=-24.12:2.24 offset=150 persist=18000 tick=1000 "
                        "school=physical pct=30 tankpct=30 tag=627 cycle=6/8" },
                    { 27000, "line 10 2000 width=1 shift=9:11.11 offset=270 persist=18000 tick=1000 school=physical "
                        "pct=30 tankpct=30 tag=627 cycle=6/8" },
                    { 27000, "line 10 2000 width=1 shift=0.12:-22.01 offset=30 persist=18000 tick=1000 school=physical "
                        "pct=30 tankpct=30 tag=627 cycle=6/8" },
                    { 29000, "soak 2 5000 at=target shift=6:0 need=1 oneclaim=1 order=205009:asc later=tank "
                        "last=healer mark=1 tag=629 cycle=6/8" },
                    { 29000, "soak 2 5000 at=target shift=-6:0 need=1 oneclaim=1 order=205009:asc later=tank "
                        "last=healer mark=1 tag=629 cycle=6/8" },
                    { 32000, "line 40 2000 width=16 shift=-20:20 offset=90 school=physical pct=60 tankpct=60 tag=630 "
                        "cycle=6/8" },
                    { 33000, "line 60 1500 width=2 anchor=target to=member min=100 exempt=target drop=clear,far "
                        "judge=clear pct=0 tag=631 cycle=6/8" },
                    { 35000, "soak 2 5000 at=target shift=6:0 need=1 oneclaim=1 order=205009:asc later=tank "
                        "last=healer mark=1 tag=629 cycle=6/8" },
                    { 35000, "soak 2 5000 at=target shift=-6:0 need=1 oneclaim=1 order=205009:asc later=tank "
                        "last=healer mark=1 tag=629 cycle=6/8" },
                    { 38000, "line 20 2000 width=16 shift=-30:0 school=physical pct=60 tankpct=60 tag=630 cycle=6/8" },
                    { 39000, "line 60 1500 width=2 anchor=target to=member min=100 exempt=target drop=clear,far "
                        "judge=clear pct=0 tag=631 cycle=6/8" },
                    { 41000, "soak 2 5000 at=target shift=-6:0 need=1 oneclaim=1 order=205009:asc later=tank "
                        "last=healer mark=1 tag=629 cycle=6/8" },
                    { 44000, "line 60 1500 width=2 anchor=target to=member min=100 exempt=target drop=clear,far "
                        "judge=clear pct=0 tag=631 cycle=6/8" },
                    { 45000, "circle 8 2000 shift=19.77:14 school=frost pct=60 tankpct=60 tag=628 cycle=6/8" },
                    { 45000, "circle 8 2000 shift=19.77:-14 school=frost pct=60 tankpct=60 tag=628 cycle=6/8" },
                    { 47000, "marker 0 cycle=6/8" },
                    { 50000, "line 1 1500 width=6 anchor=target to=member pick=fresh reach=1 past=5 "
                        "school=physical pct=70 tankpct=70 tag=617 cycle=6/8" },
                    { 51000, "line 1 1500 width=6 anchor=target to=member pick=fresh reach=1 past=5 "
                        "school=physical pct=70 tankpct=70 tag=617 cycle=6/8" },
                    { 52000, "line 1 1500 width=6 anchor=target to=member pick=fresh reach=1 past=5 "
                        "school=physical pct=70 tankpct=70 tag=617 cycle=6/8" },
                    { 54000, "circle 10 2000 anchor=target school=physical pct=70 tankpct=70 tag=623 cycle=6/8" },
                    { 56000, "donut 35 2000 inner=10 anchor=target school=physical pct=40 tankpct=40 tag=618 "
                        "cycle=6/8" },
                    // Da Court HM1, HM5, HM14 (reported): the orders round, Reavers at fixed spots (Stomp! round three,
                    // Close in!, Split! and Again!; then five Reavers: Charge! from the edge, Stomp!, Close in!,
                    // Charge! from the other edge); Royal Whirl (four 45 degree cones, then turned 45 degrees); a
                    // final-round slice: the chase, a leap, the full Stomp and the gather
                    { 0, "donut 60 1000 inner=35 persist=58000 tick=1000 inside=34 school=fire pct=50 tankpct=50 "
                        "tag=616 cycle=7/8" },
                    { 2000, "circle 10 2000 shift=8:0 school=physical pct=60 tankpct=60 tag=633 cycle=7/8" },
                    { 2000, "circle 10 2000 shift=-4:7 school=physical pct=60 tankpct=60 tag=633 cycle=7/8" },
                    { 2000, "circle 10 2000 shift=-4:-7 school=physical pct=60 tankpct=60 tag=633 cycle=7/8" },
                    { 7000, "donut 35 2000 inner=8 shift=8:0 school=physical pct=60 tankpct=60 tag=634 cycle=7/8" },
                    { 12000, "cone 15 2000 angle=60 shift=8:0 offset=90 school=physical pct=60 tankpct=60 tag=635 "
                        "cycle=7/8" },
                    { 12000, "cone 15 2000 angle=60 shift=8:0 offset=270 school=physical pct=60 tankpct=60 tag=635 "
                        "cycle=7/8" },
                    { 12000, "cone 15 2000 angle=60 shift=-4:7 offset=90 school=physical pct=60 tankpct=60 tag=635 "
                        "cycle=7/8" },
                    { 12000, "cone 15 2000 angle=60 shift=-4:7 offset=270 school=physical pct=60 tankpct=60 tag=635 "
                        "cycle=7/8" },
                    { 12000, "cone 15 2000 angle=60 shift=-4:-7 offset=90 school=physical pct=60 tankpct=60 tag=635 "
                        "cycle=7/8" },
                    { 12000, "cone 15 2000 angle=60 shift=-4:-7 offset=270 school=physical pct=60 tankpct=60 tag=635 "
                        "cycle=7/8" },
                    { 16000, "cone 15 2000 angle=60 shift=8:0 offset=90 school=physical pct=60 tankpct=60 tag=635 "
                        "cycle=7/8" },
                    { 16000, "cone 15 2000 angle=60 shift=8:0 offset=270 school=physical pct=60 tankpct=60 tag=635 "
                        "cycle=7/8" },
                    { 16000, "cone 15 2000 angle=60 shift=-4:7 offset=90 school=physical pct=60 tankpct=60 tag=635 "
                        "cycle=7/8" },
                    { 16000, "cone 15 2000 angle=60 shift=-4:7 offset=270 school=physical pct=60 tankpct=60 tag=635 "
                        "cycle=7/8" },
                    { 16000, "cone 15 2000 angle=60 shift=-4:-7 offset=90 school=physical pct=60 tankpct=60 tag=635 "
                        "cycle=7/8" },
                    { 16000, "cone 15 2000 angle=60 shift=-4:-7 offset=270 school=physical pct=60 tankpct=60 tag=635 "
                        "cycle=7/8" },
                    { 22000, "line 70 2000 width=8 shift=-35:0 school=physical pct=70 tankpct=70 tag=636 cycle=7/8" },
                    { 26000, "circle 10 2000 shift=8:0 school=physical pct=60 tankpct=60 tag=633 cycle=7/8" },
                    { 26000, "circle 10 2000 shift=-4:7 school=physical pct=60 tankpct=60 tag=633 cycle=7/8" },
                    { 26000, "circle 10 2000 shift=-4:-7 school=physical pct=60 tankpct=60 tag=633 cycle=7/8" },
                    { 26000, "circle 10 2000 shift=0:14 school=physical pct=60 tankpct=60 tag=633 cycle=7/8" },
                    { 26000, "circle 10 2000 shift=0:-14 school=physical pct=60 tankpct=60 tag=633 cycle=7/8" },
                    { 31000, "donut 35 2000 inner=8 shift=0:14 school=physical pct=60 tankpct=60 tag=634 cycle=7/8" },
                    { 35000, "line 70 2000 width=8 shift=-35:0 offset=180 school=physical pct=70 tankpct=70 tag=636 "
                        "cycle=7/8" },
                    { 40000, "cone 40 2000 angle=45 anchor=target offset=0 school=physical pct=70 tankpct=70 tag=619 "
                        "cycle=7/8" },
                    { 40000, "cone 40 2000 angle=45 anchor=target offset=90 school=physical pct=70 tankpct=70 tag=619 "
                        "cycle=7/8" },
                    { 40000, "cone 40 2000 angle=45 anchor=target offset=180 school=physical pct=70 tankpct=70 tag=619 "
                        "cycle=7/8" },
                    { 40000, "cone 40 2000 angle=45 anchor=target offset=270 school=physical pct=70 tankpct=70 tag=619 "
                        "cycle=7/8" },
                    { 44500, "cone 40 2000 angle=45 anchor=target offset=45 school=physical pct=70 tankpct=70 tag=619 "
                        "cycle=7/8" },
                    { 44500, "cone 40 2000 angle=45 anchor=target offset=135 school=physical pct=70 tankpct=70 tag=619 "
                        "cycle=7/8" },
                    { 44500, "cone 40 2000 angle=45 anchor=target offset=225 school=physical pct=70 tankpct=70 tag=619 "
                        "cycle=7/8" },
                    { 44500, "cone 40 2000 angle=45 anchor=target offset=315 school=physical pct=70 tankpct=70 tag=619 "
                        "cycle=7/8" },
                    { 47000, "chase 25 8000 home=1 cycle=7/8" },
                    { 50000, "circle 10 2000 at=member pick=any school=physical pct=60 tankpct=60 tag=623 cycle=7/8" },
                    { 55500, "cone 40 2500 angle=330 school=physical pct=70 tankpct=70 tag=624 cycle=7/8" },
                    { 55500, "donut 40 2500 inner=10 school=physical pct=70 tankpct=70 tag=624 cycle=7/8" },
                    { 55500, "stack 2 2500 anchor=point shift=-7:0 tag=625 cycle=7/8" },
                }, 8 },     // eight cycles a run (480 s): the sweep runs dire-maul-north-shapes:8 --duration 480
            { "wailing-caverns-shapes", "the phased bot (a portal's places by role, dream-only and awake-only "
                "shapes, the dream object or the timer, everyone at once), then one heroic boss a cycle: Anacondra's "
                "seeds, Kresh's Ricochet, Cobrahn's open door, Pythas's storm, Skum's Static, Serpentis's pets, "
                "Verdan's aimed Slam, Mutanus's keep-away and the swallow", 60000, false, {
                    // row 1, cycle 0 (a lord's portal, HANDOFF §3.9 row 1, normal D1, D3, D4, D7): two places at 1 s
                    // (the bots named at 4 s; the dreamers at half health), awake-only circles on the waking (8, 13,
                    // 18 s), dream-only circles on the dreamers (9, 12, 15 s) and a one-seat dream Soak (11 s), the
                    // dream object 12 yd out 10 s after the entry (held 1 s), the timer at 24 s; a second portal of
                    // one place at 32 s on the other side
                    { 1000, "dream 2 10000 aura=219440 at=-8:10 r=3 humans=3000 limit=24000 job=12 jobtag=643 "
                        "jobat=10000 jobr=2.5 dwell=1000 wound=50 tag=640 cycle=0/10" },
                    { 8000, "circle 5 2500 at=member pick=unmarked exclude=219440 phasemask=1 school=fire pct=40 "
                        "tankpct=40 tag=644 cycle=0/10" },
                    { 9000, "circle 5 2500 at=member pick=marked aura=219440:1 phasemask=2 school=nature pct=40 "
                        "tankpct=40 tag=641 cycle=0/10" },
                    { 11000, "soak 2 4000 at=member pick=marked away=6 need=1 aura=219440:1 phasemask=2 tag=642 "
                        "cycle=0/10" },
                    { 12000, "circle 5 2500 at=member pick=marked aura=219440:1 phasemask=2 school=nature pct=40 "
                        "tankpct=40 tag=641 cycle=0/10" },
                    { 13000, "circle 5 2500 at=member pick=unmarked exclude=219440 phasemask=1 school=fire pct=40 "
                        "tankpct=40 tag=644 cycle=0/10" },
                    { 15000, "circle 5 2500 at=member pick=marked aura=219440:1 phasemask=2 school=nature pct=40 "
                        "tankpct=40 tag=641 cycle=0/10" },
                    { 18000, "circle 5 2500 at=member pick=unmarked exclude=219440 phasemask=1 school=fire pct=40 "
                        "tankpct=40 tag=644 cycle=0/10" },
                    { 32000, "dream 1 8000 aura=219440 at=-8:-10 r=3 humans=3000 limit=16000 job=10 jobtag=643 "
                        "jobat=6000 jobr=2.5 dwell=1000 wound=50 tag=640 cycle=0/10" },
                    { 37000, "circle 5 2500 at=member pick=unmarked exclude=219440 phasemask=1 school=fire pct=40 "
                        "tankpct=40 tag=644 cycle=0/10" },
                    { 38000, "circle 5 2500 at=member pick=marked aura=219440:1 phasemask=2 school=nature pct=40 "
                        "tankpct=40 tag=641 cycle=0/10" },
                    { 41000, "circle 5 2500 at=member pick=marked aura=219440:1 phasemask=2 school=nature pct=40 "
                        "tankpct=40 tag=641 cycle=0/10" },
                    { 42000, "circle 5 2500 at=member pick=unmarked exclude=219440 phasemask=1 school=fire pct=40 "
                        "tankpct=40 tag=644 cycle=0/10" },
                    // row 1, cycle 1: four places with three DPS bots eligible (the tank and the only healer never
                    // go: one place stays empty, kDreamTagWrongTaker 0), the same shapes; then everyone at once at
                    // 34 s for 8 s, the tank too (Swallowed Whole's shape, no dream object: the timer wakes them)
                    { 1000, "dream 4 10000 aura=219440 at=-8:10 r=3 humans=3000 limit=20000 job=12 jobtag=643 "
                        "jobat=8000 jobr=2.5 dwell=1000 wound=50 tag=640 cycle=1/10" },
                    { 8000, "circle 5 2500 at=member pick=unmarked exclude=219440 phasemask=1 school=fire pct=40 "
                        "tankpct=40 tag=644 cycle=1/10" },
                    { 9000, "circle 5 2500 at=member pick=marked aura=219440:1 phasemask=2 school=nature pct=40 "
                        "tankpct=40 tag=641 cycle=1/10" },
                    { 10000, "soak 2 4000 at=member pick=marked away=6 need=1 aura=219440:1 phasemask=2 tag=642 "
                        "cycle=1/10" },
                    { 12000, "circle 5 2500 at=member pick=marked aura=219440:1 phasemask=2 school=nature pct=40 "
                        "tankpct=40 tag=641 cycle=1/10" },
                    { 14000, "circle 5 2500 at=member pick=unmarked exclude=219440 phasemask=1 school=fire pct=40 "
                        "tankpct=40 tag=644 cycle=1/10" },
                    { 16000, "circle 5 2500 at=member pick=marked aura=219440:1 phasemask=2 school=nature pct=40 "
                        "tankpct=40 tag=641 cycle=1/10" },
                    { 34000, "dream all 0 aura=219440 limit=8000 tag=640 cycle=1/10" },
                    { 36000, "circle 5 2500 at=member pick=marked aura=219440:1 phasemask=2 school=nature pct=40 "
                        "tankpct=40 tag=641 cycle=1/10" },
                    { 39000, "circle 5 2500 at=member pick=marked aura=219440:1 phasemask=2 school=nature pct=40 "
                        "tankpct=40 tag=641 cycle=1/10" },
                    // row 2, Lady Anacondra heroic (D1 AN1, AN2, AN7; HANDOFF §3.9 row 2): her garden's patches (5 yd
                    // awake, 10 yd in the dream: 5 wider, F51), a one-place portal at 1 and 30 s (the dream 10 s), six
                    // one-seat seed Soaks for the dreamer resolving 1 s apart (two within 8 yd of her, four by waking
                    // players: the route round the dream's wider patches), the sprouts of two seeds on waking players
                    // after each dream, Sow at her feet, a new patch at 24 s
                    { 0, "circle 5 1000 shift=16:-12 persist=58000 tick=1000 exclude=219440 phasemask=1 school=nature "
                        "pct=20 tankpct=20 tag=651 cycle=2/10" },
                    { 0, "circle 10 1000 shift=16:-12 persist=58000 tick=1000 aura=219440:1 phasemask=2 school=nature "
                        "pct=20 tankpct=20 tag=652 cycle=2/10" },
                    { 0, "circle 5 1000 shift=-14:-16 persist=58000 tick=1000 exclude=219440 phasemask=1 school=nature "
                        "pct=20 tankpct=20 tag=651 cycle=2/10" },
                    { 0, "circle 10 1000 shift=-14:-16 persist=58000 tick=1000 aura=219440:1 phasemask=2 school=nature "
                        "pct=20 tankpct=20 tag=652 cycle=2/10" },
                    { 1000, "dream 1 10000 aura=219440 at=-10:6 r=3 humans=3000 limit=10000 tag=657 cycle=2/10" },
                    { 2000, "circle 5 2000 at=target exclude=219440 phasemask=1 school=nature pct=50 tankpct=50 weak=1 "
                        "tag=650 cycle=2/10" },
                    { 7000, "soak 2 2000 shift=5:6 need=1 oneclaim=1 aura=219440:1 phasemask=2 tag=654 cycle=2/10" },
                    { 7000, "soak 2 3000 shift=7:-3 need=1 oneclaim=1 aura=219440:1 phasemask=2 tag=654 cycle=2/10" },
                    { 7000, "soak 2 4000 at=member pick=unmarked away=3 need=1 oneclaim=1 aura=219440:1 phasemask=2 "
                        "tag=654 cycle=2/10" },
                    { 7000, "soak 2 5000 at=member pick=unmarked away=3 need=1 oneclaim=1 aura=219440:1 phasemask=2 "
                        "tag=654 cycle=2/10" },
                    { 7000, "soak 2 6000 at=member pick=unmarked away=3 need=1 oneclaim=1 aura=219440:1 phasemask=2 "
                        "tag=654 cycle=2/10" },
                    { 7000, "soak 2 7000 at=member pick=unmarked away=3 need=1 oneclaim=1 aura=219440:1 phasemask=2 "
                        "tag=654 cycle=2/10" },
                    { 15000, "circle 5 1500 at=member pick=unmarked exclude=219440 phasemask=1 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=655 cycle=2/10" },
                    { 15500, "circle 5 1500 at=member pick=unmarked exclude=219440 phasemask=1 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=655 cycle=2/10" },
                    { 20000, "circle 5 2000 at=target exclude=219440 phasemask=1 school=nature pct=50 tankpct=50 "
                        "weak=1 tag=650 cycle=2/10" },
                    { 24000, "circle 6 1000 shift=-2:20 persist=34000 tick=1000 exclude=219440 phasemask=1 "
                        "school=nature pct=20 tankpct=20 tag=651 cycle=2/10" },
                    { 24000, "circle 11 1000 shift=-2:20 persist=34000 tick=1000 aura=219440:1 phasemask=2 "
                        "school=nature pct=20 tankpct=20 tag=652 cycle=2/10" },
                    { 30000, "dream 1 10000 aura=219440 at=-10:6 r=3 humans=3000 limit=10000 tag=657 cycle=2/10" },
                    { 36000, "soak 2 2000 shift=5:6 need=1 oneclaim=1 aura=219440:1 phasemask=2 tag=654 cycle=2/10" },
                    { 36000, "soak 2 3000 shift=7:-3 need=1 oneclaim=1 aura=219440:1 phasemask=2 tag=654 cycle=2/10" },
                    { 36000, "soak 2 4000 at=member pick=unmarked away=3 need=1 oneclaim=1 aura=219440:1 phasemask=2 "
                        "tag=654 cycle=2/10" },
                    { 36000, "soak 2 5000 at=member pick=unmarked away=3 need=1 oneclaim=1 aura=219440:1 phasemask=2 "
                        "tag=654 cycle=2/10" },
                    { 36000, "soak 2 6000 at=member pick=unmarked away=3 need=1 oneclaim=1 aura=219440:1 phasemask=2 "
                        "tag=654 cycle=2/10" },
                    { 36000, "soak 2 7000 at=member pick=unmarked away=3 need=1 oneclaim=1 aura=219440:1 phasemask=2 "
                        "tag=654 cycle=2/10" },
                    { 44000, "circle 5 1500 at=member pick=unmarked exclude=219440 phasemask=1 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=655 cycle=2/10" },
                    { 44500, "circle 5 1500 at=member pick=unmarked exclude=219440 phasemask=1 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=655 cycle=2/10" },
                    { 50000, "circle 5 2000 at=target exclude=219440 phasemask=1 school=nature pct=50 tankpct=50 "
                        "weak=1 tag=650 cycle=2/10" },
                    // row 3, Kresh heroic (D2 KR2, KR5, KR7): a non-tank baiter carries the standing line on the
                    // longest ray (drop=ray, 6 s, no damage), then the slide: the first lane from him through the
                    // farthest player (2.5 s), the Ricochet's legs from each impact re-aimed at the farthest (1.5 s),
                    // each lane lingering 5 s as churn (the churn a copy of its leg: at=last:1 reads the leg's source),
                    // Righting Spin on the last impact 6 s later; four legs, then three at 26 s
                    { 0, "marker 1 pick=nontank cycle=3/10" },
                    { 0, "line 30 6000 to=member pick=marked only=member drop=ray room=40 tele=0 pct=0 tag=664 "
                        "cycle=3/10" },
                    { 6000, "marker 0 cycle=3/10" },
                    { 6000, "line 1 2500 width=6 to=member min=100 reach=1 past=10 school=nature pct=60 tankpct=60 "
                        "weak=1 tag=660 cycle=3/10" },
                    { 6000, "line 1 2500 width=6 to=member min=100 reach=1 past=10 persist=5000 tick=1000 "
                        "school=nature pct=20 tankpct=20 tag=662 cycle=3/10" },
                    { 8500, "line 1 1500 width=6 at=last to=member min=100 reach=1 past=10 school=nature pct=60 "
                        "tankpct=60 weak=1 tag=661 cycle=3/10" },
                    { 8500, "line 1 1500 width=6 at=last:1 to=member min=100 reach=1 past=10 persist=5000 tick=1000 "
                        "school=nature pct=20 tankpct=20 tag=662 cycle=3/10" },
                    { 10000, "line 1 1500 width=6 at=last to=member min=100 reach=1 past=10 school=nature pct=60 "
                        "tankpct=60 weak=1 tag=661 cycle=3/10" },
                    { 10000, "line 1 1500 width=6 at=last:1 to=member min=100 reach=1 past=10 persist=5000 tick=1000 "
                        "school=nature pct=20 tankpct=20 tag=662 cycle=3/10" },
                    { 11500, "line 1 1500 width=6 at=last to=member min=100 reach=1 past=10 school=nature pct=60 "
                        "tankpct=60 weak=1 tag=661 cycle=3/10" },
                    { 11500, "line 1 1500 width=6 at=last:1 to=member min=100 reach=1 past=10 persist=5000 tick=1000 "
                        "school=nature pct=20 tankpct=20 tag=662 cycle=3/10" },
                    { 19000, "circle 8 2000 at=last school=physical pct=60 tankpct=60 weak=1 tag=663 cycle=3/10" },
                    { 26000, "marker 1 pick=nontank cycle=3/10" },
                    { 26000, "line 30 6000 to=member pick=marked only=member drop=ray room=40 tele=0 pct=0 tag=664 "
                        "cycle=3/10" },
                    { 32000, "marker 0 cycle=3/10" },
                    { 32000, "line 1 2500 width=6 to=member min=100 reach=1 past=10 school=nature pct=60 tankpct=60 "
                        "weak=1 tag=660 cycle=3/10" },
                    { 32000, "line 1 2500 width=6 to=member min=100 reach=1 past=10 persist=5000 tick=1000 "
                        "school=nature pct=20 tankpct=20 tag=662 cycle=3/10" },
                    { 34500, "line 1 1500 width=6 at=last to=member min=100 reach=1 past=10 school=nature pct=60 "
                        "tankpct=60 weak=1 tag=661 cycle=3/10" },
                    { 34500, "line 1 1500 width=6 at=last:1 to=member min=100 reach=1 past=10 persist=5000 tick=1000 "
                        "school=nature pct=20 tankpct=20 tag=662 cycle=3/10" },
                    { 36000, "line 1 1500 width=6 at=last to=member min=100 reach=1 past=10 school=nature pct=60 "
                        "tankpct=60 weak=1 tag=661 cycle=3/10" },
                    { 36000, "line 1 1500 width=6 at=last:1 to=member min=100 reach=1 past=10 persist=5000 tick=1000 "
                        "school=nature pct=20 tankpct=20 tag=662 cycle=3/10" },
                    { 42000, "circle 8 2000 at=last school=physical pct=60 tankpct=60 weak=1 tag=663 cycle=3/10" },
                    // row 4, Lord Cobrahn heroic (D3; tags provisional): the open door (two places from the pull, again
                    // at 34 s), the crossing back by the clock (the Waking Light 2 yd off the portal, 16 s and 11 s
                    // after the entry: 4 terror stacks, the timer at 22 / 17 s posts 678), Serpent Strike every 10 s
                    // through any player, the dream's 3 s lane and the waking world's 1.5 s shimmer on the same lane
                    // (to=last); the two bodies' order is a one-world partner (reported: the drill has no phase-2 unit)
                    { 0, "partner 300405 56000 every=15000 grace=3000 apart=8 tag=679 cycle=4/10" },
                    { 1000, "dream 2 10000 aura=219440 at=15:0 r=3 humans=3000 limit=22000 job=2 jobtag=678 "
                        "jobat=16000 jobr=2.5 dwell=1000 tag=676 cycle=4/10" },
                    { 10000, "line 1 3000 width=8 to=member pick=any reach=1 past=15 aura=219440:1 phasemask=2 "
                        "school=nature pct=60 tankpct=60 weak=1 tag=670 cycle=4/10" },
                    { 11500, "line 1 1500 width=8 to=last reach=1 phasemask=1 school=nature pct=60 tankpct=60 weak=1 "
                        "tag=671 cycle=4/10" },
                    { 20000, "line 1 3000 width=8 to=member pick=any reach=1 past=15 aura=219440:1 phasemask=2 "
                        "school=nature pct=60 tankpct=60 weak=1 tag=670 cycle=4/10" },
                    { 21500, "line 1 1500 width=8 to=last reach=1 phasemask=1 school=nature pct=60 tankpct=60 weak=1 "
                        "tag=671 cycle=4/10" },
                    { 30000, "line 1 3000 width=8 to=member pick=any reach=1 past=15 aura=219440:1 phasemask=2 "
                        "school=nature pct=60 tankpct=60 weak=1 tag=670 cycle=4/10" },
                    { 31500, "line 1 1500 width=8 to=last reach=1 phasemask=1 school=nature pct=60 tankpct=60 weak=1 "
                        "tag=671 cycle=4/10" },
                    { 34000, "dream 2 8000 aura=219440 at=15:0 r=3 humans=3000 limit=17000 job=2 jobtag=678 "
                        "jobat=11000 jobr=2.5 dwell=1000 tag=676 cycle=4/10" },
                    { 40000, "line 1 3000 width=8 to=member pick=any reach=1 past=15 aura=219440:1 phasemask=2 "
                        "school=nature pct=60 tankpct=60 weak=1 tag=670 cycle=4/10" },
                    { 41500, "line 1 1500 width=8 to=last reach=1 phasemask=1 school=nature pct=60 tankpct=60 weak=1 "
                        "tag=671 cycle=4/10" },
                    { 50000, "line 1 3000 width=8 to=member pick=any reach=1 past=15 aura=219440:1 phasemask=2 "
                        "school=nature pct=60 tankpct=60 weak=1 tag=670 cycle=4/10" },
                    { 51500, "line 1 1500 width=8 to=last reach=1 phasemask=1 school=nature pct=60 tankpct=60 weak=1 "
                        "tag=671 cycle=4/10" },
                    // row 5, Lord Pythas heroic (D4; tags provisional): a one-place portal at 1 s whose dream object is
                    // the rod (10 yd out, used 1 s); a storm of six 0.5 s circles in both worlds (phasemask 3; two
                    // leave charged ground) and six more in the dream only (twice the count); Storm Leap: a Bait on the
                    // farthest player (10 yd landing), then the clap's 10 yd circle where they stood (a hidden line to
                    // the farthest, at=last); the Eye's 6-25 yd donut at 25 and 55 s; three storms on the planted rod
                    // (20 yd from him), then its 15 yd overload (3 s, never within 3 s of an Eye); a second leap at 38
                    // s and an eight-circle storm at 47 s
                    { 1000, "dream 1 10000 aura=219440 at=-12:8 r=3 humans=3000 limit=12000 job=10 jobtag=687 "
                        "jobat=3000 jobr=2.5 dwell=1000 tag=688 cycle=5/10" },
                    { 7000, "circle 5 2000 at=member pick=any phasemask=3 school=nature pct=50 tankpct=50 weak=1 "
                        "tag=680 cycle=5/10" },
                    { 7250, "circle 5 2000 at=member pick=marked away=4 aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=681 cycle=5/10" },
                    { 7500, "circle 5 2000 away=12 phasemask=3 school=nature pct=50 tankpct=50 weak=1 tag=680 "
                        "cycle=5/10" },
                    { 7500, "circle 5 2000 at=prev persist=5000 tick=1000 phasemask=3 school=nature pct=20 tankpct=20 "
                        "tag=682 cycle=5/10" },
                    { 7750, "circle 5 2000 at=member pick=marked away=4 aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=681 cycle=5/10" },
                    { 8000, "circle 5 2000 at=member pick=any phasemask=3 school=nature pct=50 tankpct=50 weak=1 "
                        "tag=680 cycle=5/10" },
                    { 8250, "circle 5 2000 at=member pick=marked away=4 aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=681 cycle=5/10" },
                    { 8500, "circle 5 2000 away=16 phasemask=3 school=nature pct=50 tankpct=50 weak=1 tag=680 "
                        "cycle=5/10" },
                    { 8500, "circle 5 2000 at=prev persist=5000 tick=1000 phasemask=3 school=nature pct=20 tankpct=20 "
                        "tag=682 cycle=5/10" },
                    { 8750, "circle 5 2000 at=member pick=marked away=4 aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=681 cycle=5/10" },
                    { 9000, "circle 5 2000 away=8 phasemask=3 school=nature pct=50 tankpct=50 weak=1 tag=680 "
                        "cycle=5/10" },
                    { 9250, "circle 5 2000 at=member pick=marked away=4 aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=681 cycle=5/10" },
                    { 9500, "circle 5 2000 away=18 phasemask=3 school=nature pct=50 tankpct=50 weak=1 tag=680 "
                        "cycle=5/10" },
                    { 9750, "circle 5 2000 at=member pick=marked away=4 aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=681 cycle=5/10" },
                    { 10000, "bait 30 1500 rule=farthest r=10 exclude=219440 phasemask=1 school=nature pct=60 "
                        "tankpct=60 weak=1 tag=684 cycle=5/10" },
                    { 11500, "line 1 500 width=1 to=member min=100 reach=1 decoy=1 tag=684 cycle=5/10" },
                    { 11500, "circle 10 2000 at=last exclude=219440 phasemask=1 school=nature pct=60 tankpct=60 weak=1 "
                        "tag=683 cycle=5/10" },
                    { 18000, "circle 5 2000 shift=-20:12 phasemask=3 school=nature pct=50 tankpct=50 weak=1 tag=680 "
                        "cycle=5/10" },
                    { 25000, "donut 25 2500 inner=6 anchor=target exclude=219440 phasemask=1 school=nature pct=60 "
                        "tankpct=60 weak=1 tag=685 cycle=5/10" },
                    { 32000, "circle 5 2000 shift=-20:12 phasemask=3 school=nature pct=50 tankpct=50 weak=1 tag=680 "
                        "cycle=5/10" },
                    { 38000, "bait 30 1500 rule=farthest r=10 exclude=219440 phasemask=1 school=nature pct=60 "
                        "tankpct=60 weak=1 tag=684 cycle=5/10" },
                    { 39500, "line 1 500 width=1 to=member min=100 reach=1 decoy=1 tag=684 cycle=5/10" },
                    { 39500, "circle 10 2000 at=last exclude=219440 phasemask=1 school=nature pct=60 tankpct=60 weak=1 "
                        "tag=683 cycle=5/10" },
                    { 40000, "circle 5 2000 shift=-20:12 phasemask=3 school=nature pct=50 tankpct=50 weak=1 tag=680 "
                        "cycle=5/10" },
                    { 43000, "circle 15 3000 shift=-20:12 exclude=219440 phasemask=1 school=nature pct=60 tankpct=60 "
                        "weak=1 tag=686 cycle=5/10" },
                    { 47000, "circle 5 2000 at=member pick=any phasemask=3 school=nature pct=50 tankpct=50 weak=1 "
                        "tag=680 cycle=5/10" },
                    { 47500, "circle 5 2000 away=12 phasemask=3 school=nature pct=50 tankpct=50 weak=1 tag=680 "
                        "cycle=5/10" },
                    { 48000, "circle 5 2000 at=member pick=any phasemask=3 school=nature pct=50 tankpct=50 weak=1 "
                        "tag=680 cycle=5/10" },
                    { 48500, "circle 5 2000 away=16 phasemask=3 school=nature pct=50 tankpct=50 weak=1 tag=680 "
                        "cycle=5/10" },
                    { 49000, "circle 5 2000 away=8 phasemask=3 school=nature pct=50 tankpct=50 weak=1 tag=680 "
                        "cycle=5/10" },
                    { 49500, "circle 5 2000 at=member pick=any phasemask=3 school=nature pct=50 tankpct=50 weak=1 "
                        "tag=680 cycle=5/10" },
                    { 50000, "circle 5 2000 away=18 phasemask=3 school=nature pct=50 tankpct=50 weak=1 tag=680 "
                        "cycle=5/10" },
                    { 50500, "circle 5 2000 away=14 phasemask=3 school=nature pct=50 tankpct=50 weak=1 tag=680 "
                        "cycle=5/10" },
                    { 55000, "donut 25 2500 inner=6 anchor=target exclude=219440 phasemask=1 school=nature pct=60 "
                        "tankpct=60 weak=1 tag=685 cycle=5/10" },
                    // row 6, Skum heroic (D5 SK1-SK9): Static is Marked (drill), the move cost above 4 (live 12) for
                    // the cycle and no drain but a stalagmite's; two drain trips (a carrier at 6 Marked, a 3 yd Stack
                    // on a stalagmite for 6 s); the tank's park circle beside a stalagmite (nobody eligible; the stand-
                    // in chases its tank outside the Stampede); the Stampede: a fixed 8 yd lane out, the stand-in walks
                    // it, a stalactite at the wall, the lane back; the tank held within 6 yd of where it stood
                    // meanwhile (699: D5's risk, chasing a running Skum); the Live Floor twice (three 90 degree
                    // quarters, 4 s then 6 s, the blue safe quarter moving); Sparking Pools; Chained Bolt's 8 yd Spread
                    { 0, "movecost 4 58000 band=0 cycle=6/10" },
                    { 0, "circle 4 1000 shift=-10:10 park=1 aura=205009:9:9 tele=0 persist=58000 tick=1000 pct=0 "
                        "tag=697 cycle=6/10" },
                    { 0, "chase 25 14000 home=1 cycle=6/10" },
                    { 2000, "marker 6 pick=any cycle=6/10" },
                    { 2000, "stack 3 4000 anchor=point shift=12:-14 aura=205009:5 persist=6000 tick=1000 tag=696 "
                        "cycle=6/10" },
                    { 5000, "spread 8 1800 school=nature pct=30 tankpct=30 tag=693 cycle=6/10" },
                    { 8000, "circle 4 2000 at=member pick=any school=nature pct=50 tankpct=50 weak=1 tag=691 "
                        "cycle=6/10" },
                    { 8000, "circle 4 2000 at=prev persist=20000 tick=1000 school=nature pct=20 tankpct=20 tag=691 "
                        "cycle=6/10" },
                    { 12000, "marker 0 cycle=6/10" },
                    { 15000, "line 25 2500 width=8 offset=90 school=nature pct=60 tankpct=60 weak=1 tag=690 "
                        "cycle=6/10" },
                    { 15000, "leash 6 9000 role=tank anchor=self tag=699 cycle=6/10" },
                    { 17500, "walk 25 2000 offset=90 cycle=6/10" },
                    { 17500, "circle 4 2000 at=last school=nature pct=50 tankpct=50 weak=1 tag=692 cycle=6/10" },
                    { 19500, "line 25 2500 width=8 at=target offset=270 school=nature pct=60 tankpct=60 weak=1 tag=690 "
                        "cycle=6/10" },
                    { 22000, "walk 25 2000 offset=270 cycle=6/10" },
                    { 24000, "chase 25 34000 home=1 cycle=6/10" },
                    { 26000, "cone 26 4000 angle=90 offset=0 school=nature pct=60 tankpct=60 weak=1 tag=698 "
                        "cycle=6/10" },
                    { 26000, "cone 26 4000 angle=90 offset=0 persist=6000 tick=1000 school=nature pct=30 tankpct=30 "
                        "tag=698 cycle=6/10" },
                    { 26000, "cone 26 4000 angle=90 offset=90 school=nature pct=60 tankpct=60 weak=1 tag=698 "
                        "cycle=6/10" },
                    { 26000, "cone 26 4000 angle=90 offset=90 persist=6000 tick=1000 school=nature pct=30 tankpct=30 "
                        "tag=698 cycle=6/10" },
                    { 26000, "cone 26 4000 angle=90 offset=180 school=nature pct=60 tankpct=60 weak=1 tag=698 "
                        "cycle=6/10" },
                    { 26000, "cone 26 4000 angle=90 offset=180 persist=6000 tick=1000 school=nature pct=30 tankpct=30 "
                        "tag=698 cycle=6/10" },
                    { 26000, "cone 26 4000 angle=90 offset=270 decoy=1 color=blue tag=698 cycle=6/10" },
                    { 36000, "circle 4 2000 at=member pick=any school=nature pct=50 tankpct=50 weak=1 tag=691 "
                        "cycle=6/10" },
                    { 36000, "circle 4 2000 at=prev persist=20000 tick=1000 school=nature pct=20 tankpct=20 tag=691 "
                        "cycle=6/10" },
                    { 38000, "marker 6 pick=any cycle=6/10" },
                    { 38000, "stack 3 4000 anchor=point shift=-10:10 aura=205009:5 persist=6000 tick=1000 tag=696 "
                        "cycle=6/10" },
                    { 41000, "spread 8 1800 school=nature pct=30 tankpct=30 tag=693 cycle=6/10" },
                    { 48000, "marker 0 cycle=6/10" },
                    { 48000, "cone 26 4000 angle=90 offset=90 school=nature pct=60 tankpct=60 weak=1 tag=698 "
                        "cycle=6/10" },
                    { 48000, "cone 26 4000 angle=90 offset=90 persist=6000 tick=1000 school=nature pct=30 tankpct=30 "
                        "tag=698 cycle=6/10" },
                    { 48000, "cone 26 4000 angle=90 offset=180 school=nature pct=60 tankpct=60 weak=1 tag=698 "
                        "cycle=6/10" },
                    { 48000, "cone 26 4000 angle=90 offset=180 persist=6000 tick=1000 school=nature pct=30 tankpct=30 "
                        "tag=698 cycle=6/10" },
                    { 48000, "cone 26 4000 angle=90 offset=270 school=nature pct=60 tankpct=60 weak=1 tag=698 "
                        "cycle=6/10" },
                    { 48000, "cone 26 4000 angle=90 offset=270 persist=6000 tick=1000 school=nature pct=30 tankpct=30 "
                        "tag=698 cycle=6/10" },
                    { 48000, "cone 26 4000 angle=90 offset=0 decoy=1 color=blue tag=698 cycle=6/10" },
                    // row 7, Lord Serpentis heroic (D7; tags provisional): Kill Command every 10 s at a waking player,
                    // the three pets' shapes on one name (Zephyra's cone from her hover, Ripclaw's pounce, Old Coil's
                    // lane from his coil), the dream biting back on a dreamer; a two-place portal at 1 and 31 s, the
                    // soothe a 2 s held Soak on the pet's dream self (the dream object 8 yd out); feral once (everyone
                    // named) at 54 s; Healing Touch kicks; the kill order a partner flipping every 20 s (a raise
                    // changing the least Kingsblood; reported: the drill sets no stacks on units)
                    { 0, "partner 300405 56000 every=20000 grace=3000 apart=8 tag=707 cycle=7/10" },
                    { 1000, "dream 2 10000 aura=219440 at=-8:-12 r=3 humans=3000 limit=12000 job=8 jobtag=703 "
                        "jobat=2000 jobr=2.5 dwell=2000 tag=704 cycle=7/10" },
                    { 4000, "cone 20 2000 angle=60 shift=6:8 to=member pick=unmarked fix=1 exclude=219440 phasemask=1 "
                        "school=nature pct=50 tankpct=50 weak=1 tag=700 cycle=7/10" },
                    { 4000, "circle 6 2000 at=member pick=same exclude=219440 phasemask=1 school=physical pct=50 "
                        "tankpct=50 weak=1 tag=701 cycle=7/10" },
                    { 4000, "line 25 2000 width=6 shift=-6:-8 to=member pick=same fix=1 phasemask=1 school=physical "
                        "pct=50 tankpct=50 weak=1 tag=702 cycle=7/10" },
                    { 14000, "cone 20 2000 angle=60 shift=6:8 to=member pick=unmarked fix=1 exclude=219440 phasemask=1 "
                        "school=nature pct=50 tankpct=50 weak=1 tag=700 cycle=7/10" },
                    { 14000, "circle 6 2000 at=member pick=same exclude=219440 phasemask=1 school=physical pct=50 "
                        "tankpct=50 weak=1 tag=701 cycle=7/10" },
                    { 14000, "line 25 2000 width=6 shift=-6:-8 to=member pick=same fix=1 phasemask=1 school=physical "
                        "pct=50 tankpct=50 weak=1 tag=702 cycle=7/10" },
                    { 14000, "cone 20 2000 angle=60 shift=6:8 to=member pick=marked fix=1 aura=219440:1 phasemask=2 "
                        "school=nature pct=50 tankpct=50 weak=1 tag=700 cycle=7/10" },
                    { 14000, "circle 6 2000 at=member pick=same aura=219440:1 phasemask=2 school=physical pct=50 "
                        "tankpct=50 weak=1 tag=701 cycle=7/10" },
                    { 20000, "cast 205010 2500 kick=1 tag=706 cycle=7/10" },
                    { 24000, "cone 20 2000 angle=60 shift=6:8 to=member pick=unmarked fix=1 exclude=219440 phasemask=1 "
                        "school=nature pct=50 tankpct=50 weak=1 tag=700 cycle=7/10" },
                    { 24000, "circle 6 2000 at=member pick=same exclude=219440 phasemask=1 school=physical pct=50 "
                        "tankpct=50 weak=1 tag=701 cycle=7/10" },
                    { 24000, "line 25 2000 width=6 shift=-6:-8 to=member pick=same fix=1 phasemask=1 school=physical "
                        "pct=50 tankpct=50 weak=1 tag=702 cycle=7/10" },
                    { 31000, "dream 2 10000 aura=219440 at=-8:-12 r=3 humans=3000 limit=12000 job=8 jobtag=703 "
                        "jobat=2000 jobr=2.5 dwell=2000 tag=704 cycle=7/10" },
                    { 34000, "cone 20 2000 angle=60 shift=6:8 to=member pick=unmarked fix=1 exclude=219440 phasemask=1 "
                        "school=nature pct=50 tankpct=50 weak=1 tag=700 cycle=7/10" },
                    { 34000, "circle 6 2000 at=member pick=same exclude=219440 phasemask=1 school=physical pct=50 "
                        "tankpct=50 weak=1 tag=701 cycle=7/10" },
                    { 34000, "line 25 2000 width=6 shift=-6:-8 to=member pick=same fix=1 phasemask=1 school=physical "
                        "pct=50 tankpct=50 weak=1 tag=702 cycle=7/10" },
                    { 40000, "cast 205010 2500 kick=1 tag=706 cycle=7/10" },
                    { 44000, "cone 20 2000 angle=60 shift=6:8 to=member pick=unmarked fix=1 exclude=219440 phasemask=1 "
                        "school=nature pct=50 tankpct=50 weak=1 tag=700 cycle=7/10" },
                    { 44000, "circle 6 2000 at=member pick=same exclude=219440 phasemask=1 school=physical pct=50 "
                        "tankpct=50 weak=1 tag=701 cycle=7/10" },
                    { 44000, "line 25 2000 width=6 shift=-6:-8 to=member pick=same fix=1 phasemask=1 school=physical "
                        "pct=50 tankpct=50 weak=1 tag=702 cycle=7/10" },
                    { 44000, "cone 20 2000 angle=60 shift=6:8 to=member pick=marked fix=1 aura=219440:1 phasemask=2 "
                        "school=nature pct=50 tankpct=50 weak=1 tag=700 cycle=7/10" },
                    { 44000, "circle 6 2000 at=member pick=same aura=219440:1 phasemask=2 school=physical pct=50 "
                        "tankpct=50 weak=1 tag=701 cycle=7/10" },
                    { 54000, "circle 6 2000 at=each phasemask=3 school=physical pct=50 tankpct=50 weak=1 tag=701 "
                        "cycle=7/10" },
                    // row 8, Verdan the Everliving heroic (D8; the scripted Spot fallback, §7 #10 A: frontalAims is a
                    // descriptor rule no drill step sets): every 16 s two non-tanks are named (Marked) with a Spot in
                    // his reach 9.8 yd ahead of him (70% of the Slam), the vines land under them 3 s later (2 s: they
                    // leave), the tank's aim Spot 6 yd out on his facing (held), then the Slam (90 degrees, 14 to 18 yd
                    // as the stacks grow, the tank included, facing held); Earthshaker's 12 yd between; the stand-in
                    // chases its tank
                    { 0, "chase 25 58000 home=1 cycle=8/10" },
                    { 1000, "marker 1 pick=nontank cycle=8/10" },
                    { 1000, "marker 1 pick=nontank cycle=8/10" },
                    { 1000, "spot 2.5 3000 ring=3 at=target along=target shift=9.8:0 aura=205009:1 tag=713 "
                        "cycle=8/10" },
                    { 4000, "circle 4 2000 at=each aura=205009:1 school=nature pct=50 tankpct=50 weak=1 tag=712 "
                        "cycle=8/10" },
                    { 5000, "spot 2.5 3000 ring=0 at=target along=target shift=6:0 role=tank holdfacing=1 tag=714 "
                        "cycle=8/10" },
                    { 6000, "marker 0 cycle=8/10" },
                    { 7000, "cone 14 2000 angle=90 anchor=target holdfacing=1 school=nature pct=100 tankpct=100 weak=1 "
                        "tag=710 cycle=8/10" },
                    { 13000, "circle 12 2500 anchor=target school=nature pct=100 tankpct=100 weak=1 tag=711 "
                        "cycle=8/10" },
                    { 17000, "marker 1 pick=nontank cycle=8/10" },
                    { 17000, "marker 1 pick=nontank cycle=8/10" },
                    { 17000, "spot 2.5 3000 ring=3 at=target along=target shift=9.8:0 aura=205009:1 tag=713 "
                        "cycle=8/10" },
                    { 20000, "circle 4 2000 at=each aura=205009:1 school=nature pct=50 tankpct=50 weak=1 tag=712 "
                        "cycle=8/10" },
                    { 21000, "spot 2.5 3000 ring=0 at=target along=target shift=6:0 role=tank holdfacing=1 tag=714 "
                        "cycle=8/10" },
                    { 22000, "marker 0 cycle=8/10" },
                    { 23000, "cone 16 2000 angle=90 anchor=target holdfacing=1 school=nature pct=100 tankpct=100 "
                        "weak=1 tag=710 cycle=8/10" },
                    { 29000, "circle 12 2500 anchor=target school=nature pct=100 tankpct=100 weak=1 tag=711 "
                        "cycle=8/10" },
                    { 33000, "marker 1 pick=nontank cycle=8/10" },
                    { 33000, "marker 1 pick=nontank cycle=8/10" },
                    { 33000, "spot 2.5 3000 ring=3 at=target along=target shift=9.8:0 aura=205009:1 tag=713 "
                        "cycle=8/10" },
                    { 36000, "circle 4 2000 at=each aura=205009:1 school=nature pct=50 tankpct=50 weak=1 tag=712 "
                        "cycle=8/10" },
                    { 37000, "spot 2.5 3000 ring=0 at=target along=target shift=6:0 role=tank holdfacing=1 tag=714 "
                        "cycle=8/10" },
                    { 38000, "marker 0 cycle=8/10" },
                    { 39000, "cone 16 2000 angle=90 anchor=target holdfacing=1 school=nature pct=100 tankpct=100 "
                        "weak=1 tag=710 cycle=8/10" },
                    { 45000, "circle 12 2500 anchor=target school=nature pct=100 tankpct=100 weak=1 tag=711 "
                        "cycle=8/10" },
                    { 49000, "marker 1 pick=nontank cycle=8/10" },
                    { 49000, "marker 1 pick=nontank cycle=8/10" },
                    { 49000, "spot 2.5 3000 ring=3 at=target along=target shift=9.8:0 aura=205009:1 tag=713 "
                        "cycle=8/10" },
                    { 52000, "circle 4 2000 at=each aura=205009:1 school=nature pct=50 tankpct=50 weak=1 tag=712 "
                        "cycle=8/10" },
                    { 53000, "spot 2.5 3000 ring=0 at=target along=target shift=6:0 role=tank holdfacing=1 tag=714 "
                        "cycle=8/10" },
                    { 54000, "marker 0 cycle=8/10" },
                    { 55000, "cone 18 2000 angle=90 anchor=target holdfacing=1 school=nature pct=100 tankpct=100 "
                        "weak=1 tag=710 cycle=8/10" },
                    // rows 9 and 10, Mutanus (D9 heroic, then D9H; tags provisional). Row 9 (0-29 s): tank-only 20 yd
                    // keep-away circles (no damage) on a fixed thorn pile, an ectoplasm crawling in from 30 yd (re-
                    // registered 3 yd closer every 3 s) and the dreamers' thorns landing by the portal at 19 s; the
                    // stand-in chases its tank and `saturated` posts 721 each second it stands in one (Devour's reach);
                    // a two-place portal (the thorns a 1 s dream object), the dream lunge at a dreamer, Thundercrack 12
                    // yd, Terrify. Row 10 (30-54 s, reported): everyone swallowed (`dream all`, the tank too, 24 s: the
                    // pull-out is the timer), the safe circle on the bed 8 yd behind him shrinking 30 to 8 yd (a
                    // burning donut and the bots' bounds re-registered each second), Thundercrack and the four echoes
                    // inside
                    { 0, "chase 25 29000 home=1 cycle=9/10" },
                    { 0, "saturated 1000 29000 tag=721 cycle=9/10" },
                    { 0, "circle 20 1000 shift=-24:14 role=tank persist=28000 tick=1000 pct=0 tag=720 cycle=9/10" },
                    { 0, "circle 20 1000 shift=-22:-16 role=tank persist=28000 tick=1000 pct=0 tag=720 cycle=9/10" },
                    { 1000, "dream 2 8000 aura=219440 at=-16:-4 r=3 humans=3000 limit=12000 job=8 jobtag=723 "
                        "jobat=3000 jobr=2.5 dwell=1000 tag=722 cycle=9/10" },
                    { 4000, "circle 20 1000 shift=30:0 role=tank persist=3000 tick=1000 pct=0 tag=720 cycle=9/10" },
                    { 7000, "circle 20 1000 shift=27:0 role=tank persist=3000 tick=1000 pct=0 tag=720 cycle=9/10" },
                    { 8000, "cone 12 2000 angle=60 shift=-14:-4 to=member pick=marked fix=1 aura=219440:1 phasemask=2 "
                        "school=shadow pct=50 tankpct=50 weak=1 tag=726 cycle=9/10" },
                    { 9000, "circle 12 2000 anchor=target exclude=219440 phasemask=1 school=nature pct=60 tankpct=60 "
                        "weak=1 tag=724 cycle=9/10" },
                    { 10000, "circle 20 1000 shift=24:0 role=tank persist=3000 tick=1000 pct=0 tag=720 cycle=9/10" },
                    { 12000, "cone 12 2000 angle=60 shift=-14:-4 to=member pick=marked fix=1 aura=219440:1 phasemask=2 "
                        "school=shadow pct=50 tankpct=50 weak=1 tag=726 cycle=9/10" },
                    { 13000, "circle 20 1000 shift=21:0 role=tank persist=3000 tick=1000 pct=0 tag=720 cycle=9/10" },
                    { 14000, "gaze 40 2000 arc=180 exclude=219440 phasemask=1 school=shadow pct=30 tankpct=30 weak=1 "
                        "tag=725 cycle=9/10" },
                    { 16000, "cone 12 2000 angle=60 shift=-14:-4 to=member pick=marked fix=1 aura=219440:1 phasemask=2 "
                        "school=shadow pct=50 tankpct=50 weak=1 tag=726 cycle=9/10" },
                    { 19000, "circle 20 1000 shift=-16:-4 role=tank persist=9000 tick=1000 pct=0 tag=720 cycle=9/10" },
                    { 24000, "circle 12 2000 anchor=target exclude=219440 phasemask=1 school=nature pct=60 tankpct=60 "
                        "weak=1 tag=724 cycle=9/10" },
                    { 30000, "dream all 0 aura=219440 limit=24000 tag=730 cycle=9/10" },
                    { 31000, "donut 50 1000 inner=30 shift=-8:0 inside=29:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 32000, "donut 50 1000 inner=29 shift=-8:0 inside=28:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 33000, "donut 50 1000 inner=28 shift=-8:0 inside=27:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 33000, "circle 12 2000 anchor=target aura=219440:1 phasemask=2 school=nature pct=75 tankpct=75 "
                        "weak=1 tag=739 cycle=9/10" },
                    { 34000, "donut 50 1000 inner=27 shift=-8:0 inside=26:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 35000, "donut 50 1000 inner=26 shift=-8:0 inside=25:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 36000, "donut 50 1000 inner=25 shift=-8:0 inside=24:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 36000, "circle 5 2000 at=member pick=fresh aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=732 cycle=9/10" },
                    { 36000, "circle 5 2000 at=member pick=fresh aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=732 cycle=9/10" },
                    { 36000, "circle 5 2000 at=member pick=fresh aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=732 cycle=9/10" },
                    { 37000, "donut 50 1000 inner=24 shift=-8:0 inside=23:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 38000, "donut 50 1000 inner=23 shift=-8:0 inside=22:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 39000, "donut 50 1000 inner=22 shift=-8:0 inside=21:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 39000, "circle 5 2000 at=member pick=any aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=733 cycle=9/10" },
                    { 39500, "circle 5 2000 shift=-8:0 away=10 aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=733 cycle=9/10" },
                    { 40000, "donut 50 1000 inner=21 shift=-8:0 inside=20:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 40000, "circle 5 2000 at=member pick=any aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=733 cycle=9/10" },
                    { 40500, "circle 5 2000 shift=-8:0 away=14 aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=733 cycle=9/10" },
                    { 41000, "donut 50 1000 inner=20 shift=-8:0 inside=19:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 41000, "circle 5 2000 shift=-8:0 away=6 aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=733 cycle=9/10" },
                    { 41500, "circle 5 2000 at=member pick=any aura=219440:1 phasemask=2 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=733 cycle=9/10" },
                    { 42000, "donut 50 1000 inner=19 shift=-8:0 inside=18:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 42000, "line 1 2000 width=8 to=member pick=any reach=1 past=10 aura=219440:1 phasemask=2 "
                        "school=nature pct=60 tankpct=60 weak=1 tag=735 cycle=9/10" },
                    { 43000, "donut 50 1000 inner=18 shift=-8:0 inside=17:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 44000, "donut 50 1000 inner=17 shift=-8:0 inside=16:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 44000, "cone 20 2000 angle=60 shift=6:8 to=member pick=any fix=1 aura=219440:1 phasemask=2 "
                        "school=nature pct=50 tankpct=50 weak=1 tag=734 cycle=9/10" },
                    { 45000, "donut 50 1000 inner=16 shift=-8:0 inside=15:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 46000, "donut 50 1000 inner=15 shift=-8:0 inside=14:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 47000, "donut 50 1000 inner=14 shift=-8:0 inside=13:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 48000, "donut 50 1000 inner=13 shift=-8:0 inside=12:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 48000, "circle 12 2000 anchor=target aura=219440:1 phasemask=2 school=nature pct=75 tankpct=75 "
                        "weak=1 tag=739 cycle=9/10" },
                    { 49000, "donut 50 1000 inner=12 shift=-8:0 inside=11:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 50000, "donut 50 1000 inner=11 shift=-8:0 inside=10:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 50000, "line 25 2000 width=6 shift=-6:-8 to=member pick=any fix=1 aura=219440:1 phasemask=2 "
                        "school=physical pct=50 tankpct=50 weak=1 tag=734 cycle=9/10" },
                    { 51000, "donut 50 1000 inner=10 shift=-8:0 inside=9:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 52000, "donut 50 1000 inner=9 shift=-8:0 inside=8:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                    { 52000, "line 1 2000 width=8 to=member pick=any reach=1 past=10 aura=219440:1 phasemask=2 "
                        "school=nature pct=60 tankpct=60 weak=1 tag=735 cycle=9/10" },
                    { 53000, "donut 50 1000 inner=8 shift=-8:0 inside=7:-8 aura=219440:1 phasemask=2 school=shadow "
                        "pct=30 tankpct=30 tag=731 cycle=9/10" },
                }, 10 },    // ten cycles a run (600 s): the sweep runs wailing-caverns-shapes:10 --duration 600
            { "razorfen-kraul-shapes", "one boss a cycle: Roogug's slicks, Spark and chain, the Belch kept off the "
                "slicks, Jargba's bodies, Aggem's thorns on the dazed boar, Ramtusk's holder and banner, Halmgar's "
                "slowed member on a totem, Agathelos's Gore and Sweep, the Blind Hunter's strict silence, Charlga's "
                "pools, her stains and the hard mode's walkers", 60000, false, {
                    // row 1, cycle 0, Roogug heroic (D1; HANDOFF §3.9 row 1): a 10 yd Spread 1.5 s before each Pour;
                    // Pours every 12 s from 6 s (5 yd unlit slicks, pct=0); a chain-1 Spark is never kicked (nokick=1)
                    // and its slick lights as the 3 s cast ends (60%), then burns 20 s; a chain-2+ Spark is kicked
                    // (kick=1) and nothing lights. Both Sparks are spell 205012 with flip=1: one entry switched per
                    // cast (F17). The fixed slicks 14:8, 14:16, 14:24 are 8 yd apart (a chain by touch, permanent unlit
                    // on heroic); at 50 s a Belch crosses the first and the whole chain lights (60%), then burns
                    { 4500, "spread 10 1500 pct=0 tankpct=0 tag=754 cycle=0/10" },
                    { 6000, "circle 5 1000 at=member pick=fresh persist=3000 tick=1000 pct=0 tankpct=0 tag=750 "
                        "cycle=0/10" },
                    { 7000, "cast 205012 3000 nokick=1 flip=1 tag=752 cycle=0/10" },
                    { 7000, "circle 5 3000 at=prev school=fire pct=60 tankpct=60 weak=1 tag=755 cycle=0/10" },
                    { 10000, "circle 5 500 at=prev persist=19500 tick=1000 school=fire pct=20 tankpct=20 tag=751 "
                        "cycle=0/10" },
                    { 16500, "spread 10 1500 pct=0 tankpct=0 tag=754 cycle=0/10" },
                    { 18000, "circle 5 1000 shift=14:8 persist=41000 tick=1000 pct=0 tankpct=0 tag=750 cycle=0/10" },
                    { 18000, "circle 5 1000 shift=14:16 persist=41000 tick=1000 pct=0 tankpct=0 tag=750 cycle=0/10" },
                    { 19000, "cast 205012 3000 kick=1 flip=1 tag=753 cycle=0/10" },
                    { 28500, "spread 10 1500 pct=0 tankpct=0 tag=754 cycle=0/10" },
                    { 30000, "circle 5 1000 at=member pick=fresh persist=3000 tick=1000 pct=0 tankpct=0 tag=750 "
                        "cycle=0/10" },
                    { 31000, "cast 205012 3000 nokick=1 flip=1 tag=752 cycle=0/10" },
                    { 31000, "circle 5 3000 at=prev school=fire pct=60 tankpct=60 weak=1 tag=755 cycle=0/10" },
                    { 34000, "circle 5 500 at=prev persist=19500 tick=1000 school=fire pct=20 tankpct=20 tag=751 "
                        "cycle=0/10" },
                    { 40500, "spread 10 1500 pct=0 tankpct=0 tag=754 cycle=0/10" },
                    { 42000, "circle 5 1000 shift=14:24 persist=17000 tick=1000 pct=0 tankpct=0 tag=750 cycle=0/10" },
                    { 43000, "cast 205012 3000 kick=1 flip=1 tag=753 cycle=0/10" },
                    { 50000, "cone 20 2000 angle=60 offset=30 school=fire pct=50 tankpct=50 weak=1 tag=757 "
                        "cycle=0/10" },
                    { 50000, "circle 5 2000 shift=14:8 school=fire pct=60 tankpct=60 weak=1 tag=756 cycle=0/10" },
                    { 50000, "circle 5 2000 shift=14:16 school=fire pct=60 tankpct=60 weak=1 tag=756 cycle=0/10" },
                    { 50000, "circle 5 2000 shift=14:24 school=fire pct=60 tankpct=60 weak=1 tag=756 cycle=0/10" },
                    { 52000, "circle 5 500 shift=14:8 persist=7500 tick=1000 school=fire pct=20 tankpct=20 tag=751 "
                        "cycle=0/10" },
                    { 52000, "circle 5 500 shift=14:16 persist=7500 tick=1000 school=fire pct=20 tankpct=20 tag=751 "
                        "cycle=0/10" },
                    { 52000, "circle 5 500 shift=14:24 persist=7500 tick=1000 school=fire pct=20 tankpct=20 tag=751 "
                        "cycle=0/10" },
                    // row 2, cycle 1, Roogug heroic (D1): four unlit slicks from the start and a Pour at 24 s
                    // (permanent, pct=0); the Belch every 12 s from 6 s, a 60 degree 20 yd cone at a random member (the
                    // tank included), its carrier given the live slicks as Avoid circles and a clear center line as the
                    // cast registers (drop=avoid,clear: §7 #9 A, F18); judge=clear posts 761 on the carrier when the
                    // cone lies over a live slick at its resolve
                    { 0, "circle 5 1000 shift=12:10 persist=58000 tick=1000 pct=0 tankpct=0 tag=762 cycle=1/10" },
                    { 0, "circle 5 1000 shift=12:-10 persist=58000 tick=1000 pct=0 tankpct=0 tag=762 cycle=1/10" },
                    { 0, "circle 5 1000 shift=-10:12 persist=58000 tick=1000 pct=0 tankpct=0 tag=762 cycle=1/10" },
                    { 0, "circle 5 1000 shift=-12:-8 persist=58000 tick=1000 pct=0 tankpct=0 tag=762 cycle=1/10" },
                    { 6000, "cone 20 2000 angle=60 to=member pick=fresh drop=avoid,clear judge=clear school=fire "
                        "pct=50 tankpct=50 weak=1 tag=760 cycle=1/10" },
                    { 18000, "cone 20 2000 angle=60 to=member pick=fresh drop=avoid,clear judge=clear school=fire "
                        "pct=50 tankpct=50 weak=1 tag=760 cycle=1/10" },
                    { 24000, "circle 5 1000 at=member pick=fresh persist=34000 tick=1000 pct=0 tankpct=0 tag=762 "
                        "cycle=1/10" },
                    { 30000, "cone 20 2000 angle=60 to=member pick=fresh drop=avoid,clear judge=clear school=fire "
                        "pct=50 tankpct=50 weak=1 tag=760 cycle=1/10" },
                    { 42000, "cone 20 2000 angle=60 to=member pick=fresh drop=avoid,clear judge=clear school=fire "
                        "pct=50 tankpct=50 weak=1 tag=760 cycle=1/10" },
                    { 54000, "cone 20 2000 angle=60 to=member pick=fresh drop=avoid,clear judge=clear school=fire "
                        "pct=50 tankpct=50 weak=1 tag=760 cycle=1/10" },
                    // row 3, cycle 2, Death Speaker Jargba normal (D2): three Dominate Minds (2, 12, 40 s): a member's
                    // body beside it (clone, Clone Me! 45204 cast by the member; a tank target, ignored by the DPS),
                    // two held at once from 12 to 28 s; Borrowed Might (8 yd cone) and Fury (8 yd circle) on a body,
                    // Aim at a random member, Borrowed Mending cast by the newest body (kick=1 by=twin); each body
                    // falls at its end and its owner holds Reclaim, a 6 s owner-only Soak on the spot (at=prev
                    // only=member pick=same)
                    { 2000, "clone 300404 26000 pick=fresh look=45204 loose=771 tag=770 cycle=2/10" },
                    { 5000, "cone 8 2000 angle=90 anchor=twin school=physical pct=40 tankpct=40 weak=1 tag=772 "
                        "cycle=2/10" },
                    { 8000, "circle 8 2000 anchor=twin school=shadow pct=40 tankpct=40 weak=1 tag=773 cycle=2/10" },
                    { 9000, "circle 5 2000 at=member pick=any school=shadow pct=30 tankpct=30 weak=1 tag=775 "
                        "cycle=2/10" },
                    { 12000, "clone 300404 24000 pick=fresh look=45204 loose=771 tag=770 cycle=2/10" },
                    { 14000, "cast 205011 2500 kick=1 by=twin tag=774 cycle=2/10" },
                    { 15000, "cone 8 2000 angle=90 anchor=twin:1 school=physical pct=40 tankpct=40 weak=1 tag=772 "
                        "cycle=2/10" },
                    { 17000, "circle 8 2000 anchor=twin school=shadow pct=40 tankpct=40 weak=1 tag=773 cycle=2/10" },
                    { 20000, "cast 205011 2500 kick=1 by=twin tag=774 cycle=2/10" },
                    { 21000, "circle 5 2000 at=member pick=any school=shadow pct=30 tankpct=30 weak=1 tag=775 "
                        "cycle=2/10" },
                    { 23000, "cone 8 2000 angle=90 anchor=twin:1 school=physical pct=40 tankpct=40 weak=1 tag=772 "
                        "cycle=2/10" },
                    { 25000, "circle 8 2000 anchor=twin school=shadow pct=40 tankpct=40 weak=1 tag=773 cycle=2/10" },
                    { 28500, "soak 3 6000 at=prev only=member pick=same need=1 tag=776 cycle=2/10" },
                    { 29000, "cone 8 2000 angle=90 anchor=twin school=physical pct=40 tankpct=40 weak=1 tag=772 "
                        "cycle=2/10" },
                    { 33000, "circle 8 2000 anchor=twin school=shadow pct=40 tankpct=40 weak=1 tag=773 cycle=2/10" },
                    { 36500, "soak 3 6000 at=prev only=member pick=same need=1 tag=776 cycle=2/10" },
                    { 40000, "clone 300404 13000 pick=fresh look=45204 loose=771 tag=770 cycle=2/10" },
                    { 43000, "cone 8 2000 angle=90 anchor=twin school=physical pct=40 tankpct=40 weak=1 tag=772 "
                        "cycle=2/10" },
                    { 46000, "cast 205011 2500 kick=1 by=twin tag=774 cycle=2/10" },
                    { 49000, "circle 8 2000 anchor=twin school=shadow pct=40 tankpct=40 weak=1 tag=773 cycle=2/10" },
                    { 50000, "circle 5 2000 at=member pick=any school=shadow pct=30 tankpct=30 weak=1 tag=775 "
                        "cycle=2/10" },
                    { 53500, "soak 3 6000 at=prev only=member pick=same need=1 tag=776 cycle=2/10" },
                    // row 4, cycle 3, Aggem Thorncurse heroic (D3): Thorncurse is Marked (drill) 1, its 5 yd Spread
                    // judged every second (10%); the boar's 4 yd lanes through a member every 8 s (the next from the
                    // last one's end: a moving boar), the carriers within 5 yd of the dazed boar at the lane's end for
                    // 3 s (a Stack, eligibility Marked); one non-tank carrier, then two at 29 s, the tank one of them
                    // (on one boar: they keep 5 yd apart round it)
                    { 1000, "marker 1 pick=nontank cycle=3/10" },
                    { 1000, "spread 5 1000 self=205009:1 persist=26000 tick=1000 school=nature pct=10 tankpct=10 "
                        "tag=780 cycle=3/10" },
                    { 4000, "line 30 2500 width=4 shift=-14:12 to=member pick=fresh reach=1 past=6 school=physical "
                        "pct=60 tankpct=60 weak=1 tag=781 cycle=3/10" },
                    { 6500, "stack 5 3000 at=last aura=205009:1 tag=782 cycle=3/10" },
                    { 12000, "line 30 2500 width=4 at=last to=member pick=fresh reach=1 past=6 school=physical "
                        "pct=60 tankpct=60 weak=1 tag=781 cycle=3/10" },
                    { 14500, "stack 5 3000 at=last aura=205009:1 tag=782 cycle=3/10" },
                    { 20000, "line 30 2500 width=4 at=last to=member pick=fresh reach=1 past=6 school=physical "
                        "pct=60 tankpct=60 weak=1 tag=781 cycle=3/10" },
                    { 22500, "stack 5 3000 at=last aura=205009:1 tag=782 cycle=3/10" },
                    { 28000, "marker 0 cycle=3/10" },
                    { 29000, "marker 1 pick=tank cycle=3/10" },
                    { 29000, "marker 1 pick=nontank cycle=3/10" },
                    { 29000, "spread 5 1000 self=205009:1 persist=27000 tick=1000 school=nature pct=10 tankpct=10 "
                        "tag=780 cycle=3/10" },
                    { 32000, "line 30 2500 width=4 shift=-14:12 to=member pick=fresh reach=1 past=6 school=physical "
                        "pct=60 tankpct=60 weak=1 tag=781 cycle=3/10" },
                    { 34500, "stack 5 3000 at=last aura=205009:1 tag=782 cycle=3/10" },
                    { 40000, "line 30 2500 width=4 at=last to=member pick=fresh reach=1 past=6 school=physical "
                        "pct=60 tankpct=60 weak=1 tag=781 cycle=3/10" },
                    { 42500, "stack 5 3000 at=last aura=205009:1 tag=782 cycle=3/10" },
                    { 48000, "line 30 2500 width=4 at=last to=member pick=fresh reach=1 past=6 school=physical "
                        "pct=60 tankpct=60 weak=1 tag=781 cycle=3/10" },
                    { 50500, "stack 5 3000 at=last aura=205009:1 tag=782 cycle=3/10" },
                    { 58000, "marker 0 cycle=3/10" },
                    // row 5, cycle 4, Overlord Ramtusk heroic (D4): the holder is Marked (drill) 1; the Berserker hunts
                    // it (0.8 x run speed), Spear Throw at its feet, Thunderclap on him; Reclaim's deadline cast (a bar
                    // that must land), its charge at the holder (nobody passes in this row: the Pass is
                    // `razorfen-kraul-banner`), the banner replanted where he stands and retaken by a held 1 s Soak
                    // (mark=1: the new holder); three rounds
                    { 0, "marker 1 pick=nontank cycle=4/10" },
                    { 1000, "hunt 3 2000 speed=0.8 persist=11000 pick=marked school=physical pct=30 tankpct=30 "
                        "tag=790 cycle=4/10" },
                    { 4000, "circle 5 2000 at=member pick=marked school=physical pct=50 tankpct=50 weak=1 tag=791 "
                        "cycle=4/10" },
                    { 8000, "circle 10 2000 anchor=target school=physical pct=50 tankpct=50 weak=1 tag=792 "
                        "cycle=4/10" },
                    { 12000, "cast 205013 2500 nokick=1 tag=793 cycle=4/10" },
                    { 12000, "circle 5 2000 at=member pick=marked school=physical pct=50 tankpct=50 weak=1 tag=791 "
                        "cycle=4/10" },
                    { 14500, "line 30 1000 width=4 to=member pick=marked reach=1 school=physical pct=70 "
                        "tankpct=70 weak=1 tag=794 cycle=4/10" },
                    { 15500, "marker 0 cycle=4/10" },
                    { 16000, "soak 2 1000 at=target need=1 persist=1000 tick=1000 mark=1 tag=795 cycle=4/10" },
                    { 19000, "hunt 3 2000 speed=0.8 persist=11000 pick=marked school=physical pct=30 tankpct=30 "
                        "tag=790 cycle=4/10" },
                    { 22000, "circle 5 2000 at=member pick=marked school=physical pct=50 tankpct=50 weak=1 tag=791 "
                        "cycle=4/10" },
                    { 26000, "circle 10 2000 anchor=target school=physical pct=50 tankpct=50 weak=1 tag=792 "
                        "cycle=4/10" },
                    { 30000, "cast 205013 2500 nokick=1 tag=793 cycle=4/10" },
                    { 30000, "circle 5 2000 at=member pick=marked school=physical pct=50 tankpct=50 weak=1 tag=791 "
                        "cycle=4/10" },
                    { 32500, "line 30 1000 width=4 to=member pick=marked reach=1 school=physical pct=70 "
                        "tankpct=70 weak=1 tag=794 cycle=4/10" },
                    { 33500, "marker 0 cycle=4/10" },
                    { 34000, "soak 2 1000 at=target need=1 persist=1000 tick=1000 mark=1 tag=795 cycle=4/10" },
                    { 37000, "hunt 3 2000 speed=0.8 persist=11000 pick=marked school=physical pct=30 tankpct=30 "
                        "tag=790 cycle=4/10" },
                    { 40000, "circle 5 2000 at=member pick=marked school=physical pct=50 tankpct=50 weak=1 tag=791 "
                        "cycle=4/10" },
                    { 44000, "circle 10 2000 anchor=target school=physical pct=50 tankpct=50 weak=1 tag=792 "
                        "cycle=4/10" },
                    { 48000, "cast 205013 2500 nokick=1 tag=793 cycle=4/10" },
                    { 48000, "circle 5 2000 at=member pick=marked school=physical pct=50 tankpct=50 weak=1 tag=791 "
                        "cycle=4/10" },
                    { 50500, "line 30 1000 width=4 to=member pick=marked reach=1 school=physical pct=70 "
                        "tankpct=70 weak=1 tag=794 cycle=4/10" },
                    { 51500, "marker 0 cycle=4/10" },
                    { 52000, "soak 2 1000 at=target need=1 persist=1000 tick=1000 mark=1 tag=795 cycle=4/10" },
                    { 58000, "marker 0 cycle=4/10" },
                    // row 6, cycle 5, Earthcaller Halmgar (D5): every 12 s from 6 s a member is slowed (Earthbind 3600
                    // by afflict, 50%, never dispelled: lone=20) with a totem at its feet (clone kill=5, 4,000 health,
                    // the DPS's first target) and the Ground Slam's 8 yd circle there 3 s later (40%); the last pair 2
                    // s apart (heroic's two totems)
                    { 6000, "afflict 3600 4500 n=1 pick=any lone=20 burst=0.5 tag=800 cycle=5/10" },
                    { 6000, "clone 300405 4000 pick=same apart=0 hp=4000 kill=5 tag=801 cycle=5/10" },
                    { 6000, "circle 8 3000 at=member pick=same school=nature pct=40 tankpct=40 weak=1 tag=802 "
                        "cycle=5/10" },
                    { 18000, "afflict 3600 4500 n=1 pick=any lone=20 burst=0.5 tag=800 cycle=5/10" },
                    { 18000, "clone 300405 4000 pick=same apart=0 hp=4000 kill=5 tag=801 cycle=5/10" },
                    { 18000, "circle 8 3000 at=member pick=same school=nature pct=40 tankpct=40 weak=1 tag=802 "
                        "cycle=5/10" },
                    { 30000, "afflict 3600 4500 n=1 pick=any lone=20 burst=0.5 tag=800 cycle=5/10" },
                    { 30000, "clone 300405 4000 pick=same apart=0 hp=4000 kill=5 tag=801 cycle=5/10" },
                    { 30000, "circle 8 3000 at=member pick=same school=nature pct=40 tankpct=40 weak=1 tag=802 "
                        "cycle=5/10" },
                    { 42000, "afflict 3600 4500 n=1 pick=any lone=20 burst=0.5 tag=800 cycle=5/10" },
                    { 42000, "clone 300405 4000 pick=same apart=0 hp=4000 kill=5 tag=801 cycle=5/10" },
                    { 42000, "circle 8 3000 at=member pick=same school=nature pct=40 tankpct=40 weak=1 tag=802 "
                        "cycle=5/10" },
                    { 44000, "afflict 3600 4500 n=1 pick=any lone=20 burst=0.5 tag=800 cycle=5/10" },
                    { 44000, "clone 300405 4000 pick=same apart=0 hp=4000 kill=5 tag=801 cycle=5/10" },
                    { 44000, "circle 8 3000 at=member pick=same school=nature pct=40 tankpct=40 weak=1 tag=802 "
                        "cycle=5/10" },
                    // row 7, cycle 6, Agathelos the Raging (D6): Gore every 20 s, a one-seat 4 yd Soak 12 yd off him (3
                    // s), normal by most health among the unmarked (health=10, aura=205009:0:0), its taker Marked (Left
                    // for Dead); Tusk Sweep 10 s later, a Soak of 2 at his front on the tank, his facing held; from 38
                    // s the heroic forms together (fewest Marked, then most health)
                    { 8000, "soak 4 3000 at=target away=12 need=1 health=10 aura=205009:0:0 mark=1 tag=810 "
                        "cycle=6/10" },
                    { 18000, "soak 3 2500 at=target along=target shift=3:0 need=2 holdfacing=1 tag=811 cycle=6/10" },
                    { 28000, "soak 4 3000 at=target away=12 need=1 health=10 aura=205009:0:0 mark=1 tag=810 "
                        "cycle=6/10" },
                    { 38000, "soak 3 2500 at=target along=target shift=3:0 need=2 holdfacing=1 tag=811 cycle=6/10" },
                    { 38000, "soak 4 3000 at=target away=12 need=1 order=205009:asc health=10 mark=1 tag=812 "
                        "cycle=6/10" },
                    { 38000, "soak 3 2500 at=target along=target shift=3:0 need=2 holdfacing=1 tag=813 cycle=6/10" },
                    { 48000, "soak 4 3000 at=target away=12 need=1 order=205009:asc health=10 mark=1 tag=812 "
                        "cycle=6/10" },
                    { 48000, "soak 3 2500 at=target along=target shift=3:0 need=2 holdfacing=1 tag=813 cycle=6/10" },
                    { 57000, "marker 0 cycle=6/10" },
                    // row 8, cycle 7, Blind Hunter heroic (D7): the Screech (205013, a bar that must land) every 8 to
                    // 14 s, then the strict HoldStill's 2 s window (BM-R1: moving, swinging, casting and pets all fail
                    // it)
                    { 8000, "cast 205013 2500 nokick=1 tag=821 cycle=7/10" },
                    { 8000, "holdstill 2 2500 strict=1 tag=820 cycle=7/10" },
                    { 20000, "cast 205013 2500 nokick=1 tag=821 cycle=7/10" },
                    { 20000, "holdstill 2 2500 strict=1 tag=820 cycle=7/10" },
                    { 30000, "cast 205013 2500 nokick=1 tag=821 cycle=7/10" },
                    { 30000, "holdstill 2 2500 strict=1 tag=820 cycle=7/10" },
                    { 44000, "cast 205013 2500 nokick=1 tag=821 cycle=7/10" },
                    { 44000, "holdstill 2 2500 strict=1 tag=820 cycle=7/10" },
                    { 53000, "cast 205013 2500 nokick=1 tag=821 cycle=7/10" },
                    { 53000, "holdstill 2 2500 strict=1 tag=820 cycle=7/10" },
                    // row 9, cycle 8, Charlga Razorflank (D8): a member with 2 Marked; three pools 25 yd out (rising 3
                    // s, held 3 s by the fewest Marked, the taker Marked 1) she walks to at 5 yd a second (walk; slows
                    // listed on her by controls) and back; Purity on the drinkers (6 yd, 30%); Chain Bolt kicked; a
                    // human-only pool nobody here may take (need=0, keepout=1)
                    { 2000, "marker 2 pick=any cycle=8/10" },
                    { 4000, "soak 3 3000 shift=25:0 need=1 order=205009:asc persist=3000 tick=1000 mark=1 tag=830 "
                        "cycle=8/10" },
                    { 4000, "walk 25 5000 offset=0 cycle=8/10" },
                    { 4000, "controls 5000 kinds=slow cycle=8/10" },
                    { 10000, "walk 25 5000 offset=180 cycle=8/10" },
                    { 11000, "spread 6 3000 self=205009:1 school=holy pct=30 tankpct=30 weak=1 tag=831 cycle=8/10" },
                    { 16000, "cast 205011 2500 kick=1 tag=832 cycle=8/10" },
                    { 20000, "soak 3 3000 shift=0:25 need=1 order=205009:asc persist=3000 tick=1000 mark=1 tag=830 "
                        "cycle=8/10" },
                    { 20000, "walk 25 5000 offset=90 cycle=8/10" },
                    { 20000, "controls 5000 kinds=slow cycle=8/10" },
                    { 26000, "walk 25 5000 offset=270 cycle=8/10" },
                    { 27000, "spread 6 3000 self=205009:1 school=holy pct=30 tankpct=30 weak=1 tag=831 cycle=8/10" },
                    { 32000, "cast 205011 2500 kick=1 tag=832 cycle=8/10" },
                    { 32000, "soak 3 3000 shift=-20:-15 need=0 aura=205009:9:9 keepout=1 persist=3000 tick=1000 "
                        "tag=833 cycle=8/10" },
                    { 42000, "soak 3 3000 shift=0:-25 need=1 order=205009:asc persist=3000 tick=1000 mark=1 tag=830 "
                        "cycle=8/10" },
                    { 42000, "walk 25 5000 offset=270 cycle=8/10" },
                    { 42000, "controls 5000 kinds=slow cycle=8/10" },
                    { 48000, "walk 25 5000 offset=90 cycle=8/10" },
                    { 49000, "spread 6 3000 self=205009:1 school=holy pct=30 tankpct=30 weak=1 tag=831 cycle=8/10" },
                    { 58000, "marker 0 cycle=8/10" },
                    // row 10, cycle 9 (0-29 s), Charlga heroic and hard mode (D8, D8H): twelve player-only stains (two
                    // rings of six, 12 and 22 yd), 3 yd and 20% a second, re-registered 1 yd wider each 10 s (Festering
                    // Ground); Stir the Blood's 5 yd splash on every stain at 8 and 28 s; two drinkers' Purity Spread
                    // (6 yd, 60%) among them at 17 s
                    { 0, "circle 3 1000 shift=12:0 persist=9000 tick=1000 school=nature pct=20 tankpct=20 tag=840 "
                        "cycle=9/10" },
                    { 0, "circle 3 1000 shift=6:10.4 persist=9000 tick=1000 school=nature pct=20 tankpct=20 tag=840 "
                        "cycle=9/10" },
                    { 0, "circle 3 1000 shift=-6:10.4 persist=9000 tick=1000 school=nature pct=20 tankpct=20 tag=840 "
                        "cycle=9/10" },
                    { 0, "circle 3 1000 shift=-12:0 persist=9000 tick=1000 school=nature pct=20 tankpct=20 tag=840 "
                        "cycle=9/10" },
                    { 0, "circle 3 1000 shift=-6:-10.4 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 0, "circle 3 1000 shift=6:-10.4 persist=9000 tick=1000 school=nature pct=20 tankpct=20 tag=840 "
                        "cycle=9/10" },
                    { 0, "circle 3 1000 shift=19.1:11 persist=9000 tick=1000 school=nature pct=20 tankpct=20 tag=840 "
                        "cycle=9/10" },
                    { 0, "circle 3 1000 shift=0:22 persist=9000 tick=1000 school=nature pct=20 tankpct=20 tag=840 "
                        "cycle=9/10" },
                    { 0, "circle 3 1000 shift=-19.1:11 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 0, "circle 3 1000 shift=-19.1:-11 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 0, "circle 3 1000 shift=0:-22 persist=9000 tick=1000 school=nature pct=20 tankpct=20 tag=840 "
                        "cycle=9/10" },
                    { 0, "circle 3 1000 shift=19.1:-11 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 6000, "circle 5 2000 shift=12:0 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 6000, "circle 5 2000 shift=6:10.4 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 6000, "circle 5 2000 shift=-6:10.4 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 6000, "circle 5 2000 shift=-12:0 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 6000, "circle 5 2000 shift=-6:-10.4 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 6000, "circle 5 2000 shift=6:-10.4 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 6000, "circle 5 2000 shift=19.1:11 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 6000, "circle 5 2000 shift=0:22 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 6000, "circle 5 2000 shift=-19.1:11 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 6000, "circle 5 2000 shift=-19.1:-11 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 6000, "circle 5 2000 shift=0:-22 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 6000, "circle 5 2000 shift=19.1:-11 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 10000, "circle 4 1000 shift=12:0 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 10000, "circle 4 1000 shift=6:10.4 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 10000, "circle 4 1000 shift=-6:10.4 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 10000, "circle 4 1000 shift=-12:0 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 10000, "circle 4 1000 shift=-6:-10.4 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 10000, "circle 4 1000 shift=6:-10.4 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 10000, "circle 4 1000 shift=19.1:11 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 10000, "circle 4 1000 shift=0:22 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 10000, "circle 4 1000 shift=-19.1:11 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 10000, "circle 4 1000 shift=-19.1:-11 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 10000, "circle 4 1000 shift=0:-22 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 10000, "circle 4 1000 shift=19.1:-11 persist=9000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 12000, "marker 1 pick=nontank cycle=9/10" },
                    { 12000, "marker 1 pick=nontank cycle=9/10" },
                    { 14000, "spread 6 3000 self=205009:1 school=holy pct=60 tankpct=60 weak=1 tag=843 cycle=9/10" },
                    { 18000, "marker 0 cycle=9/10" },
                    { 20000, "circle 5 1000 shift=12:0 persist=8000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 20000, "circle 5 1000 shift=6:10.4 persist=8000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 20000, "circle 5 1000 shift=-6:10.4 persist=8000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 20000, "circle 5 1000 shift=-12:0 persist=8000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 20000, "circle 5 1000 shift=-6:-10.4 persist=8000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 20000, "circle 5 1000 shift=6:-10.4 persist=8000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 20000, "circle 5 1000 shift=19.1:11 persist=8000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 20000, "circle 5 1000 shift=0:22 persist=8000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 20000, "circle 5 1000 shift=-19.1:11 persist=8000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 20000, "circle 5 1000 shift=-19.1:-11 persist=8000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 20000, "circle 5 1000 shift=0:-22 persist=8000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 20000, "circle 5 1000 shift=19.1:-11 persist=8000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=840 cycle=9/10" },
                    { 26000, "circle 5 2000 shift=12:0 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 26000, "circle 5 2000 shift=6:10.4 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 26000, "circle 5 2000 shift=-6:10.4 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 26000, "circle 5 2000 shift=-12:0 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 26000, "circle 5 2000 shift=-6:-10.4 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 26000, "circle 5 2000 shift=6:-10.4 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 26000, "circle 5 2000 shift=19.1:11 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 26000, "circle 5 2000 shift=0:22 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 26000, "circle 5 2000 shift=-19.1:11 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 26000, "circle 5 2000 shift=-19.1:-11 school=nature pct=50 tankpct=50 weak=1 tag=842 "
                        "cycle=9/10" },
                    { 26000, "circle 5 2000 shift=0:-22 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    { 26000, "circle 5 2000 shift=19.1:-11 school=nature pct=50 tankpct=50 weak=1 tag=842 cycle=9/10" },
                    // row 11, cycle 9 (30-59 s), Our New Allies (D8H; reported): a second hard hitter beside her
                    // (partner who=tank, never flipping: her the tank's first, the Abomination its second) with its 8
                    // yd cloud (5% a second); Risen walking to two pools (crawls: one reaching its pool is the
                    // group's), the nearer one first
                    { 30000, "partner 300405 28000 every=60000 who=tank apart=6 tag=850 cycle=9/10" },
                    { 31000, "circle 8 1000 anchor=twin persist=26000 tick=1000 school=nature pct=5 tankpct=5 "
                        "tag=851 cycle=9/10" },
                    { 34000, "crawl 3 12000 yd=16 bearing=60 from=22:80 speed=2 tag=852 cycle=9/10" },
                    { 34000, "crawl 3 12000 yd=16 bearing=60 from=30:40 speed=2 tag=852 cycle=9/10" },
                    { 44000, "crawl 3 12000 yd=16 bearing=-60 from=22:-80 speed=2 tag=852 cycle=9/10" },
                    { 44000, "crawl 3 12000 yd=16 bearing=-60 from=30:-40 speed=2 tag=852 cycle=9/10" },
                }, 10 },    // ten cycles a run (600 s): the sweep runs razorfen-kraul-shapes:10 --duration 600
            { "blackfathom-deeps-shapes", "one boss a cycle: Ghamoo-ra's turning jet in the orbit band and the orb "
                "carriers, Sarevess's rods and forked lines, Gelihast's two-gap March, his net and adds, Lorgus's "
                "kicks and totem, Kelris's Dream, Serra'kis's rushes and Thrash on flat ground, Aku'mai's pools and "
                "The Void's Voidspawn", 60000, false, {
                    // row 2, cycle 0, Ghamoo-ra (D2; HANDOFF §3.9 row 2, F24, F25): two Spouts, each a 45 by 4 line
                    // light turning 22.5 degrees a second (one turn in 16 s, the second the other way) after a 3 s
                    // wind-up, Lethal for the bots (§7 #24 A), its swept floor 1.5 s ahead (rule 103) in the strict
                    // 5-17.8 yd orbit band; Shell Spin on him while it turns; heroic Geysers at members in pairs 0.5 s
                    // apart inside the band; a Water Orb between the Spouts, carried 22 yd out (the edge of a 22 yd
                    // room, past the 18 yd circle) and dropped as a lasting 3 yd circle
                    { 2000, "lights 0 19000 width=4 len=45 speed=22.5 dir=1 start=180 lit=3000 ahead=1500 step=500 "
                        "lethal=1 orbit=5:17.8 tag=920 cycle=0/10" },
                    { 2000, "circle 5 3000 anchor=target persist=16000 tick=1000 school=physical pct=10 tankpct=10 "
                        "tag=922 cycle=0/10" },
                    { 8000, "circle 4 2000 at=member pick=any orbit=5:17.8 school=frost pct=40 tankpct=40 "
                        "weak=1 tag=923 cycle=0/10" },
                    { 8500, "circle 4 2000 at=member pick=any orbit=5:17.8 school=frost pct=40 tankpct=40 "
                        "weak=1 tag=923 cycle=0/10" },
                    { 14000, "circle 4 2000 at=member pick=any orbit=5:17.8 school=frost pct=40 tankpct=40 "
                        "weak=1 tag=923 cycle=0/10" },
                    { 14500, "circle 4 2000 at=member pick=any orbit=5:17.8 school=frost pct=40 tankpct=40 "
                        "weak=1 tag=923 cycle=0/10" },
                    { 22000, "circle 3 4000 anchor=member pick=fresh drop=edge room=22 pct=0 tankpct=0 tag=924 "
                        "cycle=0/10" },
                    { 26000, "circle 3 1000 at=member pick=same persist=20000 tick=1000 school=frost pct=20 "
                        "tankpct=20 tag=925 cycle=0/10" },
                    { 32000, "lights 0 19000 width=4 len=45 speed=22.5 dir=-1 start=180 lit=3000 ahead=1500 step=500 "
                        "lethal=1 orbit=5:17.8 tag=920 cycle=0/10" },
                    { 32000, "circle 5 3000 anchor=target persist=16000 tick=1000 school=physical pct=10 tankpct=10 "
                        "tag=922 cycle=0/10" },
                    { 38000, "circle 4 2000 at=member pick=any orbit=5:17.8 school=frost pct=40 tankpct=40 "
                        "weak=1 tag=923 cycle=0/10" },
                    { 38500, "circle 4 2000 at=member pick=any orbit=5:17.8 school=frost pct=40 tankpct=40 "
                        "weak=1 tag=923 cycle=0/10" },
                    { 39000, "circle 4 2000 at=member pick=any orbit=5:17.8 school=frost pct=40 tankpct=40 "
                        "weak=1 tag=923 cycle=0/10" },
                    { 44000, "circle 4 2000 at=member pick=any orbit=5:17.8 school=frost pct=40 tankpct=40 "
                        "weak=1 tag=923 cycle=0/10" },
                    { 44500, "circle 4 2000 at=member pick=any orbit=5:17.8 school=frost pct=40 tankpct=40 "
                        "weak=1 tag=923 cycle=0/10" },
                    { 45000, "circle 4 2000 at=member pick=any orbit=5:17.8 school=frost pct=40 tankpct=40 "
                        "weak=1 tag=923 cycle=0/10" },
                    // row 3, cycle 1, Ghamoo-ra heroic (D2; row 3, F28): the same jet, and every 6 s a carrier drops
                    // its orb at the band's outer edge (drop=edge in a 17.8 yd room, the band as its bounds) while the
                    // line turns; the orb's circle stays where it was dropped (40% a second)
                    { 2000, "lights 0 19000 width=4 len=45 speed=22.5 dir=1 start=180 lit=3000 ahead=1500 step=500 "
                        "lethal=1 orbit=5:17.8 tag=927 cycle=1/10" },
                    { 6000, "circle 3 4000 anchor=member pick=fresh drop=edge room=17.8 orbit=5:17.8 pct=0 tankpct=0 "
                        "tag=929 cycle=1/10" },
                    { 10000, "circle 3 1000 at=member pick=same persist=12000 tick=1000 orbit=5:17.8 school=frost "
                        "pct=40 tankpct=40 tag=930 cycle=1/10" },
                    { 12000, "circle 3 4000 anchor=member pick=fresh drop=edge room=17.8 orbit=5:17.8 pct=0 tankpct=0 "
                        "tag=929 cycle=1/10" },
                    { 16000, "circle 3 1000 at=member pick=same persist=8000 tick=1000 orbit=5:17.8 school=frost "
                        "pct=40 tankpct=40 tag=930 cycle=1/10" },
                    { 32000, "lights 0 19000 width=4 len=45 speed=22.5 dir=-1 start=0 lit=3000 ahead=1500 step=500 "
                        "lethal=1 orbit=5:17.8 tag=927 cycle=1/10" },
                    { 36000, "circle 3 4000 anchor=member pick=fresh drop=edge room=17.8 orbit=5:17.8 pct=0 tankpct=0 "
                        "tag=929 cycle=1/10" },
                    { 40000, "circle 3 1000 at=member pick=same persist=12000 tick=1000 orbit=5:17.8 school=frost "
                        "pct=40 tankpct=40 tag=930 cycle=1/10" },
                    { 42000, "circle 3 4000 anchor=member pick=fresh drop=edge room=17.8 orbit=5:17.8 pct=0 tankpct=0 "
                        "tag=929 cycle=1/10" },
                    { 46000, "circle 3 1000 at=member pick=same persist=8000 tick=1000 orbit=5:17.8 school=frost "
                        "pct=40 tankpct=40 tag=930 cycle=1/10" },
                    // row 4, cycle 2, Lady Sarevess (D3; row 4, F33): Cold Arrows, an 8 yd Spread on three marked
                    // members (five heroic); rods land (kBfdRods, 2 yd, pct=0) and Forked Lightning strikes 3 s later:
                    // normal her to the nearest rod (R1), then R1 to each other rod (3 lines); heroic every rod to
                    // every other plus her to R1 (7 lines, BfdForkLines(4, 0, true)) and two tornado links, her to a
                    // moving member (the tornado's stand-in, exempt) with a live length (F33), while two tornadoes
                    // roam (a hunt at 4 yd a second)
                    { 3000, "spread 8 3000 count=3 school=frost pct=10 tankpct=10 weak=1 tag=940 cycle=2/10" },
                    { 6000, "circle 2 1000 shift=-4:10 persist=10000 tick=1000 pct=0 tankpct=0 tag=941 cycle=2/10" },
                    { 6000, "circle 2 1000 shift=-4:-10 persist=10000 tick=1000 pct=0 tankpct=0 tag=941 cycle=2/10" },
                    { 6000, "circle 2 1000 shift=-16:6 persist=10000 tick=1000 pct=0 tankpct=0 tag=941 cycle=2/10" },
                    { 7000, "line 10.8 3000 width=3 offset=111.8 school=nature pct=45 tankpct=45 weak=1 tag=942 "
                        "cycle=2/10" },
                    { 7000, "line 20 3000 width=3 shift=-10:-4 offset=-90 school=nature pct=45 tankpct=45 weak=1 "
                        "tag=942 cycle=2/10" },
                    { 7000, "line 12.6 3000 width=3 shift=0.63:-10.75 offset=-161.6 school=nature pct=45 tankpct=45 "
                        "weak=1 tag=942 cycle=2/10" },
                    { 28000, "spread 8 3000 count=5 school=frost pct=15 tankpct=15 weak=1 tag=940 cycle=2/10" },
                    { 28000, "hunt 4 1000 speed=0.57 persist=26000 pick=any school=nature pct=40 tankpct=40 tag=945 "
                        "cycle=2/10" },
                    { 28000, "hunt 4 1000 speed=0.57 persist=26000 pick=any school=nature pct=40 tankpct=40 tag=945 "
                        "cycle=2/10" },
                    { 31000, "circle 2 1000 shift=-4:10 persist=10000 tick=1000 pct=0 tankpct=0 tag=941 cycle=2/10" },
                    { 31000, "circle 2 1000 shift=-4:-10 persist=10000 tick=1000 pct=0 tankpct=0 tag=941 "
                        "cycle=2/10" },
                    { 31000, "circle 2 1000 shift=-16:6 persist=10000 tick=1000 pct=0 tankpct=0 tag=941 cycle=2/10" },
                    { 31000, "circle 2 1000 shift=-16:-6 persist=10000 tick=1000 pct=0 tankpct=0 tag=941 "
                        "cycle=2/10" },
                    { 32000, "line 10.8 3000 width=3 offset=111.8 school=nature pct=80 tankpct=80 weak=1 tag=943 "
                        "cycle=2/10" },
                    { 32000, "line 20 3000 width=3 shift=-10:-4 offset=-90 school=nature pct=80 tankpct=80 weak=1 "
                        "tag=943 cycle=2/10" },
                    { 32000, "line 12.6 3000 width=3 shift=0.63:-10.75 offset=-161.6 school=nature pct=80 tankpct=80 "
                        "weak=1 tag=943 cycle=2/10" },
                    { 32000, "line 20 3000 width=3 shift=-5.6:-9.2 offset=-126.9 school=nature pct=80 tankpct=80 "
                        "weak=1 tag=943 cycle=2/10" },
                    { 32000, "line 20 3000 width=3 shift=-5.6:9.2 offset=126.9 school=nature pct=80 tankpct=80 "
                        "weak=1 tag=943 cycle=2/10" },
                    { 32000, "line 12.6 3000 width=3 shift=0.63:10.75 offset=161.6 school=nature pct=80 tankpct=80 "
                        "weak=1 tag=943 cycle=2/10" },
                    { 32000, "line 12 3000 width=3 shift=-6:-16 offset=-90 school=nature pct=80 tankpct=80 weak=1 "
                        "tag=943 cycle=2/10" },
                    { 32000, "line 20 3000 width=3 anchor=target to=member pick=fresh livelen=1 exempt=target "
                        "school=nature pct=80 tankpct=80 weak=1 tag=944 cycle=2/10" },
                    { 32000, "line 20 3000 width=3 anchor=target to=member pick=fresh livelen=1 exempt=target "
                        "school=nature pct=80 tankpct=80 weak=1 tag=944 cycle=2/10" },
                    // row 5, cycle 3, Gelihast's March of the Murlocs (D4; row 5, F41): a row wall to wall, 57 yd in
                    // 8 s with two 6 yd gaps at least 6 yd apart (gaps=2); heroic two rows, then three, from
                    // different walls (one linefront a row, several at once), and Hurl Spear at a member
                    { 4000, "linefront 57 3000 width=57 gap=6 gaps=2 solid=6 band=4 speed=7.1 school=physical pct=30 "
                        "tankpct=30 weak=1 tag=960 cycle=3/10" },
                    { 18000, "circle 4 2000 at=member pick=any school=physical pct=60 tankpct=60 tag=962 "
                        "cycle=3/10" },
                    { 22000, "linefront 57 3000 width=57 gap=6 gaps=2 solid=6 band=4 speed=7.1 school=physical pct=60 "
                        "tankpct=60 weak=1 tag=961 cycle=3/10" },
                    { 22000, "linefront 57 3000 width=57 gap=6 gaps=2 solid=6 band=4 speed=7.1 facing=90 "
                        "school=physical pct=60 tankpct=60 weak=1 tag=961 cycle=3/10" },
                    { 36000, "circle 4 2000 at=member pick=any school=physical pct=60 tankpct=60 tag=962 "
                        "cycle=3/10" },
                    { 40000, "linefront 57 3000 width=57 gap=6 gaps=2 solid=6 band=4 speed=7.1 school=physical pct=60 "
                        "tankpct=60 weak=1 tag=961 cycle=3/10" },
                    { 40000, "linefront 57 3000 width=57 gap=6 gaps=2 solid=6 band=4 speed=7.1 facing=90 "
                        "school=physical pct=60 tankpct=60 weak=1 tag=961 cycle=3/10" },
                    { 40000, "linefront 57 3000 width=57 gap=6 gaps=2 solid=6 band=4 speed=7.1 facing=-90 "
                        "school=physical pct=60 tankpct=60 weak=1 tag=961 cycle=3/10" },
                    // row 6, cycle 4, Gelihast's net and adds (D4; row 6, F40; F42 not shipped by BM-B1): the Oracle
                    // first in the kill order (a 9,000 body, kill=8) casting Mending Tide (kicked, by=twin); a member
                    // netted (Entangling Roots 339 as the root, never dispelled: lone=20) with the net on it (1,250,
                    // kill=7) and two Muckdwellers fixed on it (hunts); heroic a Puffer Carrier walking at a member
                    // (a hunt, 8 yd burst) and its body in the kill order after the Oracle (4,000, kill=6)
                    { 2000, "clone 300405 26000 pick=any apart=8 hp=9000 kill=8 tag=966 cycle=4/10" },
                    { 4000, "cast 205011 2500 kick=1 by=twin tag=967 cycle=4/10" },
                    { 8000, "afflict 339 6000 n=1 pick=any lone=20 burst=0.5 tag=963 cycle=4/10" },
                    { 8000, "clone 300405 6000 pick=same apart=0 hp=1250 kill=7 tag=964 cycle=4/10" },
                    { 8000, "hunt 2 1000 speed=0.6 persist=6000 pick=same school=physical pct=10 tankpct=10 tag=965 "
                        "cycle=4/10" },
                    { 8500, "hunt 2 1000 speed=0.6 persist=5500 pick=same school=physical pct=10 tankpct=10 tag=965 "
                        "cycle=4/10" },
                    { 14000, "cast 205011 2500 kick=1 by=twin tag=967 cycle=4/10" },
                    { 24000, "cast 205011 2500 kick=1 by=twin tag=967 cycle=4/10" },
                    { 32000, "clone 300405 20000 pick=any apart=6 hp=4000 kill=6 tag=969 cycle=4/10" },
                    { 32000, "hunt 8 2000 speed=0.5 persist=16000 pick=any school=nature pct=60 tankpct=60 tag=968 "
                        "cycle=4/10" },
                    { 38000, "afflict 339 6000 n=1 pick=any lone=20 burst=0.5 tag=963 cycle=4/10" },
                    { 38000, "clone 300405 6000 pick=same apart=0 hp=1250 kill=7 tag=964 cycle=4/10" },
                    { 38000, "hunt 2 1000 speed=0.6 persist=6000 pick=same school=physical pct=10 tankpct=10 tag=965 "
                        "cycle=4/10" },
                    { 38500, "hunt 2 1000 speed=0.6 persist=5500 pick=same school=physical pct=10 tankpct=10 tag=965 "
                        "cycle=4/10" },
                    // row 7, cycle 5, Lorgus Jett (D5; row 7, F47): Lightning Bolt kicked (205011), the totem (6,000,
                    // kill=5) the DPS's first target, Overload 8 yd on him, the shield's recast kicked (205012), a
                    // second Overload. The hold at 2 Static (6 on heroic; BM-B1's bot condition) is
                    // `blackfathom-deeps-static` (it drills the normal count).
                    { 2000, "clone 300405 20000 pick=any apart=10 hp=6000 kill=5 tag=981 cycle=5/10" },
                    { 4000, "cast 205011 3000 kick=1 tag=982 cycle=5/10" },
                    { 14000, "cast 205011 3000 kick=1 tag=982 cycle=5/10" },
                    { 22000, "circle 8 2000 anchor=target school=nature pct=70 tankpct=70 weak=1 tag=980 "
                        "cycle=5/10" },
                    { 28000, "cast 205012 3000 kick=1 tag=983 cycle=5/10" },
                    { 34000, "cast 205011 3000 kick=1 tag=982 cycle=5/10" },
                    { 46000, "circle 8 2000 anchor=target school=nature pct=70 tankpct=70 weak=1 tag=980 "
                        "cycle=5/10" },
                    // row 8, cycle 6, Twilight Lord Kelris heroic (D6; row 8, F52, F55): Mind Blast kicked; two named
                    // dreamers (never the tank) through his door into the Dream (the WC dream kit 219440), each one's
                    // light 27 yd off in the dream (job=; its timer a failure under 1001); four nightmares in the
                    // dream (4 yd, pct=0: a touch); a Waking Nightmare after the healer (a hunt); heroic the waking
                    // light's twin, an awake one-seat Soak (dreamers barred, the healer last). Twice.
                    { 1000, "cast 205011 2000 kick=1 tag=1004 cycle=6/10" },
                    { 3000, "dream 2 4000 aura=219440 at=-6:0 r=3 humans=500 limit=12000 job=27 jobtag=1001 "
                        "jobat=1000 jobr=3 dwell=1000 tag=1000 cycle=6/10" },
                    { 5000, "circle 4 1000 shift=-14:8 aura=219440:1 phasemask=2 persist=10000 tick=1000 pct=0 "
                        "tankpct=0 tag=1002 cycle=6/10" },
                    { 5000, "circle 4 1000 shift=-14:-8 aura=219440:1 phasemask=2 persist=10000 tick=1000 pct=0 "
                        "tankpct=0 tag=1002 cycle=6/10" },
                    { 5000, "circle 4 1000 shift=-22:0 aura=219440:1 phasemask=2 persist=10000 tick=1000 pct=0 "
                        "tankpct=0 tag=1002 cycle=6/10" },
                    { 5000, "circle 4 1000 shift=-8:16 aura=219440:1 phasemask=2 persist=10000 tick=1000 pct=0 "
                        "tankpct=0 tag=1002 cycle=6/10" },
                    { 6000, "soak 3 8000 shift=-20:14 need=1 exclude=219440 role=nontank last=healer tag=1005 "
                        "cycle=6/10" },
                    { 10000, "hunt 3 1500 speed=0.7 persist=8000 pick=healer school=shadow pct=40 tankpct=40 "
                        "tag=1003 cycle=6/10" },
                    { 18000, "cast 205011 2000 kick=1 tag=1004 cycle=6/10" },
                    { 30000, "cast 205011 2000 kick=1 tag=1004 cycle=6/10" },
                    { 33000, "dream 2 4000 aura=219440 at=-6:0 r=3 humans=500 limit=12000 job=27 jobtag=1001 "
                        "jobat=1000 jobr=3 dwell=1000 tag=1000 cycle=6/10" },
                    { 35000, "circle 4 1000 shift=-14:8 aura=219440:1 phasemask=2 persist=10000 tick=1000 pct=0 "
                        "tankpct=0 tag=1002 cycle=6/10" },
                    { 35000, "circle 4 1000 shift=-14:-8 aura=219440:1 phasemask=2 persist=10000 tick=1000 pct=0 "
                        "tankpct=0 tag=1002 cycle=6/10" },
                    { 35000, "circle 4 1000 shift=-22:0 aura=219440:1 phasemask=2 persist=10000 tick=1000 pct=0 "
                        "tankpct=0 tag=1002 cycle=6/10" },
                    { 35000, "circle 4 1000 shift=-8:-16 aura=219440:1 phasemask=2 persist=10000 tick=1000 pct=0 "
                        "tankpct=0 tag=1002 cycle=6/10" },
                    { 36000, "soak 3 8000 shift=-20:-14 need=1 exclude=219440 role=nontank last=healer tag=1005 "
                        "cycle=6/10" },
                    { 40000, "hunt 3 1500 speed=0.7 persist=8000 pick=healer school=shadow pct=40 tankpct=40 "
                        "tag=1003 cycle=6/10" },
                    // row 9, cycle 7, Old Serra'kis heroic on flat ground (D7; row 9, F63): Into the Murk's rushes,
                    // 40 by 6 lanes through a member, 3 s warning, 3 s apart (3, then 4), then Thrash, 8 yd on him for
                    // 6 s sparing his 60 degree front (the tank). The floor under the water (F60) has no drill line:
                    // BM-B2 adds no `.mech test` key, D7's shapes take their z from PoolFloorZ (`.dbtest bfd`).
                    { 2000, "line 40 3000 width=6 to=member pick=fresh reach=1 school=physical pct=70 tankpct=70 "
                        "weak=1 tag=1010 cycle=7/10" },
                    { 5000, "line 40 3000 width=6 to=member pick=fresh reach=1 school=physical pct=70 tankpct=70 "
                        "weak=1 tag=1010 cycle=7/10" },
                    { 8000, "line 40 3000 width=6 to=member pick=fresh reach=1 school=physical pct=70 tankpct=70 "
                        "weak=1 tag=1010 cycle=7/10" },
                    { 13000, "circle 8 2000 anchor=target spare=60 persist=6000 tick=1000 school=physical pct=25 "
                        "tankpct=25 tag=1011 cycle=7/10" },
                    { 30000, "line 40 3000 width=6 to=member pick=fresh reach=1 school=physical pct=70 tankpct=70 "
                        "weak=1 tag=1010 cycle=7/10" },
                    { 33000, "line 40 3000 width=6 to=member pick=fresh reach=1 school=physical pct=70 tankpct=70 "
                        "weak=1 tag=1010 cycle=7/10" },
                    { 36000, "line 40 3000 width=6 to=member pick=fresh reach=1 school=physical pct=70 tankpct=70 "
                        "weak=1 tag=1010 cycle=7/10" },
                    { 39000, "line 40 3000 width=6 to=member pick=fresh reach=1 school=physical pct=70 tankpct=70 "
                        "weak=1 tag=1010 cycle=7/10" },
                    { 44000, "circle 8 2000 anchor=target spare=60 persist=6000 tick=1000 school=physical pct=25 "
                        "tankpct=25 tag=1011 cycle=7/10" },
                    // row 10, cycle 8, Aku'mai heroic (D8; row 10, F70, F71): Corrosion is Marked (drill); two members
                    // at 3 wash in the two best pools (claimat=205009:3:5, one claim a bot, ranks 8 and 6; the 3 pool
                    // left; the dark one closed, rank 0, kept out), never while a Blast cone lives (noclaim=1030); the
                    // tank at 5 parks her by its pool (park=1, she follows it: chase) and washes there; Spit under
                    // everyone; a second round with one washer
                    { 0, "marker 1 pick=tank cycle=8/10" },
                    { 500, "marker 3 pick=unmarked cycle=8/10" },
                    { 1000, "marker 3 pick=unmarked cycle=8/10" },
                    { 2000, "soak 5 8000 shift=-8:14 need=1 claimat=205009:3:5 oneclaim=1 rank=8 noclaim=1030 "
                        "tag=1031 cycle=8/10" },
                    { 2000, "soak 5 8000 shift=-18:14 need=1 claimat=205009:3:5 oneclaim=1 rank=6 noclaim=1030 "
                        "tag=1031 cycle=8/10" },
                    { 2000, "soak 5 8000 shift=-8:-14 need=0 claimat=205009:3:5 oneclaim=1 rank=3 noclaim=1030 "
                        "tag=1031 cycle=8/10" },
                    { 2000, "soak 5 8000 shift=-18:-14 need=0 keepout=1 rank=0 tag=1034 cycle=8/10" },
                    { 3000, "cone 30 3000 angle=60 to=member pick=any fix=1 school=nature pct=60 tankpct=60 weak=1 "
                        "tag=1030 cycle=8/10" },
                    { 11000, "marker 0 cycle=8/10" },
                    { 14000, "circle 4 2000 at=each school=nature pct=40 tankpct=40 weak=1 tag=1032 cycle=8/10" },
                    { 20000, "marker 5 pick=tank cycle=8/10" },
                    { 20000, "chase 30 14000 home=1 cycle=8/10" },
                    { 20500, "circle 6 1000 shift=-8:8 park=1 persist=12000 tick=1000 pct=0 tankpct=0 tag=1033 "
                        "cycle=8/10" },
                    { 24000, "soak 5 8000 shift=-8:14 need=1 claimat=205009:3:5 oneclaim=1 rank=8 noclaim=1030 "
                        "tag=1031 cycle=8/10" },
                    { 34000, "marker 0 cycle=8/10" },
                    { 38000, "marker 3 pick=nontank cycle=8/10" },
                    { 39000, "soak 5 8000 shift=-18:14 need=1 claimat=205009:3:5 oneclaim=1 rank=5 noclaim=1030 "
                        "tag=1031 cycle=8/10" },
                    { 39000, "soak 5 8000 shift=-18:-14 need=0 keepout=1 rank=0 tag=1034 cycle=8/10" },
                    { 40000, "cone 30 3000 angle=60 to=member pick=any fix=1 school=nature pct=60 tankpct=60 weak=1 "
                        "tag=1030 cycle=8/10" },
                    { 48000, "marker 0 cycle=8/10" },
                    { 50000, "circle 4 2000 at=each school=nature pct=40 tankpct=40 weak=1 tag=1032 cycle=8/10" },
                    // row 11, cycle 9, The Void (D8H; row 11; human only, so mostly reported): four Voidspawn rise one
                    // at each pool and walk at the group (crawls from the pools) while their bodies are the DPS's
                    // first targets one after another (6,000 each in the drill, kill=6); a Void Globule's Shadow Bolt
                    // kicked (by=twin); the Void Spit's puddles stay. The 99% shield and the refills are the live
                    // fight's (D8H).
                    { 1000, "crawl 3 12000 yd=4 bearing=120 from=16:120 speed=2 tag=1040 cycle=9/10" },
                    { 1000, "crawl 3 12000 yd=4 bearing=142 from=23:142 speed=2 tag=1040 cycle=9/10" },
                    { 1000, "crawl 3 12000 yd=4 bearing=-120 from=16:-120 speed=2 tag=1040 cycle=9/10" },
                    { 1000, "crawl 3 12000 yd=4 bearing=-142 from=23:-142 speed=2 tag=1040 cycle=9/10" },
                    { 2000, "clone 300405 10000 pick=any apart=6 hp=6000 kill=6 tag=1041 cycle=9/10" },
                    { 5000, "cast 205011 2500 kick=1 by=twin tag=1042 cycle=9/10" },
                    { 13000, "clone 300405 10000 pick=any apart=6 hp=6000 kill=6 tag=1041 cycle=9/10" },
                    { 16000, "cast 205011 2500 kick=1 by=twin tag=1042 cycle=9/10" },
                    { 24000, "clone 300405 10000 pick=any apart=6 hp=6000 kill=6 tag=1041 cycle=9/10" },
                    { 30000, "circle 4 2000 at=each persist=20000 tick=1000 school=shadow pct=2 tankpct=2 tag=1043 "
                        "cycle=9/10" },
                    { 35000, "clone 300405 10000 pick=any apart=6 hp=6000 kill=6 tag=1041 cycle=9/10" },
                    { 38000, "cast 205011 2500 kick=1 by=twin tag=1042 cycle=9/10" },
                }, 10 },    // ten cycles a run (600 s): the sweep runs blackfathom-deeps-shapes:10 --duration 600
            // Blackfathom Deeps G1 row 1 (HANDOFF §3.9 row 1, F17): Baron Aquanis's rocks, map 48 only (see
            // kBfdRocksGm*; the sweep cannot stand there). Swell floods the ridge (a 23.8 by 12 line), the group
            // hops to the small island; Surge's Stack on the big island (a second hop); a member slowed (Earthbind
            // 3600, the stand-in for Frostbolt's slow, never dispelled) as Swell floods the big island: it is refused
            // the hop and takes the Swell (902's one expected hit; `.mech bots` "bm-b1 links" refused >= 1);
            // Frostbolt kicked; Swell on the small island (out by either link); Surge back on the ridge. A swimmer
            // flung back (Spat Back) is D1's script: `.dbtest bfd` in the clears.
            { "blackfathom-deeps-rocks", "Baron's rocks on map 48 (stand at the ridge's center facing north): Swell "
                "floods a rock, Surge's Stack on another, a slowed member refused its hop, Frostbolt kicked", 60000,
                false, {
                    { 2000, "line 23.8 3000 width=12 at=gm shift=-13.4:1.3 school=frost pct=30 tankpct=30 weak=1 "
                        "tag=900" },
                    { 10000, "stack 6 6000 at=gm shift=30.6:10 tag=903" },
                    { 18000, "afflict 3600 8000 n=1 pick=any lone=20 burst=0.5 tag=904" },
                    { 19000, "circle 15 3000 at=gm shift=30.6:10 school=frost pct=30 tankpct=30 weak=1 tag=902" },
                    { 28000, "cast 205011 3000 kick=1 tag=905" },
                    { 34000, "circle 9.5 3000 at=gm shift=5.8:18.5 school=frost pct=30 tankpct=30 weak=1 tag=901" },
                    { 44000, "stack 6 6000 at=gm shift=0:0 tag=903" },
                } },
            // Blackfathom Deeps G1 row 7's marks (the program drill `blackfathom-deeps-static` runs one cycle): the
            // healer and the tank at 1 Marked (Static), two other members at 2, so exactly two DPS meet the preset's
            // bot condition (Marked 2, never the tank); Lightning Bolt kicked meanwhile; everyone clean at 38 s.
            { "blackfathom-deeps-static-marks", "row 7's Static stand-in: two DPS at 2 Marked, the tank and healer at "
                "1, Lightning Bolt kicked", 40000, false, {
                    { 0, "marker 1 pick=healer" },
                    { 0, "marker 1 pick=tank" },
                    { 500, "marker 2 pick=unmarked" },
                    { 1000, "marker 2 pick=unmarked" },
                    { 8000, "cast 205011 3000 kick=1 tag=982" },
                    { 20000, "cast 205011 3000 kick=1 tag=982" },
                    { 38000, "marker 0" },
                } },
            // Razorfen Downs G1 (HANDOFF §3.9 rows 1-8): one row a cycle on flat ground; see kRfdTag* above. The
            // numbers are the normal Build spec's (the heroic rows' heroic ones); the drill's own spots are the
            // kRfd* points.
            { "razorfen-downs-shapes", "one boss a cycle: the Idol's waves, its Breath, Hook and Cleaver, its heroic "
                "Patrons and kicks, Tuten'kash's crossable strands and the bait onto their meet, Mordresh's Fireball "
                "away from the flock, Glutton's park and Bile, Amnennar's spectres, storm and Death and Decay, and the "
                "Long Cold's ramp", 60000, false, {
                    // row 1, cycle 0, The Idol's waves (D1; row 1, F17): a pack every 20 s as kill-order bodies (the
                    // Captain 8, the Flamecaller 7, a Patron 5; Battle Command is the order), Flame Strike kicked
                    // (by=twin), Flame Spit at members and under the pile, each spit's 8 s fat; the stand-in follows
                    // the tank (chase) so the drag-out moves the pile off the fat. F17's loose pack on a non-tank
                    // (stock `tank assist`) needs real adds: the clears.
                    { 0, "chase 25 58000 home=1 cycle=0/8" },
                    { 2000, "clone 300405 18000 pick=any apart=8 hp=5000 kill=8 tag=1064 cycle=0/8" },
                    { 2000, "clone 300405 18000 pick=any apart=6 hp=3000 kill=7 tag=1064 cycle=0/8" },
                    { 2000, "clone 300405 18000 pick=any apart=4 hp=1500 kill=5 tag=1064 cycle=0/8" },
                    { 4000, "cast 205011 2000 kick=1 by=twin tag=1063 cycle=0/8" },
                    { 6000, "circle 5 2000 at=member pick=any school=fire pct=30 tankpct=30 weak=1 tag=1062 "
                        "cycle=0/8" },
                    { 8000, "circle 5 2000 at=member pick=fresh school=fire pct=30 tankpct=30 weak=1 tag=1060 "
                        "cycle=0/8" },
                    { 10500, "circle 5 1000 at=prev persist=8000 tick=1000 school=fire pct=2 tankpct=2 tag=1061 "
                        "cycle=0/8" },
                    { 12000, "circle 5 2000 at=target school=fire pct=30 tankpct=30 weak=1 tag=1060 cycle=0/8" },
                    { 14500, "circle 5 1000 at=prev persist=8000 tick=1000 school=fire pct=2 tankpct=2 tag=1061 "
                        "cycle=0/8" },
                    { 22000, "clone 300405 18000 pick=any apart=8 hp=5000 kill=8 tag=1064 cycle=0/8" },
                    { 22000, "clone 300405 18000 pick=any apart=6 hp=3000 kill=7 tag=1064 cycle=0/8" },
                    { 22000, "clone 300405 18000 pick=any apart=4 hp=1500 kill=5 tag=1064 cycle=0/8" },
                    { 24000, "cast 205011 2000 kick=1 by=twin tag=1063 cycle=0/8" },
                    { 26000, "circle 5 2000 at=member pick=any school=fire pct=30 tankpct=30 weak=1 tag=1062 "
                        "cycle=0/8" },
                    { 28000, "circle 5 2000 at=member pick=fresh school=fire pct=30 tankpct=30 weak=1 tag=1060 "
                        "cycle=0/8" },
                    { 30500, "circle 5 1000 at=prev persist=8000 tick=1000 school=fire pct=2 tankpct=2 tag=1061 "
                        "cycle=0/8" },
                    { 32000, "circle 5 2000 at=target school=fire pct=30 tankpct=30 weak=1 tag=1060 cycle=0/8" },
                    { 34500, "circle 5 1000 at=prev persist=8000 tick=1000 school=fire pct=2 tankpct=2 tag=1061 "
                        "cycle=0/8" },
                    { 42000, "clone 300405 16000 pick=any apart=8 hp=5000 kill=8 tag=1064 cycle=0/8" },
                    { 42000, "clone 300405 16000 pick=any apart=6 hp=3000 kill=7 tag=1064 cycle=0/8" },
                    { 42000, "clone 300405 16000 pick=any apart=4 hp=1500 kill=5 tag=1064 cycle=0/8" },
                    { 44000, "cast 205011 2000 kick=1 by=twin tag=1063 cycle=0/8" },
                    { 46000, "circle 5 2000 at=member pick=any school=fire pct=30 tankpct=30 weak=1 tag=1062 "
                        "cycle=0/8" },
                    { 48000, "circle 5 2000 at=target school=fire pct=30 tankpct=30 weak=1 tag=1060 cycle=0/8" },
                    { 50500, "circle 5 1000 at=prev persist=8000 tick=1000 school=fire pct=2 tankpct=2 tag=1061 "
                        "cycle=0/8" },
                    // row 2, cycle 1, The Idol's set pieces (D1; row 2, F20-F22): the Chef a body the tank holds
                    // (body mode: the DPS ignore it here, the live kill order puts it fourth), his Cleaver an 8 yd
                    // frontal on him every 8 s (the tank re-facing an add, F22), Meat Hook a 3 yd line from him to a
                    // far member every 12 s; the Breath a locked 40 yd 30 degree cone from a fixed point 11 yd past the
                    // stand-in (the mouth) through a member every 20 s; Plaguemaw's Belch 10 yd on the stand-in
                    { 2000, "clone 300405 40000 pick=tank apart=6 hp=12000 tag=1067 cycle=1/8" },
                    { 4000, "cone 40 2000 angle=30 to=member pick=any fix=1 shift=11:0 school=fire pct=40 tankpct=40 "
                        "weak=1 tag=1065 cycle=1/8" },
                    { 6000, "frontal 8 1500 angle=90 anchor=twin school=physical pct=30 weak=1 tag=1068 cycle=1/8" },
                    { 10000, "line 35 1500 width=3 anchor=twin to=member pick=any min=15 fix=1 school=physical pct=30 "
                        "tankpct=30 weak=1 tag=1066 cycle=1/8" },
                    { 14000, "frontal 8 1500 angle=90 anchor=twin school=physical pct=30 weak=1 tag=1068 cycle=1/8" },
                    { 18000, "circle 10 2000 anchor=target school=nature pct=30 tankpct=30 weak=1 tag=1069 "
                        "cycle=1/8" },
                    { 22000, "frontal 8 1500 angle=90 anchor=twin school=physical pct=30 weak=1 tag=1068 cycle=1/8" },
                    { 24000, "cone 40 2000 angle=30 to=member pick=any fix=1 shift=11:0 school=fire pct=40 "
                        "tankpct=40 weak=1 tag=1065 cycle=1/8" },
                    { 26000, "line 35 1500 width=3 anchor=twin to=member pick=any min=15 fix=1 school=physical pct=30 "
                        "tankpct=30 weak=1 tag=1066 cycle=1/8" },
                    { 30000, "frontal 8 1500 angle=90 anchor=twin school=physical pct=30 weak=1 tag=1068 cycle=1/8" },
                    { 33000, "circle 10 2000 anchor=target school=nature pct=30 tankpct=30 weak=1 tag=1069 "
                        "cycle=1/8" },
                    { 38000, "frontal 8 1500 angle=90 anchor=twin school=physical pct=30 weak=1 tag=1068 cycle=1/8" },
                    { 44000, "cone 40 2000 angle=30 to=member pick=any fix=1 shift=11:0 school=fire pct=40 "
                        "tankpct=40 weak=1 tag=1065 cycle=1/8" },
                    { 48000, "circle 10 2000 anchor=target school=nature pct=30 tankpct=30 weak=1 tag=1069 "
                        "cycle=1/8" },
                    // row 3, cycle 2, The Idol heroic (D1; row 3, F25): the Captain a kill body (11,000) casting
                    // Bloodlust while the stand-in casts Stoke the Oven (two kicks at once: the descriptor's
                    // priorities pick), three Patrons a wave walking at Plaguemaw (crawls from 35 yd; a member that
                    // meets one takes it, one reaching him is a group failure), three spits at 50% and the fat, the
                    // heroic Breath. ControlEntry is the selected unit's only (no drill line slows a walker) and the
                    // Bloodlust purge is the `purges` program drill's: the clears prove both.
                    { 1000, "clone 300405 28000 pick=any apart=8 hp=11000 kill=8 tag=1073 cycle=2/8" },
                    { 3000, "cast 205011 3000 kick=1 by=twin tag=1071 cycle=2/8" },
                    { 4000, "crawl 2 18000 from=35:150 yd=3 bearing=150 speed=2 need=1 tag=1070 cycle=2/8" },
                    { 4000, "crawl 2 18000 from=35:180 yd=3 bearing=180 speed=2 need=1 tag=1070 cycle=2/8" },
                    { 4000, "crawl 2 18000 from=35:210 yd=3 bearing=210 speed=2 need=1 tag=1070 cycle=2/8" },
                    { 4000, "cast 205012 2500 kick=1 tag=1072 cycle=2/8" },
                    { 10000, "circle 5 2000 at=member pick=any school=fire pct=50 tankpct=50 weak=1 tag=1074 "
                        "cycle=2/8" },
                    { 10000, "circle 5 2000 at=member pick=fresh school=fire pct=50 tankpct=50 weak=1 tag=1074 "
                        "cycle=2/8" },
                    { 10000, "circle 5 2000 at=member pick=fresh school=fire pct=50 tankpct=50 weak=1 tag=1074 "
                        "cycle=2/8" },
                    { 12500, "circle 5 1000 at=prev persist=8000 tick=1000 school=fire pct=2 tankpct=2 tag=1076 "
                        "cycle=2/8" },
                    { 16000, "cast 205012 2500 kick=1 tag=1072 cycle=2/8" },
                    { 20000, "cone 40 2000 angle=30 to=member pick=any fix=1 shift=11:0 school=fire pct=60 "
                        "tankpct=60 weak=1 tag=1075 cycle=2/8" },
                    { 24000, "crawl 2 18000 from=35:120 yd=3 bearing=120 speed=2 need=1 tag=1070 cycle=2/8" },
                    { 24000, "crawl 2 18000 from=35:180 yd=3 bearing=180 speed=2 need=1 tag=1070 cycle=2/8" },
                    { 24000, "crawl 2 18000 from=35:240 yd=3 bearing=240 speed=2 need=1 tag=1070 cycle=2/8" },
                    { 26000, "cast 205012 2500 kick=1 tag=1072 cycle=2/8" },
                    { 31000, "clone 300405 26000 pick=any apart=8 hp=11000 kill=8 tag=1073 cycle=2/8" },
                    { 33000, "cast 205011 3000 kick=1 by=twin tag=1071 cycle=2/8" },
                    { 34000, "cast 205012 2500 kick=1 tag=1072 cycle=2/8" },
                    { 40000, "circle 5 2000 at=member pick=any school=fire pct=50 tankpct=50 weak=1 tag=1074 "
                        "cycle=2/8" },
                    { 40000, "circle 5 2000 at=member pick=fresh school=fire pct=50 tankpct=50 weak=1 tag=1074 "
                        "cycle=2/8" },
                    { 40000, "circle 5 2000 at=member pick=fresh school=fire pct=50 tankpct=50 weak=1 tag=1074 "
                        "cycle=2/8" },
                    { 40000, "crawl 2 18000 from=35:150 yd=3 bearing=150 speed=2 need=1 tag=1070 cycle=2/8" },
                    { 40000, "crawl 2 18000 from=35:180 yd=3 bearing=180 speed=2 need=1 tag=1070 cycle=2/8" },
                    { 40000, "crawl 2 18000 from=35:210 yd=3 bearing=210 speed=2 need=1 tag=1070 cycle=2/8" },
                    { 42500, "circle 5 1000 at=prev persist=8000 tick=1000 school=fire pct=2 tankpct=2 tag=1076 "
                        "cycle=2/8" },
                    { 46000, "cast 205012 2500 kick=1 tag=1072 cycle=2/8" },
                    { 50000, "cone 40 2000 angle=30 to=member pick=any fix=1 shift=11:0 school=fire pct=60 "
                        "tankpct=60 weak=1 tag=1075 cycle=2/8" },
                    // row 4, cycle 3, Tuten'kash (D2; row 4, F32-F34, F37): three fixed crossable strands crossing
                    // at kRfdMeet (2 yd, pct=0: a touch is a tug, reported), a strand through a member from each wall,
                    // the tug bait's hidden carried circle dropped on the meet (drop=prefer, judged) and Pounce there
                    // 2.5 s later; a Reaver (kill body) kicked on Spin; Web Spray at a member and its fan of three
                    // from his feet; heroic strands through members every 6 s (no cap; the load is F37's measure);
                    // a Fiend; then the flood on the group's spot: a bot boxed in crosses the nearest strand (F34).
                    { 0, "line 36 2000 width=2 shift=-36:12 persist=56000 tick=1000 crossable=1 pct=0 tankpct=0 "
                        "tag=1080 cycle=3/8" },
                    { 0, "line 36 2000 width=2 offset=90 shift=-6:18 persist=56000 tick=1000 crossable=1 pct=0 "
                        "tankpct=0 tag=1080 cycle=3/8" },
                    { 0, "line 33.94 2000 width=2 offset=45 shift=-21.21:21.21 persist=56000 tick=1000 crossable=1 "
                        "pct=0 tankpct=0 tag=1080 cycle=3/8" },
                    { 2000, "circle 2 1000 shift=-18:12 persist=19000 tick=1000 pct=0 tankpct=0 tag=1089 cycle=3/8" },
                    { 4000, "line 50 2000 width=2 to=member pick=any fix=1 shift=-14:26 persist=52000 tick=1000 "
                        "crossable=1 pct=0 tankpct=0 tag=1080 cycle=3/8" },
                    { 6000, "circle 3 2500 anchor=member pick=any drop=prefer room=30 judge=prefer pct=0 tankpct=0 "
                        "tag=1082 cycle=3/8" },
                    { 9000, "circle 5 2000 at=prev school=physical pct=30 tankpct=30 weak=1 tag=1084 cycle=3/8" },
                    { 12000, "clone 300405 20000 pick=any apart=8 hp=4000 kill=8 tag=1088 cycle=3/8" },
                    { 14000, "cast 205011 3000 kick=1 by=twin tag=1087 cycle=3/8" },
                    { 16000, "cone 20 2000 angle=60 to=member pick=any fix=1 school=nature pct=30 tankpct=30 weak=1 "
                        "tag=1085 cycle=3/8" },
                    { 18000, "line 20 1000 width=2 offset=160 persist=38000 tick=1000 crossable=1 pct=0 tankpct=0 "
                        "tag=1086 cycle=3/8" },
                    { 18000, "line 20 1000 width=2 offset=180 persist=38000 tick=1000 crossable=1 pct=0 tankpct=0 "
                        "tag=1086 cycle=3/8" },
                    { 18000, "line 20 1000 width=2 offset=200 persist=38000 tick=1000 crossable=1 pct=0 tankpct=0 "
                        "tag=1086 cycle=3/8" },
                    { 20000, "line 50 2000 width=2 to=member pick=any fix=1 shift=-14:-26 persist=36000 tick=1000 "
                        "crossable=1 pct=0 tankpct=0 tag=1080 cycle=3/8" },
                    { 24000, "cast 205011 3000 kick=1 by=twin tag=1087 cycle=3/8" },
                    { 29500, "line 50 2000 width=2 to=member pick=any fix=1 shift=-40:12 persist=26500 tick=1000 "
                        "crossable=1 pct=0 tankpct=0 tag=1081 cycle=3/8" },
                    { 32000, "clone 300405 12000 pick=any apart=6 hp=1500 kill=6 tag=1088 cycle=3/8" },
                    { 33000, "circle 2 1000 shift=-18:12 persist=8000 tick=1000 pct=0 tankpct=0 tag=1089 cycle=3/8" },
                    { 35000, "circle 3 2500 anchor=member pick=fresh drop=prefer room=30 judge=prefer pct=0 "
                        "tankpct=0 tag=1082 cycle=3/8" },
                    { 35500, "line 50 2000 width=2 to=member pick=any fix=1 shift=-14:26 persist=20500 tick=1000 "
                        "crossable=1 pct=0 tankpct=0 tag=1081 cycle=3/8" },
                    { 38000, "circle 5 2000 at=prev school=physical pct=30 tankpct=30 weak=1 tag=1084 cycle=3/8" },
                    { 41500, "line 50 2000 width=2 to=member pick=any fix=1 shift=-14:-26 persist=14500 tick=1000 "
                        "crossable=1 pct=0 tankpct=0 tag=1081 cycle=3/8" },
                    { 44000, "cone 20 2000 angle=60 to=member pick=any fix=1 school=nature pct=30 tankpct=30 weak=1 "
                        "tag=1085 cycle=3/8" },
                    { 47500, "line 50 2000 width=2 to=member pick=any fix=1 shift=-40:-12 persist=8500 tick=1000 "
                        "crossable=1 pct=0 tankpct=0 tag=1081 cycle=3/8" },
                    { 52000, "circle 12 3000 at=group school=nature pct=40 tankpct=40 weak=1 tag=1090 cycle=3/8" },
                    // row 5, cycle 4, Mordresh Fire Eye (D3; row 5, F39, F44): twelve unlit skeletons in four
                    // clusters of three (1 yd, pct=0); Fireball kicked and its splash carried by a non-tank away from
                    // them (drop=avoid: every live point circle; heroic two marks); his step to the last cluster
                    // (blink at=prev) and Fire Nova 10 yd on him, then home; a Flaming Skeleton (kill body) whose
                    // corpse bursts (at=prev); heroic the tank parks the pile 10 yd past him, away from the clusters.
                    // F43's ranged switched to a named cluster is a TargetEntry no drill line writes (the clears).
                    { 0, "circle 1 1000 shift=-10:14 persist=57000 tick=1000 pct=0 tankpct=0 tag=1100 cycle=4/8" },
                    { 0, "circle 1 1000 shift=-11.5:15.5 persist=57000 tick=1000 pct=0 tankpct=0 tag=1100 "
                        "cycle=4/8" },
                    { 0, "circle 1 1000 shift=-8.5:15.5 persist=57000 tick=1000 pct=0 tankpct=0 tag=1100 cycle=4/8" },
                    { 0, "circle 1 1000 shift=-10:-14 persist=57000 tick=1000 pct=0 tankpct=0 tag=1100 cycle=4/8" },
                    { 0, "circle 1 1000 shift=-11.5:-15.5 persist=57000 tick=1000 pct=0 tankpct=0 tag=1100 "
                        "cycle=4/8" },
                    { 0, "circle 1 1000 shift=-8.5:-15.5 persist=57000 tick=1000 pct=0 tankpct=0 tag=1100 "
                        "cycle=4/8" },
                    { 0, "circle 1 1000 shift=-24:8 persist=57000 tick=1000 pct=0 tankpct=0 tag=1100 cycle=4/8" },
                    { 0, "circle 1 1000 shift=-25.5:9.5 persist=57000 tick=1000 pct=0 tankpct=0 tag=1100 cycle=4/8" },
                    { 0, "circle 1 1000 shift=-22.5:9.5 persist=57000 tick=1000 pct=0 tankpct=0 tag=1100 cycle=4/8" },
                    { 0, "circle 1 1000 shift=-25.5:-9.5 persist=57000 tick=1000 pct=0 tankpct=0 tag=1100 "
                        "cycle=4/8" },
                    { 0, "circle 1 1000 shift=-22.5:-9.5 persist=57000 tick=1000 pct=0 tankpct=0 tag=1100 "
                        "cycle=4/8" },
                    { 0, "circle 1 1000 shift=-24:-8 persist=57000 tick=1000 pct=0 tankpct=0 tag=1100 cycle=4/8" },
                    { 4000, "cast 205011 2500 kick=1 tag=1106 cycle=4/8" },
                    { 4000, "circle 5 2500 anchor=member pick=nontank drop=avoid,away room=25 school=fire pct=30 "
                        "tankpct=30 weak=1 tag=1101 cycle=4/8" },
                    { 12000, "blink 0 0 at=prev cycle=4/8" },
                    { 12000, "circle 10 2000 anchor=target school=fire pct=30 tankpct=30 weak=1 tag=1102 cycle=4/8" },
                    { 15000, "blink 0 0 home=1 cycle=4/8" },
                    { 18000, "clone 300405 8000 pick=any apart=6 hp=2000 kill=6 tag=1103 cycle=4/8" },
                    { 23000, "cast 205011 2500 kick=1 tag=1106 cycle=4/8" },
                    { 23000, "circle 5 2500 anchor=member pick=nontank drop=avoid,away room=25 school=fire pct=50 "
                        "tankpct=50 weak=1 tag=1101 cycle=4/8" },
                    { 23000, "circle 5 2500 anchor=member pick=other drop=avoid,away room=25 school=fire pct=50 "
                        "tankpct=50 weak=1 tag=1101 cycle=4/8" },
                    { 26500, "circle 5 2000 at=prev school=fire pct=30 tankpct=30 weak=1 tag=1104 cycle=4/8" },
                    { 32000, "chase 30 14000 home=1 cycle=4/8" },
                    { 32500, "circle 6 1000 shift=10:0 park=1 persist=12000 tick=1000 pct=0 tankpct=0 tag=1105 "
                        "cycle=4/8" },
                    { 36000, "clone 300405 8000 pick=any apart=6 hp=2000 kill=6 tag=1103 cycle=4/8" },
                    { 44500, "circle 5 2000 at=prev school=fire pct=50 tankpct=50 weak=1 tag=1104 cycle=4/8" },
                    { 48000, "cast 205011 2500 kick=1 tag=1106 cycle=4/8" },
                    { 48000, "circle 5 2500 anchor=member pick=nontank drop=avoid,away room=25 school=fire pct=50 "
                        "tankpct=50 weak=1 tag=1101 cycle=4/8" },
                    // row 6, cycle 5, Glutton (D4; row 6, F47, F48): five ranked corpses in a row 12 yd apart (1.5
                    // yd, pct=0); Bile carried by a non-tank onto a corpse else the edge (drop=prefer,edge,away,
                    // judged: reported, a wall is allowed) and its pool there; the tanks-only park beside the best
                    // corpse 8 s before the meal emote (park=1, the stand-in follows: chase); Gore a lane to a far
                    // member, Frost Breath a 15 yd frontal, Venom Spit under two members; a second Bile.
                    { 0, "circle 1.5 1000 shift=6:16 persist=57000 tick=1000 pct=0 tankpct=0 tag=1120 cycle=5/8" },
                    { 0, "circle 1.5 1000 shift=-6:16 persist=57000 tick=1000 pct=0 tankpct=0 tag=1120 cycle=5/8" },
                    { 0, "circle 1.5 1000 shift=-18:16 persist=57000 tick=1000 pct=0 tankpct=0 tag=1120 cycle=5/8" },
                    { 0, "circle 1.5 1000 shift=-30:16 persist=57000 tick=1000 pct=0 tankpct=0 tag=1120 cycle=5/8" },
                    { 0, "circle 1.5 1000 shift=-42:16 persist=57000 tick=1000 pct=0 tankpct=0 tag=1120 cycle=5/8" },
                    { 4000, "circle 4 2000 anchor=member pick=nontank drop=prefer,edge,away room=30 dwell=800 "
                        "judge=prefer school=nature pct=30 tankpct=30 weak=1 tag=1122 cycle=5/8" },
                    { 6500, "circle 4 1000 at=member pick=same persist=30000 tick=1000 school=nature pct=2 "
                        "tankpct=2 tag=1124 cycle=5/8" },
                    { 14000, "chase 30 16000 home=1 cycle=5/8" },
                    { 14500, "circle 2.5 1000 shift=-6:10 park=1 persist=12000 tick=1000 pct=0 tankpct=0 tag=1121 "
                        "cycle=5/8" },
                    { 30000, "line 30 2000 width=4 to=member pick=any min=15 reach=1 school=physical pct=30 "
                        "tankpct=30 weak=1 tag=1125 cycle=5/8" },
                    { 34000, "frontal 15 2000 angle=60 school=frost pct=30 weak=1 tag=1126 cycle=5/8" },
                    { 38000, "circle 5 2000 at=member pick=any school=nature pct=30 tankpct=30 weak=1 tag=1127 "
                        "cycle=5/8" },
                    { 38000, "circle 5 2000 at=member pick=fresh school=nature pct=30 tankpct=30 weak=1 tag=1127 "
                        "cycle=5/8" },
                    { 40000, "circle 4 2000 anchor=member pick=nontank drop=prefer,edge,away room=30 dwell=800 "
                        "judge=prefer school=nature pct=30 tankpct=30 weak=1 tag=1122 cycle=5/8" },
                    { 42500, "circle 4 1000 at=member pick=same persist=15000 tick=1000 school=nature pct=2 "
                        "tankpct=2 tag=1124 cycle=5/8" },
                    { 46000, "line 30 2000 width=4 to=member pick=any min=15 reach=1 school=physical pct=30 "
                        "tankpct=30 weak=1 tag=1125 cycle=5/8" },
                    { 50000, "frontal 15 2000 angle=60 school=frost pct=30 weak=1 tag=1126 cycle=5/8" },
                    // row 7, cycle 6, Amnennar (D6; row 7, F57, F58, F60): spectre novas at kRfdSpectreSpots
                    // (away=3), four staggered 3 s apart and 8 yd (two rounds), then eight staggered 1.5 s and 10 yd
                    // at the heroic 50% (two rounds); the Blizzard storm a hunt at half run speed on a non-tank who
                    // flees it (flee=1); Death and Decay under him dragged out (chase); Frostbolt and Shadow Bolt
                    // kicked. Spectres walking at random is KT's Roamers (its host test); the drill's novas jump.
                    { 0, "chase 25 58000 home=1 cycle=6/8" },
                    { 2000, "circle 8 2000 shift=-8:12 away=3 school=frost pct=30 tankpct=30 weak=1 tag=1150 "
                        "cycle=6/8" },
                    { 4000, "cast 205011 3000 kick=1 tag=1154 cycle=6/8" },
                    { 5000, "circle 8 2000 shift=-8:-12 away=3 school=frost pct=30 tankpct=30 weak=1 tag=1150 "
                        "cycle=6/8" },
                    { 8000, "circle 8 2000 shift=-22:6 away=3 school=frost pct=30 tankpct=30 weak=1 tag=1150 "
                        "cycle=6/8" },
                    { 10000, "hunt 6 2000 speed=0.5 persist=12000 tick=500 pick=nontank flee=1 school=frost pct=8 "
                        "tankpct=8 tag=1152 cycle=6/8" },
                    { 11000, "circle 8 2000 shift=-22:-6 away=3 school=frost pct=30 tankpct=30 weak=1 tag=1150 "
                        "cycle=6/8" },
                    { 14000, "circle 8 2000 shift=-8:12 away=3 school=frost pct=30 tankpct=30 weak=1 tag=1150 "
                        "cycle=6/8" },
                    { 16000, "circle 8 2000 at=target persist=20000 tick=1000 school=shadow pct=10 tankpct=10 "
                        "tag=1153 cycle=6/8" },
                    { 17000, "circle 8 2000 shift=-8:-12 away=3 school=frost pct=30 tankpct=30 weak=1 tag=1150 "
                        "cycle=6/8" },
                    { 20000, "circle 8 2000 shift=-22:6 away=3 school=frost pct=30 tankpct=30 weak=1 tag=1150 "
                        "cycle=6/8" },
                    { 20000, "cast 205012 2000 kick=1 tag=1155 cycle=6/8" },
                    { 23000, "circle 8 2000 shift=-22:-6 away=3 school=frost pct=30 tankpct=30 weak=1 tag=1150 "
                        "cycle=6/8" },
                    { 26000, "circle 10 2000 shift=-8:12 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 27500, "circle 10 2000 shift=-8:-12 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 29000, "circle 10 2000 shift=-22:6 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 30000, "cast 205011 3000 kick=1 tag=1154 cycle=6/8" },
                    { 30500, "circle 10 2000 shift=-22:-6 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 32000, "circle 10 2000 shift=-15:18 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 33500, "circle 10 2000 shift=-15:-18 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 35000, "circle 10 2000 shift=-30:12 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 36500, "circle 10 2000 shift=-30:-12 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 38000, "circle 10 2000 shift=-8:12 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 39500, "circle 10 2000 shift=-8:-12 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 40000, "hunt 6 2000 speed=0.5 persist=14000 tick=500 pick=nontank flee=1 school=frost pct=12 "
                        "tankpct=12 tag=1152 cycle=6/8" },
                    { 41000, "circle 10 2000 shift=-22:6 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 41000, "circle 8 2000 at=target persist=15000 tick=1000 school=shadow pct=15 tankpct=15 "
                        "tag=1153 cycle=6/8" },
                    { 42500, "circle 10 2000 shift=-22:-6 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 44000, "circle 10 2000 shift=-15:18 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 45500, "circle 10 2000 shift=-15:-18 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 46000, "cast 205012 2000 kick=1 tag=1155 cycle=6/8" },
                    { 47000, "circle 10 2000 shift=-30:12 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    { 48500, "circle 10 2000 shift=-30:-12 away=3 school=frost pct=50 tankpct=50 weak=1 tag=1151 "
                        "cycle=6/8" },
                    // row 8, cycle 7, The Long Cold (D6H; row 8, F69-F71): the stand-in climbs 50 yd along the run's
                    // facing in 30 s and comes back in 22 s, the group behind it on a 14 yd ramp (inbox=14x80:15, the
                    // bots' bounds on every hazard); storms 5 yd on alternate sides every 8 yd, each 14 s (lanes open
                    // and close); spectre novas 10 yd on the ramp's middle (spanning it: hold short, pass after); a
                    // non-healer more than 30 yd behind the climb is a straggler (leash, reported). The Cast Down
                    // teleport, the landings and Deepening Cold are D6H's (KT's Climb host test; the clears' GM stand).
                    { 2000, "walk 50 30000 cycle=7/8" },
                    { 2000, "leash 30 30000 role=nonhealer tag=1173 cycle=7/8" },
                    { 2000, "circle 5 1000 shift=8:4 inbox=14x80:15 persist=14000 tick=1000 school=frost pct=12 "
                        "tankpct=12 tag=1170 cycle=7/8" },
                    { 4000, "circle 5 1000 shift=16:-4 inbox=14x80:15 persist=14000 tick=1000 school=frost pct=12 "
                        "tankpct=12 tag=1170 cycle=7/8" },
                    { 6000, "circle 5 1000 shift=24:4 inbox=14x80:15 persist=14000 tick=1000 school=frost pct=12 "
                        "tankpct=12 tag=1170 cycle=7/8" },
                    { 8000, "circle 5 1000 shift=32:-4 inbox=14x80:15 persist=14000 tick=1000 school=frost pct=12 "
                        "tankpct=12 tag=1170 cycle=7/8" },
                    { 9000, "circle 10 2000 shift=14:0 inbox=14x80:15 school=frost pct=50 tankpct=50 weak=1 tag=1171 "
                        "cycle=7/8" },
                    { 10000, "circle 5 1000 shift=40:4 inbox=14x80:15 persist=14000 tick=1000 school=frost pct=12 "
                        "tankpct=12 tag=1170 cycle=7/8" },
                    { 12000, "circle 5 1000 shift=48:-4 inbox=14x80:15 persist=14000 tick=1000 school=frost pct=12 "
                        "tankpct=12 tag=1170 cycle=7/8" },
                    { 17000, "circle 10 2000 shift=30:0 inbox=14x80:15 school=frost pct=50 tankpct=50 weak=1 tag=1171 "
                        "cycle=7/8" },
                    { 25000, "circle 10 2000 shift=44:0 inbox=14x80:15 school=frost pct=50 tankpct=50 weak=1 tag=1171 "
                        "cycle=7/8" },
                    { 34000, "walk 50 22000 offset=180 cycle=7/8" },
                    { 34000, "circle 5 1000 shift=44:4 inbox=14x80:15 persist=14000 tick=1000 school=frost pct=12 "
                        "tankpct=12 tag=1170 cycle=7/8" },
                    { 36000, "circle 5 1000 shift=36:-4 inbox=14x80:15 persist=14000 tick=1000 school=frost pct=12 "
                        "tankpct=12 tag=1170 cycle=7/8" },
                    { 38000, "circle 5 1000 shift=28:4 inbox=14x80:15 persist=14000 tick=1000 school=frost pct=12 "
                        "tankpct=12 tag=1170 cycle=7/8" },
                    { 40000, "circle 10 2000 shift=26:0 inbox=14x80:15 school=shadow pct=50 tankpct=50 weak=1 "
                        "tag=1172 cycle=7/8" },
                    { 40000, "circle 5 1000 shift=20:-4 inbox=14x80:15 persist=14000 tick=1000 school=frost pct=12 "
                        "tankpct=12 tag=1170 cycle=7/8" },
                    { 42000, "circle 5 1000 shift=12:4 inbox=14x80:15 persist=14000 tick=1000 school=frost pct=12 "
                        "tankpct=12 tag=1170 cycle=7/8" },
                    { 48000, "circle 10 2000 shift=12:0 inbox=14x80:15 school=frost pct=50 tankpct=50 weak=1 tag=1171 "
                        "cycle=7/8" },
                }, 8 },     // eight cycles a run (480 s): the sweep runs razorfen-downs-shapes:8 --duration 480
            // Maraudon G1 (HANDOFF §3.9 rows 1-9): one row a cycle on flat ground; see kMaraTag* above. Each row's
            // normal shapes first, its heroic ones from kMaraHeroicFromMs at the heroic numbers; the drill's own spots
            // are the kMara* points.
            { "maraudon-shapes", "one boss a cycle: Noxxion's Shed, Spawns and puddles, Razorlash's Lash, hedges and "
                "Reap, Vyletongue's clouds and timed get-in, Meshlok's seeds and pods, Celebras's spirit, treants and "
                "kicks, Rotgrip's slicks and Snap, Landslide's lane patterns, Gizlock's bombs, mines and Dragon Gun, "
                "and Theradras's Boulder onto the bonds", 60000, false, {
                    // row 1, cycle 0, Noxxion (D1; FF §11 shape 1, F21, F23): Shed at a non-tank (the landing; live:
                    // 18-22 yd out toward a player beyond 15 yd), its Spawn crawling at him from 4 yd off that member
                    // (a member meeting it takes it, one reaching 3 yd of him is the Reabsorb), its puddle on the
                    // landing (live: where the Spawn dies), a puddle under the pile the tank drags him off (chase);
                    // Rupture's five circles on a 20 yd ring and a Spawn from each. Heroic: Sheds at 60%, puddles at
                    // 20% a second that re-form into a Spawn crawling at him. The Spawns' 15% a second ramp is KT's
                    // Chaser (its host test): the crawls walk 3.5 yd/s, its mean over 20 yd.
                    { 0, "chase 25 58000 home=1 cycle=0/9" },
                    { 2000, "circle 5 2000 at=member pick=nontank school=nature pct=35 tankpct=35 weak=1 tag=1200 "
                        "cycle=0/9" },
                    { 4500, "crawl 2 7500 yd=3 bearing=180 off=4 speed=3.5 need=1 pick=same tag=1203 cycle=0/9" },
                    { 7000, "circle 4 1000 at=prev persist=20000 tick=1000 school=nature pct=5 tankpct=5 tag=1202 "
                        "cycle=0/9" },
                    { 10000, "circle 5 2000 at=member pick=fresh school=nature pct=35 tankpct=35 weak=1 tag=1200 "
                        "cycle=0/9" },
                    { 12500, "crawl 2 7500 yd=3 bearing=180 off=4 speed=3.5 need=1 pick=same tag=1203 cycle=0/9" },
                    { 15000, "circle 4 1000 at=prev persist=14000 tick=1000 school=nature pct=5 tankpct=5 tag=1202 "
                        "cycle=0/9" },
                    { 18000, "circle 4 1000 at=target persist=10000 tick=1000 school=nature pct=5 tankpct=5 tag=1202 "
                        "cycle=0/9" },
                    { 20000, "circle 5 3000 around=20:5 at=target school=nature pct=35 tankpct=35 weak=1 tag=1201 "
                        "cycle=0/9" },
                    { 23500, "crawl 2 7000 from=20:0 yd=3 bearing=0 speed=3.5 need=1 tag=1203 cycle=0/9" },
                    { 23500, "crawl 2 7000 from=20:72 yd=3 bearing=72 speed=3.5 need=1 tag=1203 cycle=0/9" },
                    { 23500, "crawl 2 7000 from=20:144 yd=3 bearing=144 speed=3.5 need=1 tag=1203 cycle=0/9" },
                    { 23500, "crawl 2 7000 from=20:216 yd=3 bearing=216 speed=3.5 need=1 tag=1203 cycle=0/9" },
                    { 23500, "crawl 2 7000 from=20:288 yd=3 bearing=288 speed=3.5 need=1 tag=1203 cycle=0/9" },
                    { 32000, "circle 5 2000 at=member pick=nontank school=nature pct=60 tankpct=60 weak=1 tag=1200 "
                        "cycle=0/9" },
                    { 34500, "crawl 2 7500 yd=3 bearing=180 off=4 speed=3.5 need=1 pick=same tag=1203 cycle=0/9" },
                    { 36000, "circle 4 1000 shift=-16:8 persist=10000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=1202 cycle=0/9" },
                    { 38000, "circle 4 1000 shift=-16:-8 persist=10000 tick=1000 school=nature pct=20 tankpct=20 "
                        "tag=1202 cycle=0/9" },
                    { 40000, "circle 5 2000 at=member pick=fresh school=nature pct=60 tankpct=60 weak=1 tag=1200 "
                        "cycle=0/9" },
                    { 42500, "crawl 2 7500 yd=3 bearing=180 off=4 speed=3.5 need=1 pick=same tag=1203 cycle=0/9" },
                    { 47000, "crawl 2 8000 from=17.89:153.43 yd=3 bearing=153.43 speed=3.5 need=1 tag=1204 "
                        "cycle=0/9" },
                    { 49000, "crawl 2 8000 from=17.89:206.57 yd=3 bearing=206.57 speed=3.5 need=1 tag=1204 "
                        "cycle=0/9" },
                    // row 2, cycle 1, Razorlash (D2; FF §11 shape 2, F28, F30, F31): Lash a 3 x 45 yd line through a
                    // member every 10 s; a Razor Hedge after each, a lasting not-Crossable 3 yd line from 6 yd out on
                    // a fixed bearing toward the group (kMaraHedgeBearings; live: along the Lash, wall-clipped by KT's
                    // segment), Lacerated about 3% a second; Reap a locked 120 degree 25 yd cone at a member, never
                    // within 3 s of a Lash. Heroic: 70% Lashes, a hedge growing 10 yd a step (5 yd per end per 10 s),
                    // a fifth hedge and the Hedgeroot (kill body) while more than 4 live (the count gate is the
                    // boss WP's KillOrderBook; here the body is listed only while five stand), Reap at 90%.
                    { 6000, "line 45 2000 width=3 to=member pick=any fix=1 school=physical pct=40 tankpct=40 weak=1 "
                        "tag=1220 cycle=1/9" },
                    { 8000, "line 39 1000 width=3 offset=135 shift=6:0 persist=45000 tick=1000 school=physical pct=3 "
                        "tankpct=3 nocross=1 tag=1221 cycle=1/9" },
                    { 12000, "cone 25 3000 angle=120 to=member pick=any fix=1 school=physical pct=50 tankpct=50 "
                        "tag=1222 cycle=1/9" },
                    { 16000, "line 45 2000 width=3 to=member pick=fresh fix=1 school=physical pct=40 tankpct=40 "
                        "weak=1 tag=1220 cycle=1/9" },
                    { 18000, "line 39 1000 width=3 offset=225 shift=6:0 persist=40000 tick=1000 school=physical "
                        "pct=3 tankpct=3 nocross=1 tag=1221 cycle=1/9" },
                    { 26000, "line 45 2000 width=3 to=member pick=fresh fix=1 school=physical pct=40 tankpct=40 "
                        "weak=1 tag=1220 cycle=1/9" },
                    { 28000, "line 39 1000 width=3 offset=160 shift=6:0 persist=30000 tick=1000 school=physical "
                        "pct=3 tankpct=3 nocross=1 tag=1221 cycle=1/9" },
                    { 36000, "line 45 2000 width=3 to=member pick=any fix=1 school=physical pct=70 tankpct=70 weak=1 "
                        "tag=1220 cycle=1/9" },
                    { 38000, "line 20 1000 width=3 offset=200 shift=6:0 persist=9000 tick=1000 school=physical pct=7 "
                        "tankpct=7 nocross=1 tag=1221 cycle=1/9" },
                    { 41000, "line 39 1000 width=3 offset=110 shift=6:0 persist=17000 tick=1000 school=physical "
                        "pct=7 tankpct=7 nocross=1 tag=1221 cycle=1/9" },
                    { 43000, "clone 300405 11000 pick=any apart=6 hp=9000 kill=8 tag=1223 cycle=1/9" },
                    { 46000, "line 45 2000 width=3 to=member pick=fresh fix=1 school=physical pct=70 tankpct=70 "
                        "weak=1 tag=1220 cycle=1/9" },
                    { 47000, "line 30 1000 width=3 offset=200 shift=6:0 persist=10000 tick=1000 school=physical "
                        "pct=7 tankpct=7 nocross=1 tag=1221 cycle=1/9" },
                    { 52000, "cone 25 3000 angle=120 to=member pick=any fix=1 school=physical pct=90 tankpct=90 "
                        "tag=1222 cycle=1/9" },
                    // row 3, cycle 2, Lord Vyletongue (D3; FF §11 shape 3, F37-F41): three Smoke clouds (6 yd, Choking
                    // 2% a second) at kMaraClouds; Barrage a 4 s cast with a 5 yd shelter soak inside each cloud (D3
                    // kBarrageSoakRadiusYd; need 2, 2, 1: five members, one claim a bot) whose claimers keep out until
                    // the last 1.5 s and leave 0.1 s after (window=1500:100, the cloud lifted for them: lift=near); two
                    // Images (kill bodies) each with a 5 yd stun circle on it (anchor=twin). Heroic: two clouds far
                    // apart with a 15 yd Backstab ring each (outside the window: keep 15 yd off), Barrage at 150%
                    // (need 3 and 2) with D3's heroic window=1200:100, and Ambush, a 6 yd circle on each cloud
                    // resolving 0.65 s after the Barrage: a claimer crosses the cloud's edge a yard (0.15 s at 7 yd/s)
                    // before it reaches the 5 yd soak, so the live 2 s inside ends at 1.2 + 0.15 lead + 0.65 s (R-1-BOT
                    // Minor 3). The ranged-
                    // only Image kill order (melee and tank never) is a role TargetEntry no drill line writes: the
                    // clears. G1 reads the real time inside off the bots' claim log in the sweep (BM-MA1: about 2.1 s
                    // modeled for 1500:250).
                    { 0, "circle 6 1000 shift=-12:10 persist=24000 tick=1000 school=nature pct=2 tankpct=2 tag=1240 "
                        "cycle=2/9" },
                    { 0, "circle 6 1000 shift=-12:-10 persist=24000 tick=1000 school=nature pct=2 tankpct=2 tag=1240 "
                        "cycle=2/9" },
                    { 0, "circle 6 1000 shift=-24:0 persist=24000 tick=1000 school=nature pct=2 tankpct=2 tag=1240 "
                        "cycle=2/9" },
                    { 3000, "clone 300405 12000 pick=any apart=8 hp=1500 kill=6 tag=1245 cycle=2/9" },
                    { 3500, "circle 5 2000 anchor=twin school=physical pct=10 tankpct=10 tag=1242 cycle=2/9" },
                    { 8000, "soak 5 4000 need=2 shift=-12:10 oneclaim=1 window=1500:100 lift=near tag=1241 "
                        "cycle=2/9" },
                    { 8000, "soak 5 4000 need=2 shift=-12:-10 oneclaim=1 window=1500:100 lift=near tag=1241 "
                        "cycle=2/9" },
                    { 8000, "soak 5 4000 need=1 shift=-24:0 oneclaim=1 window=1500:100 lift=near tag=1241 "
                        "cycle=2/9" },
                    { 15000, "clone 300405 9000 pick=fresh apart=8 hp=1500 kill=6 tag=1245 cycle=2/9" },
                    { 15500, "circle 5 2000 anchor=twin school=physical pct=10 tankpct=10 tag=1242 cycle=2/9" },
                    { 30000, "circle 6 1000 shift=-20:16 persist=26000 tick=1000 school=nature pct=5 tankpct=5 "
                        "tag=1240 cycle=2/9" },
                    { 30000, "circle 6 1000 shift=-20:-16 persist=26000 tick=1000 school=nature pct=5 tankpct=5 "
                        "tag=1240 cycle=2/9" },
                    { 30000, "circle 15 1000 shift=-20:16 persist=26000 tick=2000 school=physical pct=5 tankpct=5 "
                        "tag=1244 cycle=2/9" },
                    { 30000, "circle 15 1000 shift=-20:-16 persist=26000 tick=2000 school=physical pct=5 tankpct=5 "
                        "tag=1244 cycle=2/9" },
                    { 33000, "clone 300405 12000 pick=any apart=8 hp=6000 kill=6 tag=1245 cycle=2/9" },
                    { 33500, "circle 5 2000 anchor=twin school=physical pct=10 tankpct=10 tag=1242 cycle=2/9" },
                    { 40000, "soak 5 4000 need=3 shift=-20:16 oneclaim=1 window=1200:100 lift=near tag=1241 "
                        "cycle=2/9" },
                    { 40000, "soak 5 4000 need=2 shift=-20:-16 oneclaim=1 window=1200:100 lift=near tag=1241 "
                        "cycle=2/9" },
                    { 43150, "circle 6 1500 shift=-20:16 school=physical pct=80 tankpct=80 tag=1243 cycle=2/9" },
                    { 43150, "circle 6 1500 shift=-20:-16 school=physical pct=80 tankpct=80 tag=1243 cycle=2/9" },
                    // row 4, cycle 3, Meshlok the Harvester (D4; FF §11 shape 4, F44, F45): Sow a RunOut 15 yd from
                    // him (from=owner) on a member every 15 s, a Bog Pod (kill body) where it dropped 1.5 s later,
                    // ripe 15 s after (the body's end: a pod still standing is the Harvest); the tank's own seed a
                    // tank-only 17 yd hidden zone under the pile the tank moves him off (chase); War Stomp 8 yd on him.
                    // Heroic: Bumper Crop, one 4 yd stack 16 yd out for every carrier, its pod, Stomps at 60%. His
                    // walk to a ripe pod is KT's Feast (its host test).
                    { 0, "chase 25 58000 home=1 cycle=3/9" },
                    { 2000, "runout 15 6000 at=member pick=nontank from=owner school=nature pct=8 tankpct=8 tag=1260 "
                        "cycle=3/9" },
                    { 9500, "clone 300405 16000 pick=same apart=2 hp=2500 kill=8 tag=1263 cycle=3/9" },
                    { 12000, "circle 17 1000 at=target role=tank tele=0 persist=10000 tick=1000 pct=0 tankpct=0 "
                        "tag=1261 cycle=3/9" },
                    { 17000, "runout 15 6000 at=member pick=fresh from=owner school=nature pct=8 tankpct=8 tag=1260 "
                        "cycle=3/9" },
                    { 20000, "circle 8 2000 anchor=target school=physical pct=35 tankpct=35 weak=1 tag=1264 "
                        "cycle=3/9" },
                    { 24500, "clone 300405 5000 pick=same apart=2 hp=2500 kill=8 tag=1263 cycle=3/9" },
                    { 32000, "stack 4 6000 at=target shift=-16:0 tag=1262 cycle=3/9" },
                    { 39500, "clone 300405 15000 pick=any apart=2 hp=6000 kill=8 tag=1263 cycle=3/9" },
                    { 44000, "circle 8 2000 anchor=target school=physical pct=60 tankpct=60 weak=1 tag=1264 "
                        "cycle=3/9" },
                    { 46000, "runout 15 6000 at=member pick=any from=owner school=nature pct=15 tankpct=15 tag=1260 "
                        "cycle=3/9" },
                    // row 5, cycle 4, Celebras the Cursed (D5; FF §11 shape 5, F54, F56): the Keeper Within's 8 yd
                    // heal circle 15 yd from him (a stack point, pct=0) for its 10 s channel every 20 s; three treants
                    // rising 18 yd beyond it walking at it (crawls from 33 yd at 3.5 yd/s, a member meeting each);
                    // Twisted Tranquility 4 s into each spirit, kicked. Heroic: the Shade's channel and the body's at
                    // once (cast twin=1: one kicker, the twin a kill body for the rest), the treants again. The spirit
                    // is a friendly unit only the live fight has (Walker at it, the pool): the clears; the twin stands
                    // beside him, not 30 yd off (the drill's caster).
                    { 2000, "circle 8 1000 shift=-15:0 persist=10000 tick=1000 pct=0 tankpct=0 tag=1280 cycle=4/9" },
                    { 3000, "crawl 2 9000 from=33:150 yd=15 bearing=180 speed=3.5 need=1 tag=1283 cycle=4/9" },
                    { 3000, "crawl 2 9000 from=33:180 yd=15 bearing=180 speed=3.5 need=1 tag=1283 cycle=4/9" },
                    { 3000, "crawl 2 9000 from=33:210 yd=15 bearing=180 speed=3.5 need=1 tag=1283 cycle=4/9" },
                    { 6000, "cast 205011 6000 kick=1 tag=1281 cycle=4/9" },
                    { 22000, "circle 8 1000 shift=-15:0 persist=10000 tick=1000 pct=0 tankpct=0 tag=1280 cycle=4/9" },
                    { 23000, "crawl 2 9000 from=33:140 yd=15 bearing=180 speed=3.5 need=1 tag=1283 cycle=4/9" },
                    { 23000, "crawl 2 9000 from=33:220 yd=15 bearing=180 speed=3.5 need=1 tag=1283 cycle=4/9" },
                    { 26000, "cast 205011 6000 kick=1 tag=1281 cycle=4/9" },
                    { 42000, "circle 8 1000 shift=-15:0 persist=10000 tick=1000 pct=0 tankpct=0 tag=1280 cycle=4/9" },
                    { 43000, "crawl 2 9000 from=33:150 yd=15 bearing=180 speed=3.5 need=1 tag=1283 cycle=4/9" },
                    { 43000, "crawl 2 9000 from=33:180 yd=15 bearing=180 speed=3.5 need=1 tag=1283 cycle=4/9" },
                    { 43000, "crawl 2 9000 from=33:210 yd=15 bearing=180 speed=3.5 need=1 tag=1283 cycle=4/9" },
                    { 46000, "cast 205011 6000 kick=1 twin=1 kill=9 tag=1282 cycle=4/9" },
                    // row 6, cycle 5, Rotgrip (D6; FF §11 shape 6, F57, F60): a 4 yd slick under the tank every 6 s
                    // dragged out (chase; live: Puncture's spill), Snap a 90 degree 12 yd cone at a member every
                    // 12 s spilling a slick on its victim. Heroic: slicks to the cycle's end (live: forever), the
                    // later ones a yard wider (+1 yd a Thrash, every 20 s), 5% a second inside; Snap at 70%; a Young
                    // Rotjaw (kill body) per Puncture round. The victim chosen by Bleeding stacks and the bot tank's
                    // taunt on the turn are the boss WP's Blood Scent (a TargetEntry no drill line writes): the clears.
                    { 0, "chase 25 58000 home=1 cycle=5/9" },
                    { 6000, "circle 4 500 at=target persist=24000 tick=1000 school=physical pct=1 tankpct=1 tag=1300 "
                        "cycle=5/9" },
                    { 8000, "cone 12 2000 angle=90 to=member pick=any fix=1 school=physical pct=40 tankpct=40 weak=1 "
                        "tag=1301 cycle=5/9" },
                    { 10500, "circle 4 500 at=member pick=same persist=20000 tick=1000 school=physical pct=1 "
                        "tankpct=1 tag=1300 cycle=5/9" },
                    { 12000, "circle 4 500 at=target persist=24000 tick=1000 school=physical pct=1 tankpct=1 "
                        "tag=1300 cycle=5/9" },
                    { 18000, "circle 4 500 at=target persist=24000 tick=1000 school=physical pct=1 tankpct=1 "
                        "tag=1300 cycle=5/9" },
                    { 20000, "cone 12 2000 angle=90 to=member pick=fresh fix=1 school=physical pct=40 tankpct=40 "
                        "weak=1 tag=1301 cycle=5/9" },
                    { 22500, "circle 4 500 at=member pick=same persist=20000 tick=1000 school=physical pct=1 "
                        "tankpct=1 tag=1300 cycle=5/9" },
                    { 30000, "circle 4 500 at=target persist=29000 tick=1000 school=physical pct=5 tankpct=5 "
                        "tag=1300 cycle=5/9" },
                    { 31000, "clone 300405 12000 pick=any apart=6 hp=5000 kill=8 tag=1302 cycle=5/9" },
                    { 32000, "cone 12 2000 angle=90 to=member pick=any fix=1 school=physical pct=70 tankpct=70 weak=1 "
                        "tag=1301 cycle=5/9" },
                    { 34500, "circle 4 500 at=member pick=same persist=25000 tick=1000 school=physical pct=5 "
                        "tankpct=5 tag=1300 cycle=5/9" },
                    { 36000, "circle 4 500 at=target persist=23000 tick=1000 school=physical pct=5 tankpct=5 "
                        "tag=1300 cycle=5/9" },
                    { 42000, "circle 5 500 at=target persist=17000 tick=1000 school=physical pct=5 tankpct=5 "
                        "tag=1300 cycle=5/9" },
                    { 43000, "clone 300405 12000 pick=any apart=6 hp=5000 kill=8 tag=1302 cycle=5/9" },
                    { 44000, "cone 12 2000 angle=90 to=member pick=fresh fix=1 school=physical pct=70 tankpct=70 "
                        "weak=1 tag=1301 cycle=5/9" },
                    { 46500, "circle 5 500 at=member pick=same persist=12000 tick=1000 school=physical pct=5 "
                        "tankpct=5 tag=1300 cycle=5/9" },
                    { 48000, "circle 5 500 at=target persist=11000 tick=1000 school=physical pct=5 tankpct=5 "
                        "tag=1300 cycle=5/9" },
                    // row 7, cycle 6, Landslide (D7; FF §11 shape 7, F66-F68): five 14.0 yd lanes on D7's 71 x 70 yd
                    // frame on the stand-in (live: the room frame of §3.8, lane 2 his), closed from the pattern list
                    // (open lanes 1+4, 2+4, 2+5: `open=`, LaneBuilder::Pattern) every 15 s, 3 s of warning; two
                    // Shardlings (kill bodies) per slide; Trample an 8 yd line to a member beyond 15 yd 10 s after a
                    // slide, in place a 10 yd circle on him. Heroic: from slide 3 both axes (`crossopen=`: the second
                    // frame's 14.2 yd rows, `crosswidth=`, and the burning cells where two closed lanes cross) at 80%,
                    // Trample at 70%. A fourth lane closed by three live Shardlings and the boulder rolling its lane
                    // at 15 yd/s are the boss WP's (a lane per live add; ProjectileUnit on a pattern lane, untested in
                    // game).
                    { 4000, "lanes 14 3000 count=5 open=1+4 frame=71x70 school=physical pct=40 tankpct=40 weak=1 "
                        "tag=1320 cycle=6/9" },
                    { 7000, "clone 300405 10000 pick=any apart=8 hp=1000 kill=8 tag=1322 cycle=6/9" },
                    { 7000, "clone 300405 10000 pick=fresh apart=8 hp=1000 kill=8 tag=1322 cycle=6/9" },
                    { 14000, "line 40 2000 width=8 to=member pick=any min=15 reach=1 school=physical pct=35 "
                        "tankpct=35 weak=1 tag=1323 cycle=6/9" },
                    { 19000, "lanes 14 3000 count=5 open=2+4 frame=71x70 school=physical pct=40 tankpct=40 weak=1 "
                        "tag=1320 cycle=6/9" },
                    { 22000, "clone 300405 10000 pick=any apart=8 hp=1000 kill=8 tag=1322 cycle=6/9" },
                    { 29000, "circle 10 2000 anchor=target school=physical pct=35 tankpct=35 weak=1 tag=1324 "
                        "cycle=6/9" },
                    { 34000, "lanes 14 3000 count=5 open=2+5 crossopen=1+3 crosswidth=14.2 frame=71x70 burn=4000 "
                        "school=physical pct=80 tankpct=80 weak=1 tag=1321 cycle=6/9" },
                    { 37000, "clone 300405 10000 pick=any apart=8 hp=3000 kill=8 tag=1322 cycle=6/9" },
                    { 37000, "clone 300405 10000 pick=fresh apart=8 hp=3000 kill=8 tag=1322 cycle=6/9" },
                    { 44000, "line 40 2000 width=8 to=member pick=any min=15 reach=1 school=physical pct=70 "
                        "tankpct=70 weak=1 tag=1323 cycle=6/9" },
                    { 49000, "lanes 14 3000 count=5 open=1+4 crossopen=2+5 crosswidth=14.2 frame=71x70 burn=4000 "
                        "school=physical pct=80 tankpct=80 weak=1 tag=1321 cycle=6/9" },
                    { 55000, "circle 10 2000 anchor=target school=physical pct=70 tankpct=70 weak=1 tag=1324 "
                        "cycle=6/9" },
                    // row 8, cycle 7, Tinkerer Gizlock (D8; FF §11 shape 8, F73, F76, F80, F81): two Bombs (5 yd at
                    // members) a round, two mines each within 8 yd of a Bomb (scatter=8, arming 3 s, capped at 16:
                    // cap=16), Goblin Dragon Gun a 20 yd 30 degree cone turning 30 degrees a second from a member for
                    // 8 s (a turning light: Spotted, its swept floor reported). Heroic: Bombs at 60% with three unseen
                    // mines each (tele=0), the 60-mine field as ONE ZoneSet (the 256 measure: one registry mechanic),
                    // Mine, Not Yours: two mines digging at a beacon member at 3.5 yd/s (hunts at half run speed), the
                    // Gun again. The cone setting mines off, the chains within 8 yd and the 1% on him are KT's
                    // MineField (its host test); the bot tank circling ahead of the cone is F76's (the clears).
                    { 2000, "circle 5 2000 at=member pick=any school=fire pct=30 tankpct=30 weak=1 tag=1340 "
                        "cycle=7/9" },
                    { 4500, "mine 3 3000 at=prev scatter=8 repeat=2 every=100 cap=16 group=1 life=24000 school=fire "
                        "pct=35 tankpct=35 weak=1 tag=1341 cycle=7/9" },
                    { 5000, "circle 5 2000 at=member pick=fresh school=fire pct=30 tankpct=30 weak=1 tag=1340 "
                        "cycle=7/9" },
                    { 8000, "mine 3 3000 at=prev scatter=8 repeat=2 every=100 cap=16 group=1 life=20000 school=fire "
                        "pct=35 tankpct=35 weak=1 tag=1341 cycle=7/9" },
                    { 12000, "lights 30 8000 n=1 len=20 speed=30 pick=any lit=2000 tag=1343 cycle=7/9" },
                    { 32000, "circle 5 2000 at=member pick=any school=fire pct=60 tankpct=60 weak=1 tag=1340 "
                        "cycle=7/9" },
                    { 34500, "mine 3 3000 at=prev scatter=8 repeat=3 every=100 tele=0 life=22000 school=fire pct=70 "
                        "tankpct=70 weak=1 tag=1342 cycle=7/9" },
                    { 35000, "zoneset 3 3000 ring=30 count=60 life=20000 tick=500 at=target school=fire pct=70 "
                        "tankpct=70 tag=1342 cycle=7/9" },
                    { 38000, "hunt 3 2000 speed=0.5 persist=8000 tick=250 pick=any school=fire pct=70 tankpct=70 "
                        "tag=1345 cycle=7/9" },
                    { 38500, "hunt 3 2000 speed=0.5 persist=7500 tick=250 pick=same school=fire pct=70 tankpct=70 "
                        "tag=1345 cycle=7/9" },
                    { 48000, "lights 30 8000 n=1 len=20 speed=30 pick=any lit=2000 tag=1343 cycle=7/9" },
                    // row 9, cycle 8, Princess Theradras (D9; FF §11 shape 9, F84, F86, F87, F92): the three bond
                    // feet 20 yd from the Remains and from her (kMaraBondFeet), each a pct=0 lasting point circle
                    // standing only while its bond is the named one (Stone, Dust, then heroic Sight), so the Boulder's
                    // carrier (a 6 yd circle on a member, 4 s, drop=prefer, judged) walks to that foot; Dust Field a
                    // 20 yd lasting circle on her, tank included (she is rooted); Repulsive Gaze a look-away. Heroic:
                    // a Stone Crust on a member (pct=0, the crusted ally) and a Boulder carrier dropping on it
                    // (ally=1: PreferUnit), two Dust Devils (5 yd hunts at 3 yd/s), Dust Field 30 yd at 8%, Gaze at
                    // 60%, a second crust that nobody frees bursting 10 yd (pick=same: no pick between them). The
                    // stump's Gaze needs a unit on the broken pillar (a gaze source): the clears. The ally Boulder's
                    // pick=other right after the crust keeps the crusted member out of the carriers.
                    { 0, "circle 3 1000 shift=-10:17.32 persist=21000 tick=1000 pct=0 tankpct=0 tag=1362 "
                        "cycle=8/9" },
                    { 3000, "circle 6 4000 anchor=member pick=nontank drop=prefer room=40 judge=prefer "
                        "school=physical pct=40 tankpct=40 weak=1 tag=1360 cycle=8/9" },
                    { 13000, "circle 6 4000 anchor=member pick=fresh drop=prefer room=40 judge=prefer "
                        "school=physical pct=40 tankpct=40 weak=1 tag=1360 cycle=8/9" },
                    { 17000, "circle 20 2000 anchor=target persist=8000 tick=1000 school=nature pct=6 tankpct=6 "
                        "tag=1363 cycle=8/9" },
                    { 22000, "circle 3 1000 shift=-40:0 persist=8000 tick=1000 pct=0 tankpct=0 tag=1362 cycle=8/9" },
                    { 23000, "circle 6 4000 anchor=member pick=fresh drop=prefer room=40 judge=prefer "
                        "school=physical pct=40 tankpct=40 weak=1 tag=1360 cycle=8/9" },
                    { 28000, "gaze 40 2000 school=shadow pct=30 tankpct=30 tag=1364 cycle=8/9" },
                    { 31000, "circle 3 1000 anchor=member pick=any persist=15000 tick=1000 pct=0 tankpct=0 tag=1366 "
                        "cycle=8/9" },
                    { 31000, "circle 3 1000 shift=-10:-17.32 persist=26000 tick=1000 pct=0 tankpct=0 tag=1362 "
                        "cycle=8/9" },
                    { 33000, "circle 6 4000 anchor=member pick=other drop=prefer ally=1 room=40 school=physical "
                        "pct=80 tankpct=80 weak=1 tag=1360 cycle=8/9" },
                    { 34500, "hunt 5 2000 speed=0.43 persist=20000 tick=500 pick=nontank school=nature pct=20 "
                        "tankpct=20 weak=1 tag=1365 cycle=8/9" },
                    { 38000, "circle 30 2000 anchor=target persist=8000 tick=1000 school=nature pct=8 tankpct=8 "
                        "tag=1363 cycle=8/9" },
                    { 42000, "hunt 5 2000 speed=0.43 persist=12000 tick=500 pick=fresh school=nature pct=20 "
                        "tankpct=20 weak=1 tag=1365 cycle=8/9" },
                    { 45000, "circle 6 4000 anchor=member pick=any drop=prefer room=40 judge=prefer school=physical "
                        "pct=80 tankpct=80 weak=1 tag=1360 cycle=8/9" },
                    { 46000, "circle 3 1000 anchor=member pick=fresh persist=9000 tick=1000 pct=0 tankpct=0 "
                        "tag=1366 cycle=8/9" },
                    { 50000, "gaze 40 2000 school=shadow pct=60 tankpct=60 tag=1364 cycle=8/9" },
                    { 54000, "circle 10 2000 anchor=member pick=same school=physical pct=30 tankpct=30 weak=1 "
                        "tag=1367 cycle=8/9" },
                }, 9 },     // nine cycles a run (540 s): the sweep runs maraudon-shapes:9 --duration 540
            // Maraudon G1 (HANDOFF §3.9 row 10): Mother of the Centaur's five fight Khans compressed into one 60 s
            // cycle, a GM drill only (bots never fight the hard mode; no sweep bar): Gelk (kill body) and his Mother's
            // Mending kicked (by=twin), Kolk's Stampede a 6 yd line from him at a far member, Magra's Reaping Sweep a
            // frontal on her Khan, Maraudos and his War Standard (the banner above him), Veng's Volley three 8 yd
            // circles under members. Blood of the Khans, the Free stage and Zaetar's root and heal are D9H's.
            { "maraudon-mother", "the hard mode's Khans: Gelk's Mending kicked, Kolk's Stampede, Magra's Sweep, the "
                "War Standard first, Veng's Volley", 60000, false, {
                    { 2000, "clone 300405 12000 pick=any apart=8 hp=8000 kill=7 tag=1385" },
                    { 4000, "cast 205011 3000 kick=1 by=twin tag=1380" },
                    { 9000, "cast 205011 3000 kick=1 by=twin tag=1380" },
                    { 15000, "clone 300405 12000 pick=any apart=8 hp=8000 kill=7 tag=1385" },
                    { 17000, "line 40 2000 width=6 anchor=twin to=member pick=any min=15 fix=1 school=physical pct=80 "
                        "tankpct=80 weak=1 tag=1381" },
                    { 23000, "line 40 2000 width=6 anchor=twin to=member pick=fresh min=15 fix=1 school=physical "
                        "pct=80 tankpct=80 weak=1 tag=1381" },
                    { 28000, "clone 300405 12000 pick=any apart=8 hp=8000 kill=7 tag=1385" },
                    { 30000, "frontal 10 2000 angle=90 anchor=twin school=physical pct=80 weak=1 tag=1382" },
                    { 36000, "frontal 10 2000 angle=90 anchor=twin school=physical pct=80 weak=1 tag=1382" },
                    { 41000, "clone 300405 12000 pick=any apart=8 hp=8000 kill=7 tag=1385" },
                    { 42000, "clone 300405 10000 pick=fresh apart=6 hp=5000 kill=9 tag=1383" },
                    { 52000, "circle 8 2000 at=member pick=any school=physical pct=60 tankpct=60 weak=1 tag=1384" },
                    { 52000, "circle 8 2000 at=member pick=fresh school=physical pct=60 tankpct=60 weak=1 tag=1384" },
                    { 52000, "circle 8 2000 at=member pick=fresh school=physical pct=60 tankpct=60 weak=1 tag=1384" },
                } },
            // Sunken Temple G1 (HANDOFF §3.9 rows 1-7): one row a cycle on flat ground; see kSunkTag* above. Each
            // row's normal shapes in 0-30 s, its heroic ones from kSunkHeroicFromMs at the heroic numbers; the
            // drill's own spots are the kSunk* points.
            { "sunken-temple-shapes", "one boss a cycle: Dreamscythe's strip, breaths, Turn Back and Gale knocks, "
                "Weaver's bound pairs, Spit and helper Lances, the pair's Lucid Dreaming with every side of the two "
                "worlds, Jammal'an and Ogom's kicks, Nova and Consecration, the Avatar's carriers and Drain Blood, the "
                "Shade's clouds and timed get-in, and Atal'alarion walked into his seals", 60000, false, {
                    // row 1, cycle 0, Dreamscythe (D1; FF §11 shape 1, F24, F26, F27): the stand-in walks toward the
                    // group (his advance: 3 yd after each breath, 4 yd after a Turn Back, live per hit and per throw)
                    // and every 7-8 s the Acid Bath, a 16 yd wide strip 30 yd deep from him away from the group, is
                    // re-registered where he stands; Acid Breath a 7 x 15 yd line from him on one half of the hall
                    // (40%), its lane lingering 6 s at 5% a second; Turn Back a 5 yd Stack on the tank, then BM-ST1's
                    // knock by cluster (15 / 11 / 7 / 4 / 2 yd, a member alone judged); Gale a 10 yd Stack on him
                    // through four 5 yd gusts 1.5 s apart from its start (a member past 10 yd judged at the 6 s
                    // channel's end, 1.5 s after the last gust, as D1's kGaleChannelMs); he walks back home at 29.25
                    // s. Heroic: 50% (the lanes 25% a second), an Acid Pool behind the group with each breath (ONE
                    // ZoneSet live; here one zoneset line a pool), No Way Back's first step (every throw x1.5: 22.5 /
                    // 16.5 / 10.5 / 6 / 3, gusts 7.5). Driven Out at the mist line and the throws on a breath
                    // hit are D1's (host test, .dbtest sunk).
                    { 0, "line 30 1000 width=16 at=target shift=1:0 persist=7000 tick=1000 school=nature pct=25 "
                        "tankpct=25 tag=1410 cycle=0/7" },
                    { 3000, "line 15 2000 width=7 at=target offset=180 shift=0:3.5 school=nature pct=40 tankpct=40 "
                        "weak=1 tag=1411 cycle=0/7" },
                    { 5000, "line 15 1000 width=7 at=target offset=180 shift=0:3.5 persist=6000 tick=1000 "
                        "school=nature pct=5 tankpct=5 tag=1412 cycle=0/7" },
                    { 6500, "walk 3 1500 offset=180 cycle=0/7" },
                    { 8000, "line 30 1000 width=16 at=target shift=1:0 persist=6000 tick=1000 school=nature pct=25 "
                        "tankpct=25 tag=1410 cycle=0/7" },
                    { 10000, "line 15 2000 width=7 at=target offset=180 shift=0:-3.5 school=nature pct=40 "
                        "tankpct=40 weak=1 tag=1411 cycle=0/7" },
                    { 12000, "line 15 1000 width=7 at=target offset=180 shift=0:-3.5 persist=6000 tick=1000 "
                        "school=nature pct=5 tankpct=5 tag=1412 cycle=0/7" },
                    { 13500, "walk 3 1500 offset=180 cycle=0/7" },
                    { 15000, "line 30 1000 width=16 at=target shift=1:0 persist=5000 tick=1000 school=nature pct=25 "
                        "tankpct=25 tag=1410 cycle=0/7" },
                    { 15000, "stack 5 3000 anchor=member pick=tank tag=1413 cycle=0/7" },
                    { 0, "knock 0 3000 bycount=15:11:7:4:2 cluster=5 alone=1 tag=1414 after=resolve cycle=0/7" },
                    { 19500, "walk 4 1500 offset=180 cycle=0/7" },
                    { 21000, "line 30 1000 width=16 at=target shift=1:0 persist=8000 tick=1000 school=nature pct=25 "
                        "tankpct=25 tag=1410 cycle=0/7" },
                    { 23000, "stack 10 6000 anchor=target tag=1415 cycle=0/7" },
                    { 0, "knock 5 6000 n=4 gap=1500 far=10 tag=1416 after=with cycle=0/7" },
                    { 29250, "walk 10 500 offset=0 cycle=0/7" },
                    { 30000, "line 30 1000 width=16 at=target shift=1:0 persist=7000 tick=1000 school=nature pct=50 "
                        "tankpct=50 tag=1410 cycle=0/7" },
                    { 33000, "line 15 2000 width=7 at=target offset=180 shift=0:3.5 school=nature pct=50 tankpct=50 "
                        "weak=1 tag=1411 cycle=0/7" },
                    { 33000, "zoneset 3 2000 count=1 life=24000 tick=1000 at=target shift=-24:4 school=nature "
                        "pct=25 tankpct=25 tag=1417 cycle=0/7" },
                    { 35000, "line 15 1000 width=7 at=target offset=180 shift=0:3.5 persist=6000 tick=1000 "
                        "school=nature pct=25 tankpct=25 tag=1412 cycle=0/7" },
                    { 36500, "walk 3 1500 offset=180 cycle=0/7" },
                    { 38000, "line 30 1000 width=16 at=target shift=1:0 persist=6000 tick=1000 school=nature pct=50 "
                        "tankpct=50 tag=1410 cycle=0/7" },
                    { 40000, "line 15 2000 width=7 at=target offset=180 shift=0:-3.5 school=nature pct=50 "
                        "tankpct=50 weak=1 tag=1411 cycle=0/7" },
                    { 40000, "zoneset 3 2000 count=1 life=17000 tick=1000 at=target shift=-24:-4 school=nature "
                        "pct=25 tankpct=25 tag=1417 cycle=0/7" },
                    { 42000, "line 15 1000 width=7 at=target offset=180 shift=0:-3.5 persist=6000 tick=1000 "
                        "school=nature pct=25 tankpct=25 tag=1412 cycle=0/7" },
                    { 43500, "walk 3 1500 offset=180 cycle=0/7" },
                    { 45000, "line 30 1000 width=16 at=target shift=1:0 persist=5000 tick=1000 school=nature pct=50 "
                        "tankpct=50 tag=1410 cycle=0/7" },
                    { 45000, "stack 5 3000 anchor=member pick=tank tag=1413 cycle=0/7" },
                    { 0, "knock 0 3000 bycount=22.5:16.5:10.5:6:3 cluster=5 alone=1 tag=1414 after=resolve "
                        "cycle=0/7" },
                    { 49500, "walk 4 1500 offset=180 cycle=0/7" },
                    { 51000, "line 30 1000 width=16 at=target shift=1:0 persist=7500 tick=1000 school=nature pct=50 "
                        "tankpct=50 tag=1410 cycle=0/7" },
                    { 53000, "stack 10 6000 anchor=target tag=1415 cycle=0/7" },
                    { 0, "knock 7.5 6000 n=4 gap=1500 far=10 tag=1416 after=with cycle=0/7" },
                    { 59250, "walk 10 500 offset=0 cycle=0/7" },
                    // row 2, cycle 1, Weaver (D2; FF §11 shape 2, F34, F35, F38, F40): Bound Fates as Marked (drill) 2
                    // (the target) and 1 (the partner), tank included; Acid Spit two 5 yd Spreads registered together
                    // (self=205009:1), their 4 yd pools; Dream Lance a count-1 helper Soak on the target, then on the
                    // partner 2 s after it lands (the echo), the pair barred (aura=205009:0:0), one claim a bot; Wing
                    // Buffet two 8 yd Spreads. Heroic: two pairs (2 and 1, 4 and 3) and one free player, 50%, the
                    // fight-long pools; Crossed Threads: the echo Lance's helper from the other pair with a claim
                    // window (window=1500:250, D2's kCrossedLeadMs:kCrossedStayMs). The 15 yd throw away from the
                    // partner is D2's.
                    { 0, "marker 2 cycle=1/7" },
                    { 0, "marker 1 cycle=1/7" },
                    { 3000, "spread 5 2000 self=205009:1 school=nature pct=40 tankpct=40 weak=1 tag=1430 cycle=1/7" },
                    { 5000, "circle 4 1000 at=member pick=marked:2 persist=24000 tick=1000 school=nature pct=5 "
                        "tankpct=5 tag=1431 cycle=1/7" },
                    { 5000, "circle 4 1000 at=member pick=marked:1 persist=24000 tick=1000 school=nature pct=5 "
                        "tankpct=5 tag=1431 cycle=1/7" },
                    { 9000, "soak 5 3000 anchor=member pick=marked:2 aura=205009:0:0 need=1 oneclaim=1 tag=1432 "
                        "cycle=1/7" },
                    { 12000, "soak 5 2000 anchor=member pick=marked:1 aura=205009:0:0 need=1 oneclaim=1 tag=1432 "
                        "cycle=1/7" },
                    { 14500, "marker 0 cycle=1/7" },
                    { 15000, "marker 2 cycle=1/7" },
                    { 15000, "marker 1 cycle=1/7" },
                    { 18000, "spread 8 2000 self=205009:1 school=physical pct=40 tankpct=40 weak=1 tag=1433 "
                        "cycle=1/7" },
                    { 24000, "spread 5 2000 self=205009:1 school=nature pct=40 tankpct=40 weak=1 tag=1430 cycle=1/7" },
                    { 26000, "circle 4 1000 at=member pick=marked:2 persist=30000 tick=1000 school=nature pct=5 "
                        "tankpct=5 tag=1431 cycle=1/7" },
                    { 26000, "circle 4 1000 at=member pick=marked:1 persist=30000 tick=1000 school=nature pct=5 "
                        "tankpct=5 tag=1431 cycle=1/7" },
                    { 29500, "marker 0 cycle=1/7" },
                    { 30000, "marker 4 cycle=1/7" },
                    { 30000, "marker 3 cycle=1/7" },
                    { 30000, "marker 2 cycle=1/7" },
                    { 30000, "marker 1 cycle=1/7" },
                    { 33000, "spread 5 2000 self=205009:1 school=nature pct=50 tankpct=50 weak=1 tag=1430 cycle=1/7" },
                    { 35000, "circle 4 1000 at=member pick=marked:4 persist=23000 tick=1000 school=nature pct=5 "
                        "tankpct=5 tag=1431 cycle=1/7" },
                    { 35000, "circle 4 1000 at=member pick=marked:3 persist=23000 tick=1000 school=nature pct=5 "
                        "tankpct=5 tag=1431 cycle=1/7" },
                    { 35000, "circle 4 1000 at=member pick=marked:2 persist=23000 tick=1000 school=nature pct=5 "
                        "tankpct=5 tag=1431 cycle=1/7" },
                    { 35000, "circle 4 1000 at=member pick=marked:1 persist=23000 tick=1000 school=nature pct=5 "
                        "tankpct=5 tag=1431 cycle=1/7" },
                    { 39000, "soak 5 3000 anchor=member pick=marked:2 aura=205009:0:0 need=1 oneclaim=1 tag=1432 "
                        "cycle=1/7" },
                    { 42000, "soak 5 2000 anchor=member pick=marked:1 aura=205009:3:4 need=1 oneclaim=1 "
                        "window=1500:250 tag=1434 cycle=1/7" },
                    { 44500, "marker 0 cycle=1/7" },
                    { 45000, "marker 4 cycle=1/7" },
                    { 45000, "marker 3 cycle=1/7" },
                    { 45000, "marker 2 cycle=1/7" },
                    { 45000, "marker 1 cycle=1/7" },
                    { 48000, "spread 8 2000 self=205009:1 school=physical pct=50 tankpct=50 weak=1 tag=1433 "
                        "cycle=1/7" },
                    { 54000, "soak 5 3000 anchor=member pick=marked:4 aura=205009:0:0 need=1 oneclaim=1 tag=1432 "
                        "cycle=1/7" },
                    { 57000, "soak 5 2000 anchor=member pick=marked:3 aura=205009:1:2 need=1 oneclaim=1 "
                        "window=1500:250 tag=1434 cycle=1/7" },
                    { 59500, "marker 0 cycle=1/7" },
                    // row 3, cycle 2, Morphaz and Hazzas (D3; FF §11 shape 3, F42, F44, F49; rule 146): Corrupted
                    // Breath on Hazzas's tank; Animate Flame landing on a member then its fire (at=prev); Lucid
                    // Dreaming as the WC phased bot (three places: the DPS dream, never the tank or the only healer;
                    // Dreaming 219440, Marked 1) with the awake pair's fire Soak (need 2, dreamers barred, the fire
                    // lifted for its claimers in the last 3 s); Falling Rocks dream-only on a dreamer every 4 s; the
                    // side combinations (kSunkSideCombos): dream-only under an awake member and awake-only under a
                    // dreamer (both hit nobody: gated at 0), both worlds on a dreamer and on an awake member. Heroic:
                    // 50%, a second dream, an awake-only fire on the awake. The shell (a kill body in the dream) cannot
                    // be a clone: D3's host test.
                    { 2000, "frontal 15 2000 angle=60 school=fire pct=40 weak=1 tag=1450 cycle=2/7" },
                    { 3000, "circle 5 2000 at=member pick=any school=fire pct=40 tankpct=40 weak=1 tag=1451 "
                        "cycle=2/7" },
                    { 5500, "circle 5 500 at=prev persist=20000 tick=1000 school=fire pct=5 tankpct=5 tag=1451 "
                        "cycle=2/7" },
                    { 7000, "dream 3 4000 aura=219440 at=-6:0 r=3 humans=500 limit=15000 mark=1 tag=1458 cycle=2/7" },
                    { 9000, "circle 5 1000 shift=-12:8 persist=14000 tick=1000 school=fire pct=5 tankpct=5 tag=1451 "
                        "cycle=2/7" },
                    { 12000, "soak 4 4000 shift=-12:8 need=2 exclude=219440 phasemask=1 oneclaim=1 window=3000:500 "
                        "lift=near tag=1452 cycle=2/7" },
                    { 13000, "circle 5 2000 at=member pick=marked aura=219440:1 phasemask=2 school=physical pct=40 "
                        "tankpct=40 weak=1 tag=1453 cycle=2/7" },
                    { 14000, "circle 5 2000 at=member pick=unmarked aura=219440:1 phasemask=2 school=physical "
                        "pct=40 tankpct=40 tag=1400 cycle=2/7" },
                    { 15000, "circle 5 2000 at=member pick=marked exclude=219440 phasemask=1 school=fire pct=40 "
                        "tankpct=40 tag=1401 cycle=2/7" },
                    { 17000, "circle 5 2000 at=member pick=marked aura=219440:1 phasemask=2 school=physical pct=40 "
                        "tankpct=40 weak=1 tag=1453 cycle=2/7" },
                    { 18000, "circle 5 2000 at=member pick=marked phasemask=3 school=shadow pct=40 tankpct=40 "
                        "tag=1402 cycle=2/7" },
                    { 21000, "circle 5 2000 at=member pick=marked aura=219440:1 phasemask=2 school=physical pct=40 "
                        "tankpct=40 weak=1 tag=1453 cycle=2/7" },
                    { 22000, "frontal 15 2000 angle=60 school=fire pct=40 weak=1 tag=1450 cycle=2/7" },
                    { 28500, "marker 0 cycle=2/7" },
                    { 32000, "frontal 15 2000 angle=60 school=fire pct=50 weak=1 tag=1450 cycle=2/7" },
                    { 33000, "circle 5 2000 at=member pick=any school=fire pct=50 tankpct=50 weak=1 tag=1451 "
                        "cycle=2/7" },
                    { 35500, "circle 5 500 at=prev persist=20000 tick=1000 school=fire pct=5 tankpct=5 tag=1451 "
                        "cycle=2/7" },
                    { 37000, "dream 3 4000 aura=219440 at=-6:0 r=3 humans=500 limit=15000 mark=1 tag=1458 cycle=2/7" },
                    { 39000, "circle 5 1000 shift=-12:-8 persist=14000 tick=1000 school=fire pct=5 tankpct=5 "
                        "tag=1451 cycle=2/7" },
                    { 42000, "soak 4 4000 shift=-12:-8 need=2 exclude=219440 phasemask=1 oneclaim=1 window=3000:500 "
                        "lift=near tag=1452 cycle=2/7" },
                    { 43000, "circle 5 2000 at=member pick=marked aura=219440:1 phasemask=2 school=physical pct=50 "
                        "tankpct=50 weak=1 tag=1453 cycle=2/7" },
                    { 44000, "circle 5 2000 at=member pick=unmarked exclude=219440 phasemask=1 school=fire pct=50 "
                        "tankpct=50 weak=1 tag=1451 cycle=2/7" },
                    { 47000, "circle 5 2000 at=member pick=marked aura=219440:1 phasemask=2 school=physical pct=50 "
                        "tankpct=50 weak=1 tag=1453 cycle=2/7" },
                    { 48000, "circle 5 2000 at=member pick=unmarked phasemask=3 school=shadow pct=50 tankpct=50 "
                        "tag=1402 cycle=2/7" },
                    { 51000, "circle 5 2000 at=member pick=marked aura=219440:1 phasemask=2 school=physical pct=50 "
                        "tankpct=50 weak=1 tag=1453 cycle=2/7" },
                    { 52000, "frontal 15 2000 angle=60 school=fire pct=50 weak=1 tag=1450 cycle=2/7" },
                    { 58500, "marker 0 cycle=2/7" },
                    // row 4, cycle 3, Jammal'an and Ogom (D4; FF §11 shape 4, F59, F63, F64): the stand-in chases its
                    // tank (the drag-out of Consecration); Ogom beside him as a partner (the kill order, flipped at 14
                    // s as a human's pick); Smite kicked; Holy Nova 6 yd lasting under a member, a burst every 2 s;
                    // Consecration 10 yd lasting where he stands; Psychic Scream out of 15 yd round him (the tank too).
                    // Heroic: Novas from both, Consecration 20% (30% on the tank). Divine Storm's grip and the dispels
                    // are D4's.
                    { 0, "chase 25 58000 home=1 cycle=3/7" },
                    { 0, "partner 300405 28000 every=14000 grace=3000 apart=6 tag=1475 cycle=3/7" },
                    { 2000, "cast 205011 2000 kick=1 tag=1471 cycle=3/7" },
                    { 4000, "circle 6 2000 at=member pick=any persist=12000 tick=2000 school=holy pct=10 tankpct=10 "
                        "tag=1470 cycle=3/7" },
                    { 6000, "circle 10 1000 at=target persist=20000 tick=1000 school=holy pct=10 tankpct=15 "
                        "tag=1473 cycle=3/7" },
                    { 12000, "circle 15 2500 anchor=target school=shadow pct=10 tankpct=10 tag=1472 cycle=3/7" },
                    { 14000, "cast 205011 2000 kick=1 tag=1471 cycle=3/7" },
                    { 16000, "circle 6 2000 at=member pick=fresh persist=10000 tick=2000 school=holy pct=10 "
                        "tankpct=10 tag=1470 cycle=3/7" },
                    { 22000, "circle 15 2500 anchor=target school=shadow pct=10 tankpct=10 tag=1472 cycle=3/7" },
                    { 30000, "partner 300405 28000 every=14000 grace=3000 apart=6 tag=1475 cycle=3/7" },
                    { 32000, "cast 205011 2000 kick=1 tag=1471 cycle=3/7" },
                    { 34000, "circle 6 2000 at=member pick=any persist=12000 tick=2000 school=holy pct=10 "
                        "tankpct=10 tag=1470 cycle=3/7" },
                    { 34000, "circle 6 2000 at=member pick=fresh persist=12000 tick=2000 school=holy pct=10 "
                        "tankpct=10 tag=1470 cycle=3/7" },
                    { 36000, "circle 10 1000 at=target persist=20000 tick=1000 school=holy pct=20 tankpct=30 "
                        "tag=1473 cycle=3/7" },
                    { 42000, "circle 15 2500 anchor=target school=shadow pct=10 tankpct=10 tag=1472 cycle=3/7" },
                    { 44000, "cast 205011 2000 kick=1 tag=1471 cycle=3/7" },
                    { 48000, "circle 6 2000 at=member pick=fresh persist=8000 tick=2000 school=holy pct=10 "
                        "tankpct=10 tag=1470 cycle=3/7" },
                    { 52000, "circle 15 2500 anchor=target school=shadow pct=10 tankpct=10 tag=1472 cycle=3/7" },
                    // row 5, cycle 4, the Avatar of Hakkar (D5; FF §11 shape 5, F71, F75, F77): Corrupted Blood on two
                    // members (tank included; Marked 1) as a lasting 5 yd Spread; a Bloodkeeper (a kill body, 12,000)
                    // at 8 s; Drain Blood at 17 s, a 20 yd cone on the tank the clean keep out of, and the carriers'
                    // Soak 8 yd ahead of him along his own facing (need 2, the carriers only, in for the last 1 s).
                    // Heroic: three carriers at 8 yd, two Bloodkeepers (20,000 each), need 3, spat pools where two
                    // carriers drank and where a Bloodkeeper died (at=prev). The keepers' walk to a flame and the
                    // tank's quarter turn are D5's.
                    { 3000, "marker 1 cycle=4/7" },
                    { 3000, "marker 1 cycle=4/7" },
                    { 3000, "spread 5 1000 self=205009:1 persist=16000 tick=2000 school=shadow pct=4 tankpct=4 "
                        "tag=1490 cycle=4/7" },
                    { 8000, "clone 300405 15000 pick=any apart=8 hp=12000 kill=3 tag=1493 cycle=4/7" },
                    { 17000, "frontal 20 3000 angle=60 aura=205009:0:0 school=shadow pct=40 weak=1 tag=1491 "
                        "cycle=4/7" },
                    { 17000, "soak 5 3000 at=target along=target shift=8:0 need=2 aura=205009:1 window=1000:500 "
                        "tag=1492 cycle=4/7" },
                    { 20500, "marker 0 cycle=4/7" },
                    { 33000, "marker 1 cycle=4/7" },
                    { 33000, "marker 1 cycle=4/7" },
                    { 33000, "marker 1 cycle=4/7" },
                    { 33000, "spread 8 1000 self=205009:1 persist=16000 tick=2000 school=shadow pct=5 tankpct=5 "
                        "tag=1490 cycle=4/7" },
                    { 38000, "clone 300405 15000 pick=any apart=8 hp=20000 kill=3 tag=1493 cycle=4/7" },
                    { 38000, "clone 300405 15000 pick=fresh apart=8 hp=20000 kill=3 tag=1493 cycle=4/7" },
                    { 47000, "frontal 20 3000 angle=60 aura=205009:0:0 school=shadow pct=50 weak=1 tag=1491 "
                        "cycle=4/7" },
                    { 47000, "soak 5 3000 at=target along=target shift=8:0 need=3 aura=205009:1 window=1000:500 "
                        "tag=1492 cycle=4/7" },
                    { 50000, "circle 4 1000 at=member pick=marked:1 persist=8000 tick=1000 school=shadow pct=20 "
                        "tankpct=20 tag=1494 cycle=4/7" },
                    { 50000, "circle 4 1000 at=member pick=marked:1 persist=8000 tick=1000 school=shadow pct=20 "
                        "tankpct=20 tag=1494 cycle=4/7" },
                    { 50500, "marker 0 cycle=4/7" },
                    { 53500, "circle 5 1000 at=prev persist=5000 tick=1000 school=shadow pct=20 tankpct=20 tag=1494 "
                        "cycle=4/7" },
                    // row 6, cycle 5, the Shade of Eranikus (D6; FF §11 shape 6, F83, F85, F93, F94): three clouds (5
                    // yd, 5% a second) on the drill's spots, the Waking Nightmare's get-in Soaks on them in the last
                    // 1.5 s (need 2, 2, 1; one claim a bot; each cloud lifted for its claimers); Corrosive Breath, Tail
                    // Sweep (rear), Bellowing Roar kicked, the Dreamwalker (a kill body). Heroic: a set of four clouds,
                    // one sleeper each; two whelps crawling at the group; a personal Nightmare hunting a sleeper. Wake
                    // the Dreamer's stage 2 (D6H) at its numbers: a brood add (a kill body) whose Lull is kicked
                    // (by=twin) and whose Cleave is a frontal, a count-1 bed where it died (at=prev), a Wanderer
                    // walking to a cloud. The holds at 20% and Restless are D6 and D6H's.
                    { 2000, "circle 5 2000 shift=-12:8 persist=24000 tick=1000 school=nature pct=5 tankpct=5 "
                        "tag=1510 cycle=5/7" },
                    { 5000, "frontal 15 2000 angle=60 school=nature pct=40 weak=1 tag=1513 cycle=5/7" },
                    { 8000, "frontal 10 2000 angle=90 rear=1 school=physical pct=40 weak=1 tag=1514 cycle=5/7" },
                    { 10000, "circle 5 2000 shift=-12:-8 persist=16000 tick=1000 school=nature pct=5 tankpct=5 "
                        "tag=1510 cycle=5/7" },
                    { 12000, "cast 205011 3000 kick=1 tag=1512 cycle=5/7" },
                    { 14000, "clone 300405 10000 pick=any apart=6 hp=12000 kill=4 tag=1515 cycle=5/7" },
                    { 15000, "frontal 15 2000 angle=60 school=nature pct=40 weak=1 tag=1513 cycle=5/7" },
                    { 18000, "circle 5 2000 shift=-20:0 persist=8000 tick=1000 school=nature pct=5 tankpct=5 "
                        "tag=1510 cycle=5/7" },
                    { 20000, "frontal 10 2000 angle=90 rear=1 school=physical pct=40 weak=1 tag=1514 cycle=5/7" },
                    { 22000, "soak 4 4000 shift=-12:8 need=2 oneclaim=1 window=1500:100 lift=near tag=1511 "
                        "cycle=5/7" },
                    { 22000, "soak 4 4000 shift=-12:-8 need=2 oneclaim=1 window=1500:100 lift=near tag=1511 "
                        "cycle=5/7" },
                    { 22000, "soak 4 4000 shift=-20:0 need=1 oneclaim=1 window=1500:100 lift=near tag=1511 "
                        "cycle=5/7" },
                    { 31000, "frontal 15 2000 angle=60 school=nature pct=50 weak=1 tag=1513 cycle=5/7" },
                    { 32000, "circle 5 2000 shift=-12:10 persist=16000 tick=1000 school=nature pct=5 tankpct=5 "
                        "tag=1510 cycle=5/7" },
                    { 32000, "circle 5 2000 shift=-12:-10 persist=16000 tick=1000 school=nature pct=5 tankpct=5 "
                        "tag=1510 cycle=5/7" },
                    { 32000, "circle 5 2000 shift=-24:8 persist=16000 tick=1000 school=nature pct=5 tankpct=5 "
                        "tag=1510 cycle=5/7" },
                    { 32000, "circle 5 2000 shift=-24:-8 persist=16000 tick=1000 school=nature pct=5 tankpct=5 "
                        "tag=1510 cycle=5/7" },
                    { 34000, "crawl 2 9000 from=30:150 yd=3 bearing=180 speed=3.5 need=1 tag=1516 cycle=5/7" },
                    { 38000, "cast 205011 3000 kick=1 tag=1512 cycle=5/7" },
                    { 40000, "frontal 10 2000 angle=90 rear=1 school=physical pct=50 weak=1 tag=1514 cycle=5/7" },
                    { 41000, "clone 300405 8000 pick=any apart=6 hp=6000 kill=4 tag=1534 cycle=5/7" },
                    { 42000, "cast 205011 2000 kick=1 by=twin tag=1531 cycle=5/7" },
                    { 44000, "soak 4 4000 shift=-12:10 need=1 oneclaim=1 window=1500:100 lift=near tag=1511 "
                        "cycle=5/7" },
                    { 44000, "soak 4 4000 shift=-12:-10 need=1 oneclaim=1 window=1500:100 lift=near tag=1511 "
                        "cycle=5/7" },
                    { 44000, "soak 4 4000 shift=-24:8 need=1 oneclaim=1 window=1500:100 lift=near tag=1511 "
                        "cycle=5/7" },
                    { 44000, "soak 4 4000 shift=-24:-8 need=1 oneclaim=1 window=1500:100 lift=near tag=1511 "
                        "cycle=5/7" },
                    { 45000, "frontal 8 2000 angle=90 anchor=twin school=physical pct=50 weak=1 tag=1532 cycle=5/7" },
                    { 46000, "crawl 2 8000 from=30:210 yd=3 bearing=180 speed=3.5 need=1 tag=1516 cycle=5/7" },
                    { 49000, "hunt 3 2000 speed=0.6 persist=8000 tick=250 pick=any school=shadow pct=40 tankpct=40 "
                        "tag=1517 cycle=5/7" },
                    { 49500, "soak 3 3000 at=prev need=1 oneclaim=1 window=1500:100 tag=1530 cycle=5/7" },
                    { 50000, "frontal 15 2000 angle=60 school=nature pct=50 weak=1 tag=1513 cycle=5/7" },
                    { 52000, "crawl 2 7000 from=35:200 yd=14.42 bearing=146.31 speed=2.5 need=1 tag=1533 cycle=5/7" },
                    // row 7, cycle 6, Atal'alarion (D7; FF §11 shape 7, F99-F103, F107): the stand-in on the pit's
                    // center chases its tank; the seals (kSunkSeals) as Park circles nobody may stand in, with no
                    // telegraph (tele=0, as the live seal's NoTelegraph; the tank walks him in), 8 s ahead round the
                    // ring (25 yd apart), heroic across the pit (50 and 43 yd), the second registered at the statue's
                    // glow (15 s ahead); Ground Tremor out of 20 yd round him on a 3 s bar; Sweeping Slam a 10 yd cone
                    // with the tank's Spot toward the next seal. Heroic: 75% / 50%, Loro's taken Shield Wall as the
                    // front-half judge (D8's tag 1575). The water floor is the pit's (D7's host test and the .dbtest
                    // sunk GM stand).
                    { 0, "chase 30 58000 home=1 cycle=6/7" },
                    { 1000, "circle 6 8000 shift=-25:0 park=1 aura=205009:9:9 persist=2000 tick=1000 pct=0 "
                        "tankpct=0 tele=0 tag=1540 cycle=6/7" },
                    { 4000, "circle 20 3000 anchor=target school=physical pct=50 tankpct=50 tag=1542 cycle=6/7" },
                    { 9500, "frontal 10 2000 angle=90 school=physical pct=40 weak=1 tag=1543 cycle=6/7" },
                    { 9500, "spot 3 2000 ring=0 at=target shift=2.5:-4.33 role=tank tag=1544 cycle=6/7" },
                    { 11000, "circle 6 8000 shift=-12.5:-21.65 park=1 aura=205009:9:9 persist=2000 tick=1000 pct=0 "
                        "tankpct=0 tele=0 tag=1540 cycle=6/7" },
                    { 14000, "circle 20 3000 anchor=target school=physical pct=50 tankpct=50 tag=1542 cycle=6/7" },
                    { 19500, "frontal 10 2000 angle=90 school=physical pct=40 weak=1 tag=1543 cycle=6/7" },
                    { 19500, "spot 3 2000 ring=0 at=target shift=5:0 role=tank tag=1544 cycle=6/7" },
                    { 21000, "circle 6 7000 shift=12.5:-21.65 park=1 aura=205009:9:9 persist=1000 tick=1000 pct=0 "
                        "tankpct=0 tele=0 tag=1540 cycle=6/7" },
                    { 24000, "circle 20 3000 anchor=target school=physical pct=50 tankpct=50 tag=1542 cycle=6/7" },
                    { 31000, "circle 6 15000 shift=-12.5:21.65 park=1 aura=205009:9:9 persist=2000 tick=1000 pct=0 "
                        "tankpct=0 tele=0 tag=1540 cycle=6/7" },
                    { 31000, "frontal 30 2000 angle=180 persist=26000 tick=1000 pct=0 tag=1575 cycle=6/7" },
                    { 34000, "circle 20 3000 anchor=target school=physical pct=75 tankpct=75 tag=1542 cycle=6/7" },
                    { 40000, "frontal 10 2000 angle=90 school=physical pct=50 weak=1 tag=1543 cycle=6/7" },
                    { 40000, "spot 3 2000 ring=0 at=target shift=4.33:-2.5 role=tank tag=1544 cycle=6/7" },
                    { 48000, "circle 6 10000 shift=25:0 park=1 aura=205009:9:9 persist=1000 tick=1000 pct=0 "
                        "tankpct=0 tele=0 tag=1540 cycle=6/7" },
                    { 50000, "circle 20 3000 anchor=target school=physical pct=75 tankpct=75 tag=1542 cycle=6/7" },
                    { 54000, "frontal 10 2000 angle=90 school=physical pct=50 weak=1 tag=1543 cycle=6/7" },
                }, 7 },     // seven cycles a run (420 s): the sweep runs sunken-temple-shapes:7 --duration 420
            // Sunken Temple G1 (HANDOFF §3.9 row 8): The Wardens Return's pit, a GM drill only (bots never arm a hard
            // mode; no sweep bar): a pit Defender (a kill body, 40,000) lands as the seal's Park circle is lit, held
            // while the tank walks the boss in; the AoE clip measure, a pct=0 8 yd circle on him counting the members
            // whose cleave or 8 yd AoE would clip him (FF flag 11); his powers by=twin (Hukku's Volley kicked, Zolo's
            // fork, Zul'Lor's Cleave, Mijan's ward, the Guardians, the Skeleton Totem); a second Defender on the next
            // seal with Loro's front-half judge.
            { "sunken-temple-wardens", "The Wardens Return's pit: a held Defender on the seal the tank walks the "
                "boss into, the AoE clip measured, and the Defenders' powers", 60000, false, {
                    { 0, "chase 30 58000 home=1" },
                    { 2000, "circle 6 12000 shift=-25:0 park=1 aura=205009:9:9 persist=10000 tick=1000 pct=0 "
                        "tankpct=0 tele=0 tag=1560" },
                    { 3000, "clone 300405 20000 pick=any apart=6 hp=40000 kill=1 tag=1561" },
                    { 3500, "circle 8 1000 anchor=twin persist=11000 tick=1000 pct=0 tankpct=0 tag=1562" },
                    { 6000, "cast 205011 3000 kick=1 by=twin tag=1576" },
                    { 10000, "spread 8 1000 count=1 school=nature pct=30 tankpct=30 tag=1573" },
                    { 12000, "frontal 8 2000 angle=90 anchor=twin school=physical pct=40 weak=1 tag=1572" },
                    { 16000, "clone 300405 12000 pick=any apart=6 hp=5000 kill=2 tag=1578" },
                    { 26000, "circle 6 12000 shift=-12.5:21.65 park=1 aura=205009:9:9 persist=10000 tick=1000 pct=0 "
                        "tankpct=0 tele=0 tag=1560" },
                    { 26000, "frontal 30 2000 angle=180 persist=30000 tick=1000 pct=0 tag=1575" },
                    { 27000, "clone 300405 20000 pick=any apart=6 hp=40000 kill=1 tag=1561" },
                    { 27500, "circle 8 1000 anchor=twin persist=2000 tick=1000 pct=0 tankpct=0 tag=1562" },
                    { 28500, "cast 205011 3000 kick=1 by=twin tag=1576" },
                    { 31000, "clone 300405 12000 pick=any apart=6 hp=5000 kill=3 tag=1577" },
                    { 31000, "clone 300405 12000 pick=fresh apart=6 hp=5000 kill=3 tag=1577" },
                    { 31000, "clone 300405 12000 pick=fresh apart=6 hp=5000 kill=3 tag=1577" },
                    { 36000, "clone 300405 12000 pick=any apart=6 hp=5000 kill=2 tag=1574" },
                    { 44000, "spread 8 1000 count=1 school=nature pct=30 tankpct=30 tag=1573" },
                } },
            // Molten Core G0 (HANDOFF section 4.4 row 1): Panic and the throws, one drill a plan of section 7 #27. Each
            // 30 s: a floor of 4 yd pools round the stand-in on uneven rings (standing from 2 s to 19 s; pct=1, so a
            // tick only shows in the ledger), the flight registered at 8 s and flown at 14 s (the throw's 2 s warning
            // as Wrath: at 12 s). Cycle 0: 12 then 24 pools, 21 yd, ending at the first pool. Cycle 1: 40 pools, 21 yd;
            // 24 pools, 28 yd with an 8 yd chain (heroic). Cycle 2: 40 pools, 28 yd with the chain; then 20 yd thrown
            // over 12 traps. The chained floors lie in groups closer than 8 yd, so one crossing sets off its group. The
            // three drills differ in plan= and tag= alone.
            { "molten-core-flight-rule", "20 bots sent 21 and 28 yd straight away and thrown 20 yd over 12 to 40 "
                "pools: the solver's clean floor rule", 60000, false, {
                    { 0, "zoneset 4 2000 ring=14 count=4 life=17000 tick=1000 at=target shift=2:1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 0, "zoneset 4 2000 ring=26 count=8 life=17000 tick=1000 at=target shift=-1:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 8000, "flight 21 6000 plan=rule fly=3000 break=1 tag=1647 cycle=0/3" },
                    { 30000, "zoneset 4 2000 ring=14 count=4 life=17000 tick=1000 at=target shift=1:-2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 30000, "zoneset 4 2000 ring=24 count=8 life=17000 tick=1000 at=target shift=-2:1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 30000, "zoneset 4 2000 ring=35 count=12 life=17000 tick=1000 at=target shift=2:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 38000, "flight 21 6000 plan=rule fly=3000 break=1 tag=1647 cycle=0/3" },
                    { 0, "zoneset 4 2000 ring=13 count=4 life=17000 tick=1000 at=target shift=-1:-1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 0, "zoneset 4 2000 ring=22 count=8 life=17000 tick=1000 at=target shift=2:1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 0, "zoneset 4 2000 ring=31 count=12 life=17000 tick=1000 at=target shift=-2:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 0, "zoneset 4 2000 ring=41 count=16 life=17000 tick=1000 at=target shift=1:-2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 8000, "flight 21 6000 plan=rule fly=3000 break=1 tag=1647 cycle=1/3" },
                    { 30000, "zoneset 4 2000 ring=20 count=6 life=17000 tick=1000 at=target shift=2:-1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 30000, "zoneset 4 2000 ring=26 count=6 life=17000 tick=1000 at=target shift=2:-1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 30000, "zoneset 4 2000 ring=37 count=12 life=17000 tick=1000 at=target shift=-2:-1 "
                        "school=fire pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 38000, "flight 28 6000 plan=rule fly=4000 chain=8 tag=1647 cycle=1/3" },
                    { 0, "zoneset 4 2000 ring=17 count=6 life=17000 tick=1000 at=target shift=1:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 0, "zoneset 4 2000 ring=23 count=6 life=17000 tick=1000 at=target shift=-2:0 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 0, "zoneset 4 2000 ring=31 count=14 life=17000 tick=1000 at=target shift=2:-2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 0, "zoneset 4 2000 ring=38 count=14 life=17000 tick=1000 at=target shift=-2:3 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 8000, "flight 28 6000 plan=rule fly=4000 chain=8 tag=1647 cycle=2/3" },
                    { 30000, "zoneset 4 2000 ring=26 count=5 life=17000 tick=1000 at=target shift=1:1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 30000, "zoneset 4 2000 ring=42 count=7 life=17000 tick=1000 at=target shift=-1:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 40000, "flight 20 2000 plan=rule mode=throw tag=1767 cycle=2/3" },
                } },
            { "molten-core-flight-spots", "20 bots sent 21 and 28 yd straight away and thrown 20 yd over 12 to 40 "
                "pools: spots handed out by the script", 60000, false, {
                    { 0, "zoneset 4 2000 ring=14 count=4 life=17000 tick=1000 at=target shift=2:1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 0, "zoneset 4 2000 ring=26 count=8 life=17000 tick=1000 at=target shift=-1:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 8000, "flight 21 6000 plan=spots fly=3000 break=1 tag=1648 cycle=0/3" },
                    { 30000, "zoneset 4 2000 ring=14 count=4 life=17000 tick=1000 at=target shift=1:-2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 30000, "zoneset 4 2000 ring=24 count=8 life=17000 tick=1000 at=target shift=-2:1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 30000, "zoneset 4 2000 ring=35 count=12 life=17000 tick=1000 at=target shift=2:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 38000, "flight 21 6000 plan=spots fly=3000 break=1 tag=1648 cycle=0/3" },
                    { 0, "zoneset 4 2000 ring=13 count=4 life=17000 tick=1000 at=target shift=-1:-1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 0, "zoneset 4 2000 ring=22 count=8 life=17000 tick=1000 at=target shift=2:1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 0, "zoneset 4 2000 ring=31 count=12 life=17000 tick=1000 at=target shift=-2:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 0, "zoneset 4 2000 ring=41 count=16 life=17000 tick=1000 at=target shift=1:-2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 8000, "flight 21 6000 plan=spots fly=3000 break=1 tag=1648 cycle=1/3" },
                    { 30000, "zoneset 4 2000 ring=20 count=6 life=17000 tick=1000 at=target shift=2:-1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 30000, "zoneset 4 2000 ring=26 count=6 life=17000 tick=1000 at=target shift=2:-1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 30000, "zoneset 4 2000 ring=37 count=12 life=17000 tick=1000 at=target shift=-2:-1 "
                        "school=fire pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 38000, "flight 28 6000 plan=spots fly=4000 chain=8 tag=1648 cycle=1/3" },
                    { 0, "zoneset 4 2000 ring=17 count=6 life=17000 tick=1000 at=target shift=1:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 0, "zoneset 4 2000 ring=23 count=6 life=17000 tick=1000 at=target shift=-2:0 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 0, "zoneset 4 2000 ring=31 count=14 life=17000 tick=1000 at=target shift=2:-2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 0, "zoneset 4 2000 ring=38 count=14 life=17000 tick=1000 at=target shift=-2:3 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 8000, "flight 28 6000 plan=spots fly=4000 chain=8 tag=1648 cycle=2/3" },
                    { 30000, "zoneset 4 2000 ring=26 count=5 life=17000 tick=1000 at=target shift=1:1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 30000, "zoneset 4 2000 ring=42 count=7 life=17000 tick=1000 at=target shift=-1:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 40000, "flight 20 2000 plan=spots mode=throw tag=1768 cycle=2/3" },
                } },
            { "molten-core-flight-none", "20 bots sent 21 and 28 yd straight away and thrown 20 yd over 12 to 40 "
                "pools: no preparation", 60000, false, {
                    { 0, "zoneset 4 2000 ring=14 count=4 life=17000 tick=1000 at=target shift=2:1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 0, "zoneset 4 2000 ring=26 count=8 life=17000 tick=1000 at=target shift=-1:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 8000, "flight 21 6000 plan=none fly=3000 break=1 tag=1649 cycle=0/3" },
                    { 30000, "zoneset 4 2000 ring=14 count=4 life=17000 tick=1000 at=target shift=1:-2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 30000, "zoneset 4 2000 ring=24 count=8 life=17000 tick=1000 at=target shift=-2:1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 30000, "zoneset 4 2000 ring=35 count=12 life=17000 tick=1000 at=target shift=2:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=0/3" },
                    { 38000, "flight 21 6000 plan=none fly=3000 break=1 tag=1649 cycle=0/3" },
                    { 0, "zoneset 4 2000 ring=13 count=4 life=17000 tick=1000 at=target shift=-1:-1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 0, "zoneset 4 2000 ring=22 count=8 life=17000 tick=1000 at=target shift=2:1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 0, "zoneset 4 2000 ring=31 count=12 life=17000 tick=1000 at=target shift=-2:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 0, "zoneset 4 2000 ring=41 count=16 life=17000 tick=1000 at=target shift=1:-2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 8000, "flight 21 6000 plan=none fly=3000 break=1 tag=1649 cycle=1/3" },
                    { 30000, "zoneset 4 2000 ring=20 count=6 life=17000 tick=1000 at=target shift=2:-1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 30000, "zoneset 4 2000 ring=26 count=6 life=17000 tick=1000 at=target shift=2:-1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 30000, "zoneset 4 2000 ring=37 count=12 life=17000 tick=1000 at=target shift=-2:-1 "
                        "school=fire pct=1 tankpct=1 tag=1646 cycle=1/3" },
                    { 38000, "flight 28 6000 plan=none fly=4000 chain=8 tag=1649 cycle=1/3" },
                    { 0, "zoneset 4 2000 ring=17 count=6 life=17000 tick=1000 at=target shift=1:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 0, "zoneset 4 2000 ring=23 count=6 life=17000 tick=1000 at=target shift=-2:0 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 0, "zoneset 4 2000 ring=31 count=14 life=17000 tick=1000 at=target shift=2:-2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 0, "zoneset 4 2000 ring=38 count=14 life=17000 tick=1000 at=target shift=-2:3 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 8000, "flight 28 6000 plan=none fly=4000 chain=8 tag=1649 cycle=2/3" },
                    { 30000, "zoneset 4 2000 ring=26 count=5 life=17000 tick=1000 at=target shift=1:1 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 30000, "zoneset 4 2000 ring=42 count=7 life=17000 tick=1000 at=target shift=-1:2 school=fire "
                        "pct=1 tankpct=1 tag=1646 cycle=2/3" },
                    { 40000, "flight 20 2000 plan=none mode=throw tag=1769 cycle=2/3" },
                } },
        };
        return drills;
    }

    inline Def const* Find(std::string_view name)
    {
        for (Def const& d : All())
            if (name == d.name)
                return &d;
        return nullptr;
    }

    // ---- line helpers (the host test reads the lines with them) ---------------------------------------------------

    // The whitespace-separated tokens of a step line.
    inline std::vector<std::string_view> Tokens(std::string_view line)
    {
        std::vector<std::string_view> out;
        std::size_t i = 0;
        while (i < line.size())
        {
            while (i < line.size() && line[i] == ' ')
                ++i;
            std::size_t const start = i;
            while (i < line.size() && line[i] != ' ')
                ++i;
            if (i > start)
                out.push_back(line.substr(start, i - start));
        }
        return out;
    }

    // The value of `key=` in a step line, if present.
    inline std::optional<std::string_view> Value(std::string_view line, std::string_view key)
    {
        for (std::string_view const t : Tokens(line))
        {
            std::size_t const eq = t.find('=');
            if (eq != std::string_view::npos && t.substr(0, eq) == key)
                return t.substr(eq + 1);
        }
        return std::nullopt;
    }

    // A non-negative decimal number token (no sign, optional fraction); nullopt when it is not one.
    inline std::optional<float> Number(std::string_view s)
    {
        if (s.empty())
            return std::nullopt;
        float v = 0.f;
        float scale = 0.f;
        for (char const ch : s)
        {
            if (ch == '.' && scale == 0.f)
                scale = 1.f;
            else if (ch >= '0' && ch <= '9')
            {
                if (scale == 0.f)
                    v = v * 10.f + static_cast<float>(ch - '0');
                else
                {
                    scale /= 10.f;
                    v += scale * static_cast<float>(ch - '0');
                }
            }
            else
                return std::nullopt;
        }
        return v;
    }

    // How long a rolling front step rolls after its warning (ms): (end - start) / speed for a conefront, travel /
    // speed for a linefront (MechanicFront.h ConeParams, LineParams); 0 for any other step.
    inline float FrontRollMs(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 2 || (t[0] != "conefront" && t[0] != "linefront"))
            return 0.f;
        float const size = Number(t[1]).value_or(0.f);
        auto key = [&line](std::string_view k, float def)
        {
            std::optional<std::string_view> v = Value(line, k);
            return v ? Number(*v).value_or(def) : def;
        };
        float const speed = key("speed", 8.f);
        float const start = t[0] == "conefront" ? key("start", 0.f) : 0.f;
        return speed > 0.f ? (size - start) / speed * 1000.f : 0.f;
    }

    // Does the runner add `dmg=` to this step? Every damage shape, and a bell soak (`soak ... bell=<n>`: its landing
    // circle carries the damage keys).
    inline bool DamageStep(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.empty())
            return false;
        if (t[0] == "soak")
        {
            std::optional<std::string_view> const bell = Value(line, "bell");
            return bell && Number(*bell).value_or(0.f) > 0.f;
        }
        return DamageShape(t[0]);
    }

    // ---- step timing (after=, cycle=) ------------------------------------------------------------------------------
    // Two keys of a drill step that the plan reads and the runner strips before the `.mech test` parser
    // (StripPlanKeys): `after=resolve` starts the step `atMs` after the previous step of its cycle resolves (that
    // step's start plus its warning), `after=with` `atMs` after that step starts; without `after=`, `atMs` counts from
    // the cycle start. `cycle=even|odd` runs the step only in even (0, 2, ...) or odd cycles, `cycle=<k>/<m>` (WP-G2)
    // only in cycles k, k + m, k + 2m ... (m from 2 to kMaxCycleEvery, k below m); a skipped step is not "the previous
    // step" of the next one.

    enum class After : std::uint8_t
    {
        CycleStart,
        Resolve,
        With
    };

    // Which cycles a step runs in: those with cycle % every == at (every 1: all of them).
    struct CycleRule
    {
        std::uint32_t every = 1;
        std::uint32_t at = 0;
    };

    constexpr std::uint32_t kMaxCycleEvery = 12;

    // The warning of a step line (its third token, ms); 0 for `marker` and anything unreadable.
    inline std::uint32_t WarnMs(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] == "marker")
            return 0;
        std::optional<float> const ms = Number(t[2]);
        return ms ? static_cast<std::uint32_t>(*ms) : 0;
    }

    // nullopt when the value is not one of the key's words.
    inline std::optional<After> AfterOf(std::string_view line)
    {
        std::optional<std::string_view> const v = Value(line, "after");
        if (!v)
            return After::CycleStart;
        if (*v == "resolve")
            return After::Resolve;
        if (*v == "with")
            return After::With;
        return std::nullopt;
    }

    // A whole number of 1-2 digits (no sign, no fraction); nullopt otherwise.
    inline std::optional<std::uint32_t> SmallCount(std::string_view s)
    {
        if (s.empty() || s.size() > 2)
            return std::nullopt;
        std::uint32_t n = 0;
        for (char const ch : s)
        {
            if (ch < '0' || ch > '9')
                return std::nullopt;
            n = n * 10 + static_cast<std::uint32_t>(ch - '0');
        }
        return n;
    }

    // The step's `cycle=` (absent: every cycle); nullopt when the value is not even, odd or a valid <k>/<m>.
    inline std::optional<CycleRule> CycleOf(std::string_view line)
    {
        std::optional<std::string_view> const v = Value(line, "cycle");
        if (!v)
            return CycleRule{};
        if (*v == "even")
            return CycleRule{ 2, 0 };
        if (*v == "odd")
            return CycleRule{ 2, 1 };
        std::size_t const slash = v->find('/');
        if (slash == std::string_view::npos)
            return std::nullopt;
        std::optional<std::uint32_t> const at = SmallCount(v->substr(0, slash));
        std::optional<std::uint32_t> const every = SmallCount(v->substr(slash + 1));
        if (!at || !every || *every < 2 || *every > kMaxCycleEvery || *at >= *every)
            return std::nullopt;
        return CycleRule{ *every, *at };
    }

    // Are the step's timing keys readable? (The runner refuses a drill whose step fails this.)
    inline bool PlanKeysOk(std::string_view line)
    {
        return AfterOf(line).has_value() && CycleOf(line).has_value();
    }

    inline bool RunsInCycle(std::string_view line, std::uint32_t cycle)
    {
        CycleRule const r = CycleOf(line).value_or(CycleRule{});
        return cycle % r.every == r.at;
    }

    // When each step starts in cycle `cycle`, in ms after the cycle start (nullopt: skipped in this cycle). An
    // after= step with no earlier step in the cycle counts from the cycle start.
    inline std::vector<std::optional<std::uint32_t>> StepOffsets(Def const& def, std::uint32_t cycle)
    {
        std::vector<std::optional<std::uint32_t>> out(def.steps.size());
        std::optional<std::size_t> prev;
        for (std::size_t i = 0; i < def.steps.size(); ++i)
        {
            Step const& step = def.steps[i];
            if (!RunsInCycle(step.line, cycle))
                continue;
            After const after = AfterOf(step.line).value_or(After::CycleStart);
            std::uint32_t base = 0;
            if (prev && after != After::CycleStart)
            {
                base = *out[*prev];
                if (after == After::Resolve)
                    base += WarnMs(def.steps[*prev].line);
            }
            out[i] = base + step.atMs;
            prev = i;
        }
        return out;
    }

    // The line without the plan's keys (after=, cycle=), as the `.mech test` parser reads it.
    inline std::string StripPlanKeys(std::string_view line)
    {
        std::string out;
        for (std::string_view const t : Tokens(line))
        {
            std::string_view const key = t.substr(0, t.find('='));
            if (t.find('=') != std::string_view::npos && (key == "after" || key == "cycle"))
                continue;
            if (!out.empty())
                out += ' ';
            out += t;
        }
        return out;
    }

    // ---- member picks (pick=any|nontank|other|tank, min=) ----------------------------------------------------------

    enum class PickRule : std::uint8_t
    {
        Any,
        NonTank,        // never the selected unit's victim
        Other,          // a non-tank the chain has not picked yet (see PickPool)
        Tank,           // the selected unit's victim (Scarlet Monastery G1: Torment on the tank); none: anyone
        Fresh,          // a member, the tank included, the chain has not picked (Ragefire Chasm G1; see PickPool)
        Marked,         // a member holding Marked (drill) (Zul'Farrak G1: the walker); none: anyone
        Unmarked,       // a member without it (the living); none: anyone
        Healer,         // a healer by the role provider (the healer walker); none: anyone
        MarkedAt        // pick=marked:<n> (Gnomeregan G1): a member holding exactly n Marked stacks; none: anyone
    };

    // One member as a pick sees it (members in guid order).
    struct PickCandidate
    {
        bool victim = false;    // the selected unit's victim (the tank)
        bool chained = false;   // picked since the last pick that was not pick=other (the chain)
        bool last = false;      // the previous pick
        float dist = 0.f;       // from the shape's source (min=)
        bool marked = false;    // holds Marked (drill) (pick=marked, unmarked)
        bool healer = false;    // a healer by the role provider (pick=healer)
        std::uint32_t stacks = 0;   // its Marked (drill) stacks (pick=marked:<n>)
    };

    // The members a pick draws from (indices into `c`, in order; empty: nobody). pick=other: a non-tank outside the
    // chain, else a non-tank other than the previous pick, else any non-tank (a small group runs out of fresh
    // targets). pick=fresh (Ragefire Chasm G1): a member, the tank included, outside the chain; everyone picked: anyone
    // but the previous pick, and the chain starts over (a shuffled rotation; FreshRestarts). min > 0: of those, the
    // ones at least `min` yd from the source, else the single farthest one.
    // pick=marked:<n> (Gnomeregan G1): the holders of exactly `stacks` Marked stacks (two Rubber Band owners at 1 and
    // 2 stacks are told apart for every later step of their chains), else anyone.
    inline std::vector<std::size_t> PickPool(std::vector<PickCandidate> const& c, PickRule rule, float min,
        std::uint32_t stacks = 0)
    {
        std::vector<std::size_t> pool;
        auto collect = [&c, &pool](auto const& keep)
        {
            pool.clear();
            for (std::size_t i = 0; i < c.size(); ++i)
                if (keep(c[i]))
                    pool.push_back(i);
        };
        if (rule == PickRule::Tank)
        {
            collect([](PickCandidate const& m) { return m.victim; });
            if (pool.empty())
                collect([](PickCandidate const&) { return true; });
        }
        else if (rule == PickRule::Any)
            collect([](PickCandidate const&) { return true; });
        else if (rule == PickRule::MarkedAt)
        {
            collect([stacks](PickCandidate const& m) { return m.stacks == stacks; });
            if (pool.empty())
                collect([](PickCandidate const&) { return true; });
        }
        else if (rule == PickRule::Marked || rule == PickRule::Unmarked || rule == PickRule::Healer)
        {
            // Zul'Farrak G1: the walker, the living, the healer walker; nobody fits: anyone.
            collect([rule](PickCandidate const& m)
            {
                return rule == PickRule::Marked ? m.marked : rule == PickRule::Unmarked ? !m.marked : m.healer;
            });
            if (pool.empty())
                collect([](PickCandidate const&) { return true; });
        }
        else if (rule == PickRule::Fresh)
        {
            collect([](PickCandidate const& m) { return !m.chained; });
            if (pool.empty())
                collect([](PickCandidate const& m) { return !m.last; });
            if (pool.empty())
                collect([](PickCandidate const&) { return true; });
        }
        else
        {
            if (rule == PickRule::Other)
            {
                collect([](PickCandidate const& m) { return !m.victim && !m.chained; });
                if (pool.empty())
                    collect([](PickCandidate const& m) { return !m.victim && !m.last; });
            }
            if (pool.empty())
                collect([](PickCandidate const& m) { return !m.victim; });
        }
        if (min > 0.f && !pool.empty())
        {
            std::vector<std::size_t> far;
            std::size_t farthest = pool.front();
            for (std::size_t i : pool)
            {
                if (c[i].dist >= min)
                    far.push_back(i);
                if (c[i].dist > c[farthest].dist)
                    farthest = i;
            }
            if (far.empty())
                far.push_back(farthest);
            pool = far;
        }
        return pool;
    }

    // pick=fresh with every member in the chain: the pick starts a new round (the runner clears the chain first).
    inline bool FreshRestarts(std::vector<PickCandidate> const& c)
    {
        for (PickCandidate const& m : c)
            if (!m.chained)
                return false;
        return true;
    }

    // ---- fixed lines (fix=1, reach=1, at=last) ---------------------------------------------------------------------

    // A line frozen at registration: from `source` toward `toward`, `size` long, or (reach) ending at `toward` but
    // never shorter than `size`; `past` (reach, Scarlet Monastery G2 `past=<yd>`) runs it that far beyond `toward`
    // (Crell's Proving Strike: "to 5 yd past the target's spot"). A target on the source keeps the given facing.
    struct FixedLine
    {
        Geo::Vec3 source;
        float facing = 0.f;
        float length = 0.f;
    };

    inline FixedLine FixLine(Geo::Vec3 const& source, Geo::Vec3 const& toward, float size, bool reach,
        float facing, float past = 0.f)
    {
        float const dx = toward.x - source.x;
        float const dy = toward.y - source.y;
        float const d = std::sqrt(dx * dx + dy * dy);
        FixedLine out{ source, d > 1e-3f ? std::atan2(dy, dx) : facing, size };
        if (reach)
            out.length = std::max(size, d + std::max(past, 0.f));
        return out;
    }

    // The far end of a line (`at=last` lands the next one there).
    inline Geo::Vec3 LineEnd(Geo::Vec3 const& source, float facing, float length)
    {
        return Shifted(source, facing, length, 0.f);
    }

    // ---- the drill-only walk and leash steps (Blackrock Depths build WP-G1; see kWalkStepMs) -----------------------

    constexpr std::uint32_t kMaxWalkMs = 120000;
    constexpr std::uint32_t kMinLeashTickMs = 250;

    struct WalkStep
    {
        float yd = 0.f;
        std::uint32_t ms = 0;
        float offsetDeg = 0.f;          // counterclockwise from the run's facing
    };

    struct LeashStep
    {
        float yd = 0.f;
        std::uint32_t ms = 0;
        std::uint32_t tickMs = kDefaultLeashTickMs;
        LeashRole role = LeashRole::Any;
        LeashAnchor anchor = LeashAnchor::Unit;
        std::uint32_t ledgerTag = 0;
        bool near = false;              // near=1 (Scarlet Monastery G1): a failure when CLOSER than yd (LeashFails)
    };

    // Does a leash fail a member whose distance test came out `outOfLeash` (farther than yd)? near=1 inverts it: the
    // member fails while it stands within yd (a Torment target that has not backed off).
    constexpr bool LeashFails(bool near, bool outOfLeash)
    {
        return near ? !outOfLeash : outOfLeash;
    }

    // Every token after the third is key=value with one of `keys`, each at most once.
    inline bool OnlyKeys(std::vector<std::string_view> const& t, std::vector<std::string_view> const& keys)
    {
        std::vector<std::string_view> seen;
        for (std::size_t i = 3; i < t.size(); ++i)
        {
            std::size_t const eq = t[i].find('=');
            if (eq == std::string_view::npos || eq == 0 || eq + 1 == t[i].size())
                return false;
            std::string_view const key = t[i].substr(0, eq);
            if (std::find(keys.begin(), keys.end(), key) == keys.end()
                || std::find(seen.begin(), seen.end(), key) != seen.end())
                return false;
            seen.push_back(key);
        }
        return true;
    }

    // `walk <yd> <ms> [offset=<deg>]` (plan keys stripped): yd in (0, kMaxWalkYd], ms from kWalkStepMs to
    // kMaxWalkMs, offset 0-360; nullopt otherwise.
    inline std::optional<WalkStep> ParseWalk(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "walk" || !OnlyKeys(t, { "offset" }))
            return std::nullopt;
        std::optional<float> const yd = Number(t[1]);
        std::optional<float> const ms = Number(t[2]);
        if (!yd || *yd <= 0.f || *yd > kMaxWalkYd || !ms || *ms < static_cast<float>(kWalkStepMs)
            || *ms > static_cast<float>(kMaxWalkMs))
            return std::nullopt;
        WalkStep w;
        w.yd = *yd;
        w.ms = static_cast<std::uint32_t>(*ms);
        if (std::optional<std::string_view> const v = Value(line, "offset"))
        {
            std::optional<float> const deg = Number(*v);
            if (!deg || *deg > 360.f)
                return std::nullopt;
            w.offsetDeg = *deg;
        }
        return w;
    }

    // `leash <yd> <ms> [role=tank|healer|nonhealer|any] [anchor=tank|self] [tick=<ms>] [near=0|1] tag=<n>` (plan keys
    // stripped): yd > 0, ms up to kMaxWalkMs, tick from kMinLeashTickMs to ms, a whole tag >= 1; nullopt otherwise.
    inline std::optional<LeashStep> ParseLeash(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "leash" || !OnlyKeys(t, { "role", "anchor", "tick", "near", "tag" }))
            return std::nullopt;
        std::optional<float> const yd = Number(t[1]);
        std::optional<float> const ms = Number(t[2]);
        if (!yd || *yd <= 0.f || !ms || *ms <= 0.f || *ms > static_cast<float>(kMaxWalkMs))
            return std::nullopt;
        LeashStep l;
        l.yd = *yd;
        l.ms = static_cast<std::uint32_t>(*ms);
        if (std::optional<std::string_view> const role = Value(line, "role"))
        {
            if (*role == "tank")
                l.role = LeashRole::Tank;
            else if (*role == "healer")
                l.role = LeashRole::Healer;
            else if (*role == "nonhealer")
                l.role = LeashRole::NonHealer;
            else if (*role != "any")
                return std::nullopt;
        }
        if (std::optional<std::string_view> const anchor = Value(line, "anchor"))
        {
            if (*anchor == "tank")
                l.anchor = LeashAnchor::Tank;
            else if (*anchor == "self")
                l.anchor = LeashAnchor::Self;
            else
                return std::nullopt;
        }
        if (std::optional<std::string_view> const v = Value(line, "tick"))
        {
            std::optional<float> const tick = Number(*v);
            if (!tick || *tick < static_cast<float>(kMinLeashTickMs) || *tick > *ms)
                return std::nullopt;
            l.tickMs = static_cast<std::uint32_t>(*tick);
        }
        else if (l.tickMs > l.ms)
            return std::nullopt;
        if (std::optional<std::string_view> const v = Value(line, "near"))
        {
            if (*v != "0" && *v != "1")
                return std::nullopt;
            l.near = *v == "1";
        }
        std::optional<std::string_view> const tag = Value(line, "tag");
        std::optional<float> const n = tag ? Number(*tag) : std::nullopt;
        if (!n || *n < 1.f || *n != std::floor(*n))
            return std::nullopt;
        l.ledgerTag = static_cast<std::uint32_t>(*n);
        return l;
    }

    // `chase <yd> <ms> [home=0|1]` (Scarlet Monastery G1; plan keys stripped): yd in (0, kMaxChaseYd], ms from
    // kChaseStepMs to kMaxWalkMs; nullopt otherwise.
    inline std::optional<ChaseSpec> ParseChase(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "chase" || !OnlyKeys(t, { "home" }))
            return std::nullopt;
        std::optional<float> const yd = Number(t[1]);
        std::optional<float> const ms = Number(t[2]);
        if (!yd || *yd <= 0.f || *yd > kMaxChaseYd || !ms || *ms < static_cast<float>(kChaseStepMs)
            || *ms > static_cast<float>(kMaxWalkMs))
            return std::nullopt;
        ChaseSpec c;
        c.yd = *yd;
        c.ms = static_cast<std::uint32_t>(*ms);
        if (std::optional<std::string_view> const v = Value(line, "home"))
        {
            if (*v != "0" && *v != "1")
                return std::nullopt;
            c.home = *v == "1";
        }
        return c;
    }

    // `holdfacing <ms>` (Scarlet Monastery G2; plan keys stripped, no other key): for <ms> the selected unit's bot
    // tank holds its facing (Mechanic::HoldTankFacing(the test owner, the selected unit, ms), SM-BM F6: D12's call
    // from the Sow to the Prune that cuts the seedlings); ms from kChaseStepMs to kMaxWalkMs; nullopt otherwise.
    inline std::optional<std::uint32_t> ParseHoldFacing(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() != 2 || t[0] != "holdfacing")
            return std::nullopt;
        std::optional<float> const ms = Number(t[1]);
        if (!ms || *ms < static_cast<float>(kChaseStepMs) || *ms > static_cast<float>(kMaxWalkMs)
            || *ms != std::floor(*ms))
            return std::nullopt;
        return static_cast<std::uint32_t>(*ms);
    }

    // `blink <yd> 0 [pick=any|fresh|nontank|same] [at=prev] [home=1]` (Ragefire Chasm G1; plan keys stripped; the 0 is
    // the warning column, a blink takes none): exactly one of a pick (yd in (0, kMaxBlinkYd]; default any), at=prev
    // (yd 0) and home=1 (yd 0); nullopt otherwise.
    constexpr float kMaxBlinkYd = 10.f;

    struct BlinkStep
    {
        float yd = 0.f;
        bool atPrev = false;            // at=prev: the last point circle's centre
        bool home = false;              // home=1: where the unit stood before the run's first blink
        PickRule pick = PickRule::Any;
        bool same = false;              // pick=same: the last pick (else as PickRule::Any)
    };

    inline std::optional<BlinkStep> ParseBlink(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "blink" || t[2] != "0" || !OnlyKeys(t, { "pick", "at", "home" }))
            return std::nullopt;
        std::optional<float> const yd = Number(t[1]);
        if (!yd || *yd > kMaxBlinkYd)
            return std::nullopt;
        BlinkStep b;
        b.yd = *yd;
        std::optional<std::string_view> const at = Value(line, "at");
        std::optional<std::string_view> const home = Value(line, "home");
        std::optional<std::string_view> const pick = Value(line, "pick");
        if ((at && *at != "prev") || (home && *home != "1"))
            return std::nullopt;
        b.atPrev = at.has_value();
        b.home = home.has_value();
        if (b.atPrev || b.home)
            return (b.atPrev && b.home) || pick || b.yd > 0.f ? std::nullopt : std::optional<BlinkStep>(b);
        if (b.yd <= 0.f)
            return std::nullopt;
        if (pick)
        {
            if (*pick == "fresh")
                b.pick = PickRule::Fresh;
            else if (*pick == "nontank")
                b.pick = PickRule::NonTank;
            else if (*pick == "same")
                b.same = true;
            else if (*pick != "any")
                return std::nullopt;
        }
        return b;
    }

    // `cast <spell> <ms> [kick=1] [every=<ms>] [twin=1] [by=twin] [flip=1] tag=<n>` (Ragefire Chasm G1, twin=
    // Zul'Farrak G1, by= and flip= Razorfen Kraul G1; plan keys stripped): ms from kMinCastMs to kMaxCastMs, every=
    // (with kick=1 only) longer than ms, a whole tag >= 1; nullopt otherwise. `<ms>` is the cast's own length: the
    // judge reads it kCastJudgeLeadMs before its end.
    constexpr std::uint32_t kMinCastMs = 500;
    constexpr std::uint32_t kMaxCastMs = 30000;
    constexpr std::uint32_t kCastJudgeLeadMs = 150;

    struct CastStep
    {
        std::uint32_t spell = 0;
        std::uint32_t ms = 0;
        std::uint32_t everyMs = 0;      // 0: no cadence noted
        bool kick = false;
        std::uint32_t ledgerTag = 0;
        bool twin = false;              // twin=1 (Zul'Farrak G1): a Drill Caster beside it casts it too, judged alone
        bool noKick = false;            // nokick=1 (Gnomeregan G1): a do-not-kick entry (priority 0); not with kick=1
        std::uint32_t kill = 0;         // kill=<n> (Gnomeregan G1, with twin=1): the twin a kill target of priority n
        bool byTwin = false;            // by=twin (Razorfen Kraul G1): the run's newest live twin casts it, not the
                                        // selected unit (a Stolen Body's Borrowed Mending); not with twin=1
        bool flip = false;              // flip=1 (Razorfen Kraul G1, F17): with kick=1 or nokick=1, the spell's entry
                                        // is set to that priority for this cast and put back after its judge (one
                                        // entry switched per cast: Roogug's heroic Spark), not kept as first listed
    };

    constexpr std::uint32_t kMaxCastKill = 10;

    // Is the cast a group failure? `running`: it still runs kCastJudgeLeadMs before its end (false: it never started,
    // was interrupted, or was cut). A kick=1 cast fails when nobody stopped it, and when it never started (a row that
    // did not run must not read as a pass); a must-play bar when it does not run to its end.
    constexpr bool CastFails(bool kick, bool started, bool running)
    {
        return kick ? !started || running : !running;
    }

    inline std::optional<CastStep> ParseCast(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "cast"
            || !OnlyKeys(t, { "kick", "every", "tag", "twin", "nokick", "kill", "by", "flip" }))
            return std::nullopt;
        std::optional<float> const ms = Number(t[2]);
        if (!ms || *ms < static_cast<float>(kMinCastMs) || *ms > static_cast<float>(kMaxCastMs))
            return std::nullopt;
        CastStep c;
        for (char const ch : t[1])      // a spell id does not fit a float: whole digits only
        {
            if (ch < '0' || ch > '9' || c.spell > 99999999u)
                return std::nullopt;
            c.spell = c.spell * 10 + static_cast<std::uint32_t>(ch - '0');
        }
        if (!c.spell)
            return std::nullopt;
        c.ms = static_cast<std::uint32_t>(*ms);
        if (std::optional<std::string_view> const v = Value(line, "kick"))
        {
            if (*v != "0" && *v != "1")
                return std::nullopt;
            c.kick = *v == "1";
        }
        if (std::optional<std::string_view> const v = Value(line, "every"))
        {
            std::optional<float> const every = Number(*v);
            if (!every || !c.kick || *every <= *ms)
                return std::nullopt;
            c.everyMs = static_cast<std::uint32_t>(*every);
        }
        if (std::optional<std::string_view> const v = Value(line, "twin"))
        {
            if (*v != "0" && *v != "1")
                return std::nullopt;
            c.twin = *v == "1";
        }
        // Gnomeregan G1: nokick=1 lists the spell as never kicked (the cast must run to its end: kick=0's bar);
        // kill=<n> lists the twin (Drill Caster) as a kill target of priority n while it lives (a casting bug first).
        if (std::optional<std::string_view> const v = Value(line, "nokick"))
        {
            if ((*v != "0" && *v != "1") || (*v == "1" && c.kick))
                return std::nullopt;
            c.noKick = *v == "1";
        }
        if (std::optional<std::string_view> const v = Value(line, "kill"))
        {
            std::optional<float> const n = Number(*v);
            if (!n || *n < 1.f || *n > static_cast<float>(kMaxCastKill) || *n != std::floor(*n) || !c.twin)
                return std::nullopt;
            c.kill = static_cast<std::uint32_t>(*n);
        }
        // Razorfen Kraul G1: by=twin (the newest live twin of the run casts; not with twin=1) and flip=1 (the entry
        // switched for this cast; it needs kick=1 or nokick=1 to say which way).
        if (std::optional<std::string_view> const v = Value(line, "by"))
        {
            if (*v != "twin" || c.twin)
                return std::nullopt;
            c.byTwin = true;
        }
        if (std::optional<std::string_view> const v = Value(line, "flip"))
        {
            if ((*v != "0" && *v != "1") || (*v == "1" && !c.kick && !c.noKick))
                return std::nullopt;
            c.flip = *v == "1";
        }
        std::optional<std::string_view> const tag = Value(line, "tag");
        std::optional<float> const n = tag ? Number(*tag) : std::nullopt;
        if (!n || *n < 1.f || *n != std::floor(*n))
            return std::nullopt;
        c.ledgerTag = static_cast<std::uint32_t>(*n);
        return c;
    }

    // A signed decimal number (Number reads none).
    inline std::optional<float> SignedNumber(std::string_view s)
    {
        bool const minus = !s.empty() && s.front() == '-';
        std::optional<float> const v = Number(minus ? s.substr(1) : s);
        return v && minus ? std::optional<float>(-*v) : v;
    }

    // `inside=<yd>` or `inside=<yd>:<ahead>` (Ragefire Chasm G1): yd > 0, ahead at most 50 yd either way; nullopt
    // otherwise.
    inline std::optional<InsideSpec> ParseInside(std::string_view value)
    {
        std::size_t const colon = value.find(':');
        std::optional<float> const yd = Number(value.substr(0, colon));
        if (!yd || *yd <= 0.f)
            return std::nullopt;
        InsideSpec out;
        out.yd = *yd;
        if (colon != std::string_view::npos)
        {
            out.ahead = SignedNumber(value.substr(colon + 1));
            if (!out.ahead || std::fabs(*out.ahead) > 50.f)
                return std::nullopt;
        }
        return out;
    }

    // ---- Zul'Farrak shapes: the grammar's pure halves (WP-G1; MechanicDrill.h "Zul'Farrak shapes") ----------------

    // A whole number token (digits only, at most 9 of them); nullopt otherwise.
    inline std::optional<std::uint32_t> DigitsNumber(std::string_view s)
    {
        if (s.empty() || s.size() > 9)
            return std::nullopt;
        std::uint32_t n = 0;
        for (char const ch : s)
        {
            if (ch < '0' || ch > '9')
                return std::nullopt;
            n = n * 10 + static_cast<std::uint32_t>(ch - '0');
        }
        return n;
    }

    // `tag=<n>` of a drill-only step: a whole tag >= 1; nullopt otherwise.
    inline std::optional<std::uint32_t> StepTag(std::string_view line)
    {
        std::optional<std::string_view> const tag = Value(line, "tag");
        std::optional<std::uint32_t> const n = tag ? DigitsNumber(*tag) : std::nullopt;
        return n && *n >= 1 ? n : std::nullopt;
    }

    // `inbox=<w>x<l>[:<ahead>]`: w and l in (0, 100], ahead at most 50 yd either way (0 when absent).
    struct BoxSpec
    {
        float width = 0.f;
        float length = 0.f;
        float ahead = 0.f;
    };

    inline std::optional<BoxSpec> ParseInBox(std::string_view value)
    {
        std::size_t const colon = value.find(':');
        std::string_view const dims = value.substr(0, colon);
        std::size_t const x = dims.find('x');
        if (x == std::string_view::npos)
            return std::nullopt;
        std::optional<float> const w = Number(dims.substr(0, x));
        std::optional<float> const l = Number(dims.substr(x + 1));
        if (!w || !l || *w <= 0.f || *l <= 0.f || *w > 100.f || *l > 100.f)
            return std::nullopt;
        BoxSpec out{ *w, *l, 0.f };
        if (colon != std::string_view::npos)
        {
            std::optional<float> const ahead = SignedNumber(value.substr(colon + 1));
            if (!ahead || std::fabs(*ahead) > 50.f)
                return std::nullopt;
            out.ahead = *ahead;
        }
        return out;
    }

    // The corner SpotBounds::Box takes (X along `facing` for `length`, Y to its left for `width`) of a box centered on
    // `center`.
    inline Geo::Vec3 BoxCorner(Geo::Vec3 const& center, float facing, float width, float length)
    {
        return Shifted(center, facing, -length / 2.f, -width / 2.f);
    }

    // Is `p` inside that box (the plane)?
    inline bool InBox(Geo::Vec3 const& center, float facing, float width, float length, Geo::Vec3 const& p)
    {
        float const dx = p.x - center.x;
        float const dy = p.y - center.y;
        float const along = dx * std::cos(facing) + dy * std::sin(facing);
        float const across = -dx * std::sin(facing) + dy * std::cos(facing);
        return std::fabs(along) <= length / 2.f && std::fabs(across) <= width / 2.f;
    }

    // `crawl ... from=<yd>:<bearing>` (yd in (0, 100], bearing in degrees, either sign) and `circle ...
    // around=<yd>:<n>` (yd in (0, 100], n from 2 to kMaxAround): two numbers split by a colon.
    struct PolarSpec
    {
        float yd = 0.f;
        float second = 0.f;     // from=: the bearing (degrees); around=: the count
    };

    constexpr std::uint32_t kMaxAround = 16;

    inline std::optional<PolarSpec> ParseFrom(std::string_view value)
    {
        std::size_t const colon = value.find(':');
        if (colon == std::string_view::npos)
            return std::nullopt;
        std::optional<float> const yd = Number(value.substr(0, colon));
        std::optional<float> const bearing = SignedNumber(value.substr(colon + 1));
        if (!yd || *yd <= 0.f || *yd > 100.f || !bearing || std::fabs(*bearing) > 360.f)
            return std::nullopt;
        return PolarSpec{ *yd, *bearing };
    }

    inline std::optional<PolarSpec> ParseAround(std::string_view value)
    {
        std::size_t const colon = value.find(':');
        if (colon == std::string_view::npos)
            return std::nullopt;
        std::optional<float> const yd = Number(value.substr(0, colon));
        std::optional<std::uint32_t> const n = DigitsNumber(value.substr(colon + 1));
        if (!yd || *yd <= 0.f || *yd > 100.f || !n || *n < 2 || *n > kMaxAround)
            return std::nullopt;
        return PolarSpec{ *yd, static_cast<float>(*n) };
    }

    // Where a `from=` crawl starts: `yd` from `center` at `bearingDeg` from `facing` (counterclockwise).
    inline Geo::Vec3 FromPoint(Geo::Vec3 const& center, float facing, float yd, float bearingDeg)
    {
        return Shifted(center, facing + Geo::DegToRad(bearingDeg), yd, 0.f);
    }

    // `mark=<n>` (soak, crawl): 1 to kMaxMark Marked (drill) stacks for whoever fills it.
    constexpr std::uint32_t kMaxMark = 10;      // Ids::MARKED_DRILL_MAX_STACKS

    // The stacks a holder of `have` reaches after `add` more (never past kMaxMark).
    constexpr std::uint32_t MarkedAfter(std::uint32_t have, std::uint32_t add)
    {
        return have + add > kMaxMark ? kMaxMark : have + add;
    }

    // `afflict <spell> <ms> [n=1] [pick=any|same] [lone=6] [burst=6] tag=<n>` (plan keys stripped): ms from 1000 to
    // kMaxWalkMs, n from 1 to 5, lone and burst in (0, 20]; nullopt otherwise.
    struct AfflictStep
    {
        std::uint32_t spell = 0;
        std::uint32_t ms = 0;
        std::uint32_t count = 1;
        bool same = false;              // pick=same: the last pick first (a `marker` before it)
        float lone = 6.f;               // DispelEntry when Not(NearPlayer(lone))
        float burst = 6.f;              // Shatter: the others this near a dispelled carrier
        std::uint32_t ledgerTag = 0;
    };

    constexpr std::uint32_t kAfflictPollMs = 250;

    inline std::optional<AfflictStep> ParseAfflict(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "afflict" || !OnlyKeys(t, { "n", "pick", "lone", "burst", "tag" }))
            return std::nullopt;
        AfflictStep a;
        std::optional<std::uint32_t> const spell = DigitsNumber(t[1]);
        std::optional<std::uint32_t> const ms = DigitsNumber(t[2]);
        std::optional<std::uint32_t> const tag = StepTag(line);
        if (!spell || !*spell || !ms || *ms < 1000 || *ms > kMaxWalkMs || !tag)
            return std::nullopt;
        a.spell = *spell;
        a.ms = *ms;
        a.ledgerTag = *tag;
        if (std::optional<std::string_view> const v = Value(line, "n"))
        {
            std::optional<std::uint32_t> const n = DigitsNumber(*v);
            if (!n || *n < 1 || *n > 5)
                return std::nullopt;
            a.count = *n;
        }
        if (std::optional<std::string_view> const v = Value(line, "pick"))
        {
            if (*v != "any" && *v != "same")
                return std::nullopt;
            a.same = *v == "same";
        }
        for (auto [key, field] : { std::pair<std::string_view, float*>{ "lone", &a.lone }, { "burst", &a.burst } })
            if (std::optional<std::string_view> const v = Value(line, key))
            {
                std::optional<float> const yd = Number(*v);
                if (!yd || *yd <= 0.f || *yd > 20.f)
                    return std::nullopt;
                *field = *yd;
            }
        return a;
    }

    // A carrier that lost the aura before the step's end (`elapsedMs` < ms) was dispelled: every other member within
    // `burst` (the plane) is hit. An aura that ran its course is no dispel.
    inline bool ShatterHits(Geo::Vec3 const& carrier, Geo::Vec3 const& other, float burst)
    {
        float const dx = other.x - carrier.x;
        float const dy = other.y - carrier.y;
        return dx * dx + dy * dy <= burst * burst;
    }

    // `partner <entry> <ms> [every=15000] [grace=3000] [tick=1000] [apart=6] [who=dps|tank] tag=<n>` (plan keys
    // stripped): ms from 2 s to kMaxWalkMs, every from 2 s, grace below every, tick from 250 ms, apart in [2, 20];
    // nullopt otherwise. who=tank (Uldaman WP-G1, the Lost Dwarves' active unit, F11): the flip is the tank's (a tank
    // TargetEntry on the favored unit, no DPS ignore) and the tanks are judged; who=dps (the default) is Zul'Farrak's
    // kill-order flip.
    struct PartnerStep
    {
        std::uint32_t entry = 0;
        std::uint32_t ms = 0;
        std::uint32_t everyMs = kZfFlipMs;
        std::uint32_t graceMs = kZfFlipGraceMs;
        std::uint32_t tickMs = 1000;
        float apart = 6.f;
        bool tank = false;              // who=tank
        std::uint32_t ledgerTag = 0;
    };

    inline std::optional<PartnerStep> ParsePartner(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "partner" || !OnlyKeys(t, { "every", "grace", "tick", "apart", "who", "tag" }))
            return std::nullopt;
        PartnerStep p;
        std::optional<std::uint32_t> const entry = DigitsNumber(t[1]);
        std::optional<std::uint32_t> const ms = DigitsNumber(t[2]);
        std::optional<std::uint32_t> const tag = StepTag(line);
        if (!entry || !*entry || !ms || *ms < 2000 || *ms > kMaxWalkMs || !tag)
            return std::nullopt;
        p.entry = *entry;
        p.ms = *ms;
        p.ledgerTag = *tag;
        for (auto [key, field] : { std::pair<std::string_view, std::uint32_t*>{ "every", &p.everyMs },
            { "grace", &p.graceMs }, { "tick", &p.tickMs } })
            if (std::optional<std::string_view> const v = Value(line, key))
            {
                std::optional<std::uint32_t> const n = DigitsNumber(*v);
                if (!n)
                    return std::nullopt;
                *field = *n;
            }
        if (std::optional<std::string_view> const v = Value(line, "apart"))
        {
            std::optional<float> const yd = Number(*v);
            if (!yd || *yd < 2.f || *yd > 20.f)
                return std::nullopt;
            p.apart = *yd;
        }
        if (std::optional<std::string_view> const v = Value(line, "who"))
        {
            if (*v != "dps" && *v != "tank")
                return std::nullopt;
            p.tank = *v == "tank";
        }
        if (p.everyMs < 2000 || p.graceMs >= p.everyMs || p.tickMs < 250)
            return std::nullopt;
        return p;
    }

    // Is the selected unit (true) or the partner (false) the favored target `elapsedMs` into the step? The selected
    // unit first, flipping every `everyMs`.
    constexpr bool PartnerSelectedFavored(std::uint32_t elapsedMs, std::uint32_t everyMs)
    {
        return everyMs == 0 || (elapsedMs / everyMs) % 2 == 0;
    }

    // Is a tick `elapsedMs` into the step judged? Not within `graceMs` of the start or of a flip.
    constexpr bool PartnerJudged(std::uint32_t elapsedMs, std::uint32_t everyMs, std::uint32_t graceMs)
    {
        return everyMs == 0 ? elapsedMs >= graceMs : elapsedMs % everyMs >= graceMs;
    }

    // `anchor=twin[:<k>]` (Uldaman WP-G2, the Obsidian Mirrors): a zone ridden on the k-th newest live twin of the
    // run's `partner` steps (k below kMaxTwinIndex; `twin` = `twin:0`, the newest). nullopt for anything else.
    constexpr std::uint32_t kMaxTwinIndex = 4;

    inline std::optional<std::uint32_t> TwinIndex(std::string_view anchor)
    {
        if (anchor == "twin")
            return 0u;
        if (anchor.size() < 6 || anchor.substr(0, 5) != "twin:")
            return std::nullopt;
        std::optional<std::uint32_t> const k = DigitsNumber(anchor.substr(5));
        if (!k || *k >= kMaxTwinIndex)
            return std::nullopt;
        return k;
    }

    // Which of the run's twins (oldest first, `live` per twin) `anchor=twin:<k>` rides: the k-th newest live one,
    // skipping the dead (a killed shard mirrors nothing); nullopt when fewer than k + 1 live.
    inline std::optional<std::size_t> TwinPick(std::vector<bool> const& live, std::uint32_t k)
    {
        std::uint32_t seen = 0;
        for (std::size_t i = live.size(); i-- > 0;)
            if (live[i] && seen++ == k)
                return i;
        return std::nullopt;
    }

    // `stalk <speed> <ms> [every=2000] [trail=0] [trailms=15000] [trailtag=0] [home=1] [mark=1] [honor=1]` (plan keys
    // stripped): speed in (0, 14], ms from kZfStalkStepMs to kMaxWalkMs, every from 500 ms, trail in [0, 10] (0:
    // none), trailms from 1 s with a trail, trailtag >= 1 with a trail; nullopt otherwise. Dire Maul G1-N (F60, F61):
    // mark=1 fixates the holder of Marked (drill) instead of a member picked every `every` ms (Fengus's chase, the
    // squad's "Get da little one": nobody marked, it stands); honor=1 makes a player's controls count: no step while a
    // player's stun or root is on it, the step cut by the strongest player slow, and a player's taunt turns it on the
    // taunter while it lasts (ControlledStepYd; the core never moves the teleported stand-in on its own).
    struct StalkStep
    {
        float speed = 0.f;
        std::uint32_t ms = 0;
        std::uint32_t everyMs = 2000;
        float trail = 0.f;
        std::uint32_t trailMs = 15000;
        std::uint32_t trailTag = 0;
        bool home = false;
        bool mark = false;
        bool honor = false;
    };

    inline std::optional<StalkStep> ParseStalk(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "stalk"
            || !OnlyKeys(t, { "every", "trail", "trailms", "trailtag", "home", "mark", "honor" }))
            return std::nullopt;
        StalkStep s;
        std::optional<float> const speed = Number(t[1]);
        std::optional<std::uint32_t> const ms = DigitsNumber(t[2]);
        if (!speed || *speed <= 0.f || *speed > 14.f || !ms || *ms < kZfStalkStepMs || *ms > kMaxWalkMs)
            return std::nullopt;
        s.speed = *speed;
        s.ms = *ms;
        for (auto [key, field] : { std::pair<std::string_view, std::uint32_t*>{ "every", &s.everyMs },
            { "trailms", &s.trailMs }, { "trailtag", &s.trailTag } })
            if (std::optional<std::string_view> const v = Value(line, key))
            {
                std::optional<std::uint32_t> const n = DigitsNumber(*v);
                if (!n)
                    return std::nullopt;
                *field = *n;
            }
        if (std::optional<std::string_view> const v = Value(line, "trail"))
        {
            std::optional<float> const r = Number(*v);
            if (!r || *r > 10.f)
                return std::nullopt;
            s.trail = *r;
        }
        for (auto [key, field] : { std::pair<std::string_view, bool*>{ "home", &s.home }, { "mark", &s.mark },
            { "honor", &s.honor } })
            if (std::optional<std::string_view> const v = Value(line, key))
            {
                if (*v != "0" && *v != "1")
                    return std::nullopt;
                *field = *v == "1";
            }
        if (s.everyMs < 500 || (s.trail > 0.f && (s.trailMs < 1000 || !s.trailTag)))
            return std::nullopt;
        return s;
    }

    // The stalk's walked distance since its last trail circle: a new one when it reaches kZfTrailEveryYd (the rest
    // carries over).
    struct TrailMeter
    {
        float since = 0.f;

        bool Walk(float yd)
        {
            since += yd;
            if (since < kZfTrailEveryYd)
                return false;
            since -= kZfTrailEveryYd;
            return true;
        }
    };

    // `floes <r> <ms> n=<n> ring=<yd> [center=1] [inset=0] [grace=2000] [tick=1000] tag=<n>` (plan keys stripped): r in
    // (0, 20], ms from 1 s to kMaxWalkMs, n from 1 to 12, ring in (0, 40], inset in [0, r), grace below ms, tick from
    // 250 ms; nullopt otherwise. inset= shrinks only the bots' bounds (each floe r - inset, D7Hb's live bounds); the
    // look and the OffSpot judge keep r.
    struct FloesStep
    {
        float r = 0.f;
        std::uint32_t ms = 0;
        std::uint32_t n = 0;
        float ring = 0.f;
        bool center = false;
        float inset = 0.f;
        std::uint32_t graceMs = 2000;
        std::uint32_t tickMs = 1000;
        std::uint32_t ledgerTag = 0;
        float coneDeg = 0.f;            // Zul'Gurub G2 (row 13): cone=<deg>, one floe: a cone of r from the selected
                                        // unit along its facing (GZ10, the Frost Breath's floe), not n= and ring=
    };

    // Zul'Gurub G2 (row 13): a cone floe's angle, from a narrow lane to a half circle.
    constexpr float kMinConeFloeDeg = 10.f;
    constexpr float kMaxConeFloeDeg = 180.f;

    inline std::optional<FloesStep> ParseFloes(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "floes"
            || !OnlyKeys(t, { "n", "ring", "center", "inset", "grace", "tick", "tag", "cone" }))
            return std::nullopt;
        FloesStep f;
        std::optional<float> const r = Number(t[1]);
        std::optional<std::uint32_t> const ms = DigitsNumber(t[2]);
        std::optional<std::uint32_t> const tag = StepTag(line);
        std::optional<std::string_view> const n = Value(line, "n");
        std::optional<std::string_view> const ring = Value(line, "ring");
        std::optional<std::string_view> const cone = Value(line, "cone");
        if (!r || *r <= 0.f || *r > 20.f || !ms || *ms < 1000 || *ms > kMaxWalkMs || !tag)
            return std::nullopt;
        f.r = *r;
        f.ms = *ms;
        f.ledgerTag = *tag;
        if (cone)
        {
            // Zul'Gurub G2: one cone floe, no ring of circles.
            std::optional<float> const deg = Number(*cone);
            if (n || ring || Value(line, "center") || !deg || *deg < kMinConeFloeDeg || *deg > kMaxConeFloeDeg)
                return std::nullopt;
            f.coneDeg = *deg;
        }
        else
        {
            if (!n || !ring)
                return std::nullopt;
            std::optional<std::uint32_t> const count = DigitsNumber(*n);
            std::optional<float> const ringYd = Number(*ring);
            if (!count || *count < 1 || *count > 12 || !ringYd || *ringYd <= 0.f || *ringYd > 40.f)
                return std::nullopt;
            f.n = *count;
            f.ring = *ringYd;
        }
        if (std::optional<std::string_view> const v = Value(line, "center"))
        {
            if (*v != "0" && *v != "1")
                return std::nullopt;
            f.center = *v == "1";
        }
        if (std::optional<std::string_view> const v = Value(line, "inset"))
        {
            std::optional<float> const k = Number(*v);
            if (!k || *k < 0.f || *k >= f.r)
                return std::nullopt;
            f.inset = *k;
        }
        for (auto [key, field] : { std::pair<std::string_view, std::uint32_t*>{ "grace", &f.graceMs },
            { "tick", &f.tickMs } })
            if (std::optional<std::string_view> const v = Value(line, key))
            {
                std::optional<std::uint32_t> const k = DigitsNumber(*v);
                if (!k)
                    return std::nullopt;
                *field = *k;
            }
        if (f.graceMs >= f.ms || f.tickMs < 250)
            return std::nullopt;
        return f;
    }

    // The floes' centers: one on `center` (with center=1), then n on the ring from bearing `rotation`.
    inline std::vector<Geo::Vec3> FloeCenters(Geo::Vec3 const& center, FloesStep const& f, float rotation)
    {
        std::vector<Geo::Vec3> out;
        if (f.center)
            out.push_back(center);
        for (Geo::Vec3 const& p : RingSpots(center, f.ring, f.n, rotation))
            out.push_back(p);
        return out;
    }

    // Zul'Gurub G2 (row 13): is `p` on the cone floe of `r` and `deg` from `apex` along `facing` (the plane; the apex
    // itself counts)?
    inline bool OnConeFloe(Geo::Vec3 const& apex, float facing, float r, float deg, Geo::Vec3 const& p)
    {
        float const dx = p.x - apex.x;
        float const dy = p.y - apex.y;
        float const d2 = dx * dx + dy * dy;
        if (d2 > r * r)
            return false;
        if (d2 <= 1e-6f)
            return true;
        float const off = std::fabs(Geo::WrapPi(std::atan2(dy, dx) - facing));
        return off <= Geo::DegToRad(deg) * 0.5f + 1e-4f;
    }

    // Zul'Gurub G2: the cone floe's outline for the bots' Strict bounds: the apex, then the arc of `r` from one edge
    // to the other in steps of at most kConeFloeArcStepDeg (a polygon inside the true cone).
    constexpr float kConeFloeArcStepDeg = 6.f;

    inline std::vector<Geo::Vec3> ConeFloeOutline(Geo::Vec3 const& apex, float facing, float r, float deg)
    {
        std::vector<Geo::Vec3> out{ apex };
        std::uint32_t const steps = std::max<std::uint32_t>(1u,
            static_cast<std::uint32_t>(std::ceil(deg / kConeFloeArcStepDeg)));
        float const half = Geo::DegToRad(deg) * 0.5f;
        for (std::uint32_t i = 0; i <= steps; ++i)
        {
            float const a = facing - half + 2.f * half * static_cast<float>(i) / static_cast<float>(steps);
            out.push_back({ apex.x + r * std::cos(a), apex.y + r * std::sin(a), apex.z });
        }
        return out;
    }

    // Is `p` on any floe (the plane)?
    inline bool OnAnyFloe(std::vector<Geo::Vec3> const& centers, float r, Geo::Vec3 const& p)
    {
        for (Geo::Vec3 const& c : centers)
        {
            float const dx = p.x - c.x;
            float const dy = p.y - c.y;
            if (dx * dx + dy * dy <= r * r)
                return true;
        }
        return false;
    }

    // `cast ... twin=1`: the second head stands this far to the selected unit's left.
    constexpr float kTwinApartYd = 4.f;

    // ---- Gnomeregan shapes: the grammar's pure halves (WP-G1; MechanicDrill.h "Gnomeregan shapes") ----------------

    // pick=marked:<n>: n from 1 to kMaxMark; nullopt for anything else (plain `marked` is PickRule::Marked).
    inline std::optional<std::uint32_t> ParseMarkedPick(std::string_view value)
    {
        constexpr std::string_view head = "marked:";
        if (value.substr(0, head.size()) != head)
            return std::nullopt;
        std::optional<std::uint32_t> const n = DigitsNumber(value.substr(head.size()));
        if (!n || !*n || *n > kMaxMark)
            return std::nullopt;
        return n;
    }

    // `lights <angle> <ms> [n=1] [len=30] [speed=12] [dir=1] [start=<deg>|pick=any] [lit=0] [reverse=0] [stop=2000]
    // [faster=0] [latch=3000] [ahead=3000] [step=500] tag=<n>` (the Alert System's searchlights, MA1-MA4, and the
    // hard mode's MT23; KT-G's TurningLights as a drill): n cones of `angle` degrees and `len` yd on the selected unit,
    // 360 / n apart, light 0 at start= degrees from the run's facing (pick=any: at a random member; neither: a random
    // bearing), turning `speed` degrees a second (dir=1 counterclockwise, -1 clockwise). Dark for `lit` ms (they hold
    // still and judge nobody), then every kLightsTickMs each alive member inside a light (2D, InLightCone) is Spotted
    // once per `latch` ms, shared by every light: a Hit failure `Zone/<tag>`, and the speed grows by `faster` percent
    // (no cap but kLightsMaxDegPerSec). From `lit`, every `reverse` ms the lights turn the other way after a `stop` ms
    // halt (MA4). Every `step` ms each light's floor over the next `ahead` ms (LightsClock::Swept, KT-G's look ahead)
    // registers as a lasting cone on the unit's spot that lives `step` ms plus kLightsOverlapMs past its warning (no
    // damage, contacts reported under tag + 1), so the bots see the swept floor with no gap between two steps.
    // Uldaman WP-G1 (Olaf's Guard, LD4; KT-U TurningLights::TurnTo): `turn=<every>:<ms>` turns in steps instead:
    // from `lit`, every `every` ms the light turns in `ms` toward the most players (MostPlayersBearing round the apex,
    // at the tick the turn starts) and holds there (speed= is not read; not with reverse= or faster=);
    // `src=<ahead>:<left>` stands the apex that far along and left of the run's facing from the selected unit.
    // Blackfathom Deeps G1 (Ghamoo-ra's Spout, F24, F25): `lights 0 <ms> width=<yd> [lethal=1] [orbit=<in>:<out>]`
    // is a line light, `len` long and `width` wide from the apex (InLightLine); its floor each step is the line now,
    // the line at the end of the look ahead and the sector between them (LineLightFloorOf), registered as two lasting
    // lines and a lasting cone; lethal=1 marks them Lethal() and orbit= gives them the strict orbit band round the
    // selected unit. Not with turn=.
    constexpr std::uint32_t kLightsTickMs = 250;
    constexpr std::uint32_t kLightsWarnMs = 250;        // each step's cone: warned this long, then lasting
    constexpr std::uint32_t kLightsOverlapMs = 250;     // ... and this long past the next step's arming
    constexpr std::uint32_t kLightsMaxCount = 4;
    constexpr float kLightsMaxDegPerSec = 180.f;

    struct LightsStep
    {
        float angleDeg = 30.f;
        std::uint32_t ms = 0;
        std::uint32_t count = 1;
        float lengthYd = 30.f;
        float degPerSec = 12.f;
        int direction = 1;                  // +1 counterclockwise, -1 clockwise
        std::optional<float> startDeg;      // from the run's facing
        bool pickMember = false;            // pick=any: light 0 starts at a random member
        std::uint32_t litMs = 0;
        std::uint32_t reverseMs = 0;        // 0: never reverses
        std::uint32_t stopMs = 2000;
        float fasterPct = 0.f;
        std::uint32_t latchMs = 3000;
        std::uint32_t aheadMs = 3000;
        std::uint32_t stepMs = 500;
        std::uint32_t ledgerTag = 0;        // Spotted; the swept floor's contacts are ledgerTag + 1
        std::uint32_t turnEveryMs = 0;      // turn=<every>:<ms> (Uldaman WP-G1): 0 turns continuously
        std::uint32_t turnMs = 0;
        float srcAhead = 0.f;               // src=<ahead>:<left>: the apex off the selected unit (the run's facing)
        float srcLeft = 0.f;
        // Blackfathom Deeps G1 (§3.9 rows 2 and 3; F24, F25): `lights 0 <ms> width=<yd>` is a line light (KT-BFD's
        // TurningLightsSpec::widthYd as a drill), `lethal=1` marks its swept floor Lethal() (§7 #24 A) and
        // `orbit=<inner>:<outer>` gives that floor the strict orbit band round the selected unit (BM-B1's Donut).
        float widthYd = 0.f;                // 0: a cone light of angleDeg
        bool lethal = false;
        float orbitInner = 0.f;             // orbitOuter 0: no band
        float orbitOuter = 0.f;
    };

    constexpr float kLightsMaxWidthYd = 12.f;

    constexpr std::uint32_t kLightsMinTurnMs = 1000;    // a step turn of up to 180 degrees stays within the speed cap
    constexpr float kLightsMaxSrcYd = 30.f;

    // The step's swept-floor cones: warned kLightsWarnMs, then lasting this long (so step k's cone is hot until step
    // k + 1's is armed, plus kLightsOverlapMs).
    constexpr std::uint32_t LightsPersistMs(std::uint32_t stepMs)
    {
        return stepMs + kLightsOverlapMs;
    }

    inline std::optional<LightsStep> ParseLights(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "lights" || !OnlyKeys(t, { "n", "len", "speed", "dir", "start", "pick", "lit",
            "reverse", "stop", "faster", "latch", "ahead", "step", "tag", "turn", "src", "width", "lethal", "orbit" }))
            return std::nullopt;
        LightsStep l;
        std::optional<float> const angle = Number(t[1]);
        std::optional<std::uint32_t> const ms = DigitsNumber(t[2]);
        // Blackfathom Deeps G1: a line light (width=) takes the angle 0 (unused); a cone light 0-180 as before.
        if (std::optional<std::string_view> const v = Value(line, "width"))
        {
            std::optional<float> const w = Number(*v);
            if (!w || *w <= 0.f || *w > kLightsMaxWidthYd || !angle || *angle != 0.f)
                return std::nullopt;
            l.widthYd = *w;
        }
        if (!angle || (l.widthYd <= 0.f && (*angle <= 0.f || *angle > 180.f)) || !ms || *ms > kMaxWalkMs)
            return std::nullopt;
        if (std::optional<std::string_view> const v = Value(line, "lethal"))
        {
            if (*v != "0" && *v != "1")
                return std::nullopt;
            l.lethal = *v == "1";
        }
        if (std::optional<std::string_view> const v = Value(line, "orbit"))
        {
            std::size_t const colon = v->find(':');
            std::optional<float> const inner = colon == std::string_view::npos ? std::nullopt
                : Number(v->substr(0, colon));
            std::optional<float> const outer = colon == std::string_view::npos ? std::nullopt
                : Number(v->substr(colon + 1));
            if (!inner || !outer || *outer <= *inner || *outer > 60.f)
                return std::nullopt;
            l.orbitInner = *inner;
            l.orbitOuter = *outer;
        }
        l.angleDeg = *angle;
        l.ms = *ms;
        for (auto [key, field] : { std::pair<std::string_view, std::uint32_t*>{ "n", &l.count }, { "lit", &l.litMs },
            { "reverse", &l.reverseMs }, { "stop", &l.stopMs }, { "latch", &l.latchMs }, { "ahead", &l.aheadMs },
            { "step", &l.stepMs }, { "tag", &l.ledgerTag } })
            if (std::optional<std::string_view> const v = Value(line, key))
            {
                std::optional<std::uint32_t> const n = DigitsNumber(*v);
                if (!n)
                    return std::nullopt;
                *field = *n;
            }
        for (auto [key, field] : { std::pair<std::string_view, float*>{ "len", &l.lengthYd },
            { "speed", &l.degPerSec }, { "faster", &l.fasterPct } })
            if (std::optional<std::string_view> const v = Value(line, key))
            {
                std::optional<float> const n = Number(*v);
                if (!n)
                    return std::nullopt;
                *field = *n;
            }
        if (std::optional<std::string_view> const v = Value(line, "dir"))
        {
            if (*v != "1" && *v != "-1")
                return std::nullopt;
            l.direction = *v == "1" ? 1 : -1;
        }
        if (std::optional<std::string_view> const v = Value(line, "start"))
        {
            l.startDeg = SignedNumber(*v);
            if (!l.startDeg || std::fabs(*l.startDeg) > 360.f)
                return std::nullopt;
        }
        if (std::optional<std::string_view> const v = Value(line, "pick"))
        {
            if (*v != "any" || l.startDeg)
                return std::nullopt;
            l.pickMember = true;
        }
        // turn=<every>:<ms> and src=<ahead>:<left> (Uldaman WP-G1)
        auto const pair = [](std::string_view v) -> std::optional<std::pair<float, float>>
        {
            std::size_t const colon = v.find(':');
            if (colon == std::string_view::npos)
                return std::nullopt;
            std::optional<float> const a = SignedNumber(v.substr(0, colon));
            std::optional<float> const b = SignedNumber(v.substr(colon + 1));
            if (!a || !b)
                return std::nullopt;
            return std::pair<float, float>{ *a, *b };
        };
        if (std::optional<std::string_view> const v = Value(line, "turn"))
        {
            std::size_t const colon = v->find(':');
            std::optional<std::uint32_t> const every = colon == std::string_view::npos ? std::nullopt
                : DigitsNumber(v->substr(0, colon));
            std::optional<std::uint32_t> const ms = colon == std::string_view::npos ? std::nullopt
                : DigitsNumber(v->substr(colon + 1));
            if (!every || !ms || *ms < kLightsMinTurnMs || *every < *ms + kLightsTickMs || *ms % kLightsTickMs != 0
                || *every % kLightsTickMs != 0 || l.reverseMs || l.fasterPct > 0.f || l.widthYd > 0.f)
                return std::nullopt;
            l.turnEveryMs = *every;
            l.turnMs = *ms;
        }
        if (std::optional<std::string_view> const v = Value(line, "src"))
        {
            std::optional<std::pair<float, float>> const src = pair(*v);
            if (!src || std::fabs(src->first) > kLightsMaxSrcYd || std::fabs(src->second) > kLightsMaxSrcYd)
                return std::nullopt;
            l.srcAhead = src->first;
            l.srcLeft = src->second;
        }
        bool const ok = l.count >= 1 && l.count <= kLightsMaxCount && l.lengthYd > 0.f && l.lengthYd <= 60.f
            && l.degPerSec > 0.f && l.degPerSec <= kLightsMaxDegPerSec && l.fasterPct >= 0.f && l.fasterPct <= 50.f
            && l.litMs < l.ms && l.stopMs <= 5000 && l.stopMs % kLightsTickMs == 0
            && (!l.reverseMs || (l.reverseMs >= l.stopMs + 1000 && l.reverseMs % kLightsTickMs == 0))
            && l.latchMs >= 500 && l.aheadMs <= 10000 && l.stepMs >= kLightsTickMs && l.stepMs <= 2000
            && l.stepMs % kLightsTickMs == 0 && l.ms >= l.stepMs && l.litMs % kLightsTickMs == 0 && l.ledgerTag >= 1;
        if (!ok)
            return std::nullopt;
        return l;
    }

    // A sector of the floor round the lights' apex: `bearing` its middle (radians), `angleDeg` its width (360: all).
    struct LightSector
    {
        float bearing = 0.f;
        float angleDeg = 0.f;
    };

    // The lights' clock (KT-G LightClock's drill twin): light 0's bearing, the turn rate and direction, a hold (the
    // dark start, a reversal's stop) that runs down before any turn.
    class LightsClock
    {
    public:
        LightsClock(float startBearing = 0.f, float degPerSec = 12.f, int direction = 1, std::uint32_t holdMs = 0)
            : _bearing(Geo::WrapPi(startBearing)), _degPerSec(degPerSec), _direction(direction < 0 ? -1 : 1),
            _holdMs(holdMs)
        {
        }

        float Bearing() const { return _bearing; }
        float DegPerSec() const { return _degPerSec; }
        int Direction() const { return _direction; }
        std::uint32_t HoldMs() const { return _holdMs; }

        // Light i of n: 360 / n degrees on from light 0.
        float BearingOf(std::uint32_t i, std::uint32_t n) const
        {
            return Geo::WrapPi(_bearing + Geo::kTwoPi * static_cast<float>(i) / static_cast<float>(n ? n : 1));
        }

        // The hold runs down first; the rest of `ms` turns (a step turn only to its end, then it holds there).
        void Advance(std::uint32_t ms)
        {
            std::uint32_t const held = std::min(_holdMs, ms);
            _holdMs -= held;
            std::uint32_t turning = ms - held;
            if (_stepped)
            {
                if (!_turnLeftMs)
                    return;
                turning = std::min(turning, _turnLeftMs);
                _turnLeftMs -= turning;
                if (!_turnLeftMs)
                {
                    _bearing = _target;
                    _degPerSec = 0.f;
                    return;
                }
            }
            _bearing = Geo::WrapPi(_bearing + static_cast<float>(_direction) * Geo::DegToRad(_degPerSec)
                * static_cast<float>(turning) / 1000.f);
        }

        // KT-U TurningLights::TurnTo (Uldaman WP-G1, Olaf's Guard): turn light 0 the short way to `bearing` over
        // `ms` (after any hold), then hold still; the clock stays in step mode from here on.
        void TurnTo(float bearing, std::uint32_t ms)
        {
            _stepped = true;
            _target = Geo::WrapPi(bearing);
            float const delta = Geo::WrapPi(_target - _bearing);
            _direction = delta < 0.f ? -1 : 1;
            if (!ms)
            {
                _bearing = _target;
                _degPerSec = 0.f;
                _turnLeftMs = 0;
                return;
            }
            _degPerSec = Geo::RadToDeg(std::fabs(delta)) * 1000.f / static_cast<float>(ms);
            _turnLeftMs = ms;
        }

        bool Stepped() const { return _stepped; }
        std::uint32_t TurnLeftMs() const { return _turnLeftMs; }

        // MA4: the other way, after a stop (a longer hold already running is kept).
        void Reverse(std::uint32_t stopMs)
        {
            _direction = -_direction;
            _holdMs = std::max(_holdMs, stopMs);
        }

        void SetSpeed(float degPerSec)
        {
            _degPerSec = std::clamp(degPerSec, 0.f, kLightsMaxDegPerSec);
        }

        // The floor light i of n covers over the next `aheadMs` (the hold first, then the current direction): one
        // sector of the light's width plus the turn, a full circle past 360 degrees.
        LightSector Swept(std::uint32_t i, std::uint32_t n, float angleDeg, std::uint32_t aheadMs) const
        {
            std::uint32_t turning = aheadMs > _holdMs ? aheadMs - _holdMs : 0;
            if (_stepped)
                turning = std::min(turning, _turnLeftMs);   // a step turn ends where it was aimed
            float const turnDeg = _degPerSec * static_cast<float>(turning) / 1000.f;
            LightSector s;
            s.angleDeg = std::min(360.f, angleDeg + turnDeg);
            s.bearing = Geo::WrapPi(BearingOf(i, n) + static_cast<float>(_direction) * Geo::DegToRad(turnDeg) / 2.f);
            return s;
        }

    private:
        float _bearing = 0.f;
        float _degPerSec = 12.f;
        int _direction = 1;
        std::uint32_t _holdMs = 0;
        bool _stepped = false;          // TurnTo: step turns (Uldaman WP-G1)
        float _target = 0.f;
        std::uint32_t _turnLeftMs = 0;
    };

    // Is p in the light (2D): within `lengthYd` of the apex and inside `angleDeg` round `bearing`? The apex itself is.
    inline bool InLightCone(Geo::Vec3 const& apex, float bearing, float angleDeg, float lengthYd, Geo::Vec3 const& p)
    {
        float const dx = p.x - apex.x;
        float const dy = p.y - apex.y;
        float const d2 = dx * dx + dy * dy;
        if (d2 > lengthYd * lengthYd)
            return false;
        if (d2 < 0.01f || angleDeg >= 360.f)
            return true;
        return std::fabs(Geo::WrapPi(std::atan2(dy, dx) - bearing)) <= Geo::DegToRad(angleDeg) * 0.5f;
    }

    // Blackfathom Deeps G1 (§3.9 row 2, F24; the drill twin of KT-BFD's InLineLight in MDB Kit/DungeonKitLightLogic.h):
    // is p in a line light (2D), `lengthYd` from the apex along `bearing` and `widthYd` across?
    inline bool InLightLine(Geo::Vec3 const& apex, float bearing, float lengthYd, float widthYd, Geo::Vec3 const& p)
    {
        float const dx = p.x - apex.x;
        float const dy = p.y - apex.y;
        float const along = dx * std::cos(bearing) + dy * std::sin(bearing);
        float const across = -dx * std::sin(bearing) + dy * std::cos(bearing);
        return along >= 0.f && along <= lengthYd && std::fabs(across) <= widthYd * 0.5f;
    }

    // A line light's swept floor over the look ahead (KT-BFD's LineSweptZones as a drill): the line where it stands
    // and where it will stand (both `widthYd` wide), and, when it turns at all, the sector between them reaching the
    // line's far corners (hypot(length, width / 2)). Together they cover every point the line passes over: inside
    // the arc a point is on the line once it bears on it, outside the arc the nearest bearing is an end line's.
    struct LineLightFloor
    {
        float startBearing = 0.f;
        float endBearing = 0.f;
        bool sector = false;            // false: the light holds still over the look ahead (only the line)
        float sectorBearing = 0.f;
        float sectorDeg = 0.f;
        float sectorYd = 0.f;
    };

    // `swept` is LightsClock::Swept(i, n, 0, ahead) of the light: its middle and its turn (angleDeg 0 for a line).
    inline LineLightFloor LineLightFloorOf(LightSector const& swept, float lengthYd, float widthYd)
    {
        LineLightFloor f;
        float const half = Geo::DegToRad(std::min(360.f, swept.angleDeg)) * 0.5f;
        f.startBearing = Geo::WrapPi(swept.bearing - half);
        f.endBearing = Geo::WrapPi(swept.bearing + half);
        f.sector = swept.angleDeg > 0.05f;
        f.sectorBearing = swept.bearing;
        f.sectorDeg = std::min(360.f, swept.angleDeg);
        f.sectorYd = std::hypot(lengthYd, widthYd * 0.5f);
        return f;
    }

    // Is p on the swept floor (the union LineLightFloorOf registers)?
    inline bool OnLineLightFloor(Geo::Vec3 const& apex, LineLightFloor const& f, float lengthYd, float widthYd,
        Geo::Vec3 const& p)
    {
        return InLightLine(apex, f.startBearing, lengthYd, widthYd, p) || InLightLine(apex, f.endBearing, lengthYd,
            widthYd, p) || (f.sector && InLightCone(apex, f.sectorBearing, f.sectorDeg, f.sectorYd, p));
    }

    // Olaf's Guard (Uldaman WP-G1, LD4 "turns toward the most players"; the drill twin of KT-U's BestCover in MDB
    // Kit/DungeonKitLightLogic.h, change both together): the bearing from `apex` whose cone of `angleDeg` and
    // `lengthYd` covers the most of `points` (InLightCone). Candidates: each point in reach's own bearing and the two
    // that put it just inside either edge; ties go to the smallest turn from `current`; nobody in reach: `current`.
    inline float MostPlayersBearing(Geo::Vec3 const& apex, std::vector<Geo::Vec3> const& points, float angleDeg,
        float lengthYd, float current)
    {
        float best = Geo::WrapPi(current);
        std::size_t bestCount = 0;
        float bestTurn = 0.f;
        float const half = Geo::DegToRad(std::max(0.f, angleDeg)) * 0.5f * 0.999f;     // just inside the edge
        auto const consider = [&](float bearing)
        {
            bearing = Geo::WrapPi(bearing);
            std::size_t count = 0;
            for (Geo::Vec3 const& p : points)
                if (InLightCone(apex, bearing, angleDeg, lengthYd, p))
                    ++count;
            float const turn = std::fabs(Geo::WrapPi(bearing - current));
            if (count > bestCount || (count == bestCount && count > 0 && turn < bestTurn))
            {
                best = bearing;
                bestCount = count;
                bestTurn = turn;
            }
        };
        for (Geo::Vec3 const& p : points)
        {
            float const dx = p.x - apex.x;
            float const dy = p.y - apex.y;
            float const d2 = dx * dx + dy * dy;
            if (d2 > lengthYd * lengthYd || d2 < 0.0001f)
                continue;
            float const b = std::atan2(dy, dx);
            consider(b);
            consider(b + half);
            consider(b - half);
        }
        return best;
    }

    // A step turn is due at `elapsed` (on the tick grid): at `litMs`, then every `everyMs`.
    constexpr bool LightsTurnDue(std::uint32_t elapsed, std::uint32_t litMs, std::uint32_t everyMs)
    {
        return everyMs && elapsed >= litMs && (elapsed - litMs) % everyMs == 0;
    }

    // A reversal is due at `elapsed` (ms since the step's start, on the tick grid): every `reverseMs` once lit.
    constexpr bool LightsReverseDue(std::uint32_t elapsed, std::uint32_t litMs, std::uint32_t reverseMs)
    {
        return reverseMs && elapsed > litMs && (elapsed - litMs) % reverseMs == 0;
    }

    // MA2: +`pct` percent per Spotted, kLightsMaxDegPerSec at most.
    inline float LightsFaster(float degPerSec, float pct)
    {
        return std::min(kLightsMaxDegPerSec, degPerSec * (1.f + pct / 100.f));
    }

    // `movecost <above> <ms> [band=11:12|0]` (Electrocutioner's Static, EL6 heroic, §7 #12 A; BM-G's MoveCostEntry and
    // RangeBandEntry): for `ms` the encounter's descriptor carries "more than `above` Marked (drill) stacks: no
    // optional move" and the ranged band round the owner (band=0: none); both come off at the end. BM-G's own
    // `describe move-cost` preset (4 stacks, 11-12 yd) is the same rule for a whole program; this step scopes it to
    // one row, so the other rows' Marked carriers (the dose) and ranged bots are not touched.
    struct MoveCostStep
    {
        std::uint32_t above = 4;
        std::uint32_t ms = 0;
        bool band = true;
        float bandMinYd = 11.f;
        float bandMaxYd = 12.f;
    };

    inline std::optional<MoveCostStep> ParseMoveCost(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "movecost" || !OnlyKeys(t, { "band" }))
            return std::nullopt;
        MoveCostStep m;
        std::optional<std::uint32_t> const above = DigitsNumber(t[1]);
        std::optional<std::uint32_t> const ms = DigitsNumber(t[2]);
        if (!above || *above >= kMaxMark || !ms || !*ms || *ms > kMaxWalkMs)
            return std::nullopt;
        m.above = *above;
        m.ms = *ms;
        if (std::optional<std::string_view> const v = Value(line, "band"))
        {
            if (*v == "0")
                m.band = false;
            else
            {
                std::size_t const colon = v->find(':');
                std::optional<float> const lo = colon == std::string_view::npos ? std::nullopt
                    : Number(v->substr(0, colon));
                std::optional<float> const hi = colon == std::string_view::npos ? std::nullopt
                    : Number(v->substr(colon + 1));
                if (!lo || !hi || *lo <= 0.f || *hi <= *lo || *hi > 40.f)
                    return std::nullopt;
                m.bandMinYd = *lo;
                m.bandMaxYd = *hi;
            }
        }
        return m;
    }

    // `saturated <tick> <ms> tag=<n>` (Viscous Fallout VF5, §7 #38 b: Saturated is judged on armed pools only): every
    // `tick` ms for `ms`, the selected unit standing inside an armed lasting point circle of the owner (a pool past its
    // warning) is an OffSpot failure `Zone/<tag>` on its victim, the tank that should have dragged it out (L47).
    struct SaturatedStep
    {
        std::uint32_t tickMs = 1000;
        std::uint32_t ms = 0;
        std::uint32_t ledgerTag = 0;
    };

    inline std::optional<SaturatedStep> ParseSaturated(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "saturated" || !OnlyKeys(t, { "tag" }))
            return std::nullopt;
        std::optional<std::uint32_t> const tick = DigitsNumber(t[1]);
        std::optional<std::uint32_t> const ms = DigitsNumber(t[2]);
        std::optional<std::uint32_t> const tag = StepTag(line);
        if (!tick || *tick < kMinLeashTickMs || !ms || *ms < *tick || *ms > kMaxWalkMs || !tag || !*tag)
            return std::nullopt;
        SaturatedStep s;
        s.tickMs = *tick;
        s.ms = *ms;
        s.ledgerTag = *tag;
        return s;
    }

    // Is p inside an armed pool: a circle of `radius` round `center` whose warning ended (now >= armedAt)?
    constexpr bool InArmedPool(float distYd, float radius, std::uint64_t nowMs, std::uint64_t armedAtMs)
    {
        return nowMs >= armedAtMs && distYd <= radius;
    }

    // ---- Dire Maul North (WP G1-N, §3.9 rows 12 and 14; F60, F61, F62b): the chase under controls ----------------
    // `stalk ... honor=1`: the step a stalking stand-in takes under a player's controls. None while stunned or rooted;
    // a slow (the strongest player MOD_DECREASE_SPEED amount, negative percent) cuts it, never below 0.
    inline float ControlledStepYd(float stepYd, bool stunned, bool rooted, float slowPct)
    {
        if (stunned || rooted || stepYd <= 0.f)
            return 0.f;
        float const keep = 1.f + std::min(0.f, slowPct) / 100.f;
        return stepYd * std::clamp(keep, 0.f, 1.f);
    }

    // `controls <ms> [kinds=slow,root,stun,knockback,taunt] [protect=8] [gap=1500] [tick=250]` (plan keys stripped;
    // no tag: `.mech bots`' controls line and the chase's catch tag judge it): for `ms` the encounter's descriptor
    // carries BM-D2's ControlEntry on the selected unit (its kinds at full worth; the mark it protects is Marked
    // (drill), due within `protect` yd of the holder, 0: at any distance; one control per `gap`), the taunt held from
    // the rotations always and the other kinds while fresh (HoldEntry::Controls, FreshOnly), and the drill's own count
    // of the kinds that landed: every `tick` ms a player's control aura new on the unit spends its kinds one step (the
    // first full, the second half, then none: Fengus's Shrug It Off, ControlWorthAfter); a new Marked holder resets the
    // count. Everything comes off at the end. The kind bits are BM-D2's ControlBit (static_assert in
    // MechanicCommand.cpp): slow 1, root 2, stun 4, knockback 8, taunt 16.
    constexpr std::uint8_t kControlsSlow = 1;
    constexpr std::uint8_t kControlsRoot = 2;
    constexpr std::uint8_t kControlsStun = 4;
    constexpr std::uint8_t kControlsKnockback = 8;
    constexpr std::uint8_t kControlsTaunt = 16;
    constexpr std::uint8_t kControlsAll = 31;
    constexpr std::uint32_t kMinControlsTickMs = 100;

    struct ControlsStep
    {
        std::uint32_t ms = 0;
        std::uint8_t kinds = kControlsAll;
        float protectYd = 8.f;
        std::uint32_t gapMs = 1500;
        std::uint32_t tickMs = 250;
    };

    // One kind name of `kinds=` (slow, root, stun, knockback, taunt); 0: not one.
    inline std::uint8_t ControlsKindBit(std::string_view name)
    {
        return name == "slow" ? kControlsSlow : name == "root" ? kControlsRoot : name == "stun" ? kControlsStun
            : name == "knockback" ? kControlsKnockback : name == "taunt" ? kControlsTaunt : 0;
    }

    inline std::optional<ControlsStep> ParseControls(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 2 || t[0] != "controls")
            return std::nullopt;
        // One positional (<ms>): OnlyKeys reads keys from the third token, so pad the second.
        std::vector<std::string_view> keys = t;
        keys.insert(keys.begin() + 2, "ms");
        if (!OnlyKeys(keys, { "kinds", "protect", "gap", "tick" }))
            return std::nullopt;
        std::optional<std::uint32_t> const ms = DigitsNumber(t[1]);
        if (!ms || *ms < 1000 || *ms > kMaxWalkMs)
            return std::nullopt;
        ControlsStep c;
        c.ms = *ms;
        if (std::optional<std::string_view> const v = Value(line, "kinds"))
        {
            c.kinds = 0;
            std::string_view rest = *v;
            while (!rest.empty())
            {
                std::size_t const comma = rest.find(',');
                std::uint8_t const bit = ControlsKindBit(rest.substr(0, comma));
                if (!bit || (c.kinds & bit))
                    return std::nullopt;
                c.kinds = static_cast<std::uint8_t>(c.kinds | bit);
                if (comma == std::string_view::npos)
                    break;
                rest = rest.substr(comma + 1);
                if (rest.empty())
                    return std::nullopt;
            }
        }
        if (std::optional<std::string_view> const v = Value(line, "protect"))
        {
            std::optional<float> const yd = Number(*v);
            if (!yd || *yd < 0.f || *yd > 40.f)
                return std::nullopt;
            c.protectYd = *yd;
        }
        for (auto [key, field] : { std::pair<std::string_view, std::uint32_t*>{ "gap", &c.gapMs },
            { "tick", &c.tickMs } })
            if (std::optional<std::string_view> const v = Value(line, key))
            {
                std::optional<std::uint32_t> const n = DigitsNumber(*v);
                if (!n)
                    return std::nullopt;
                *field = *n;
            }
        if (!c.kinds || c.gapMs < 250 || c.gapMs > 10000 || c.tickMs < kMinControlsTickMs || c.tickMs > c.ms)
            return std::nullopt;
        return c;
    }

    // The worth of a kind after `uses` landings of it in one chase (BM-D2's kControlFull 2, kControlHalf 1,
    // kControlSpent 0): the first full, the second half, then none.
    constexpr std::uint8_t ControlWorthAfter(std::uint32_t uses)
    {
        return uses == 0 ? 2 : uses == 1 ? 1 : 0;
    }

    // ---- repeat= and every= on a drill step (Scarlet Monastery G2: the runner used to drop them) -------------------
    // `.mech test` reads `repeat=` (1, at most kMaxStepRepeat) and `every=` (1000 ms) and registers the repeats every
    // `every` ms, each one tag higher. A drill step does the same but keeps its tag: a drill's ledger tag names its
    // mechanic (`pass-eggs`: 40 eggs on tag 60, DrillPresets::kPassEggTag, which the `pass` descriptor counts).
    // Before this the runner (RunDrillWith) parsed and dropped both, so `pass-eggs` laid one egg per cycle.

    constexpr std::uint32_t kMaxStepRepeat = 50;            // MechanicCommand.cpp kMaxRepeat
    constexpr std::uint32_t kDefaultStepEveryMs = 1000;

    // The start offsets (ms after the step's own start) of a step's repeats: 0, every, 2 * every, ...; `repeat`
    // clamped to 1 .. kMaxStepRepeat.
    inline std::vector<std::uint32_t> RepeatOffsets(std::uint32_t repeat, std::uint32_t everyMs)
    {
        std::uint32_t const n = std::clamp<std::uint32_t>(repeat, 1u, kMaxStepRepeat);
        std::vector<std::uint32_t> out;
        out.reserve(n);
        for (std::uint32_t k = 0; k < n; ++k)
            out.push_back(k * everyMs);
        return out;
    }

    // A step line's repeats as the `.mech test` parser reads them (repeat= whole, default 1, clamped; every= ms,
    // default kDefaultStepEveryMs, never below 0): the offsets the runner schedules.
    inline std::vector<std::uint32_t> StepRepeatOffsets(std::string_view line)
    {
        std::uint32_t repeat = 1;
        std::uint32_t every = kDefaultStepEveryMs;
        if (std::optional<std::string_view> const v = Value(line, "repeat"))
            if (std::optional<float> const n = Number(*v))
                repeat = *n < 1.f ? 1u : static_cast<std::uint32_t>(std::min(*n, static_cast<float>(kMaxStepRepeat)));
        if (std::optional<std::string_view> const v = Value(line, "every"))
            if (std::optional<float> const n = Number(*v))
                every = *n < 0.f ? 0u : static_cast<std::uint32_t>(*n);
        return RepeatOffsets(repeat, every);
    }

    // ---- the phased bot: the drill-only step `dream` (Wailing Caverns build G1-A, HANDOFF §3.9 row 1) ------------
    // `dream <places> <ms> aura=<spell> tag=<n> [at=<ahead>:<left>] [r=3] [humans=3000] [limit=20000] [job=<yd>
    // jobtag=<n>] [jobat=0] [jobr=2.5] [dwell=1000] [wound=0] [mark=1]` (plan keys stripped): a portal of `r` yd opens
    // at=<ahead>:<left> from the selected unit (the run frame: ahead along the run's facing) for <ms>, drawn as a Soak
    // in the waking world. Humans (no bot session) take a place by standing in it from the start; after humans= ms the
    // portal names the bots by PortalBotOrder (role order, never the tank, the stand-in's victim, the only awake
    // healer or a dreamer) and they walk in. A taker gets <spell> (a SPELL_AURA_PHASE aura: the runner checks it; its
    // duration is set to limit= plus the slack, so a dropped schedule still wakes it), Marked (drill) 1 with mark=1
    // (the dream shapes' `pick=marked`) and, with wound=<pct>, its health cut to that percent (a lure for the
    // healers). With job=<yd> its dream object opens jobat= ms after the entry, job= yd from the portal at a random
    // bearing: a one-seat Soak only it may take (PhaseMask of the aura's phase, the aura as its eligibility, tag=
    // jobtag) held dwell= ms within jobr= yd wakes it (the job); limit= ms after the entry the timer wakes it, a
    // failure under jobtag when it had a job. `dream all 0 ...` puts every alive scope member in at once (the tank
    // too; no portal, no at=, r= or humans=). Judges (fixed tags, any drill): a named bot not through when the portal
    // closes (tag=), a bot the rule forbids that took a place anyway (kDreamTagWrongTaker), a dreamer that was in
    // combat with the stand-in at its entry and is no longer (kDreamTagCombatLost on a dungeon map, else
    // kDreamTagCombatLostOpenWorld), and the cast watch (MechanicDrillSpells.cpp): a scope bot's cast check at a unit
    // in another phase (kDreamTagCrossPick for a helpful spell at a member, kDreamTagStaleCast for a harmful one).
    // Each judge posts once per player per step. Everyone still dreaming at the step's end wakes without a failure.

    constexpr std::uint32_t kMaxDreamPlaces = 10;
    constexpr std::uint32_t kMinDreamWindowMs = 1000;
    constexpr std::uint32_t kMaxDreamWindowMs = 60000;
    constexpr std::uint32_t kMinDreamLimitMs = 1000;
    constexpr std::uint32_t kMaxDreamLimitMs = 120000;
    constexpr std::uint32_t kDefaultDreamLimitMs = 20000;
    constexpr float kMaxDreamJobYd = 40.f;
    constexpr std::uint32_t kMaxDreamDwellMs = 10000;
    constexpr std::uint32_t kDreamTickMs = 250;         // the step's poll (the kit's DwellSoaks poll too)
    constexpr std::uint32_t kDreamAuraSlackMs = 2000;   // the phase aura outlives the limit by this much
    constexpr float kDreamZBandYd = 6.f;                // a place or a dream object counts within this height

    struct DreamStep
    {
        bool all = false;               // `dream all 0`: every alive scope member at once, no portal
        std::uint32_t places = 0;       // 0: no limit (Cobrahn heroic's open door)
        std::uint32_t windowMs = 0;     // how long the portal stays open (0 with all)
        std::uint32_t aura = 0;         // the phase aura
        float ahead = 0.f;              // at=<ahead>:<left>: the portal from the selected unit, in the run frame
        float left = 0.f;
        float radiusYd = kWcPortalYd;
        std::uint32_t humansMs = kWcHumansFirstMs;
        std::uint32_t limitMs = kDefaultDreamLimitMs;
        float jobYd = 0.f;              // 0: no dream object (the timer is the planned wake, never a failure)
        std::uint32_t jobAtMs = 0;
        float jobReachYd = kWcJobReachYd;
        std::uint32_t dwellMs = kWcJobDwellMs;
        std::uint32_t woundPct = 0;
        std::uint32_t mark = 1;         // Marked (drill) stacks on a dreamer while it dreams (0 or 1)
        std::uint32_t tag = 0;          // the portal's ledger tag
        std::uint32_t jobTag = 0;       // the dream object's (required with job=)
    };

    inline std::optional<DreamStep> ParseDream(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "dream" || !OnlyKeys(t, { "aura", "tag", "at", "r", "humans", "limit", "job",
            "jobtag", "jobat", "jobr", "dwell", "wound", "mark" }))
            return std::nullopt;
        DreamStep d;
        d.all = t[1] == "all";
        if (d.all)
        {
            if (t[2] != "0" || Value(line, "at") || Value(line, "r") || Value(line, "humans"))
                return std::nullopt;
        }
        else
        {
            std::optional<std::uint32_t> const places = DigitsNumber(t[1]);
            std::optional<std::uint32_t> const window = DigitsNumber(t[2]);
            if (!places || *places > kMaxDreamPlaces || !window || *window < kMinDreamWindowMs
                || *window > kMaxDreamWindowMs)
                return std::nullopt;
            d.places = *places;
            d.windowMs = *window;
        }
        auto digits = [&line](std::string_view key, std::uint32_t& field) -> bool
        {
            std::optional<std::string_view> const v = Value(line, key);
            if (!v)
                return true;
            std::optional<std::uint32_t> const n = DigitsNumber(*v);
            if (!n)
                return false;
            field = *n;
            return true;
        };
        auto number = [&line](std::string_view key, float& field) -> bool
        {
            std::optional<std::string_view> const v = Value(line, key);
            if (!v)
                return true;
            std::optional<float> const n = Number(*v);
            if (!n)
                return false;
            field = *n;
            return true;
        };
        if (!digits("aura", d.aura) || !digits("tag", d.tag) || !digits("humans", d.humansMs)
            || !digits("limit", d.limitMs) || !digits("jobtag", d.jobTag) || !digits("jobat", d.jobAtMs)
            || !digits("dwell", d.dwellMs) || !digits("wound", d.woundPct) || !digits("mark", d.mark)
            || !number("r", d.radiusYd) || !number("job", d.jobYd) || !number("jobr", d.jobReachYd))
            return std::nullopt;
        if (std::optional<std::string_view> const v = Value(line, "at"))
        {
            std::size_t const colon = v->find(':');
            if (colon == std::string_view::npos)
                return std::nullopt;
            std::optional<float> const ahead = SignedNumber(v->substr(0, colon));
            std::optional<float> const left = SignedNumber(v->substr(colon + 1));
            if (!ahead || !left || std::fabs(*ahead) > 40.f || std::fabs(*left) > 40.f)
                return std::nullopt;
            d.ahead = *ahead;
            d.left = *left;
        }
        if (!d.aura || !d.tag || d.mark > 1 || d.woundPct > 99 || d.limitMs < kMinDreamLimitMs
            || d.limitMs > kMaxDreamLimitMs || d.radiusYd < 1.f || d.radiusYd > 10.f
            || (!d.all && d.humansMs >= d.windowMs) || d.jobYd > kMaxDreamJobYd || d.dwellMs > kMaxDreamDwellMs
            || d.jobReachYd < 0.5f || d.jobReachYd > 10.f)
            return std::nullopt;
        // A dream object needs its own tag and must open before the timer; without one, no job key means anything.
        bool const job = d.jobYd > 0.f;
        if (job ? (!d.jobTag || d.jobTag == d.tag || d.jobAtMs + d.dwellMs >= d.limitMs)
            : (Value(line, "jobtag") || Value(line, "jobat") || Value(line, "jobr") || Value(line, "dwell")))
            return std::nullopt;
        return d;
    }

    // How long a dream step runs after its start: the portal's window, then the longest dream that can start in it.
    constexpr std::uint32_t DreamSpanMs(DreamStep const& d)
    {
        return d.windowMs + d.limitMs;
    }

    // The step's polls: one every kDreamTickMs from its start, the last one at DreamSpanMs + one tick (the sweep).
    constexpr std::uint32_t DreamTicks(DreamStep const& d)
    {
        return DreamSpanMs(d) / kDreamTickMs + 2;
    }

    // The portal and the dream objects (Geo::Vec3 in map coordinates). The portal: at=<ahead>:<left> from the selected
    // unit along the run's facing; a dream object: `yd` from the portal at `bearing` (radians, the run's dice).
    inline Geo::Vec3 PortalSpot(Geo::Vec3 const& selected, float facing, DreamStep const& d)
    {
        return Shifted(selected, facing, d.ahead, d.left);
    }

    inline Geo::Vec3 DreamJobSpot(Geo::Vec3 const& portal, float bearing, float yd)
    {
        return { portal.x + yd * std::cos(bearing), portal.y + yd * std::sin(bearing), portal.z };
    }

    // The portal's places left (0 places: no limit).
    constexpr std::uint32_t DreamPlacesLeft(std::uint32_t places, std::uint32_t taken)
    {
        return places == 0 ? kMaxDreamPlaces * 4 : (places > taken ? places - taken : 0u);
    }

    // Is the point within `r` yd (2D) and kDreamZBandYd of the spot?
    inline bool DreamWithin(Geo::Vec3 const& who, Geo::Vec3 const& spot, float r)
    {
        float const dx = who.x - spot.x;
        float const dy = who.y - spot.y;
        return dx * dx + dy * dy <= r * r && std::fabs(who.z - spot.z) <= kDreamZBandYd;
    }

    // The dream object's hold: `held` ms so far, the player inside it at this poll or not.
    constexpr std::uint32_t DwellAfter(std::uint32_t heldMs, bool inside, std::uint32_t tickMs)
    {
        return inside ? heldMs + tickMs : 0u;
    }

    // Why a dreamer stopped dreaming (the step's log), and whether it is the drill's failure (the job's tag).
    enum class DreamWake : std::uint8_t
    {
        Job,            // held its dream object
        Timer,          // the limit ran out
        Died,           // the core drops the aura at death
        Left,           // left the map or the world
        Lost,           // the aura went by other means
        End             // the step's end (everyone left)
    };

    constexpr bool DreamWakeFails(DreamWake why, bool hadJob)
    {
        return why == DreamWake::Timer && hadJob;
    }

    constexpr char const* DreamWakeName(DreamWake why)
    {
        return why == DreamWake::Job ? "job" : why == DreamWake::Timer ? "timer" : why == DreamWake::Died ? "died"
            : why == DreamWake::Left ? "left" : why == DreamWake::Lost ? "lost" : "end";
    }

    // A `dream` step dropped before its last poll (R-1-FW m2). StopProgram, a new program (StartProgram drops the old
    // one's steps), the encounter's end and the owner's despawn all drop the pending polls, and with them the last
    // poll that wakes everyone and ends the cast watch. The runner's DreamRun lives only in its polls (each holds a
    // shared_ptr), so a DreamDropSweep member goes with the last of them and hands what is left (the players still
    // dreaming, the cast watch) to its sweep, once. A step whose last poll ran has nothing left and sweeps nothing.
    // The phase aura's own duration (the limit plus kDreamAuraSlackMs) stays the backstop. The registry destroys
    // dropped polls outside its containers (Registry::CancelScheduled, FinishEncounter): the sweep removes auras.
    struct DreamLeftover
    {
        std::vector<std::uint64_t> dreamers;
        std::uint32_t watch = 0;

        bool Empty() const
        {
            return dreamers.empty() && !watch;
        }
    };

    class DreamDropSweep
    {
    public:
        using Peek = std::function<DreamLeftover()>;
        using Sweep = std::function<void(DreamLeftover const&)>;

        DreamDropSweep() = default;
        DreamDropSweep(DreamDropSweep const&) = delete;
        DreamDropSweep& operator=(DreamDropSweep const&) = delete;

        ~DreamDropSweep()
        {
            Run();
        }

        // `peek` reads the run's leftovers at the drop; `sweep` wakes them. Armed again: the last pair wins.
        void Arm(Peek peek, Sweep sweep)
        {
            _peek = std::move(peek);
            _sweep = std::move(sweep);
        }

        bool Armed() const
        {
            return _peek && _sweep;
        }

        // Sweeps now, once (the destructor then does nothing); nothing when unarmed or nothing is left.
        void Run()
        {
            if (!Armed())
                return;
            Peek const peek = std::move(_peek);
            Sweep const sweep = std::move(_sweep);
            _peek = nullptr;
            _sweep = nullptr;
            DreamLeftover const left = peek();
            if (!left.Empty())
                sweep(left);
        }

    private:
        Peek _peek;
        Sweep _sweep;
    };

    // The portal's bot order: a copy of the kit's (mod-dungeon-bosses Kit/DungeonKitDreamLogic.h PortalBotOrder, KT-WC,
    // rule 77), so the drill names the bots the kit would. Keep the two in step (MDB's kit_dream_test can pin them).
    enum class PortalRole : std::uint8_t
    {
        Ranged,
        Melee,
        Healer,
        Tank
    };

    struct PortalCandidate
    {
        std::uint64_t guid = 0;
        PortalRole role = PortalRole::Ranged;
        bool bot = true;
        bool alive = true;
        bool dreaming = false;
        bool victim = false;        // the stand-in's current victim (the tank, whatever the role provider says)
        float distYd = 0.f;         // to the portal
    };

    // Living, awake healers among the candidates (humans included).
    inline std::uint32_t AwakeHealers(std::vector<PortalCandidate> const& all)
    {
        std::uint32_t n = 0;
        for (PortalCandidate const& c : all)
            if (c.alive && !c.dreaming && c.role == PortalRole::Healer)
                ++n;
        return n;
    }

    // One bot may take a place: alive, awake, a bot, not the tank or the victim, not the only awake healer.
    constexpr bool PortalBotEligible(PortalCandidate const& c, std::uint32_t awakeHealers)
    {
        if (!c.bot || !c.alive || c.dreaming || c.role == PortalRole::Tank || c.victim)
            return false;
        return c.role != PortalRole::Healer || awakeHealers >= 2;
    }

    // The bots the portal names, best first (ranged, melee, a healer; then nearest; then lowest guid), at most
    // `count`. A second healer stays out once one goes: the one left behind is the only awake healer then.
    inline std::vector<std::uint64_t> PortalBotOrder(std::vector<PortalCandidate> const& all, std::uint32_t count)
    {
        std::uint32_t const healers = AwakeHealers(all);
        std::vector<PortalCandidate> pool;
        for (PortalCandidate const& c : all)
            if (PortalBotEligible(c, healers))
                pool.push_back(c);
        std::sort(pool.begin(), pool.end(), [](PortalCandidate const& a, PortalCandidate const& b)
        {
            if (a.role != b.role)
                return a.role < b.role;
            if (a.distYd != b.distYd)
                return a.distYd < b.distYd;
            return a.guid < b.guid;
        });
        std::vector<std::uint64_t> out;
        std::uint32_t healersLeft = healers;
        for (PortalCandidate const& c : pool)
        {
            if (out.size() >= count)
                break;
            if (c.role == PortalRole::Healer)
            {
                if (healersLeft < 2)
                    continue;
                --healersLeft;
            }
            out.push_back(c.guid);
        }
        return out;
    }

    // The cast watch's verdict on one cast check by a scope bot (MechanicDrillSpells.cpp, OnSpellCheckCast): nothing
    // unless the explicit unit target is another unit on the caster's map in no phase of the caster's; then a helpful
    // spell at a scope member is a cross pick (a healer bot picking a dreamer) and a harmful spell a stale cast (a
    // dreamer at the stand-in it cannot see); a helpful spell at a non-member is nobody's business.
    enum class CrossCast : std::uint8_t
    {
        None,
        Pick,
        Stale
    };

    constexpr CrossCast CrossCastOf(bool self, bool sameMap, bool samePhase, bool positive, bool targetIsMember)
    {
        if (self || !sameMap || samePhase)
            return CrossCast::None;
        if (!positive)
            return CrossCast::Stale;
        return targetIsMember ? CrossCast::Pick : CrossCast::None;
    }

    constexpr std::uint32_t CrossCastTag(CrossCast c)
    {
        return c == CrossCast::Pick ? kDreamTagCrossPick : c == CrossCast::Stale ? kDreamTagStaleCast : 0u;
    }

    // The combat judge's tag: a dungeon map gates it; the open world's range check ends it anyway (see the tags).
    constexpr std::uint32_t CombatLostTag(bool dungeon)
    {
        return dungeon ? kDreamTagCombatLost : kDreamTagCombatLostOpenWorld;
    }

    // Did a bot that took a place break the rule (the tank, the victim, the only awake healer before it went in)?
    // Humans take places freely (the kit lets them), and `dream all` puts everyone in on purpose.
    constexpr bool WrongTaker(bool all, PortalCandidate const& c, std::uint32_t awakeHealersBefore)
    {
        if (all || !c.bot)
            return false;
        PortalCandidate awake = c;
        awake.dreaming = false;
        awake.alive = true;
        return !PortalBotEligible(awake, awakeHealersBefore);
    }

    // ---- `clone` (Razorfen Kraul build G1, HANDOFF §3.9 rows 3 and 6; program `razorfen-kraul-shapes`) ------------
    // `clone <entry> <ms> [pick=any|fresh|nontank|tank|same] [look=<spell>] [apart=3] [hp=<n>] [kill=<n>]
    // [grace=3000] [tick=1000] [loose=<n>] tag=<n>` (plan keys stripped): a unit of <entry> appears `apart` yd to the
    // left of a member (picked as the step starts; apart=0: at its feet) for <ms>, at the owner's level.
    // - Body mode (no kill=; Jargba's Stolen Body, row 3): the selected unit's health (hp=: a flat health instead),
    //   sent at the selected unit's victim; the member casts look= on it, triggered (Clone Me! 45204: the member's
    //   look; none: the unit's own display, the fallback); the tanks' TargetEntry by guid at priority 2 and the DPS's
    //   IgnoreEntry (out of their attacker counts). Every `tick` ms from `grace`, each DPS member (role provider)
    //   whose victim (else selection) is the body is an OffSpot under tag=, and with loose= the member the body
    //   attacks when it is no tank is an OffSpot under loose= (a body loose on a non-tank).
    // - Kill mode (kill=<n>; Halmgar's Earthbind Totem, row 6): hp= health (required), passive and rooted where it
    //   appears, the DPS's kill target of priority n; still standing at its end it is a group failure (MissedSoak)
    //   under tag=.
    // Either way the unit joins the run's twins (`anchor=twin[:<k>]`, `cast ... by=twin`); at its end it goes, and the
    // run's last pick is its member again (`pick=same`) and its spot the last point (`at=prev`): the Reclaim Soak on
    // a fallen body. The step itself deals no damage.
    constexpr std::uint32_t kMinCloneMs = 2000;
    constexpr float kMaxCloneApartYd = 10.f;
    constexpr std::uint32_t kMaxCloneKill = 10;         // as kMaxCastKill
    constexpr std::uint32_t kMinCloneTickMs = 250;

    struct CloneStep
    {
        std::uint32_t entry = 0;
        std::uint32_t ms = 0;
        PickRule pick = PickRule::Any;
        bool same = false;              // pick=same: the last pick (a `marker` or `afflict` before it)
        std::uint32_t look = 0;         // the member's triggered cast on the unit (0: none)
        float apart = 3.f;
        std::uint32_t health = 0;       // hp= (0: the selected unit's)
        std::uint32_t kill = 0;         // kill=<n>: kill mode
        std::uint32_t graceMs = 3000;
        std::uint32_t tickMs = 1000;
        std::uint32_t looseTag = 0;
        std::uint32_t ledgerTag = 0;
    };

    inline std::optional<CloneStep> ParseClone(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "clone"
            || !OnlyKeys(t, { "pick", "look", "apart", "hp", "kill", "grace", "tick", "loose", "tag" }))
            return std::nullopt;
        CloneStep c;
        std::optional<std::uint32_t> const entry = DigitsNumber(t[1]);
        std::optional<std::uint32_t> const ms = DigitsNumber(t[2]);
        std::optional<std::uint32_t> const tag = StepTag(line);
        if (!entry || !*entry || !ms || *ms < kMinCloneMs || *ms > kMaxWalkMs || !tag)
            return std::nullopt;
        c.entry = *entry;
        c.ms = *ms;
        c.ledgerTag = *tag;
        if (std::optional<std::string_view> const v = Value(line, "pick"))
        {
            if (*v == "fresh")
                c.pick = PickRule::Fresh;
            else if (*v == "nontank")
                c.pick = PickRule::NonTank;
            else if (*v == "tank")
                c.pick = PickRule::Tank;
            else if (*v == "same")
                c.same = true;
            else if (*v != "any")
                return std::nullopt;
        }
        for (auto [key, field] : { std::pair<std::string_view, std::uint32_t*>{ "look", &c.look },
            { "hp", &c.health }, { "kill", &c.kill }, { "grace", &c.graceMs }, { "tick", &c.tickMs },
            { "loose", &c.looseTag } })
            if (std::optional<std::string_view> const v = Value(line, key))
            {
                std::optional<std::uint32_t> const n = DigitsNumber(*v);
                if (!n || !*n)
                    return std::nullopt;
                *field = *n;
            }
        if (std::optional<std::string_view> const v = Value(line, "apart"))
        {
            std::optional<float> const yd = Number(*v);
            if (!yd || *yd > kMaxCloneApartYd)
                return std::nullopt;
            c.apart = *yd;
        }
        if ((!c.kill && c.graceMs >= c.ms) || c.tickMs < kMinCloneTickMs || c.looseTag == c.ledgerTag)
            return std::nullopt;
        // Kill mode: a flat health, a priority in range, and none of the body's keys.
        if (c.kill && (c.kill > kMaxCloneKill || !c.health || c.look || c.looseTag))
            return std::nullopt;
        return c;
    }

    // Is a clone tick `elapsedMs` into the step judged (body mode)? From the grace on.
    constexpr bool CloneJudged(std::uint32_t elapsedMs, std::uint32_t graceMs)
    {
        return elapsedMs >= graceMs;
    }

    // Body mode: a DPS member whose victim is the body is off its job.
    constexpr bool CloneDpsOnBody(bool dps, bool onBody)
    {
        return dps && onBody;
    }

    // Body mode: the body loose (its victim a member who is no tank). No victim, or a tank: held.
    constexpr bool CloneLoose(bool victimIsMember, bool victimIsTank)
    {
        return victimIsMember && !victimIsTank;
    }

    // Kill mode: the unit still alive at its end is the group's failure.
    constexpr bool CloneTotemFails(bool killMode, bool aliveAtEnd)
    {
        return killMode && aliveAtEnd;
    }

    // `cone ... judge=clear` (F18, Roogug's heroic Belch): the points the runner tests against the owner's lasting
    // hazards: the apex, then rays every kConeSampleDeg from one edge to the other (both edges included), a point every
    // `stepYd` along each, out to `length`. Facing in radians, the angle in degrees; nothing for a degenerate cone.
    constexpr float kConeSampleDeg = 5.f;

    inline std::vector<Geo::Vec3> ConeSamples(Geo::Vec3 const& apex, float facing, float angleDeg, float length,
        float stepYd)
    {
        std::vector<Geo::Vec3> out;
        if (angleDeg <= 0.f || length <= 0.f || stepYd <= 0.f)
            return out;
        out.push_back(apex);
        std::uint32_t const rays = static_cast<std::uint32_t>(std::ceil(angleDeg / kConeSampleDeg));
        std::uint32_t const steps = static_cast<std::uint32_t>(std::ceil(length / stepYd));
        float const half = angleDeg * 0.5f * Geo::kPi / 180.f;
        for (std::uint32_t r = 0; r <= rays; ++r)
        {
            float const a = facing - half + (2.f * half) * static_cast<float>(r) / static_cast<float>(rays);
            for (std::uint32_t k = 1; k <= steps; ++k)
            {
                float const d = length * static_cast<float>(k) / static_cast<float>(steps);
                out.push_back({ apex.x + d * std::cos(a), apex.y + d * std::sin(a), apex.z });
            }
        }
        return out;
    }

    // `cast ... flip=1` (F17): the priority the entry holds for the cast (kick=1: 1, nokick=1: 0), and after the
    // judge the priority it held before (std::nullopt: it was not listed, so it comes off).
    constexpr std::uint8_t FlipPriority(bool kick)
    {
        return kick ? 1 : 0;
    }

    // ---- `knock` (Sunken Temple build BM-ST1, HANDOFF §3.4 and §3.9 row 1; FF 11 row 1, F26) ---------------------
    // `knock <yd> <ms> [n=1] [gap=1500] [at=<ahead>:<left>] [r=0] [bycount=<d1>:<d2>:...] [cluster=5] [speedz=7]
    // [far=<yd>] [alone=1] [tag=<n>]` (plan keys stripped): n knockbacks, the k-th at k x gap ms after the step's start
    // (k = 0 .. n-1; (n-1) x gap <= ms), each throwing the alive scope members (the GM with self=1) straight away from
    // a point: the selected unit's position at that moment, shifted at=<ahead>:<left> along the run's facing. A member
    // farther than r= yd from the point is left alone (r=0: every member). Each throw is <yd> yd (Unit::KnockbackFrom
    // with KnockSpeedXY(yd, speedz)), or with bycount= the d_c of its cluster count c (the members within cluster= yd
    // of it, itself included, counted before anyone moves; c past the list takes the last entry): Dreamscythe's Turn
    // Back is `knock 0 3000 bycount=15:11:7:4:2 cluster=5` (alone 15 yd, five together 2 yd). A member on the point
    // (under kKnockOnPointYd) is thrown along the run's facing turned round (back toward the GM's side). 3.3.5 has no
    // movement force: Gale's four gusts are `knock 5 6000 n=4 gap=1500` (from the boss, every member, 5 yd each).
    // Judges (both need tag=, and tag= needs one of them): far=<yd> posts Zone/<tag> OffSpot at the step's end on
    // every alive scope member farther than far yd (2D) from the point then (Gale: he advances for each player more
    // than 10 yd from him); alone=1 (with bycount=) posts it at each knock on a thrown member whose cluster count is
    // 1 (Turn Back alone). Nothing deals damage and nothing registers: pair it with the step's own `stack` for the
    // shared hit and the green circle. Bots are not steered by it; the drill shows what they do after a throw.

    constexpr std::uint32_t kMaxKnocks = 10;
    constexpr std::uint32_t kMinKnockGapMs = 250;
    constexpr std::uint32_t kMaxKnockByCount = 10;
    constexpr float kMaxKnockYd = 40.f;
    constexpr float kMaxKnockRadiusYd = 100.f;
    constexpr float kDefaultKnockSpeedZ = 7.f;      // the kit's ring push (K/DungeonKitRingLogic.h kRingPushSpeedZ)
    constexpr float kMinKnockSpeedZ = 1.f;
    constexpr float kMaxKnockSpeedZ = 20.f;
    constexpr float kKnockOnPointYd = 0.5f;
    constexpr float kKnockGravity = 19.29110527038574f;     // Movement::gravity (MechanicJump.h kGravity)

    struct KnockStep
    {
        float yd = 0.f;                 // the throw (0 with bycount=)
        std::uint32_t ms = 0;           // the step's length (far= judges at its end)
        std::uint32_t n = 1;
        std::uint32_t gapMs = 1500;
        float ahead = 0.f;              // at=<ahead>:<left>: the point from the selected unit, in the run frame
        float left = 0.f;
        float radiusYd = 0.f;           // 0: every member
        std::vector<float> byCount;     // d_1 (alone), d_2, ...
        float clusterYd = 5.f;
        float speedZ = kDefaultKnockSpeedZ;
        float farYd = 0.f;              // 0: no end judge
        bool alone = false;
        std::uint32_t tag = 0;
    };

    inline std::optional<KnockStep> ParseKnock(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "knock" || !OnlyKeys(t, { "n", "gap", "at", "r", "bycount", "cluster", "speedz",
            "far", "alone", "tag" }))
            return std::nullopt;
        KnockStep k;
        std::optional<float> const yd = Number(t[1]);
        std::optional<std::uint32_t> const ms = DigitsNumber(t[2]);
        if (!yd || *yd > kMaxKnockYd || !ms || !*ms || *ms > kMaxWalkMs)
            return std::nullopt;
        k.yd = *yd;
        k.ms = *ms;
        for (auto [key, field] : { std::pair<std::string_view, std::uint32_t*>{ "n", &k.n }, { "gap", &k.gapMs } })
            if (std::optional<std::string_view> const v = Value(line, key))
            {
                std::optional<std::uint32_t> const n = DigitsNumber(*v);
                if (!n)
                    return std::nullopt;
                *field = *n;
            }
        for (auto [key, field] : { std::pair<std::string_view, float*>{ "r", &k.radiusYd },
            { "cluster", &k.clusterYd }, { "speedz", &k.speedZ }, { "far", &k.farYd } })
            if (std::optional<std::string_view> const v = Value(line, key))
            {
                std::optional<float> const n = Number(*v);
                if (!n)
                    return std::nullopt;
                *field = *n;
            }
        if (std::optional<std::string_view> const v = Value(line, "at"))
        {
            std::size_t const colon = v->find(':');
            if (colon == std::string_view::npos)
                return std::nullopt;
            std::optional<float> const ahead = SignedNumber(v->substr(0, colon));
            std::optional<float> const left = SignedNumber(v->substr(colon + 1));
            if (!ahead || !left || std::fabs(*ahead) > 40.f || std::fabs(*left) > 40.f)
                return std::nullopt;
            k.ahead = *ahead;
            k.left = *left;
        }
        if (std::optional<std::string_view> const v = Value(line, "bycount"))
        {
            std::string_view rest = *v;
            while (true)
            {
                std::size_t const colon = rest.find(':');
                std::optional<float> const d = Number(rest.substr(0, colon));
                if (!d || *d <= 0.f || *d > kMaxKnockYd || k.byCount.size() >= kMaxKnockByCount)
                    return std::nullopt;
                k.byCount.push_back(*d);
                if (colon == std::string_view::npos)
                    break;
                rest = rest.substr(colon + 1);
            }
        }
        if (std::optional<std::string_view> const v = Value(line, "alone"))
        {
            if (*v != "1")
                return std::nullopt;
            k.alone = true;
        }
        if (Value(line, "tag"))
        {
            std::optional<std::uint32_t> const tag = StepTag(line);
            if (!tag)
                return std::nullopt;
            k.tag = *tag;
        }
        bool const sized = !k.byCount.empty();
        // <yd> or bycount=, never both; cluster= and alone= belong to bycount=.
        if (sized ? k.yd != 0.f : k.yd <= 0.f)
            return std::nullopt;
        if (!sized && (Value(line, "cluster") || k.alone))
            return std::nullopt;
        if (k.n < 1 || k.n > kMaxKnocks || (k.n > 1 && (k.gapMs < kMinKnockGapMs || (k.n - 1) * k.gapMs > k.ms)))
            return std::nullopt;
        if (k.radiusYd > kMaxKnockRadiusYd || k.clusterYd <= 0.f || k.clusterYd > 40.f || k.speedZ < kMinKnockSpeedZ
            || k.speedZ > kMaxKnockSpeedZ || k.farYd > kMaxKnockRadiusYd)
            return std::nullopt;
        // A judge needs its tag, a tag needs a judge.
        if ((k.farYd > 0.f || k.alone) != (k.tag != 0))
            return std::nullopt;
        return k;
    }

    // The knocks' offsets (ms after the step's start): 0, gap, ..., (n-1) x gap.
    inline std::vector<std::uint32_t> KnockOffsets(KnockStep const& k)
    {
        std::vector<std::uint32_t> out;
        out.reserve(k.n);
        for (std::uint32_t i = 0; i < k.n; ++i)
            out.push_back(i * k.gapMs);
        return out;
    }

    // The point the members are thrown from: the selected unit shifted at=<ahead>:<left> along the run's facing.
    inline Geo::Vec3 KnockPoint(Geo::Vec3 const& selected, float facing, KnockStep const& k)
    {
        return Shifted(selected, facing, k.ahead, k.left);
    }

    // Is a member `distYd` (2D) from the point thrown? r=0: always.
    constexpr bool KnockReaches(float radiusYd, float distYd)
    {
        return radiusYd <= 0.f || distYd <= radiusYd;
    }

    // The cluster count of points[i]: the points within `clusterYd` (2D) of it, itself included.
    inline std::uint32_t KnockClusterCount(std::vector<Geo::Vec3> const& points, std::size_t i, float clusterYd)
    {
        if (i >= points.size())
            return 0;
        std::uint32_t c = 0;
        for (Geo::Vec3 const& p : points)
            if (Geo::Dist2d(points[i].x, points[i].y, p.x, p.y) <= clusterYd)
                ++c;
        return c;
    }

    // The throw of a member with cluster count `count` (bycount=: d_count, the last entry past the list; else <yd>).
    inline float KnockDistance(KnockStep const& k, std::uint32_t count)
    {
        if (k.byCount.empty())
            return k.yd;
        std::size_t const i = std::clamp<std::size_t>(count, 1, k.byCount.size()) - 1;
        return k.byCount[i];
    }

    // Unit::KnockbackFrom's horizontal speed for a throw of `distance` yd (MotionMaster::MoveKnockbackFrom: distance =
    // 2 x speedXY x speedZ / gravity; the same sum as the kit's PushSpeedXY).
    inline float KnockSpeedXY(float distance, float speedZ)
    {
        return speedZ > 0.f && distance > 0.f ? distance * kKnockGravity / (2.f * speedZ) : 0.f;
    }

    // The source handed to Unit::KnockbackFrom for a member at `member`: the point itself, or, for a member on the
    // point (under kKnockOnPointYd), a spot 1 yd along `facing` from the member (it flies along facing + pi).
    inline Geo::Vec3 KnockSource(Geo::Vec3 const& point, Geo::Vec3 const& member, float facing)
    {
        if (Geo::Dist2d(point.x, point.y, member.x, member.y) >= kKnockOnPointYd)
            return point;
        return { member.x + std::cos(facing), member.y + std::sin(facing), member.z };
    }

    // Where a member at `member` lands on flat open floor: `distance` yd straight away from `source` (the engine stops
    // it at the first collision, MovePositionToFirstCollision).
    inline Geo::Vec3 KnockLanding(Geo::Vec3 const& source, Geo::Vec3 const& member, float distance)
    {
        float const dx = member.x - source.x;
        float const dy = member.y - source.y;
        float const len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.0001f)
            return member;
        return { member.x + dx / len * distance, member.y + dy / len * distance, member.z };
    }

    // far=: a member `distYd` (2D) from the point at the step's end fails past far yd.
    constexpr bool KnockFarFails(float farYd, float distYd)
    {
        return farYd > 0.f && distYd > farYd;
    }

    // alone=1: a thrown member whose cluster count is 1 fails.
    constexpr bool KnockAloneFails(bool alone, std::uint32_t count)
    {
        return alone && count == 1;
    }

    // ---- `flight` (Molten Core build BM-MC1, HANDOFF section 4.4 row 1; F17) --------------------------------------
    // `flight <yd> <ms> [mode=run|throw] [plan=rule|spots|none] [fly=<ms>] [r=60] [break=1] [chain=<yd>] [tag=<n>]`:
    // <ms> after the step's start every alive scope member within r= yd of the selected unit (the GM with self=1) goes
    // <yd> yd straight away from it: `run` along the floor over fly= ms (Magmadar's Panic; default 7 yd a second), a
    // wall ends it; `throw` a knockback (Ragnaros). Until then the bots prepare as plan= says, the choice the HANDOFF
    // section 7 #27 leaves to this drill:
    //   rule    MechanicRef::ClearBehind on an undrawn circle of r= on the unit, from the step's start (A);
    //   spots   Mechanic::Spot on Mechanic::ClearBehindSpots, handed out at the step's start (B);
    //   none    nothing (the baseline).
    // What they fly over is whatever stands there: the row's own lasting circles of the test owner. break=1 ends a run
    // at the first pool it enters (a normal Panic: any damage ends it). chain=<yd> (heroic): a pool crossed bursts and
    // bursts every pool within <yd> of it, on and on. Judge (tag=): one Zone/<tag> OffSpot on each member who met a
    // pool or ended in lava. The log line `Drill flight` gives the members, those who met one, the pools met, the
    // bursts and the lava landings. Nothing deals damage.

    constexpr float kMaxFlightYd = 40.f;
    constexpr float kFlightRunYdPerSec = 7.f;
    constexpr float kDefaultFlightRadiusYd = 60.f;

    enum class FlightPlan : std::uint8_t { Rule, Spots, None };

    struct FlightStep
    {
        float yd = 0.f;
        std::uint32_t ms = 0;                   // the warning
        ClearBehind::Flight mode = ClearBehind::Flight::Run;
        FlightPlan plan = FlightPlan::Rule;
        std::uint32_t flyMs = 0;
        float radiusYd = kDefaultFlightRadiusYd;
        bool breaks = false;
        float chainYd = 0.f;
        std::uint32_t tag = 0;
    };

    inline std::optional<FlightStep> ParseFlight(std::string_view line)
    {
        std::vector<std::string_view> const t = Tokens(line);
        if (t.size() < 3 || t[0] != "flight" || !OnlyKeys(t, { "mode", "plan", "fly", "r", "break", "chain", "tag" }))
            return std::nullopt;
        FlightStep f;
        std::optional<float> const yd = Number(t[1]);
        std::optional<std::uint32_t> const ms = DigitsNumber(t[2]);
        if (!yd || *yd <= 0.f || *yd > kMaxFlightYd || !ms || !*ms || *ms > kMaxWalkMs)
            return std::nullopt;
        f.yd = *yd;
        f.ms = *ms;
        if (std::optional<std::string_view> const v = Value(line, "mode"))
        {
            if (*v != "run" && *v != "throw")
                return std::nullopt;
            f.mode = *v == "run" ? ClearBehind::Flight::Run : ClearBehind::Flight::Throw;
        }
        if (std::optional<std::string_view> const v = Value(line, "plan"))
        {
            if (*v != "rule" && *v != "spots" && *v != "none")
                return std::nullopt;
            f.plan = *v == "rule" ? FlightPlan::Rule : *v == "spots" ? FlightPlan::Spots : FlightPlan::None;
        }
        bool const run = f.mode == ClearBehind::Flight::Run;
        f.flyMs = run ? static_cast<std::uint32_t>(f.yd / kFlightRunYdPerSec * 1000.f) : 1000;
        if (std::optional<std::string_view> const v = Value(line, "fly"))
        {
            std::optional<std::uint32_t> const n = DigitsNumber(*v);
            if (!run || !n || *n < 250 || *n > 20000)
                return std::nullopt;
            f.flyMs = *n;
        }
        for (auto [key, field, most] : { std::tuple<std::string_view, float*, float>{ "r", &f.radiusYd, 100.f },
            { "chain", &f.chainYd, 40.f } })
            if (std::optional<std::string_view> const v = Value(line, key))
            {
                std::optional<float> const n = Number(*v);
                if (!n || *n <= 0.f || *n > most)
                    return std::nullopt;
                *field = *n;
            }
        if (std::optional<std::string_view> const v = Value(line, "break"))
        {
            if (*v != "1" || !run)
                return std::nullopt;
            f.breaks = true;
        }
        if (Value(line, "tag"))
        {
            std::optional<std::uint32_t> const tag = StepTag(line);
            if (!tag)
                return std::nullopt;
            f.tag = *tag;
        }
        return f;
    }

    inline ClearBehind::Spec FlightSpec(FlightStep const& f)
    {
        std::chrono::milliseconds const lasts(f.flyMs);
        return f.mode == ClearBehind::Flight::Run ? ClearBehind::Run(f.yd, lasts) : ClearBehind::Throw(f.yd, lasts);
    }

    // How far a runner from `from`, straight away from `source`, gets before it enters a circle (0: it stands in one);
    // nullopt: it meets none within `flown` yd.
    inline std::optional<float> FirstMeetYd(std::vector<ClearBehind::Circle> const& circles, Geo::Vec3 const& source,
        Geo::Vec3 const& from, float flown)
    {
        Geo::Vec3 const one = ClearBehind::Along(source, from, 1.f);
        float const ux = one.x - from.x;
        float const uy = one.y - from.y;
        std::optional<float> best;
        for (ClearBehind::Circle const& c : circles)
        {
            float const dx = c.c.x - from.x;
            float const dy = c.c.y - from.y;
            float const along = dx * ux + dy * uy;
            float const off2 = dx * dx + dy * dy - along * along;
            float const half2 = c.r * c.r - off2;
            if (half2 < 0.f)
                continue;
            float const half = std::sqrt(half2);
            float const enter = std::max(0.f, along - half);
            if (along + half >= 0.f && enter <= flown && (!best || enter < *best))
                best = enter;
        }
        return best;
    }

    // chain=: how many circles burst when those in `crossed` do and each burst sets off every circle whose center lies
    // within chainYd of its own (chainYd 0: the crossed ones only).
    inline std::uint32_t ChainBursts(std::vector<ClearBehind::Circle> const& circles,
        std::vector<std::size_t> const& crossed, float chainYd)
    {
        std::vector<std::uint8_t> burst(circles.size(), 0);
        std::vector<std::size_t> open;
        auto light = [&](std::size_t i)
        {
            if (i < circles.size() && !burst[i])
            {
                burst[i] = 1;
                open.push_back(i);
            }
        };
        for (std::size_t i : crossed)
            light(i);
        std::uint32_t n = 0;
        while (!open.empty())
        {
            std::size_t const at = open.back();
            open.pop_back();
            ++n;
            if (chainYd > 0.f)
                for (std::size_t i = 0; i < circles.size(); ++i)
                    if (Geo::Dist2d(circles[at].c.x, circles[at].c.y, circles[i].c.x, circles[i].c.y) <= chainYd)
                        light(i);
        }
        return n;
    }
}

#endif
