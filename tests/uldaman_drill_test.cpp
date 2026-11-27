// Standalone tests for the Uldaman shapes of src/MechanicDrill.h (Uldaman build §3.9, WP-G1, rows 1-4 this half): the
// `uldaman-shapes` drill (Revelosh's surges among drifting sparks and the Grounded Shaft's ordered soak, the Lost
// Dwarves' swap under Olaf's step-turning Guard with Volleys, Laps, plays, Shield Bounce and Over the Top, Ironaya's
// colored hammers, Wrath of Light, Judgment's runes by carrier sets and the unmarked Conduit) against the build spec
// rows it reproduces (heroic numbers, §7 and §10 rulings) and the grammar it adds (partner who=tank, lights turn= and
// src=, marker pick=tank). Rows 9-11 (the Stone Keepers, Archaedas, the hard mode) come with the second half.
// Build: tests/run.sh.

#include "check.h"
#include "MechanicDrill.h"
#include "MechanicDrillPlan.h"
#include "MechanicGeometry.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using namespace BossMechanics;
using Geo::Vec3;

namespace
{
    constexpr float kEps = 1e-3f;

    float Key(std::string_view line, std::string_view key, float def)
    {
        std::optional<std::string_view> v = Drill::Value(line, key);
        return v ? Drill::SignedNumber(*v).value_or(-1.f) : def;
    }

    bool Is(std::string_view line, std::string_view key, std::string_view value)
    {
        std::optional<std::string_view> v = Drill::Value(line, key);
        return v && *v == value;
    }

    std::string_view ShapeOf(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        return t.empty() ? std::string_view() : t[0];
    }

    float Size(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        return t.size() >= 2 ? Drill::Number(t[1]).value_or(-1.f) : -1.f;
    }

    std::uint32_t Tag(std::string_view line)
    {
        return static_cast<std::uint32_t>(Key(line, "tag", 0.f));
    }

    std::string Plain(std::string_view line)
    {
        return Drill::StripPlanKeys(line);
    }

    Drill::Def const& Shapes()
    {
        static Drill::Def const* d = Drill::Find("uldaman-shapes");
        return *d;
    }

    // `shift=<ahead>:<left>` (0:0 when absent).
    std::pair<float, float> ShiftOf(std::string_view line)
    {
        std::optional<std::string_view> const v = Drill::Value(line, "shift");
        if (!v)
            return { 0.f, 0.f };
        std::size_t const colon = v->find(':');
        return { Drill::SignedNumber(v->substr(0, colon)).value_or(0.f),
            Drill::SignedNumber(v->substr(colon + 1)).value_or(0.f) };
    }

    // A projectile's flight: out along its length, and back with back=1.
    std::uint32_t FlightMs(std::string_view line)
    {
        float const oneWay = 1000.f * Size(line) / Key(line, "speed", 10.f);
        return static_cast<std::uint32_t>(std::lround(oneWay * (Is(line, "back", "1") ? 2.f : 1.f)));
    }

    // A step's whole life past its start: the drill-only steps their own length, a projectile its warning plus its
    // flight (out and back), every repeat and persist included.
    std::uint32_t LifeMs(std::string_view line)
    {
        std::string_view const shape = ShapeOf(line);
        std::string const plain = Plain(line);
        if (shape == "lights")
            return Drill::ParseLights(plain)->ms;
        if (shape == "partner")
            return Drill::ParsePartner(plain)->ms;
        if (shape == "cast")
            return Drill::ParseCast(plain)->ms;
        if (shape == "marker")
            return 0;
        std::uint32_t life = Drill::WarnMs(line) + static_cast<std::uint32_t>(Key(line, "persist", 0.f))
            + Drill::StepRepeatOffsets(line).back();
        if (shape == "projectile")
            life += FlightMs(line);
        return life;
    }

    struct At
    {
        std::string_view line;
        std::uint32_t startMs = 0;
        std::uint32_t resolveMs = 0;
        std::uint32_t endMs = 0;
    };

    bool OwnClock(std::string_view shape)
    {
        return shape == "lights" || shape == "partner" || shape == "cast" || shape == "marker";
    }

    std::vector<At> Cycle(std::uint32_t cycle)
    {
        std::vector<At> out;
        Drill::Def const& d = Shapes();
        std::vector<std::optional<std::uint32_t>> const offsets = Drill::StepOffsets(d, cycle);
        for (std::size_t i = 0; i < d.steps.size(); ++i)
            if (offsets[i])
            {
                std::string_view const line = d.steps[i].line;
                std::uint32_t const resolve = *offsets[i] + (OwnClock(ShapeOf(line)) ? LifeMs(line)
                    : Drill::WarnMs(line));
                out.push_back({ line, *offsets[i], resolve, *offsets[i] + LifeMs(line) });
            }
        return out;
    }

    std::vector<At> WithTag(std::uint32_t cycle, std::uint32_t tag)
    {
        std::vector<At> out;
        for (At const& a : Cycle(cycle))
            if (Tag(a.line) == tag)
                out.push_back(a);
        return out;
    }

    std::vector<At> WithShape(std::uint32_t cycle, std::string_view shape)
    {
        std::vector<At> out;
        for (At const& a : Cycle(cycle))
            if (ShapeOf(a.line) == shape)
                out.push_back(a);
        return out;
    }

    std::set<std::uint32_t> Set(std::uint32_t const* first, std::uint32_t const* last)
    {
        return std::set<std::uint32_t>(first, last);
    }

    // `aura=205009:<lo>:<hi>`: the Marked stack band (lo, hi).
    std::pair<std::uint32_t, std::uint32_t> Band(std::string_view line)
    {
        std::optional<std::string_view> const v = Drill::Value(line, "aura");
        if (!v)
            return { 0, 0 };
        std::string_view const rest = v->substr(v->find(':') + 1);
        std::size_t const colon = rest.find(':');
        std::uint32_t const lo = Drill::DigitsNumber(rest.substr(0, colon)).value_or(99);
        std::uint32_t const hi = colon == std::string_view::npos ? 99
            : Drill::DigitsNumber(rest.substr(colon + 1)).value_or(99);
        return { lo, hi };
    }

    // ---- the table -------------------------------------------------------------------------------------------------
    void TestTable()
    {
        Drill::Def const* found = Drill::Find("uldaman-shapes");
        CHECK(found != nullptr);
        if (!found)
            return;
        Drill::Def const& d = *found;
        CHECK(d.cycleMs == Drill::kUlCycleMs && d.defaultCycles == Drill::kUlCycles && !d.ownerAtCreature);
        CHECK(Drill::kUlCycleMs * Drill::kUlCycles == 180000u);
        CHECK(Drill::kUlCycles <= Drill::kUlPlannedCycles);

        std::set<std::uint32_t> used;
        for (Drill::Step const& s : d.steps)
        {
            // laid out for nine cycles; this half fills 0-2 (rows 1-4)
            std::optional<std::string_view> const cycle = Drill::Value(s.line, "cycle");
            CHECK(cycle && cycle->size() == 3 && cycle->substr(1) == "/9" && (*cycle)[0] >= '0' && (*cycle)[0] <= '2');
            CHECK(Drill::PlanKeysOk(s.line));
            if (std::uint32_t const tag = Tag(s.line))
            {
                used.insert(tag);
                if (ShapeOf(s.line) == "lights")
                    used.insert(Drill::LightsFloorTag(tag));
            }
        }
        std::set<std::uint32_t> const bar = Set(std::begin(Drill::kUlBarTags), std::end(Drill::kUlBarTags));
        std::set<std::uint32_t> const group = Set(std::begin(Drill::kUlGroupTags), std::end(Drill::kUlGroupTags));
        std::set<std::uint32_t> const refs = Set(std::begin(Drill::kUlReferenceTags),
            std::end(Drill::kUlReferenceTags));
        std::set<std::uint32_t> const reported = Set(std::begin(Drill::kUlReportedTags),
            std::end(Drill::kUlReportedTags));
        std::set<std::uint32_t> all;
        all.insert(bar.begin(), bar.end());
        all.insert(group.begin(), group.end());
        all.insert(reported.begin(), reported.end());
        // Every tag the drill posts is listed exactly once, and every listed tag is posted.
        CHECK(used == all);
        CHECK(bar.size() + group.size() + reported.size() == all.size());
        CHECK(*all.rbegin() == Drill::kUlLastTag);
        CHECK(refs == bar);
        // Each boss owns its block (Revelosh 1-19, the Dwarves 20-39, Ironaya 40-59); later blocks for later WPs.
        for (std::uint32_t t : all)
        {
            std::string_view const gate = Drill::UlGateOf(t);
            CHECK(gate == (t < 20 ? "D1" : t < 40 ? "D2" : "D3"));
        }
        CHECK(std::string_view(Drill::UlGateOf(60)) == "D4" && std::string_view(Drill::UlGateOf(105)) == "D8"
            && std::string_view(Drill::UlGateOf(110)) == "D9" && std::string_view(Drill::UlGateOf(125)) == "D9H");
        for (std::string_view const wp : { "D1", "D2", "D3" })
        {
            bool gated = false;
            for (std::uint32_t t : bar)
                gated = gated || Drill::UlGateOf(t) == wp;
            CHECK(gated);
        }

        // Every row inside its cycle, steps in time order, one boss a cycle; the planned cycles past 2 are empty.
        for (std::uint32_t c = 0; c < Drill::kUlPlannedCycles; ++c)
        {
            std::vector<At> const steps = Cycle(c);
            CHECK(steps.empty() == (c >= Drill::kUlCycles));
            std::uint32_t last = 0;
            for (At const& a : steps)
            {
                CHECK(a.startMs >= last);
                last = a.startMs;
                CHECK(a.endMs <= Drill::kUlCycleMs);
            }
        }
        // Rule 17: every hit that can reach the tank carries a tank percent equal to the others'.
        for (Drill::Step const& s : d.steps)
            if (Drill::DamageStep(s.line))
            {
                CHECK(Key(s.line, "pct", -1.f) > 0.f);
                CHECK(Key(s.line, "tankpct", -1.f) == Key(s.line, "pct", -2.f));
                // Weakened only below 50% (a hit over 50% is its own penalty: Red, Over the Top)
                CHECK(Is(s.line, "weak", "1") == (Key(s.line, "pct", 0.f) < 50.f));
            }
        // Only Marked is a selector.
        for (Drill::Step const& s : d.steps)
            for (char const* key : { "aura", "self", "order" })
                if (std::optional<std::string_view> v = Drill::Value(s.line, key))
                    CHECK(v->substr(0, 6) == "205009");
        // Every cycle that marks (the Shaft's Static, Ironaya's colors) ends with Marked off everyone after the last
        // shape that reads it; the Dwarves' cycle marks nobody.
        for (std::uint32_t c : { 0u, 2u })
        {
            std::vector<At> const markers = WithShape(c, "marker");
            CHECK(!markers.empty() && Size(markers.back().line) == 0.f);
            for (At const& a : Cycle(c))
                if (ShapeOf(a.line) != "marker"
                    && (Drill::Value(a.line, "aura") || Drill::Value(a.line, "order") || Drill::Value(a.line, "mark")))
                    CHECK(a.endMs <= markers.back().startMs);
        }
        CHECK(WithShape(1, "marker").empty());
        // RB-29: nothing in this drill moves the stand-in (no walk, blink, chase or stalk), so nothing teleports or
        // walks on a resolve instant; every repeat's cadence is at least its warning + 0.5 s.
        for (Drill::Step const& s : d.steps)
        {
            std::string_view const shape = ShapeOf(s.line);
            CHECK(shape != "walk" && shape != "blink" && shape != "chase" && shape != "stalk");
            std::vector<std::uint32_t> const reps = Drill::StepRepeatOffsets(s.line);
            if (reps.size() > 1 && shape != "projectile")
                CHECK(reps[1] - reps[0] >= Drill::WarnMs(s.line) + 500);
        }
    }

    // ---- the grammar -----------------------------------------------------------------------------------------------
    void TestParsers()
    {
        std::optional<Drill::PartnerStep> p = Drill::ParsePartner("partner 300405 58000 every=15000 grace=3000 apart=6 "
            "who=tank tag=20");
        CHECK(p && p->tank && p->everyMs == 15000u && p->graceMs == 3000u && p->apart == 6.f && p->ledgerTag == 20u);
        p = Drill::ParsePartner("partner 300405 28000 every=7500 grace=3000 apart=6 tag=23");
        CHECK(p && !p->tank);
        p = Drill::ParsePartner("partner 300405 28000 who=dps tag=23");
        CHECK(p && !p->tank);
        for (char const* bad : { "partner 300405 28000 who=healer tag=1", "partner 300405 28000 who= tag=1",
            "partner 300405 28000 who=Tank tag=1" })
            CHECK(!Drill::ParsePartner(bad));

        std::optional<Drill::LightsStep> l = Drill::ParseLights("lights 120 58000 n=1 len=10 src=0:-6 turn=8000:2000 "
            "latch=2000 pick=any ahead=2000 tag=22");
        CHECK(l && l->angleDeg == 120.f && l->lengthYd == 10.f && l->turnEveryMs == 8000u && l->turnMs == 2000u
            && l->srcAhead == 0.f && l->srcLeft == -6.f && l->latchMs == 2000u && l->pickMember && l->ledgerTag == 22u);
        // Without the new keys a light reads as before.
        l = Drill::ParseLights("lights 30 42000 n=2 len=30 speed=12 lit=3000 reverse=15000 stop=2000 faster=10 tag=52");
        CHECK(l && !l->turnEveryMs && !l->turnMs && l->srcAhead == 0.f && l->srcLeft == 0.f);
        l = Drill::ParseLights("lights 90 20000 turn=4000:1000 src=3.5:2 tag=1");
        CHECK(l && l->turnEveryMs == 4000u && l->srcAhead == 3.5f && l->srcLeft == 2.f);
        for (char const* bad : { "lights 120 20000 turn=8000 tag=1", "lights 120 20000 turn=8000: tag=1",
            "lights 120 20000 turn=2000:2000 tag=1", "lights 120 20000 turn=8000:750 tag=1",
            "lights 120 20000 turn=8000:1100 tag=1", "lights 120 20000 turn=8100:2000 tag=1",
            "lights 120 20000 turn=8000:2000 reverse=4000 tag=1", "lights 120 20000 turn=8000:2000 faster=10 tag=1",
            "lights 120 20000 src=0 tag=1", "lights 120 20000 src=31:0 tag=1", "lights 120 20000 src=0:-31 tag=1",
            "lights 120 20000 src=x:1 tag=1", "lights 120 20000 turn=-8000:2000 tag=1" })
            CHECK(!Drill::ParseLights(bad));
        for (char const* step : { "partner", "lights" })
            CHECK(!Drill::DamageShape(step));
    }

    // ---- the step turn (KT-U TurningLights::TurnTo's drill twin) ---------------------------------------------------
    void TestStepTurn()
    {
        // A still clock (speed 0 until the first turn) holds through its dark start.
        Drill::LightsClock clock(0.f, 0.f, 1, 0);
        clock.Advance(1000);
        CHECK_NEAR(clock.Bearing(), 0.f, kEps);
        CHECK(!clock.Stepped());
        // 90 degrees counterclockwise in 2 s: 45 degrees a second, then it holds there.
        clock.TurnTo(Geo::kPi / 2.f, 2000);
        CHECK(clock.Stepped() && clock.Direction() == 1 && clock.TurnLeftMs() == 2000u);
        CHECK_NEAR(clock.DegPerSec(), 45.f, 1e-3f);
        clock.Advance(1000);
        CHECK_NEAR(Geo::RadToDeg(clock.Bearing()), 45.f, 1e-2f);
        // The floor ahead stops where the turn ends: the rest of the turn plus the light, never past.
        Drill::LightSector const s = clock.Swept(0, 1, 120.f, 3000);
        CHECK_NEAR(s.angleDeg, 120.f + 45.f, 1e-2f);
        CHECK_NEAR(Geo::RadToDeg(s.bearing), 67.5f, 1e-2f);
        clock.Advance(1500);
        CHECK_NEAR(Geo::RadToDeg(clock.Bearing()), 90.f, 1e-3f);
        CHECK(clock.TurnLeftMs() == 0u && clock.DegPerSec() == 0.f);
        clock.Advance(6000);
        CHECK_NEAR(Geo::RadToDeg(clock.Bearing()), 90.f, 1e-3f);
        CHECK_NEAR(clock.Swept(0, 1, 120.f, 2000).angleDeg, 120.f, 1e-3f);
        // The short way: from 90 to -120 degrees turns counterclockwise through 180 (150 degrees, not 210).
        clock.TurnTo(Geo::DegToRad(-120.f), 2000);
        CHECK(clock.Direction() == 1);
        CHECK_NEAR(clock.DegPerSec(), 75.f, 1e-2f);
        for (int i = 0; i < 8; ++i)
            clock.Advance(Drill::kLightsTickMs);
        CHECK_NEAR(Geo::WrapPi(clock.Bearing() - Geo::DegToRad(-120.f)), 0.f, 1e-3f);
        // ... from there to -30 degrees counterclockwise (90 degrees); a new turn replaces one not finished (from
        // where the light stands: -120 to -150 is 30 degrees clockwise).
        clock.TurnTo(Geo::DegToRad(-30.f), 2000);
        CHECK(clock.Direction() == 1);
        CHECK_NEAR(clock.DegPerSec(), 45.f, 1e-2f);
        clock.TurnTo(Geo::DegToRad(-150.f), 2000);
        CHECK(clock.Direction() == -1);
        CHECK_NEAR(clock.DegPerSec(), 15.f, 1e-2f);
        for (int i = 0; i < 8; ++i)
            clock.Advance(Drill::kLightsTickMs);
        CHECK_NEAR(Geo::RadToDeg(clock.Bearing()), -150.f, 1e-2f);
        // The worst turn (180 degrees) in the shortest allowed time stays within the cap.
        CHECK(180.f * 1000.f / static_cast<float>(Drill::kLightsMinTurnMs) <= Drill::kLightsMaxDegPerSec);
        // A hold (a dark start) runs down before a step turn.
        Drill::LightsClock held(0.f, 0.f, 1, 1000);
        held.TurnTo(Geo::kPi / 2.f, 2000);
        held.Advance(1000);
        CHECK_NEAR(held.Bearing(), 0.f, kEps);
        held.Advance(2000);
        CHECK_NEAR(Geo::RadToDeg(held.Bearing()), 90.f, 1e-3f);

        // Turns are due at the light's start, then every `every` ms on the tick grid.
        CHECK(Drill::LightsTurnDue(0, 0, 8000) && Drill::LightsTurnDue(8000, 0, 8000));
        CHECK(!Drill::LightsTurnDue(4000, 0, 8000) && !Drill::LightsTurnDue(8250, 0, 8000));
        CHECK(!Drill::LightsTurnDue(1000, 2000, 8000) && Drill::LightsTurnDue(10000, 2000, 8000));
        CHECK(!Drill::LightsTurnDue(8000, 0, 0));

        // The most players (KT-U BestCover's rule): three to the east beat two to the north; ties take the smaller
        // turn; nobody in reach: no turn.
        Vec3 const apex{ 0.f, 0.f, 0.f };
        std::vector<Vec3> const pts = { { 10.f, 1.f, 0.f }, { 9.f, -2.f, 0.f }, { 20.f, 0.f, 0.f },
            { 0.f, 10.f, 0.f }, { 1.f, 12.f, 0.f } };
        float const b = Drill::MostPlayersBearing(apex, pts, 120.f, 100.f, Geo::kPi / 2.f);
        int in = 0;
        for (Vec3 const& p : pts)
            in += Drill::InLightCone(apex, b, 120.f, 100.f, p) ? 1 : 0;
        CHECK(in >= 3);
        // the edge candidates find the cone holding all five (they span 102.5 degrees: -12.5 to 90)
        CHECK(in == 5);
        // only reach counts: with 12 yd the east point at 20 yd is out, and with 9.5 yd only (9, -2) is in reach
        float const near = Drill::MostPlayersBearing(apex, pts, 120.f, 9.5f, Geo::kPi / 2.f);
        CHECK(Drill::InLightCone(apex, near, 120.f, 9.5f, { 9.f, -2.f, 0.f }));
        std::vector<Vec3> const tie = { { 10.f, 0.f, 0.f }, { -10.f, 0.f, 0.f } };
        float const tieA = Drill::MostPlayersBearing(apex, tie, 30.f, 30.f, 0.3f);
        CHECK(Drill::InLightCone(apex, tieA, 30.f, 30.f, tie[0]) && std::fabs(tieA - 0.3f) < Geo::DegToRad(16.f));
        float const tieB = Drill::MostPlayersBearing(apex, tie, 30.f, 30.f, 2.9f);
        CHECK(Drill::InLightCone(apex, tieB, 30.f, 30.f, tie[1]));
        CHECK_NEAR(Drill::MostPlayersBearing(apex, {}, 120.f, 10.f, 1.25f), 1.25f, kEps);
        CHECK_NEAR(Drill::MostPlayersBearing(apex, { apex }, 120.f, 10.f, -1.f), -1.f, kEps);
        CHECK_NEAR(Drill::MostPlayersBearing(apex, { { 30.f, 0.f, 0.f } }, 120.f, 10.f, -1.f), -1.f, kEps);
        // A 120 degree cone over five members round the active dwarf: the turn always lands on at least as many as
        // any one member's own bearing would (the rule's own guarantee).
        for (float rot = 0.f; rot < Geo::kTwoPi; rot += 0.7f)
        {
            std::vector<Vec3> ring;
            for (int i = 0; i < 5; ++i)
            {
                float const a = rot + 0.9f * static_cast<float>(i * i);
                ring.push_back({ 6.f + 4.f * std::cos(a), 4.f * std::sin(a), 0.f });
            }
            float const best = Drill::MostPlayersBearing(apex, ring, 120.f, 10.f, 0.f);
            auto const count = [&ring, &apex](float bearing)
            {
                int n = 0;
                for (Vec3 const& p : ring)
                    n += Drill::InLightCone(apex, bearing, 120.f, 10.f, p) ? 1 : 0;
                return n;
            };
            for (Vec3 const& p : ring)
                CHECK(count(best) >= count(std::atan2(p.y, p.x)));
        }
    }

    // ---- rows 1 and 2, Revelosh ------------------------------------------------------------------------------------
    void TestRevelosh()
    {
        // Row 2: 25 sparks from the start, 3 yd (a 6 yd body), walk speed, through the group and back; one more per
        // color fired at each surge's end; 25-40 live once the backlog is out, none outliving the cycle.
        std::vector<At> const sparks = WithTag(0, Drill::kUlTagSpark);
        CHECK(!sparks.empty());
        std::vector<std::pair<std::uint32_t, std::uint32_t>> lives;     // (live from, live to) per spark
        for (At const& a : sparks)
        {
            CHECK(ShapeOf(a.line) == "projectile" && Key(a.line, "width", 0.f) == 2.f * Drill::kUlSparkYd
                && Key(a.line, "speed", 0.f) == Drill::kUlSparkSpeedYdS && Is(a.line, "back", "1")
                && Is(a.line, "at", "group") && Is(a.line, "to", "member") && Is(a.line, "fix", "1")
                && Key(a.line, "pct", 0.f) == 35.f && Is(a.line, "weak", "1"));
            for (std::uint32_t off : Drill::StepRepeatOffsets(a.line))
                lives.push_back({ a.startMs + off + Drill::WarnMs(a.line),
                    a.startMs + off + Drill::WarnMs(a.line) + FlightMs(a.line) });
        }
        CHECK(lives.size() == Drill::kUlSparkBacklog + 6);
        std::uint32_t peak = 0;
        for (std::uint32_t t = 0; t <= Drill::kUlCycleMs; t += 250)
        {
            std::uint32_t live = 0;
            for (auto const& [from, to] : lives)
                live += from <= t && t < to ? 1 : 0;
            peak = std::max(peak, live);
            if (t >= 4000 && t <= 53000)
                CHECK(live >= Drill::kUlSparkMin && live <= Drill::kUlSparkMax);
        }
        CHECK(peak == Drill::kUlSparkBacklog + 6 && peak <= Drill::kUlSparkMax);
        // Schools: one spark per color, Blue nature, Gold arcane, Red fire (the backlog nature).
        std::map<std::string, int> schools;
        for (At const& a : sparks)
            if (a.startMs > 0)
                ++schools[std::string(*Drill::Value(a.line, "school"))];
        CHECK(schools["nature"] == 2 && schools["arcane"] == 2 && schools["fire"] == 2);

        // Row 1: surges every 14 s at most (one, two, then all three colors at once), registered at the cast start
        // (3 s), heroic numbers; each color fires its spark at the surge's end.
        std::vector<At> const blue = WithTag(0, Drill::kUlTagBlue);
        std::vector<At> const gold = WithTag(0, Drill::kUlTagGold);
        std::vector<At> const red = WithTag(0, Drill::kUlTagRed);
        CHECK(blue.size() == 2 && gold.size() == 2 && red.size() == 2);
        for (At const& a : blue)
            CHECK(ShapeOf(a.line) == "spread" && Size(a.line) == Drill::kUlBlueYd && Key(a.line, "pct", 0.f) == 40.f
                && Drill::WarnMs(a.line) == Drill::kUlSurgeMs);
        for (At const& a : gold)
            CHECK(ShapeOf(a.line) == "circle" && Size(a.line) == Drill::kUlGoldYd && Is(a.line, "at", "each")
                && Key(a.line, "pct", 0.f) == 45.f && Drill::WarnMs(a.line) == Drill::kUlSurgeMs);
        for (At const& a : red)
            CHECK(ShapeOf(a.line) == "circle" && Size(a.line) == Drill::kUlRedYd && Is(a.line, "at", "target")
                && Key(a.line, "pct", 0.f) == 70.f && !Is(a.line, "weak", "1")
                && Drill::WarnMs(a.line) == Drill::kUlSurgeMs);
        std::map<std::uint32_t, int> colorsAt;
        for (auto const* set : { &blue, &gold, &red })
            for (At const& a : *set)
                ++colorsAt[a.startMs];
        CHECK(colorsAt.size() == 3);
        std::vector<int> counts;
        std::uint32_t prev = 0;
        for (auto const& [at, n] : colorsAt)
        {
            counts.push_back(n);
            if (prev)
                CHECK(at - prev >= Drill::kUlSurgeEveryMs);
            prev = at;
            // a spark per color at the surge's end
            int fired = 0;
            for (At const& s : sparks)
                if (s.startMs == at + Drill::kUlSurgeMs)
                    fired += static_cast<int>(Drill::StepRepeatOffsets(s.line).size());
            CHECK(fired == n);
        }
        CHECK((counts == std::vector<int>{ 1, 2, 3 }));

        // RV5: Command the Shaft, the 3 s drill cast, on the kick list; never inside the Shaft's window.
        std::vector<At> const commands = WithTag(0, Drill::kUlTagCommand);
        CHECK(commands.size() == 2);
        std::optional<Drill::CastStep> const cast = Drill::ParseCast(Plain(commands[0].line));
        CHECK(cast && cast->kick && cast->spell == 205012u && cast->ms == Drill::kUlCommandMs);

        // RV6 + RV7: six arcs, each a 10 yd Soak of one, 12 yd off, 2 s apart (1.5 s warnings: cadence >= warning +
        // 0.5 s), claimers by Static ascending capped at 3, the arc giving its soaker a stack.
        std::vector<At> const shaft = WithTag(0, Drill::kUlTagShaft);
        CHECK(shaft.size() == 1);
        std::string_view const s = shaft[0].line;
        CHECK(ShapeOf(s) == "soak" && Size(s) == Drill::kUlShaftYd && Key(s, "need", 0.f) == 1.f
            && Is(s, "order", "205009:asc:cap=3") && Key(s, "mark", 0.f) == 1.f && Is(s, "at", "target"));
        CHECK(ShiftOf(s).first == Drill::kUlShaftOffYd && ShiftOf(s).second == 0.f);
        std::vector<std::uint32_t> const arcs = Drill::StepRepeatOffsets(s);
        CHECK(arcs.size() == Drill::kUlShaftArcs && arcs[1] == Drill::kUlShaftEveryMs
            && Drill::WarnMs(s) == Drill::kUlShaftArcMs && Drill::kUlShaftEveryMs >= Drill::kUlShaftArcMs + 500);
        // the plant lasts about 13 s
        CHECK(shaft[0].endMs - shaft[0].startMs >= 11000 && shaft[0].endMs - shaft[0].startMs <= 14000);
        // RB-29: the Shaft's arcs never overlap (each resolves before the next one registers).
        CHECK(Drill::kUlShaftArcMs < Drill::kUlShaftEveryMs);
        // With five members and Static capped at 3 the plant's six arcs always find a claimer: 3 + 3 > 6 - 1.
        CHECK(Drill::kUlStaticCap * 2 >= Drill::kUlShaftArcs);
        // Surges and Commands pause while the Shaft stands.
        for (At const& a : Cycle(0))
            if (Tag(a.line) == Drill::kUlTagBlue || Tag(a.line) == Drill::kUlTagGold || Tag(a.line) == Drill::kUlTagRed
                || Tag(a.line) == Drill::kUlTagCommand)
                CHECK(a.endMs <= shaft[0].startMs || a.startMs >= shaft[0].endMs);
        // the Command before the Overcharged surge ends before it starts (a missed Command fires all three)
        CHECK(commands[1].endMs <= colorsAt.rbegin()->first);
    }

    // ---- row 3, the Lost Dwarves -----------------------------------------------------------------------------------
    void TestLostDwarves()
    {
        std::vector<At> const swap = WithTag(1, Drill::kUlTagActive);
        CHECK(swap.size() == 1 && swap[0].startMs == 0);
        std::optional<Drill::PartnerStep> const p = Drill::ParsePartner(Plain(swap[0].line));
        CHECK(p && p->tank && p->everyMs == Drill::kUlSwapMs && p->graceMs == Drill::kUlSwapGraceMs);
        CHECK(p && p->ms >= Drill::kUlCycleMs - 2000 && p->ms <= Drill::kUlCycleMs);
        // three swaps a cycle, each judged outside its grace
        std::uint32_t flips = 0;
        for (std::uint32_t at = p->everyMs; at < p->ms; at += p->everyMs)
            ++flips;
        CHECK(flips == 3);
        CHECK(!Drill::PartnerJudged(Drill::kUlSwapMs + 1000, p->everyMs, p->graceMs)
            && Drill::PartnerJudged(Drill::kUlSwapMs + Drill::kUlSwapGraceMs, p->everyMs, p->graceMs));

        // LD4: Olaf's Guard beside the active dwarf, 120 degrees, 10 yd, a step turn every 8 s in 2 s toward the most
        // players, a Shield Bash every 2 s inside (the Spotted latch), its floor reported under the next tag.
        std::vector<At> const guard = WithTag(1, Drill::kUlTagGuard);
        CHECK(guard.size() == 1 && guard[0].startMs == 0);
        std::optional<Drill::LightsStep> const l = Drill::ParseLights(Plain(guard[0].line));
        CHECK(l && l->angleDeg == Drill::kUlGuardDeg && l->lengthYd == Drill::kUlGuardYd && l->count == 1u
            && l->turnEveryMs == Drill::kUlGuardTurnEveryMs && l->turnMs == Drill::kUlGuardTurnMs
            && l->latchMs == Drill::kUlGuardPulseMs && l->srcLeft == Drill::kUlOlafLeftYd && l->srcAhead == 0.f);
        CHECK(Drill::LightsFloorTag(Drill::kUlTagGuard) == Drill::kUlTagGuardFloor);
        // The look ahead covers a whole step turn.
        CHECK(l && l->aheadMs >= l->turnMs);
        // Run the clock against a group that walks round the active dwarf: every turn ends facing the most players
        // it saw, and between turns the cone holds still (the bots' floor is the cone itself).
        Drill::LightsClock clock(0.f, 0.f, 1, l->litMs);
        Vec3 const apex = Drill::Shifted({ 0.f, 0.f, 0.f }, 0.f, l->srcAhead, l->srcLeft);
        float aimed = 0.f;
        for (std::uint32_t t = 0; t < l->ms; t += Drill::kLightsTickMs)
        {
            if (t)
                clock.Advance(Drill::kLightsTickMs);
            if (Drill::LightsTurnDue(t, l->litMs, l->turnEveryMs))
            {
                float const a = 0.4f * static_cast<float>(t / 1000);
                std::vector<Vec3> group;
                for (int i = 0; i < 5; ++i)
                    group.push_back({ 3.f * std::cos(a + static_cast<float>(i)), 3.f * std::sin(a + static_cast<float>(
                        i)) + (i < 3 ? 4.f : -4.f), 0.f });
                aimed = Drill::MostPlayersBearing(apex, group, l->angleDeg, l->lengthYd, clock.Bearing());
                clock.TurnTo(aimed, l->turnMs);
            }
            std::uint32_t const since = (t - l->litMs) % l->turnEveryMs;
            if (since >= l->turnMs)
                CHECK_NEAR(Geo::WrapPi(clock.Bearing() - aimed), 0.f, 1e-3f);
        }

        // LD2: Volleys in pairs on two different players (pick=any, then fresh), 5 yd, 2 s, 45%.
        std::vector<At> const volleys = WithTag(1, Drill::kUlTagVolley);
        CHECK(volleys.size() == 8);
        for (std::size_t i = 0; i < volleys.size(); i += 2)
        {
            CHECK(volleys[i].startMs == volleys[i + 1].startMs);
            CHECK(Is(volleys[i].line, "pick", "any") && Is(volleys[i + 1].line, "pick", "fresh"));
            CHECK(Size(volleys[i].line) == Drill::kUlVolleyYd && Drill::WarnMs(volleys[i].line) == 2000
                && Key(volleys[i].line, "pct", 0.f) == 45.f);
            if (i)
                CHECK(volleys[i].startMs - volleys[i - 2].startMs >= 6000);
        }
        // LD3: Laps, 3 yd lanes frozen at registration from Eric's room end through a player, 30 yd (10+ yd past
        // any player in the frame), 1.5 s, both ends in turn.
        std::vector<At> const laps = WithTag(1, Drill::kUlTagLaps);
        CHECK(laps.size() == 5);
        float side = 0.f;
        for (At const& a : laps)
        {
            CHECK(ShapeOf(a.line) == "line" && Size(a.line) == Drill::kUlLapsYd && Key(a.line, "width", 0.f)
                == Drill::kUlLapsWidthYd && Is(a.line, "to", "member") && Is(a.line, "fix", "1")
                && Is(a.line, "at", "target") && Drill::WarnMs(a.line) == 1500 && Key(a.line, "pct", 0.f) == 45.f);
            CHECK(std::fabs(ShiftOf(a.line).second) == Drill::kUlEricLeftYd);
            CHECK(ShiftOf(a.line).second != side);
            side = ShiftOf(a.line).second;
        }
        // LD5: two play calls (the 2 s drill cast) to kick; LD6 after the first, LD7 after the second.
        std::vector<At> const plays = WithTag(1, Drill::kUlTagPlay);
        CHECK(plays.size() == 2);
        std::optional<Drill::CastStep> const call = Drill::ParseCast(Plain(plays[0].line));
        CHECK(call && call->kick && call->spell == 205010u && call->ms == 2000u);
        CHECK(plays[1].startMs - plays[0].startMs >= 25000);
        std::vector<At> const bounce = WithTag(1, Drill::kUlTagBounce);
        CHECK(bounce.size() == 1 && bounce[0].startMs >= plays[0].endMs);
        std::vector<std::uint32_t> const bursts = Drill::StepRepeatOffsets(bounce[0].line);
        CHECK(bursts.size() == Drill::kUlBounces && bursts[1] == 2000 && Size(bounce[0].line) == Drill::kUlBounceYd);
        CHECK(ShiftOf(bounce[0].line).second == Drill::kUlOlafLeftYd && ShiftOf(bounce[0].line).first == 0.f);
        // LD7 (§7 #11): a Stack on a 6 yd disc 5 yd behind Olaf, everyone, the 60% outside it (no Weakened) on the
        // same disc's edge.
        std::vector<At> const shadow = WithTag(1, Drill::kUlTagOverTop);
        std::vector<At> const outside = WithTag(1, Drill::kUlTagOverTopHit);
        CHECK(shadow.size() == 1 && outside.size() == 1 && shadow[0].startMs >= plays[1].endMs
            && outside[0].startMs == shadow[0].startMs);
        CHECK(ShapeOf(shadow[0].line) == "stack" && Size(shadow[0].line) == Drill::kUlShadowYd
            && Is(shadow[0].line, "at", "target") && !Drill::Value(shadow[0].line, "aura"));
        CHECK(ShiftOf(shadow[0].line).first == -Drill::kUlShadowBehindYd
            && ShiftOf(shadow[0].line).second == Drill::kUlOlafLeftYd);
        CHECK(ShapeOf(outside[0].line) == "donut" && Key(outside[0].line, "inner", 0.f) == Drill::kUlShadowYd
            && ShiftOf(outside[0].line) == ShiftOf(shadow[0].line) && Key(outside[0].line, "pct", 0.f) == 60.f
            && Drill::WarnMs(outside[0].line) == Drill::WarnMs(shadow[0].line)
            && Drill::WarnMs(shadow[0].line) == 3000);
        // The shadow fits beside the stand-in: the active dwarf (the origin) is outside the disc, so the tank steps
        // off him for the 3 s.
        CHECK(std::hypot(Drill::kUlShadowBehindYd, Drill::kUlOlafLeftYd) > Drill::kUlShadowYd);
    }

    // ---- row 4, Ironaya --------------------------------------------------------------------------------------------
    void TestIronaya()
    {
        // IR1: five markers at the pull: the tank Arcane (3), the healer Holy (1), then the rest unmarked; Holy two
        // (1, 2), Arcane three (3, 4, 4).
        std::vector<At> const markers = WithShape(2, "marker");
        CHECK(markers.size() == 6);
        std::vector<std::uint32_t> holy;
        std::vector<std::uint32_t> arcane;
        for (std::size_t i = 0; i + 1 < markers.size(); ++i)
        {
            CHECK(markers[i].startMs == 0);
            std::uint32_t const n = static_cast<std::uint32_t>(Size(markers[i].line));
            (n <= Drill::kUlHolyHigh ? holy : arcane).push_back(n);
        }
        CHECK(holy.size() == Drill::kUlHoly && arcane.size() == Drill::kUlArcane);
        CHECK(Is(markers[0].line, "pick", "tank") && Size(markers[0].line) == Drill::kUlArcaneLow);
        CHECK(Is(markers[1].line, "pick", "healer") && Size(markers[1].line) == Drill::kUlHolyLow);
        for (std::size_t i = 2; i + 1 < markers.size(); ++i)
            CHECK(Is(markers[i].line, "pick", "unmarked"));
        // Each marker gives exactly n stacks to a member below n: unmarked members never collide with a lower color.
        CHECK(Size(markers.back().line) == 0.f);

        // IR2: hammers, 8 yd, 3 s; the soak needs every member of its color, the other color kept out by a circle on
        // the same spot (pick=same right after the soak's pick); the first hammer one color, later ones both, the
        // second picked fresh.
        std::vector<At> const soaks = WithTag(2, Drill::kUlTagHammer);
        std::vector<At> const zones = WithTag(2, Drill::kUlTagWrongColor);
        CHECK(soaks.size() == 7 && zones.size() == soaks.size());
        std::map<std::uint32_t, int> perCast;
        for (std::size_t i = 0; i < soaks.size(); ++i)
        {
            std::string_view const s = soaks[i].line;
            std::string_view const z = zones[i].line;
            ++perCast[soaks[i].startMs];
            CHECK(ShapeOf(s) == "soak" && Size(s) == Drill::kUlHammerYd && Drill::WarnMs(s) == Drill::kUlHammerMs
                && Is(s, "at", "member"));
            CHECK(ShapeOf(z) == "circle" && Size(z) == Drill::kUlHammerYd && Drill::WarnMs(z) == Drill::kUlHammerMs
                && Is(z, "at", "member") && Is(z, "pick", "same") && zones[i].startMs == soaks[i].startMs
                && Key(z, "pct", 0.f) == 45.f);
            auto const sb = Band(s);
            auto const zb = Band(z);
            bool const holySoak = sb.first == Drill::kUlHolyLow && sb.second == Drill::kUlHolyHigh;
            CHECK(holySoak || (sb.first == Drill::kUlArcaneLow && sb.second == Drill::kUlArcaneHigh));
            CHECK(Key(s, "need", 0.f) == static_cast<float>(holySoak ? Drill::kUlHoly : Drill::kUlArcane));
            CHECK(zb.first == (holySoak ? Drill::kUlArcaneLow : Drill::kUlHolyLow)
                && zb.second == (holySoak ? Drill::kUlArcaneHigh : Drill::kUlHolyHigh));
            CHECK(Is(z, "school", holySoak ? "holy" : "arcane"));
        }
        // the zone right after its soak in the table (pick=same reads the soak's pick)
        Drill::Def const& d = Shapes();
        for (std::size_t i = 0; i + 1 < d.steps.size(); ++i)
            if (Tag(d.steps[i].line) == Drill::kUlTagHammer)
                CHECK(Tag(d.steps[i + 1].line) == Drill::kUlTagWrongColor);
        std::vector<int> casts;
        for (auto const& [at, n] : perCast)
            casts.push_back(n);
        CHECK((casts == std::vector<int>{ 1, 2, 2, 2 }));

        // IR5: Wrath of Light, an 8 yd spread, 2 s, 30%; 12 s apart at least, 6 s off any hammer.
        std::vector<At> const wrath = WithTag(2, Drill::kUlTagWrathOfLight);
        CHECK(wrath.size() == 4);
        for (std::size_t i = 0; i < wrath.size(); ++i)
        {
            CHECK(ShapeOf(wrath[i].line) == "spread" && Size(wrath[i].line) == Drill::kUlWrathOfLightYd
                && Drill::WarnMs(wrath[i].line) == 2000 && Key(wrath[i].line, "pct", 0.f) == 30.f);
            if (i)
                CHECK(wrath[i].startMs - wrath[i - 1].startMs >= 11000);
            for (auto const& [at, n] : perCast)
                CHECK(wrath[i].startMs >= at + 6000 || wrath[i].startMs + 6000 <= at);
        }

        // IR3: four 4 yd runes, one Stack per rune whose carriers are one stack value; Holy (1, 2) on one diagonal,
        // Arcane (3, 4) on the other; the runes never touch; the stone outside a carrier's own rune on the same spot.
        std::vector<At> const runes = WithTag(2, Drill::kUlTagRune);
        std::vector<At> const stone = WithTag(2, Drill::kUlTagStone);
        CHECK(runes.size() == 4 && stone.size() == 4);
        std::map<std::uint32_t, std::pair<float, float>> spot;
        for (std::size_t i = 0; i < runes.size(); ++i)
        {
            std::string_view const r = runes[i].line;
            CHECK(ShapeOf(r) == "stack" && Size(r) == Drill::kUlRuneYd && Drill::WarnMs(r) == Drill::kUlJudgmentFallsMs
                && Is(r, "at", "target"));
            auto const band = Band(r);
            CHECK(band.first == band.second && band.first >= 1 && band.first <= 4);
            CHECK(spot.emplace(band.first, ShiftOf(r)).second);
            std::string_view const st = stone[i].line;
            CHECK(ShapeOf(st) == "donut" && Key(st, "inner", 0.f) == Drill::kUlRuneYd && Band(st) == band
                && ShiftOf(st) == ShiftOf(r) && stone[i].startMs == runes[i].startMs && Key(st, "pct", 0.f) == 45.f
                && Drill::WarnMs(st) == Drill::kUlJudgmentFallsMs);
            CHECK(Is(st, "school", band.first <= Drill::kUlHolyHigh ? "holy" : "arcane"));
        }
        CHECK(spot.size() == 4);
        auto const pt = [&spot](std::uint32_t k) { return spot[k]; };
        // diagonals: rune 1 opposite rune 2, rune 3 opposite rune 4
        CHECK_NEAR(pt(1).first, -pt(2).first, kEps);
        CHECK_NEAR(pt(1).second, -pt(2).second, kEps);
        CHECK_NEAR(pt(3).first, -pt(4).first, kEps);
        CHECK_NEAR(pt(3).second, -pt(4).second, kEps);
        for (std::uint32_t a = 1; a <= 4; ++a)
        {
            CHECK_NEAR(std::fabs(pt(a).first), Drill::kUlRuneAheadYd, kEps);
            CHECK_NEAR(std::fabs(pt(a).second), Drill::kUlRuneLeftYd, kEps);
            for (std::uint32_t b = a + 1; b <= 4; ++b)
                CHECK(std::hypot(pt(a).first - pt(b).first, pt(a).second - pt(b).second) > 2.f * Drill::kUlRuneYd);
        }
        // No hammer during the 12 s channel (paused), and none still live as Judgment falls.
        std::uint32_t const channel = runes[0].startMs;
        for (auto const& [at, n] : perCast)
            CHECK(at + Drill::kUlHammerMs <= channel || at >= channel + Drill::kUlChannelMs);

        // IR6: the Conduit for the channel, 12 yd from her, an add the DPS bots leave alone (it never becomes the
        // favored unit); judged once its grace is out.
        std::vector<At> const conduit = WithTag(2, Drill::kUlTagConduit);
        CHECK(conduit.size() == 1 && conduit[0].startMs == channel);
        std::optional<Drill::PartnerStep> const c = Drill::ParsePartner(Plain(conduit[0].line));
        CHECK(c && !c->tank && c->ms == Drill::kUlChannelMs && c->apart == Drill::kUlConduitYd && c->everyMs > c->ms);
        for (std::uint32_t at = 0; at < c->ms; at += c->tickMs)
            CHECK(Drill::PartnerSelectedFavored(at, c->everyMs));
        CHECK(Drill::PartnerJudged(c->graceMs, c->everyMs, c->graceMs));
    }
}

int main()
{
    TestTable();
    TestParsers();
    TestStepTurn();
    TestRevelosh();
    TestLostDwarves();
    TestIronaya();
    return Report("uldaman_drill_test");
}
