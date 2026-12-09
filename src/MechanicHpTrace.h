/*
 * mod-boss-mechanics: the boss health trace (`.mech hptrace`, BossMechanics.HealthTrace.IntervalS).
 *
 * While on, every live encounter logs one line on module.bossmechanics at its begin, every interval, and at its end:
 *
 *   hp-trace map=429 inst=3 boss=11492 "Alzzin the Wildshaper" t=35.0 hp=63.4 adds=2 addhp=11491:80.0,13022:12.5
 *       event=tick
 *
 * (one line). t is seconds since the encounter began; hp is the owner's health percent (na: not found on the map);
 * adds counts the alive tracked units (Mechanic::TrackUnit, program adds); addhp lists them as entry:pct up to
 * kMaxListedAdds, else their percent sum as sum:<pct>, and "-" with none. event is begin, tick, kill (owner dead),
 * wipe (owner alive: evade or reset) or end (owner gone).
 *
 * Ticks sit on a grid anchored at the encounter's begin (begin + k * interval): a late map update never drifts the
 * grid, and a stall longer than an interval logs once, not once per missed step.
 *
 * Pure header: no AzerothCore includes (tests/hp_trace_test.cpp compiles it with the host compiler).
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_HP_TRACE_H
#define MOD_BOSS_MECHANICS_MECHANIC_HP_TRACE_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace BossMechanics::HpTrace
{
    constexpr std::uint32_t kDefaultIntervalS = 5;
    constexpr std::uint32_t kMinIntervalS = 1;
    constexpr std::uint32_t kMaxIntervalS = 60;
    constexpr std::size_t kMaxListedAdds = 6;

    // An "on" interval in seconds, clamped into [kMinIntervalS, kMaxIntervalS].
    inline std::uint32_t ClampIntervalS(std::uint32_t seconds)
    {
        return std::clamp(seconds, kMinIntervalS, kMaxIntervalS);
    }

    // One decimal; 0.0 for a dead unit, a negative or a non-finite value; at most 100.0.
    inline std::string FormatPct(float pct)
    {
        if (!std::isfinite(pct) || pct < 0.f)
            pct = 0.f;

        char buf[16];
        std::snprintf(buf, sizeof(buf), "%.1f", static_cast<double>(std::min(pct, 100.f)));
        return buf;
    }

    // Seconds, one decimal (a negative span reads 0.0).
    inline std::string FormatSeconds(std::int64_t ms)
    {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f", static_cast<double>(std::max<std::int64_t>(ms, 0)) / 1000.0);
        return buf;
    }

    enum class Event
    {
        Begin,
        Tick,
        Kill,
        Wipe,
        End,
    };

    inline char const* EventName(Event e)
    {
        switch (e)
        {
            case Event::Begin: return "begin";
            case Event::Tick:  return "tick";
            case Event::Kill:  return "kill";
            case Event::Wipe:  return "wipe";
            case Event::End:   return "end";
        }
        return "?";
    }

    struct Sample
    {
        std::uint32_t mapId = 0;
        std::uint32_t instanceId = 0;
        std::uint32_t entry = 0;
        std::string name;
        std::int64_t sinceBeginMs = 0;
        std::optional<float> hpPct;                         // empty: the owner was not found
        std::vector<std::pair<std::uint32_t, float>> adds;  // alive tracked units: entry, health percent
        Event event = Event::Tick;
    };

    inline std::string FormatAdds(std::vector<std::pair<std::uint32_t, float>> const& adds)
    {
        if (adds.empty())
            return "-";

        if (adds.size() > kMaxListedAdds)
        {
            float sum = 0.f;
            for (auto const& [entry, pct] : adds)
                sum += std::isfinite(pct) ? std::clamp(pct, 0.f, 100.f) : 0.f;
            char buf[32];
            std::snprintf(buf, sizeof(buf), "sum:%.1f", static_cast<double>(sum));
            return buf;
        }
        std::string out;
        for (auto const& [entry, pct] : adds)
        {
            if (!out.empty())
                out += ',';

            out += std::to_string(entry);
            out += ':';
            out += FormatPct(pct);
        }
        return out;
    }

    inline std::string FormatLine(Sample const& s)
    {
        return "hp-trace map=" + std::to_string(s.mapId) + " inst=" + std::to_string(s.instanceId)
            + " boss=" + std::to_string(s.entry) + " \"" + s.name + "\" t=" + FormatSeconds(s.sinceBeginMs)
            + " hp=" + (s.hpPct ? FormatPct(*s.hpPct) : std::string("na")) + " adds=" + std::to_string(s.adds.size())
            + " addhp=" + FormatAdds(s.adds) + " event=" + EventName(s.event);
    }

    // The first tick of an encounter that began at `beginMs`.
    inline std::int64_t FirstDue(std::int64_t beginMs, std::uint32_t intervalMs)
    {
        return beginMs + std::max<std::uint32_t>(intervalMs, 1);
    }

    // True when a tick is due at `nowMs`; then moves `nextMs` to the first grid step after `nowMs` (the grid stays
    // anchored on the old steps, so no drift and one tick however late). A step farther than one interval away (the
    // interval was shortened) is pulled in to nowMs + interval.
    inline bool Due(std::int64_t& nextMs, std::int64_t nowMs, std::uint32_t intervalMs)
    {
        std::int64_t const step = std::max<std::uint32_t>(intervalMs, 1);
        if (nextMs > nowMs + step)
            nextMs = nowMs + step;

        if (nowMs < nextMs)
            return false;

        nextMs += ((nowMs - nextMs) / step + 1) * step;
        return true;
    }
}

#endif
