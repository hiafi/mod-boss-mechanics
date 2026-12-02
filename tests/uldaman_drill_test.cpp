// Standalone tests for the Uldaman shapes of src/MechanicDrill.h (Uldaman build §3.9, WP-G1 rows 1-4, WP-G2 rows
// 5-11): the `uldaman-shapes` drill (Revelosh's surges among drifting sparks and the Grounded Shaft's ordered soak, the
// Lost Dwarves' swap under Olaf's step-turning Guard with Volleys, Laps, plays, Shield Bounce and Over the Top,
// Ironaya's colored hammers, Wrath of Light, Judgment's runes by carrier sets and the unmarked Conduit; the Obsidian
// Sentinel's marks and mirrors, the Ancient Stone Keeper's Hides in turn and storms, Galgann's fuses and cave-ins,
// Grimlok's drag, Stack and arcs, the Stone Keepers' heirs and echoes, Archaedas's lanes, Guardians and Warders, the
// hard mode's colored load) against the build spec rows it reproduces (heroic numbers, §7 and §10 rulings) and the
// grammar it adds (partner who=tank, lights turn= and src=, marker pick=tank; anchor=twin, projectile offset=).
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
        if (shape == "chase")
            return Drill::ParseChase(plain)->ms;
        if (shape == "saturated")
            return Drill::ParseSaturated(plain)->ms;
        if (shape == "marker")
            return 0;
        std::uint32_t life = Drill::WarnMs(line) + static_cast<std::uint32_t>(Key(line, "persist", 0.f))
            + Drill::StepRepeatOffsets(line).back();
        if (shape == "projectile")
            life += FlightMs(line);
        if (shape == "linefront")
            life += static_cast<std::uint32_t>(std::lround(Drill::FrontRollMs(line)));
        if (shape == "hide")
            life += static_cast<std::uint32_t>(Key(line, "linger", 3000.f));     // the blockers outlive the resolve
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
        return shape == "lights" || shape == "partner" || shape == "cast" || shape == "marker" || shape == "chase"
            || shape == "saturated";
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
        CHECK(Drill::kUlCycleMs * Drill::kUlCycles == 540000u);
        CHECK(Drill::kUlCycles == Drill::kUlPlannedCycles);

        std::set<std::uint32_t> used;
        for (Drill::Step const& s : d.steps)
        {
            // nine cycles, one boss a cycle (rows 1-4 in 0-2, rows 5-8 in 3-6, rows 9-11 in 7-8)
            std::optional<std::string_view> const cycle = Drill::Value(s.line, "cycle");
            CHECK(cycle && cycle->size() == 3 && cycle->substr(1) == "/9" && (*cycle)[0] >= '0' && (*cycle)[0] <= '8');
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
        // Every tag the drill posts is listed exactly once, and every listed tag is posted but the live-only ones (the
        // boss Logic headers' tags the drill does not model: Galgann's shake 82, the live group failure, and the
        // reported 74, 75, 85, 86), which the drill never posts.
        std::set<std::uint32_t> const liveOnly = Set(std::begin(Drill::kUlLiveOnlyTags),
            std::end(Drill::kUlLiveOnlyTags));
        std::set<std::uint32_t> posted = used;
        for (std::uint32_t t : liveOnly)
        {
            CHECK(used.count(t) == 0 && all.count(t) == 1);
            posted.insert(t);
        }
        CHECK(posted == all);
        CHECK(group.count(Drill::kUlTagShake) == 1 && group.count(Drill::kUlTagFuse) == 1);
        // Row 9's pedestal tags are D8's (StoneKeepersLogic.h KeeperTags: 104-106 by power), all gated.
        for (std::uint32_t t : { Drill::kUlTagPedTrample, Drill::kUlTagPedFaultLine, Drill::kUlTagPedBoulder })
            CHECK(used.count(t) == 1 && bar.count(t) == 1);
        CHECK(bar.size() + group.size() + reported.size() == all.size());
        CHECK(*all.rbegin() == Drill::kUlLastTag);
        CHECK(refs == bar);
        // Each boss owns its block (Revelosh 1-19, the Dwarves 20-39, Ironaya 40-59, the Sentinel 60-69, the Ancient
        // Stone Keeper 70-79, Galgann 80-89, Grimlok 90-99, the Stone Keepers 100-109, Archaedas 110-119, the hard
        // mode 120-139), and each block's tags post in its boss's cycle only.
        std::uint32_t constexpr kBlockFloor[] = { 1, 20, 40, 60, 70, 80, 90, 100, 110 };
        auto const cycleOfTag = [](std::uint32_t t)
        {
            return t < 20 ? 0u : t < 40 ? 1u : t < 60 ? 2u : t < 70 ? 3u : t < 80 ? 4u : t < 90 ? 5u : t < 100 ? 6u
                : t < 110 ? 7u : 8u;
        };
        for (std::uint32_t c = 0; c < Drill::kUlPlannedCycles; ++c)
            for (At const& a : Cycle(c))
                if (std::uint32_t const t = Tag(a.line))
                    CHECK(cycleOfTag(t) == c);
        CHECK(std::string_view(Drill::UlGateOf(60)) == "D4" && std::string_view(Drill::UlGateOf(75)) == "D5"
            && std::string_view(Drill::UlGateOf(85)) == "D6" && std::string_view(Drill::UlGateOf(95)) == "D7"
            && std::string_view(Drill::UlGateOf(105)) == "D8" && std::string_view(Drill::UlGateOf(110)) == "D9"
            && std::string_view(Drill::UlGateOf(125)) == "D9H");
        // Every boss WP is gated by at least one tag; the hard mode is reported only (§3.9 row 11).
        for (std::uint32_t floor : kBlockFloor)
        {
            bool gated = false;
            for (std::uint32_t t : bar)
                gated = gated || Drill::UlGateOf(t) == std::string_view(Drill::UlGateOf(floor));
            CHECK(gated);
        }
        for (std::uint32_t t : all)
            if (t >= 120)
                CHECK(reported.count(t) == 1);
        // The lingering zones are gated lasting shapes (or moving bodies) of their boss.
        for (std::uint32_t t : Drill::kUlLingeringTags)
            CHECK(bar.count(t) == 1);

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
        // Rule 17: every hit that can reach the tank carries a tank percent equal to the others'. Grimlok's fields
        // are the tank's alone and deal nothing (the drag is the read: Saturated judges it).
        std::set<std::uint32_t> const lingering = Set(std::begin(Drill::kUlLingeringTags),
            std::end(Drill::kUlLingeringTags));
        std::set<std::uint32_t> const noWeak = Set(std::begin(Drill::kUlNoWeakTags), std::end(Drill::kUlNoWeakTags));
        CHECK(noWeak.count(Drill::kUlTagChainSpread) == 1);
        for (Drill::Step const& s : d.steps)
            if (Drill::DamageStep(s.line))
            {
                bool const field = Tag(s.line) == Drill::kUlTagField;
                CHECK((Key(s.line, "pct", -1.f) > 0.f) != field);
                CHECK(!field || (Is(s.line, "role", "tank") && Drill::Value(s.line, "persist")));
                CHECK(Key(s.line, "tankpct", -1.f) == Key(s.line, "pct", -2.f));
                // Weakened only below 50% (a hit over 50% is its own penalty: Red, Over the Top), never on a lingering
                // zone (SP's penalty columns: the marks, storms, rubble, fields, arcs, Guardians and cracks) or a
                // penalty "None" hit (Chain Bolt's spread, GK3)
                CHECK(Is(s.line, "weak", "1") == (Key(s.line, "pct", 0.f) < 50.f && !field
                    && !lingering.count(Tag(s.line)) && !noWeak.count(Tag(s.line))));
                // a lasting zone is a lingering one
                if (Drill::Value(s.line, "persist") && !field)
                    CHECK(lingering.count(Tag(s.line)) == 1);
            }
        // Only Marked is a selector.
        for (Drill::Step const& s : d.steps)
            for (char const* key : { "aura", "self", "order" })
                if (std::optional<std::string_view> v = Drill::Value(s.line, key))
                    CHECK(v->substr(0, 6) == "205009");
        // Every cycle that marks (the Shaft's Static, Ironaya's colors, Galgann's Amplify Flames, the hard mode's
        // colors) ends with Marked off everyone after the last shape that reads it; the other cycles mark nobody.
        for (std::uint32_t c : { 0u, 2u, 5u, 8u })
        {
            std::vector<At> const markers = WithShape(c, "marker");
            CHECK(!markers.empty() && Size(markers.back().line) == 0.f);
            for (At const& a : Cycle(c))
                if (ShapeOf(a.line) != "marker"
                    && (Drill::Value(a.line, "aura") || Drill::Value(a.line, "order") || Drill::Value(a.line, "mark")))
                    CHECK(a.endMs <= markers.back().startMs);
        }
        for (std::uint32_t c : { 1u, 3u, 4u, 6u, 7u })
            CHECK(WithShape(c, "marker").empty());
        // RB-29: nothing in this drill walks or blinks the stand-in, so nothing teleports or walks on a resolve
        // instant; it only steps after its tank (chase, the Sentinel's Rubble and Grimlok's drag), back home at the
        // end. Every repeat's cadence is at least its warning + 0.5 s.
        for (Drill::Step const& s : d.steps)
        {
            std::string_view const shape = ShapeOf(s.line);
            CHECK(shape != "walk" && shape != "blink" && shape != "stalk");
            if (shape == "chase")
                CHECK(Is(s.line, "home", "1"));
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
    // ---- WP-G2 ---------------------------------------------------------------------------------------------------
    // A point in the run's frame (x along the facing, y to its left).
    struct P2
    {
        float x = 0.f;
        float y = 0.f;
    };

    float Dist(P2 a, P2 b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    P2 Polar(float r, float deg)
    {
        return { r * std::cos(Geo::DegToRad(deg)), r * std::sin(Geo::DegToRad(deg)) };
    }

    // A point-anchored line or projectile: shift= reads along its turned facing (offset=), it runs `size` yd along it.
    struct Seg
    {
        P2 from;
        P2 to;
        float facingDeg = 0.f;
    };

    Seg SegOf(std::string_view line)
    {
        float const th = Geo::DegToRad(Key(line, "offset", 0.f));
        auto const [a, l] = ShiftOf(line);
        P2 const from{ a * std::cos(th) - l * std::sin(th), a * std::sin(th) + l * std::cos(th) };
        float const len = Size(line);
        return { from, { from.x + len * std::cos(th), from.y + len * std::sin(th) }, Key(line, "offset", 0.f) };
    }

    // The point at the start of a point step (shift= in the run's frame).
    P2 SpotOf(std::string_view line)
    {
        auto const [a, l] = ShiftOf(line);
        return { a, l };
    }

    float BearingDeg(P2 p)
    {
        float const b = Geo::RadToDeg(std::atan2(p.y, p.x));
        return b < 0.f ? b + 360.f : b;
    }

    float TurnDeg(float a, float b)
    {
        float d = std::fmod(std::fabs(a - b), 360.f);
        return d > 180.f ? 360.f - d : d;
    }

    void TestTwinGrammar()
    {
        CHECK(Drill::TwinIndex("twin") == 0u && Drill::TwinIndex("twin:0") == 0u && Drill::TwinIndex("twin:3") == 3u);
        for (char const* bad : { "twin:4", "twin:", "twin:x", "twins", "Twin", "twin:-1", "member", "" })
            CHECK(!Drill::TwinIndex(bad));
        // newest live first, the dead skipped
        CHECK(Drill::TwinPick({ true, true }, 0) == std::optional<std::size_t>(1));
        CHECK(Drill::TwinPick({ true, true }, 1) == std::optional<std::size_t>(0));
        CHECK(!Drill::TwinPick({ true, true }, 2));
        CHECK(Drill::TwinPick({ true, false }, 0) == std::optional<std::size_t>(0));
        CHECK(!Drill::TwinPick({ true, false }, 1));
        CHECK(!Drill::TwinPick({}, 0));
        CHECK(Drill::TwinPick({ false, true, false, true }, 1) == std::optional<std::size_t>(1));
    }

    // Row 5, the Obsidian Sentinel heroic: three 20 s directives, each casting at +3, +9 and +15 s; Excavation's marks
    // all end at the switch to Destruction; the mirrors ride the living shards, one at the Excavation Lance (the
    // backlog shard), two at the Destruction Lance.
    void TestSentinel()
    {
        std::uint32_t const c = 3;
        for (At const& a : Cycle(c))
            if (ShapeOf(a.line) != "partner" && ShapeOf(a.line) != "chase")
            {
                // every cast at a directive's +3, +9 or +15 s (Splinter's landing 2 s after its cast)
                std::uint32_t const at = a.startMs % Drill::kUlDirectiveMs;
                std::uint32_t const cast = Tag(a.line) == Drill::kUlTagSplinter
                    || (Tag(a.line) == Drill::kUlTagExcavation && ShapeOf(a.line) == "circle" && at == 11000)
                    || (Tag(a.line) == Drill::kUlTagMarks && Is(a.line, "at", "prev")) ? at - 2000 : at;
                CHECK(std::find(std::begin(Drill::kUlDirectiveCastsMs), std::end(Drill::kUlDirectiveCastsMs), cast)
                    != std::end(Drill::kUlDirectiveCastsMs));
            }
        // Excavation's marks: Rubble, Pit and Trench, all gone at the switch (19.5 s of 20)
        std::vector<At> const marks = WithTag(c, Drill::kUlTagMarks);
        CHECK(marks.size() == 3);
        for (At const& m : marks)
        {
            CHECK(m.startMs < Drill::kUlDirectiveMs && m.endMs == Drill::kUlDirectiveMs - 500);
            CHECK(m.endMs > m.resolveMs);
        }
        CHECK(Size(marks[0].line) == Drill::kUlRubbleYd && Size(marks[1].line) == Drill::kUlPitYd
            && Key(marks[2].line, "width", 0.f) == Drill::kUlTrenchWidthYd);
        // the Trench lies along the Lance (the same member, frozen at the same instant)
        std::vector<At> const exc = WithTag(c, Drill::kUlTagExcavation);
        CHECK(exc.size() == 3 && exc.back().startMs == marks[2].startMs && Is(marks[2].line, "pick", "same"));
        // the shards: a backlog shard the whole cycle and a new one from Splinter's landing
        std::vector<At> const shards = WithTag(c, Drill::kUlTagShard);
        CHECK(shards.size() == 2);
        std::vector<At> const splinter = WithTag(c, Drill::kUlTagSplinter);
        CHECK(splinter.size() == 1 && shards[1].startMs == splinter[0].resolveMs);
        for (At const& sh : shards)
        {
            std::optional<Drill::PartnerStep> const p = Drill::ParsePartner(Plain(sh.line));
            CHECK(p && !p->tank && p->everyMs > p->ms);
        }
        // the mirrors: from each living shard to its nearest player (the shard's victim), as the Lance
        std::vector<At> const mirrors = WithTag(c, Drill::kUlTagMirror);
        CHECK(mirrors.size() == 3);
        for (At const& m : mirrors)
        {
            CHECK(Is(m.line, "to", "member") && Is(m.line, "pick", "tank"));
            std::optional<std::string_view> const anchor = Drill::Value(m.line, "anchor");
            CHECK(anchor && Drill::TwinIndex(*anchor));
            std::uint32_t live = 0;
            for (At const& sh : shards)
                live += sh.startMs <= m.startMs && sh.endMs >= m.resolveMs ? 1 : 0;
            CHECK(*Drill::TwinIndex(*anchor) < live);
            // a mirror goes with a Lance, the same shape
            bool lance = false;
            for (At const& a : Cycle(c))
                lance = lance || (a.startMs == m.startMs && ShapeOf(a.line) == "line" && Is(a.line, "fix", "1")
                    && Key(a.line, "width", 0.f) == Key(m.line, "width", 1.f) && Size(a.line) == Size(m.line)
                    && Key(a.line, "pct", 0.f) == Key(m.line, "pct", 1.f));
            CHECK(lance);
        }
        CHECK(mirrors[0].startMs < Drill::kUlDirectiveMs && mirrors[1].startMs == mirrors[2].startMs);
        // the Slam and the donut, the Lance 5 yd to the wall, Reconstitute to kick
        std::vector<At> const slams = WithTag(c, Drill::kUlTagSlam);
        CHECK(slams.size() == 2 && ShapeOf(slams[0].line) == "circle" && Size(slams[0].line) == Drill::kUlSlamYd
            && ShapeOf(slams[1].line) == "donut" && Size(slams[1].line) == Drill::kUlDonutOuterYd
            && Key(slams[1].line, "inner", 0.f) == Drill::kUlDonutInnerYd);
        CHECK(WithTag(c, Drill::kUlTagLance).size() == 1
            && Key(WithTag(c, Drill::kUlTagLance)[0].line, "width", 0.f) == Drill::kUlLanceWidthYd);
        std::vector<At> const kick = WithTag(c, Drill::kUlTagReconstitute);
        CHECK(kick.size() == 1 && ShapeOf(kick[0].line) == "cast" && Is(kick[0].line, "kick", "1")
            && kick[0].startMs >= 2 * Drill::kUlDirectiveMs);
        // the stand-in follows its tank off the Rubble, and is home before Destruction
        std::vector<At> const chase = WithShape(c, "chase");
        CHECK(chase.size() == 1 && chase[0].endMs <= Drill::kUlDirectiveMs && chase[0].endMs >= marks[0].resolveMs);
    }

    // Row 6, the Ancient Stone Keeper heroic: gales of two, three and four Hides (ruling 36), each source 90 degrees
    // on from the last and 3 s later, every Hide registered at the gale's start, taken in turn and watching the
    // storms; the storms slide downwind into a lee of the gale's first source during its cast and stay.
    void TestStoneKeeper()
    {
        std::uint32_t const c = 4;
        std::map<std::uint32_t, std::vector<At>> gales;
        for (At const& a : WithShape(c, "hide"))
            gales[a.startMs].push_back(a);
        CHECK(gales.size() == 3);
        std::vector<std::size_t> sizes;
        std::uint32_t lastResolve = 0;
        for (auto const& [start, hides] : gales)
        {
            sizes.push_back(hides.size());
            CHECK(start >= lastResolve);
            for (std::size_t k = 0; k < hides.size(); ++k)
            {
                std::string_view const line = hides[k].line;
                CHECK(Drill::WarnMs(line) == Drill::kUlGaleMs + static_cast<std::uint32_t>(k) * Drill::kUlVeerMs);
                CHECK(Tag(line) == (k == 0 ? Drill::kUlTagGale : Drill::kUlTagVeer));
                CHECK(Is(line, "inturn", "1") && Is(line, "watch", "1"));
                CHECK(Key(line, "blockers", 0.f) == static_cast<float>(Drill::kUlPillars));
                CHECK(Key(line, "pct", 0.f) == 90.f);
                std::optional<Drill::PolarSpec> const from = Drill::ParseFrom(*Drill::Value(line, "from"));
                CHECK(from && from->yd >= 21.f && from->yd <= 24.f);
                if (k > 0)
                {
                    std::optional<Drill::PolarSpec> const prev = Drill::ParseFrom(*Drill::Value(hides[k - 1].line,
                        "from"));
                    CHECK(TurnDeg(from->second, prev->second) == 90.f);
                }
                lastResolve = std::max(lastResolve, hides[k].resolveMs);
            }
        }
        CHECK((sizes == std::vector<std::size_t>{ 2, 3, 4 }));
        // Scouring Sands only between gales (never while a Hide is pending)
        for (At const& f : WithTag(c, Drill::kUlTagScouring))
            for (auto const& [start, hides] : gales)
                CHECK(f.resolveMs <= start || f.startMs >= hides.back().resolveMs);
        // the storms: each lasting storm lies in a lee of its gale's first source (a pillar 11 yd out, the spot 5.5 yd
        // past its center away from the source), registered so it stands there before that Hide resolves; its slide
        // runs downwind (away from the source) into that spot
        std::vector<At> storms;
        std::vector<At> slides;
        for (At const& a : WithTag(c, Drill::kUlTagStorm))
            (ShapeOf(a.line) == "circle" ? storms : slides).push_back(a);
        CHECK(storms.size() == 4 && slides.size() == 4);
        for (At const& st : storms)
        {
            CHECK(Size(st.line) == Drill::kUlStormYd);
            std::vector<At> const* gale = nullptr;
            for (auto const& [start, hides] : gales)
                if (start <= st.startMs && st.startMs < hides.front().resolveMs)
                    gale = &hides;
            CHECK(gale != nullptr);
            if (!gale)
                continue;
            CHECK(st.resolveMs < gale->front().resolveMs);
            std::optional<Drill::PolarSpec> const from = Drill::ParseFrom(*Drill::Value(gale->front().line, "from"));
            P2 const src = Polar(from->yd, from->second);
            float const apart = Key(gale->front().line, "apart", 0.f);
            float best = 99.f;
            for (std::uint32_t i = 0; i < Drill::kUlPillars; ++i)
            {
                P2 const b = Polar(apart, 360.f * static_cast<float>(i) / static_cast<float>(Drill::kUlPillars));
                float const d = Dist(b, src);
                P2 const lee{ b.x + (b.x - src.x) / d * 5.5f, b.y + (b.y - src.y) / d * 5.5f };
                best = std::min(best, Dist(lee, SpotOf(st.line)));
            }
            CHECK(best < 0.2f);
            // its slide ends on it, downwind, at the drift speed, arriving within the gale's first Hide
            bool slid = false;
            for (At const& sl : slides)
            {
                Seg const g = SegOf(sl.line);
                if (Dist(g.to, SpotOf(st.line)) > 0.2f)
                    continue;
                slid = true;
                CHECK(Key(sl.line, "speed", 0.f) == Drill::kUlStormDriftYdS);
                CHECK(Key(sl.line, "width", 0.f) == 2.f * Drill::kUlStormYd);
                CHECK(TurnDeg(g.facingDeg, BearingDeg({ -src.x, -src.y })) < 1.f);
                CHECK(sl.endMs <= gale->front().resolveMs);
            }
            CHECK(slid);
        }
    }

    // Row 7, Galgann heroic: every fuse a crawling touch Soak from him to a charge 16 yd out at 4 yd/s, its life the
    // run (so the miss and the cave-in land together), the Amplify carrier excluded, the cave-in's half circle at the
    // charge facing back into the cave; one fuse, then two at once; a charge's rubble burning all cycle.
    void TestGalgann()
    {
        std::uint32_t const c = 5;
        std::vector<At> const fuses = WithTag(c, Drill::kUlTagFuse);
        std::vector<At> const caveIns = WithTag(c, Drill::kUlTagCaveIn);
        CHECK(fuses.size() == 5 && caveIns.size() == fuses.size());
        std::map<std::uint32_t, int> perLighting;
        for (std::size_t i = 0; i < fuses.size(); ++i)
        {
            std::string_view const f = fuses[i].line;
            ++perLighting[fuses[i].startMs];
            CHECK(ShapeOf(f) == "crawl" && Is(f, "aura", "205009:0:0") && Key(f, "need", 0.f) == 1.f);
            CHECK(Key(f, "speed", 0.f) == Drill::kUlFuseSpeedYdS && Key(f, "yd", 0.f) == Drill::kUlChargeYd);
            std::optional<Drill::PolarSpec> const from = Drill::ParseFrom(*Drill::Value(f, "from"));
            float const bearing = Key(f, "bearing", -1.f);
            CHECK(from && from->second == bearing);
            float const runMs = (Drill::kUlChargeYd - from->yd) / Drill::kUlFuseSpeedYdS * 1000.f;
            CHECK_NEAR(static_cast<float>(Drill::WarnMs(f)), runMs, 1.f);
            CHECK(Drill::WarnMs(f) >= 1500u);
            // its cave-in: registered with it, landing as it arrives, on the charge, facing back into the cave
            At const& cave = caveIns[i];
            CHECK(cave.startMs == fuses[i].startMs && cave.resolveMs == fuses[i].resolveMs);
            CHECK(Size(cave.line) == Drill::kUlCaveInYd && Key(cave.line, "angle", 0.f) == 180.f);
            CHECK(Dist(SpotOf(cave.line), Polar(Drill::kUlChargeYd, bearing)) < 0.1f);
            CHECK(TurnDeg(Key(cave.line, "offset", 0.f), bearing + 180.f) < 0.5f);
        }
        std::vector<int> counts;
        for (auto const& [at, n] : perLighting)
            counts.push_back(n);
        CHECK((counts == std::vector<int>{ 1, 2, 2 }));
        // never two fuses to one charge at once
        for (std::size_t i = 0; i < fuses.size(); ++i)
            for (std::size_t j = i + 1; j < fuses.size(); ++j)
                if (fuses[i].startMs == fuses[j].startMs)
                    CHECK(Key(fuses[i].line, "bearing", 0.f) != Key(fuses[j].line, "bearing", 0.f));
        // the Amplify carrier is set before the first fuse and kept through every fuse's run
        std::vector<At> const markers = WithShape(c, "marker");
        CHECK(markers.front().startMs <= fuses.front().startMs && Size(markers.front().line) == 1.f);
        for (At const& m : markers)
            for (At const& f : fuses)
                CHECK(m.startMs <= f.startMs || m.startMs >= f.endMs);
        // the rubble: a blown charge's half circle burning all cycle; firebombs under everyone
        std::vector<At> const rubble = WithTag(c, Drill::kUlTagRubble);
        CHECK(rubble.size() == 1 && rubble[0].startMs == 0 && rubble[0].endMs >= Drill::kUlCycleMs - 1000);
        for (At const& b : WithTag(c, Drill::kUlTagFirebomb))
            CHECK(Is(b.line, "at", "each") && Size(b.line) == Drill::kUlFirebombYd);
    }

    // Row 8, Grimlok heroic: the stand-in follows its tank out of every field (tank only, at his feet) and fails the
    // tank while it stands in one; the basilisk twin beside it; the Windfury Stack for the ranged and the healer on
    // the first field; Magma landings and fields on the totem spots; an arc between every pair of standing totems,
    // never more than six, six at the peak.
    void TestGrimlok()
    {
        std::uint32_t const c = 6;
        std::vector<At> const chase = WithShape(c, "chase");
        std::vector<At> const sat = WithShape(c, "saturated");
        std::vector<At> const fields = WithTag(c, Drill::kUlTagField);
        CHECK(chase.size() == 1 && sat.size() == 1 && fields.size() == 3);
        for (At const& f : fields)
        {
            CHECK(Is(f.line, "at", "target") && Is(f.line, "role", "tank") && Size(f.line) == Drill::kUlFieldYd);
            CHECK(chase[0].startMs <= f.startMs && chase[0].endMs >= f.endMs && sat[0].endMs >= f.endMs);
            CHECK(f.endMs - f.resolveMs <= Drill::kUlTotemMs);
        }
        CHECK(fields[1].startMs - fields[0].startMs == Drill::kUlPlantEveryMs);
        std::vector<At> const wind = WithTag(c, Drill::kUlTagWindfury);
        CHECK(wind.size() == 1 && ShapeOf(wind[0].line) == "stack" && Is(wind[0].line, "role", "rangedheal")
            && wind[0].startMs == fields[0].startMs && Is(wind[0].line, "at", "target")
            && Size(wind[0].line) == Drill::kUlFieldYd && wind[0].endMs == fields[0].endMs);
        std::vector<At> const basilisk = WithTag(c, Drill::kUlTagBasilisk);
        CHECK(basilisk.size() == 1 && ShapeOf(basilisk[0].line) == "partner");
        // the totems: H1 at the start (the first field's spot), the Magma spots from the landings
        std::vector<P2> totems{ { 0.f, 0.f }, { -6.f, -10.f } };
        std::vector<At> const throws = WithTag(c, Drill::kUlTagMagmaThrow);
        std::vector<At> const magma = WithTag(c, Drill::kUlTagMagma);
        CHECK(throws.size() == 2 && magma.size() == 2);
        for (std::size_t i = 0; i < throws.size(); ++i)
        {
            totems.push_back(SpotOf(throws[i].line));
            CHECK(Size(throws[i].line) == Drill::kUlMagmaYd && Size(magma[i].line) == Drill::kUlMagmaYd);
            CHECK(Dist(SpotOf(throws[i].line), SpotOf(magma[i].line)) < 1e-3f && magma[i].startMs == throws[i].startMs);
        }
        // every arc runs between two totem spots, after the second of them stands
        std::vector<At> const arcs = WithTag(c, Drill::kUlTagArc);
        CHECK(arcs.size() == Drill::kUlMaxArcs);
        std::set<std::pair<int, int>> pairs;
        for (At const& a : arcs)
        {
            CHECK(Key(a.line, "width", 0.f) == Drill::kUlArcWidthYd);
            Seg const g = SegOf(a.line);
            int from = -1;
            int to = -1;
            for (std::size_t t = 0; t < totems.size(); ++t)
            {
                if (Dist(g.from, totems[t]) < 0.15f)
                    from = static_cast<int>(t);
                if (Dist(g.to, totems[t]) < 0.15f)
                    to = static_cast<int>(t);
            }
            CHECK(from >= 0 && to >= 0 && from != to);
            pairs.insert({ std::min(from, to), std::max(from, to) });
            CHECK(a.resolveMs >= throws[0].resolveMs);
        }
        CHECK(pairs.size() == Drill::kUlMaxArcs);
        std::uint32_t peak = 0;
        for (std::uint32_t t = 0; t < Drill::kUlCycleMs; t += 500)
        {
            std::uint32_t live = 0;
            for (At const& a : arcs)
                live += a.resolveMs <= t && t < a.endMs ? 1 : 0;
            CHECK(live <= Drill::kUlMaxArcs);
            peak = std::max(peak, live);
        }
        CHECK(peak == Drill::kUlMaxArcs);
        // Chain Bolt: a kick with its spread, 25 s apart
        std::vector<At> const bolts = WithTag(c, Drill::kUlTagChainBolt);
        std::vector<At> const spreads = WithTag(c, Drill::kUlTagChainSpread);
        CHECK(bolts.size() == 3 && spreads.size() == 3);
        for (std::size_t i = 0; i < bolts.size(); ++i)
        {
            CHECK(Is(bolts[i].line, "kick", "1") && spreads[i].startMs == bolts[i].startMs);
            if (i)
                CHECK(bolts[i].startMs - bolts[i - 1].startMs >= 25000u);
        }
        CHECK(WithTag(c, Drill::kUlTagSpikes).size() == 9);
    }

    // Row 9, the Stone Keepers heroic: the awake Keeper and its heirs on the stand-in (+15% per Inherited Core), a
    // Core Burst on each corpse, the sleepers' Restless Ring from their pedestals, and once a Keeper has died its
    // pedestal's echo (after its Core Burst, from where it stood).
    void TestStoneKeepers()
    {
        std::uint32_t const c = 7;
        std::vector<At> const bursts = WithTag(c, Drill::kUlTagCoreBurst);
        CHECK(bursts.size() == 2);
        for (At const& b : bursts)
            CHECK(Is(b.line, "at", "target") && Size(b.line) == Drill::kUlCoreBurstYd
                && Drill::WarnMs(b.line) == 3000u);
        auto const cores = [&bursts](std::uint32_t at)
        {
            std::uint32_t n = 0;
            for (At const& b : bursts)
                n += b.resolveMs <= at ? 1 : 0;
            return n;
        };
        // the stand-in's own powers grow 15% a core (60%, 69%, 78%)
        for (std::uint32_t tag : { Drill::kUlTagTrample, Drill::kUlTagFaultLine })
            for (At const& a : WithTag(c, tag))
                if (Is(a.line, "at", "target"))
                    CHECK_NEAR(Key(a.line, "pct", 0.f), 60.f * (1.f + 0.15f * static_cast<float>(cores(a.startMs))),
                        0.01f);
        for (At const& t : WithTag(c, Drill::kUlTagTrample))
            CHECK(Size(t.line) == Drill::kUlTrampleYd && Is(t.line, "at", "target"));
        // pedestals 14 yd round the altar, 14 yd behind the start
        P2 const altar{ -Drill::kUlKeeperRingYd, 0.f };
        auto const onPedestal = [&altar](P2 p)
        {
            return std::fabs(Dist(p, altar) - Drill::kUlKeeperRingYd) < 0.1f;
        };
        // The awake Keeper's casts (100-102) on the stand-in; a pedestal's (104-106 by power, StoneKeepersLogic.h
        // KeeperTags: a sleeper's Restless Ring and a dead Keeper's echo alike) from its pedestal, never the stand-in's
        // own spot (the heirs stay on it, so the first Keeper's echo stands one pedestal round the ring, P3).
        for (At const& f : WithTag(c, Drill::kUlTagFaultLine))
            CHECK(Size(f.line) == Drill::kUlFaultLineYd && Key(f.line, "width", 0.f) == 4.f && Is(f.line, "fix", "1")
                && Is(f.line, "at", "target"));
        for (std::uint32_t tag : { Drill::kUlTagBoulder, Drill::kUlTagPedBoulder })
            for (At const& b : WithTag(c, tag))
                CHECK(ShapeOf(b.line) == "stack" && Size(b.line) == Drill::kUlBoulderYd && Is(b.line, "at", "member"));
        P2 const p1{ -14.f, 14.f };
        P2 const p3{ -14.f, -14.f };
        // P1's Fault Line Keeper sleeps until the first core reaches it and is dead after the second: its pedestal
        // casts only then (the Restless Ring, then the echo)
        std::vector<At> const pedLines = WithTag(c, Drill::kUlTagPedFaultLine);
        CHECK(pedLines.size() >= 2);
        bool sleeper = false;
        bool echo = false;
        for (At const& f : pedLines)
        {
            CHECK(Size(f.line) == Drill::kUlFaultLineYd && Key(f.line, "width", 0.f) == 4.f && Is(f.line, "fix", "1"));
            CHECK(!Drill::Value(f.line, "at") && onPedestal(SpotOf(f.line)) && Dist(SpotOf(f.line), p1) < 0.1f
                && Key(f.line, "pct", 0.f) == 60.f);
            CHECK(f.startMs < bursts[0].resolveMs || f.startMs >= bursts[1].resolveMs);
            sleeper = sleeper || f.startMs < bursts[0].resolveMs;
            echo = echo || f.startMs >= bursts[1].resolveMs;
        }
        CHECK(sleeper && echo);
        // P2's Boulder Keeper sleeps until the second core: its Restless Ring Boulders come before that
        std::vector<At> const pedBoulders = WithTag(c, Drill::kUlTagPedBoulder);
        CHECK(pedBoulders.size() >= 2);
        for (At const& b : pedBoulders)
            CHECK(b.startMs < bursts[1].resolveMs);
        // the first Keeper's (Trample) echo: after its death, 8 yd on a pedestal one round the ring (P3), not the fight
        std::vector<At> const pedTramples = WithTag(c, Drill::kUlTagPedTrample);
        CHECK(pedTramples.size() >= 2);
        for (At const& e : pedTramples)
        {
            P2 const at = SpotOf(e.line);
            CHECK(ShapeOf(e.line) == "circle" && Size(e.line) == Drill::kUlTrampleYd && onPedestal(at)
                && Dist(at, p3) < 0.1f && Dist(at, {}) > 19.f);
            CHECK(e.startMs >= bursts[0].resolveMs);
            CHECK(!Drill::Value(e.line, "at") && Key(e.line, "pct", 0.f) == 60.f);
        }
    }

    // Row 10, Archaedas heroic: nine marchers on chords of the 31 yd ring (at least 90 degrees around), three a wake;
    // each wake's Shatterpoint on the crossing of two of its lanes, its warning the time both marchers meet there;
    // six Guardians out and back on the star chords, four Warders at 2 yd/s with their cracks behind them.
    void TestArchaedas()
    {
        std::uint32_t const c = 8;
        std::vector<At> const lanes = WithTag(c, Drill::kUlTagMarcher);
        CHECK(lanes.size() == Drill::kUlMarchers);
        std::map<std::uint32_t, std::vector<At>> wakes;
        for (At const& l : lanes)
        {
            Seg const g = SegOf(l.line);
            CHECK_NEAR(std::hypot(g.from.x, g.from.y), Drill::kUlRingYd, 0.1f);
            CHECK_NEAR(std::hypot(g.to.x, g.to.y), Drill::kUlRingYd, 0.1f);
            CHECK(TurnDeg(BearingDeg(g.from), BearingDeg(g.to)) >= 90.f);
            CHECK(Key(l.line, "speed", 0.f) == Drill::kUlMarchYdS && Drill::WarnMs(l.line) == Drill::kUlLaneDrawMs);
            wakes[l.startMs].push_back(l);
        }
        CHECK(wakes.size() == 3);
        std::vector<At> const shatters = WithTag(c, Drill::kUlTagShatter);
        CHECK(shatters.size() == 3);
        for (At const& sp : shatters)
        {
            CHECK(Size(sp.line) == Drill::kUlShatterYd);
            CHECK(wakes.count(sp.startMs) == 1);
            // two lanes of the wake reach the circle's center at its resolve
            int meeting = 0;
            for (At const& l : wakes[sp.startMs])
            {
                Seg const g = SegOf(l.line);
                P2 const p = SpotOf(sp.line);
                // distance of the center from the lane, and the time its marcher gets there
                float const len = Size(l.line);
                float const ux = (g.to.x - g.from.x) / len;
                float const uy = (g.to.y - g.from.y) / len;
                float const along = (p.x - g.from.x) * ux + (p.y - g.from.y) * uy;
                float const off = std::fabs(-(p.x - g.from.x) * uy + (p.y - g.from.y) * ux);
                float const arrive = static_cast<float>(Drill::WarnMs(l.line)) + along / Drill::kUlMarchYdS * 1000.f;
                if (off < 0.2f && std::fabs(arrive - static_cast<float>(Drill::WarnMs(sp.line))) < 50.f)
                    ++meeting;
            }
            CHECK(meeting == 2);
        }
        std::vector<At> const guardians = WithTag(c, Drill::kUlTagGuardian);
        CHECK(guardians.size() == Drill::kUlGuardians);
        for (At const& g : guardians)
        {
            Seg const s = SegOf(g.line);
            CHECK(Is(g.line, "back", "1"));
            // a star chord: both ends on the posts (17.85 yd), 8-10 yd from him at its nearest
            CHECK_NEAR(std::hypot(s.from.x, s.from.y), 17.85f, 0.1f);
            CHECK_NEAR(std::hypot(s.to.x, s.to.y), 17.85f, 0.1f);
            P2 const mid{ (s.from.x + s.to.x) / 2.f, (s.from.y + s.to.y) / 2.f };
            CHECK(std::hypot(mid.x, mid.y) >= 8.f && std::hypot(mid.x, mid.y) <= 10.f);
        }
        std::vector<At> const warders = WithTag(c, Drill::kUlTagWarder);
        std::vector<At> const cracks = WithTag(c, Drill::kUlTagCrack);
        CHECK(warders.size() == Drill::kUlWarders && cracks.size() == 3 * Drill::kUlWarders);
        for (At const& w : warders)
        {
            Seg const s = SegOf(w.line);
            CHECK(Key(w.line, "speed", 0.f) == Drill::kUlWarderYdS);
            CHECK(std::hypot(s.from.x, s.from.y) >= 30.5f && std::hypot(s.from.x, s.from.y) <= 33.5f);
            // its cracks: along its leg, each lasting 8 s from the moment it leaves the length
            int found = 0;
            for (At const& k : cracks)
            {
                Seg const g = SegOf(k.line);
                if (TurnDeg(g.facingDeg, s.facingDeg) > 0.1f)
                    continue;
                float const along = std::hypot(g.from.x - s.from.x, g.from.y - s.from.y);
                float const off = std::fabs(-(g.from.x - s.from.x) * std::sin(Geo::DegToRad(s.facingDeg))
                    + (g.from.y - s.from.y) * std::cos(Geo::DegToRad(s.facingDeg)));
                if (off > 0.2f)
                    continue;
                ++found;
                CHECK(k.startMs == w.startMs && Key(k.line, "persist", 0.f) == static_cast<float>(Drill::kUlCrackMs));
                float const leaves = static_cast<float>(Drill::WarnMs(w.line))
                    + (along + Size(k.line)) / Drill::kUlWarderYdS * 1000.f;
                CHECK(std::fabs(static_cast<float>(Drill::WarnMs(k.line)) - leaves) <= 100.f);
            }
            CHECK(found == 3);
        }
        std::vector<At> const tremor = WithTag(c, Drill::kUlTagTremor);
        CHECK(tremor.size() == 2 && Size(tremor[0].line) == Drill::kUlTremorYd);
        // the heroic half ends before the hard mode's colors go out
        for (std::uint32_t tag : { Drill::kUlTagMarcher, Drill::kUlTagGuardian, Drill::kUlTagWarder })
            for (At const& a : WithTag(c, tag))
                CHECK(a.endMs <= WithShape(c, "marker").front().startMs + 1000);
    }

    // Row 11, the Makers' Lights' load (reported): the colors as Ironaya's; twenty colored lanes (F-2e: the pull's
    // wake of six, then the 20% wake of fourteen, twice heroic's 3 and 7) each hitting the other color only, the
    // colors split evenly in every wake (each player's other color is heroic's count); a hammer of each color with its
    // other-color zone; the walls in pairs, complementary gaps (side=other) on the two colors, 8 s apart from opposite
    // sides, the fourteen between them.
    void TestHardMode()
    {
        std::uint32_t const c = 8;
        std::vector<At> const lanes = WithTag(c, Drill::kUlTagHmLane);
        CHECK(lanes.size() == Drill::kUlHmLanes);
        std::map<std::uint32_t, int> wakes;
        std::map<std::uint32_t, int> holyLanes;
        for (At const& l : lanes)
        {
            ++wakes[l.startMs];
            auto const [lo, hi] = Band(l.line);
            bool const holy = lo == Drill::kUlArcaneLow && hi == Drill::kUlArcaneHigh;  // a Holy lane hits Arcane
            holyLanes[l.startMs] += holy ? 1 : 0;
            CHECK(holy || (lo == Drill::kUlHolyLow && hi == Drill::kUlHolyHigh));
            CHECK(Is(l.line, "school", holy ? "holy" : "arcane"));
            Seg const g = SegOf(l.line);
            CHECK_NEAR(std::hypot(g.from.x, g.from.y), Drill::kUlRingYd, 0.1f);
            CHECK(TurnDeg(BearingDeg(g.from), BearingDeg(g.to)) >= 89.9f);
        }
        std::vector<int> counts;
        for (auto const& [at, n] : wakes)
        {
            counts.push_back(n);
            CHECK(holyLanes[at] * 2 == n);
        }
        std::vector<int> const want(std::begin(Drill::kUlHmWakes), std::end(Drill::kUlHmWakes));
        CHECK((counts == std::vector<int>{ 6, 14 }) && counts == want);
        std::vector<At> const hammers = WithTag(c, Drill::kUlTagHmHammer);
        std::vector<At> const wrong = WithTag(c, Drill::kUlTagHmWrongColor);
        CHECK(hammers.size() == 2 && wrong.size() == 2);
        for (std::size_t i = 0; i < hammers.size(); ++i)
        {
            auto const [lo, hi] = Band(hammers[i].line);
            auto const [olo, ohi] = Band(wrong[i].line);
            CHECK(ShapeOf(hammers[i].line) == "soak" && Is(wrong[i].line, "pick", "same"));
            CHECK(lo != olo && hi != ohi);
            CHECK(Key(hammers[i].line, "need", 0.f) == (lo == Drill::kUlHolyLow ? 2.f : 3.f));
        }
        std::vector<At> const walls = WithTag(c, Drill::kUlTagHmWall);
        CHECK(walls.size() == 4);
        for (std::size_t i = 0; i + 1 < walls.size(); i += 2)
        {
            CHECK(walls[i].startMs == walls[i + 1].startMs && Is(walls[i + 1].line, "side", "other")
                && !Drill::Value(walls[i].line, "side"));
            CHECK(Band(walls[i].line) != Band(walls[i + 1].line));
            CHECK(Key(walls[i].line, "facing", 0.f) == Key(walls[i + 1].line, "facing", 0.f));
        }
        // each wall as live (F-2d; ArchaedasHardModeLogic.h Tune: 70 yd across from 35 yd behind the middle, over
        // after 70 yd at 10 yd/s, 4 yd pieces, Physical, 80%): two fronts on one cut, the side=other one right after
        for (At const& w : walls)
        {
            CHECK(ShapeOf(w.line) == "linefront" && Size(w.line) == Drill::kUlWallYd
                && Key(w.line, "width", 0.f) == Drill::kUlWallYd
                && Key(w.line, "segments", 0.f) == Drill::kUlWallSegmentYd
                && Key(w.line, "speed", 0.f) == Drill::kUlWallYdS && Is(w.line, "school", "physical")
                && Key(w.line, "pct", 0.f) == 80.f && !Drill::Value(w.line, "gap"));
        }
        CHECK(walls[2].startMs - walls[0].startMs == Drill::kUlWallEveryMs);
        CHECK(walls[0].startMs < wakes.rbegin()->first && wakes.rbegin()->first < walls[2].startMs);
        CHECK(TurnDeg(Key(walls[0].line, "facing", 0.f), Key(walls[2].line, "facing", 0.f)) == 180.f);
        // the colors before the first colored shape, both colors present (tank Arcane, healer Holy)
        std::vector<At> const markers = WithShape(c, "marker");
        CHECK(markers.size() == 6 && Is(markers[0].line, "pick", "tank") && Size(markers[0].line) == 3.f
            && Is(markers[1].line, "pick", "healer") && Size(markers[1].line) == 1.f);
        CHECK(markers[0].startMs <= lanes.front().startMs);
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
    TestTwinGrammar();
    TestSentinel();
    TestStoneKeeper();
    TestGalgann();
    TestGrimlok();
    TestStoneKeepers();
    TestArchaedas();
    TestHardMode();
    return Report("uldaman_drill_test");
}
