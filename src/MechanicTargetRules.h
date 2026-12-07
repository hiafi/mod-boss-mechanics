/*
 * mod-boss-mechanics: the pure rules of the bots' target priority and ignore list (STAGE-M5-HANDOFF §3.5, WP-T), on
 * top of Desc::PickTarget and Desc::IsIgnored (MechanicDescriptor.h). MechanicBotTargets.cpp is the playerbots glue.
 *
 * - DecideFocus: the bot's pick and whether it is engaged. An engaged focus attacks the pick (`boss focus`, ACTION_RAID
 *   + 2) and stands the stock pickers down (dps assist, dps aoe unless the pick is aoeOk, tank assist), as MgT's focus
 *   order does. It engages while the pick outranks the boss (a listed unit above priority 0), while a live listed
 *   unit ranks below the pick for this bot (an add below the boss: the bot keeps the boss) or while the pick is a
 *   kill-together group's, the owner included (Zul'Gurub BR-TK; never a pairwise KillTogether's, BR-F). A bot no
 *   entry names (a tank or a healer under Dps entries) has the owner as its pick and nothing below it: never engaged.
 * - DecideFocusInSight: DecideFocus with the line-of-sight re-pick. A pick the bot cannot see is set aside and the
 *   list ranked again; the first one set aside stays the focus (`unseen`: the bot walks into sight before it attacks)
 *   when it outranks the boss (or is a kill-together group's pick), stands within kUnseenFocusYd and nothing in sight
 *   ranks as high. A pick set aside still counts as a group's partner (BR-TK; not a pairwise KillTogether's, BR-F).
 *   SightSamples: the points along the bot's path to such a pick where the focus action looks for sight. SightWalkFor /
 *   SightRouteWanted: who walks it (SM HEROIC-1 fix 3: in Hold, the brain's own route).
 * - MayBeIgnored: the cheap name test the target filter runs before it builds a unit's facts.
 * - DecideMinion: what to do with a pet, guardian or totem whose victim is ignored.
 * - BreakOutClock: how long each prison held its player, as one bot saw it (the break-out time counter).
 *
 * No AzerothCore includes: tests/target_rules_test.cpp compiles this with the host compiler.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_TARGET_RULES_H
#define MOD_BOSS_MECHANICS_MECHANIC_TARGET_RULES_H

#include "MechanicDescriptor.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace BossMechanics::TargetRules
{
    using Desc::Key;
    using Desc::Ms;

    // The bot's focus at one tick.
    struct Focus
    {
        Key target = 0;                 // the pick (0: none: no listed targets, or no live candidate)
        std::int8_t priority = 0;
        bool aoeOk = false;             // the pick's entry allows AoE (the dps aoe picker stays)
        bool outranksBoss = false;      // a listed unit above priority 0 that is not the owner
        bool lowerListed = false;       // a live, not ignored candidate listed for this bot ranks below the pick
        bool swapHold = false;          // a tank keeps the taunt swap boss it holds (TauntSwap::HeldFocus), whatever
                                        // the list says (WP-TS)
        bool unseen = false;            // the pick is out of the bot's line of sight: it walks into sight first
                                        // (DecideFocusInSight)
        Key seen = 0;                   // unseen only: the best pick in sight (0: none), attacked while the walk
                                        // into sight cannot go (SightWalkFor)
        bool together = false;          // Zul'Gurub BR-TK: a kill-together group's pick, the owner included: engaged
                                        // (before it the owner's turn of Thekal's three left the bots to the stock
                                        // pickers, which kept them on the zealots)

        bool Engaged() const { return target && (outranksBoss || lowerListed || swapHold || together); }
    };

    inline Focus DecideFocus(Descriptor const& d, std::vector<Desc::TargetCandidate> const& candidates, Key owner,
        Desc::BotFacts const& bot, Key current, Desc::Context const& ctx)
    {
        Focus f;
        if (d.targets.empty())
            return f;
        std::optional<Desc::TargetPick> const pick = Desc::PickTarget(d, candidates, owner, bot, current, ctx);
        if (!pick)
            return f;
        f.target = candidates[pick->candidate].facts->guid;
        f.priority = pick->priority;
        f.aoeOk = pick->aoeOk;
        f.outranksBoss = pick->outranksBoss;
        f.together = pick->together;
        for (Desc::TargetCandidate const& c : candidates)
        {
            Desc::UnitFacts const* u = c.facts;
            if (!u || !u->alive || !c.pickable || u->guid == f.target || Desc::IsIgnored(d, *u, ctx, &bot))
                continue;
            std::int8_t rank = 0;
            if (std::optional<std::size_t> const e = Desc::MatchTarget(d, *u, bot, ctx))
                rank = d.targets[*e].priority;
            else if (u->guid != owner)
                continue;       // unlisted for this bot: the stock pickers' business
            if (rank < f.priority)
            {
                f.lowerListed = true;
                break;
            }
        }
        return f;
    }

    // An unseen pick further than this from the bot is not kept (DecideFocusInSight): a listed unit in another room
    // or behind a far wall is not worth the walk.
    constexpr float kUnseenFocusYd = 40.f;

    // DecideFocus with the line-of-sight re-pick (MechanicBotKillTargetValue). `sees(key)`: the bot has the pick in
    // its line of sight (playerbots' Attack refuses a unit it does not); `distanceYd(key)`: how far the pick stands.
    // A pick out of sight is set aside and the list ranked again without it, at most `maxRepicks` times. The first one
    // set aside stays the focus, marked `unseen` (the bot walks into sight before it attacks), when it outranks the
    // boss or is a kill-together group's pick, stands within kUnseenFocusYd and the best pick in sight ranks below it;
    // otherwise the best pick in sight (none once the repicks run out). Set aside is not erased: a kill-together
    // partner out of sight still levels the bars (Zul'Gurub BR-TK). Before this a kill-order add behind an obstacle
    // left every bot that could not see it on the boss (Blackrock Depths 2026-11-19: Hurley's marked keg K1 behind the
    // cellar's barrels, two of three DPS bots never switched and he drank it).
    template <class Sees, class DistanceYd>
    Focus DecideFocusInSight(Descriptor const& d, std::vector<Desc::TargetCandidate> candidates, Key owner,
        Desc::BotFacts const& bot, Key current, Desc::Context const& ctx, int maxRepicks, Sees&& sees,
        DistanceYd&& distanceYd)
    {
        Focus f;
        Focus unseen;
        for (int i = 0; i <= maxRepicks; ++i)
        {
            f = DecideFocus(d, candidates, owner, bot, current, ctx);
            if (!f.target || sees(f.target))
                break;
            if (!unseen.target && (f.outranksBoss || f.together) && distanceYd(f.target) <= kUnseenFocusYd)
            {
                unseen = f;
                unseen.unseen = true;
            }
            // Zul'Gurub BR-TK: set aside, not erased: a kill-together partner out of sight still levels the bars
            // (erased, the zealot the bot saw had no healthier partner left and was hit to the floor).
            Key const gone = f.target;
            for (Desc::TargetCandidate& c : candidates)
                if (c.facts && c.facts->guid == gone)
                    c.pickable = false;
            f = Focus();
        }
        if (unseen.target && (!f.target || f.priority < unseen.priority))
        {
            unseen.seen = f.target;
            return unseen;
        }
        return f;
    }

    // The focus action's walk into sight of an `unseen` pick (MechanicBotFocusAction): points along the bot's path to
    // the pick, every kSightStepYd from the bot's end (the first one kSightStepYd out), at most kSightSamples; the
    // path's end is always the last one. The action walks to the first point that sees the pick.
    constexpr float kSightStepYd = 2.f;
    constexpr std::size_t kSightSamples = 30;

    struct PathPoint
    {
        float x = 0.f;
        float y = 0.f;
        float z = 0.f;
    };

    inline std::vector<PathPoint> SightSamples(std::vector<PathPoint> const& path)
    {
        std::vector<PathPoint> out;
        if (path.size() < 2)
            return out;
        float next = kSightStepYd;  // the distance along the path of the next sample
        float walked = 0.f;
        for (std::size_t i = 1; i < path.size() && out.size() + 1 < kSightSamples; ++i)
        {
            PathPoint const& a = path[i - 1];
            PathPoint const& b = path[i];
            float const dx = b.x - a.x;
            float const dy = b.y - a.y;
            float const dz = b.z - a.z;
            float const len = std::sqrt(dx * dx + dy * dy + dz * dz);
            while (len > 0.f && next <= walked + len && out.size() + 1 < kSightSamples)
            {
                float const t = (next - walked) / len;
                out.push_back({ a.x + dx * t, a.y + dy * t, a.z + dz * t });
                next += kSightStepYd;
            }
            walked += len;
        }
        PathPoint const& end = path.back();
        if (out.empty() || out.back().x != end.x || out.back().y != end.y || out.back().z != end.z)
            out.push_back(end);
        return out;
    }

    // Scarlet Monastery HEROIC-1 DIAG fix 3 (the Library's books behind the tables: 66 sight walks, 55 of them stopped
    // by the hold as a lock leak; books took 18 to 25 s instead of 5). How the focus action walks into sight of an
    // unseen pick, by the brain's mode (the lock's: Watch with a deferred escape counts as Escape):
    // - Raw: Idle, Watch. Its own MoveTo to the sight point, as before (nothing of the brain's stops it there).
    // - Brain: Hold. It asks the brain for the walk (MechanicBotState::sightAsk); the brain routes it as its own walk
    //   (an Escape the hold does not stop), round the hazards, when SightRouteWanted. Meanwhile, and when the brain
    //   cannot walk it, the bot attacks the best pick in sight (Focus::seen).
    // - None: Escape, Freeze. No walk (the lock refuses `boss focus` in Escape anyway); Freeze attacks Focus::seen.
    enum class SightWalk : std::uint8_t
    {
        Raw,
        Brain,
        None
    };

    constexpr SightWalk SightWalkFor(bool escape, bool hold, bool freeze)
    {
        if (escape || freeze)
            return SightWalk::None;
        return hold ? SightWalk::Brain : SightWalk::Raw;
    }

    // An ask older than this is stale (the focus action asks every kSightRetry while the pick stays unseen).
    constexpr std::int64_t kSightAskFreshMs = 1500;

    // The brain takes the ask (routes to its goal) only in Hold, while it is fresh, and not under a task hold, a
    // release or a move cost; the goal itself must also be safe and in bounds (the brain's SightGoal).
    constexpr bool SightRouteWanted(bool hold, std::int64_t askAt, std::int64_t now, bool taskHeld, bool released,
        bool moveCost)
    {
        return hold && askAt > 0 && now >= askAt && now - askAt <= kSightAskFreshMs && !taskHeld && !released
            && !moveCost;
    }

    // The stock target pickers the focus stands down.
    enum class Picker : std::uint8_t
    {
        None,
        Assist,         // DpsAssistAction
        Aoe,            // DpsAoeAction
        TankAssist      // TankAssistAction
    };

    inline bool SuppressPicker(Picker p, Focus const& f)
    {
        if (p == Picker::None || !f.Engaged())
            return false;
        return p != Picker::Aoe || !f.aoeOk;
    }

    // The bot attacks something else while its engaged pick lives (the lower-priority time counter).
    inline bool OnLowerTarget(Focus const& f, Key victim)
    {
        return f.Engaged() && victim && victim != f.target;
    }

    // Can any ignore entry name this unit at all? false: it is not ignored whatever the conditions say, and the
    // caller skips its facts.
    inline bool MayBeIgnored(Descriptor const& d, Key guid, std::uint32_t entry)
    {
        for (IgnoreEntry const& e : d.ignores)
            if (e.guid ? e.guid == guid : e.entry && e.entry == entry)
                return true;
        // WP-DS: an Attacks hold acts as an ignore entry (entry 0: any non-player unit; the facts tell players apart).
        for (HoldEntry const& e : d.holds)
            if (e.action == HoldEntry::Action::Attacks && (e.guid ? e.guid == guid : !e.entry || e.entry == entry))
                return true;
        return false;
    }

    enum class MinionStep : std::uint8_t
    {
        Keep,           // its victim is not ignored
        Redirect,       // onto the owner's target (alive, hostile, not ignored)
        Recall          // back to the owner (follow)
    };

    inline MinionStep DecideMinion(bool victimIgnored, bool ownerTargetUsable)
    {
        if (!victimIgnored)
            return MinionStep::Keep;
        return ownerTargetUsable ? MinionStep::Redirect : MinionStep::Recall;
    }

    // A sample further than this from the previous one is not counted (as the waker's mode clocks).
    constexpr Ms kMaxSampleGap{ 2000 };

    inline Ms SampleGap(Ms last, Ms now)
    {
        if (last <= Ms(0) || now <= last || now - last > kMaxSampleGap)
            return Ms(0);
        return now - last;
    }

    // How long each prison held its player, as one bot saw it: a prison is timed from the first sample that lists it
    // to the first that does not. MaxMs covers the open ones too, so a prison never broken shows.
    class BreakOutClock
    {
    public:
        // `prisons`: the prisons that hold a player now.
        void Sample(std::vector<Key> const& prisons, Ms now)
        {
            for (std::size_t i = 0; i < _open.size();)
            {
                if (std::find(prisons.begin(), prisons.end(), _open[i].first) != prisons.end())
                {
                    ++i;
                    continue;
                }
                _closedMax = std::max(_closedMax, Span(_open[i].second, now));
                _open.erase(_open.begin() + static_cast<std::ptrdiff_t>(i));
            }
            for (Key p : prisons)
                if (p && std::none_of(_open.begin(), _open.end(), [p](auto const& o) { return o.first == p; }))
                    _open.emplace_back(p, now);
            _lastAt = now;
        }

        std::uint32_t MaxMs() const
        {
            std::uint32_t m = _closedMax;
            for (auto const& o : _open)
                m = std::max(m, Span(o.second, _lastAt));
            return m;
        }

        std::size_t Open() const { return _open.size(); }

    private:
        static std::uint32_t Span(Ms from, Ms to)
        {
            return to > from ? static_cast<std::uint32_t>((to - from).count()) : 0;
        }

        std::vector<std::pair<Key, Ms>> _open;
        std::uint32_t _closedMax = 0;
        Ms _lastAt{ 0 };
    };

    // A focus older than this is not sampled (the bot's engine has not run the value since).
    constexpr Ms kFocusStale{ 1000 };

    // The per-bot part of WP-T that is not a counter (MechanicBotState::targets).
    struct State
    {
        Focus focus;                    // the last `boss kill target` result...
        Ms focusAt{ 0 };                // ...and when it was taken
        Ms sampledAt{ 0 };              // the waker's last sample (lower-priority clock)
        BreakOutClock breakOut;
        bool attackersLogged = false;   // the `attackers` class check was logged for this bot
    };
}

#endif
