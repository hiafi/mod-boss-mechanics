// Standalone tests for the Wailing Caverns drills (Wailing Caverns build §3.9 row 1, WP G1-A): `wailing-caverns-shapes`
// in src/MechanicDrill.h (row 1, the phased bot: two 60 s cycles) and the drill-only step `dream` with its pure rules
// (ParseDream, the portal's bot order copied from the kit, the dream object's hold, the wake reasons, the cast watch's
// verdicts, the combat judge's tag, the wrong-taker judge). Every step's parse through the live `.mech test` parser is
// drill_parse_test's and the generic checks (start order, every step over inside its cycle) are drill_test's; this
// test adds the tag block and the bar arrays, the row's timeline (the dream shapes land on dreamers, the awake shapes
// on the waking) and the rules the runner (MechanicCommand.cpp ScheduleDream, NoteDrillCastCheck) reads.
// Build: tests/run.sh (or the same g++ line by hand).

#include "check.h"
#include "BossMechanicsIds.h"
#include "MechanicDrill.h"
#include "MechanicGeometry.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using namespace BossMechanics;

namespace
{
    constexpr float kEps = 0.02f;

    std::string_view ShapeOf(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        return t.empty() ? std::string_view() : t[0];
    }

    std::uint32_t Tag(std::string_view line)
    {
        std::optional<std::string_view> const v = Drill::Value(line, "tag");
        return v ? Drill::DigitsNumber(*v).value_or(0u) : 0u;
    }

    bool Is(std::string_view line, std::string_view key, std::string_view value)
    {
        std::optional<std::string_view> const v = Drill::Value(line, key);
        return v && *v == value;
    }

    float WarnMs(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        return t.size() >= 3 ? Drill::Number(t[2]).value_or(-1.f) : -1.f;
    }

    template <std::size_t N>
    std::set<std::uint32_t> SetOf(std::uint32_t const (&a)[N])
    {
        return std::set<std::uint32_t>(a, a + N);
    }

    Drill::Def const& Shapes()
    {
        Drill::Def const* d = Drill::Find("wailing-caverns-shapes");
        CHECK(d != nullptr);
        return *d;
    }

    // The steps of one cycle (cycle=<k>/2), with their start offsets.
    std::vector<std::pair<std::uint32_t, std::string_view>> CycleSteps(std::uint32_t cycle)
    {
        Drill::Def const& d = Shapes();
        std::vector<std::optional<std::uint32_t>> const at = Drill::StepOffsets(d, cycle);
        std::vector<std::pair<std::uint32_t, std::string_view>> out;
        for (std::size_t i = 0; i < d.steps.size(); ++i)
            if (at[i])
                out.emplace_back(*at[i], std::string_view(d.steps[i].line));
        return out;
    }

    Drill::PortalCandidate Bot(std::uint64_t guid, Drill::PortalRole role, float dist = 10.f)
    {
        Drill::PortalCandidate c;
        c.guid = guid;
        c.role = role;
        c.distYd = dist;
        return c;
    }

    Drill::PortalCandidate Human(std::uint64_t guid, Drill::PortalRole role, float dist = 10.f)
    {
        Drill::PortalCandidate c = Bot(guid, role, dist);
        c.bot = false;
        return c;
    }

    bool Contains(std::vector<std::uint64_t> const& v, std::uint64_t g)
    {
        return std::find(v.begin(), v.end(), g) != v.end();
    }

    // ---- the tag block and the bars --------------------------------------------------------------------------------

    void TestTags()
    {
        CHECK(Drill::kWcTagPortal == 640 && Drill::kWcTagDreamZone == 641 && Drill::kWcTagDreamSoak == 642
            && Drill::kWcTagDreamJob == 643 && Drill::kWcTagAwakeZone == 644 && Drill::kDreamTagStaleCast == 645
            && Drill::kDreamTagCrossPick == 646 && Drill::kDreamTagCombatLost == 647
            && Drill::kDreamTagCombatLostOpenWorld == 648 && Drill::kDreamTagWrongTaker == 649);
        CHECK(Drill::kWcFirstTag == Drill::kDmnLastTag + 1 && Drill::kWcRow1LastTag == 649u);
        CHECK(Drill::kWcDreamingAura == 219440u);

        std::set<std::uint32_t> const bar = SetOf(Drill::kWcBarTags);
        std::set<std::uint32_t> const refs = SetOf(Drill::kWcReferenceTags);
        std::set<std::uint32_t> const group = SetOf(Drill::kWcGroupTags);
        std::set<std::uint32_t> const reported = SetOf(Drill::kWcReportedTags);
        // Every tag of the block has exactly one bar; the references are the gated tags.
        for (std::uint32_t t = Drill::kWcFirstTag; t <= Drill::kWcRow1LastTag; ++t)
            CHECK(bar.count(t) + group.count(t) + reported.count(t) == 1);
        CHECK(refs == bar);
        CHECK(bar.size() + group.size() + reported.size() == 10);
        // The judges that are expected to post in the sweep (the open world) are reported, never gated.
        CHECK(reported.count(Drill::kDreamTagCombatLostOpenWorld) && reported.count(Drill::kDreamTagStaleCast));
        CHECK(bar.count(Drill::kDreamTagCrossPick) && bar.count(Drill::kDreamTagCombatLost)
            && bar.count(Drill::kDreamTagWrongTaker) && group.count(Drill::kWcTagDreamSoak));

        // The tags the steps name are the block's; no other drill names one of them.
        std::set<std::uint32_t> used;
        for (Drill::Step const& s : Shapes().steps)
        {
            std::uint32_t const t = Tag(s.line);
            CHECK(t >= Drill::kWcFirstTag && t <= Drill::kWcRow1LastTag);
            used.insert(t);
            if (std::optional<std::string_view> const j = Drill::Value(s.line, "jobtag"))
                used.insert(Drill::DigitsNumber(*j).value_or(0u));
        }
        CHECK((used == std::set<std::uint32_t>{ 640, 641, 642, 643, 644 }));
        for (Drill::Def const& d : Drill::All())
        {
            if (&d == &Shapes())
                continue;
            for (Drill::Step const& s : d.steps)
            {
                std::uint32_t const t = Tag(s.line);
                CHECK(t < Drill::kWcFirstTag || t > Drill::kWcRow1LastTag);
            }
        }
    }

    // ---- the row's timeline ----------------------------------------------------------------------------------------

    void TestDef()
    {
        Drill::Def const& d = Shapes();
        CHECK(d.cycleMs == Drill::kWcCycleMs && d.defaultCycles == Drill::kWcCycles && !d.ownerAtCreature);
        CHECK(d.cycleMs * d.defaultCycles == 120000u);
        // Every step runs in exactly one of the two cycles.
        for (Drill::Step const& s : d.steps)
        {
            std::optional<std::string_view> const c = Drill::Value(s.line, "cycle");
            CHECK(c && (*c == "0/2" || *c == "1/2"));
        }
        for (Drill::Step const& s : d.steps)
        {
            std::string_view const shape = ShapeOf(s.line);
            std::string const line = Drill::StripPlanKeys(s.line);
            if (shape == "dream")
            {
                std::optional<Drill::DreamStep> const dr = Drill::ParseDream(line);
                CHECK(dr.has_value());
                if (!dr)
                    continue;
                CHECK(dr->aura == Drill::kWcDreamingAura && dr->tag == Drill::kWcTagPortal && dr->mark == 1);
                // Over inside its cycle (the closing poll included).
                CHECK(s.atMs + Drill::DreamSpanMs(*dr) + Drill::kDreamTickMs <= d.cycleMs);
                if (!dr->all)
                {
                    CHECK(dr->windowMs == Drill::kWcPortalOpenMs || dr->windowMs == 8000u);
                    CHECK(dr->humansMs == Drill::kWcHumansFirstMs && dr->radiusYd == Drill::kWcPortalYd);
                    CHECK(dr->jobTag == Drill::kWcTagDreamJob && dr->jobYd >= 10.f
                        && std::fabs(dr->jobReachYd - Drill::kWcJobReachYd) < kEps
                        && dr->dwellMs == Drill::kWcJobDwellMs);
                    CHECK(dr->woundPct == Drill::kWcDreamWoundPct);
                    // The portal stands beside the group, never on the stand-in.
                    CHECK(std::hypot(dr->ahead, dr->left) >= 8.f);
                }
                else
                {
                    // Everyone at once has no dream object: the timer is the planned wake, never a failure.
                    CHECK(dr->jobYd == 0.f && dr->limitMs <= 10000u && !Drill::DreamWakeFails(Drill::DreamWake::Timer,
                        false));
                }
                continue;
            }
            // A dream-only shape: on a dreamer (Marked by its dream step), the phase aura as its eligibility, its
            // markers in the dream. An awake-only shape: on the waking, dreamers never eligible, the waking world's
            // markers (BM-W1's rule 78 forms).
            std::uint32_t const tag = Tag(s.line);
            if (tag == Drill::kWcTagDreamZone || tag == Drill::kWcTagDreamSoak)
            {
                CHECK(Is(line, "at", "member") && Is(line, "pick", "marked"));
                CHECK(Is(line, "aura", "219440:1") && Is(line, "phasemask", "2"));
                CHECK(!Drill::Value(line, "exclude"));
                if (tag == Drill::kWcTagDreamSoak)
                    CHECK(shape == "soak" && Is(line, "need", "1") && Drill::Value(line, "away"));
                else
                    CHECK(shape == "circle");
            }
            else
            {
                CHECK(tag == Drill::kWcTagAwakeZone && shape == "circle");
                CHECK(Is(line, "at", "member") && Is(line, "pick", "unmarked"));
                CHECK(Is(line, "exclude", "219440") && Is(line, "phasemask", "1") && !Drill::Value(line, "aura"));
            }
        }
    }

    // Each dream-only shape of a portal lands after its bots can be in (named at humans=, a 3 s walk) and before the
    // earliest timer; each cycle has awake shapes while dreamers dream.
    void TestTimeline()
    {
        for (std::uint32_t cycle = 0; cycle < 2; ++cycle)
        {
            std::vector<std::pair<std::uint32_t, std::string_view>> const steps = CycleSteps(cycle);
            std::vector<std::pair<std::uint32_t, Drill::DreamStep>> dreams;
            for (auto const& [at, line] : steps)
                if (ShapeOf(line) == "dream")
                    if (std::optional<Drill::DreamStep> const d = Drill::ParseDream(Drill::StripPlanKeys(line)))
                        dreams.emplace_back(at, *d);
            CHECK(dreams.size() == 2);
            std::uint32_t dreamShapes = 0;
            std::uint32_t awakeShapes = 0;
            for (auto const& [at, line] : steps)
            {
                std::uint32_t const tag = Tag(line);
                if (ShapeOf(line) == "dream")
                    continue;
                // The dream step whose dreamers this shape is for: the last one started before it.
                std::optional<std::pair<std::uint32_t, Drill::DreamStep>> owner;
                for (auto const& d : dreams)
                    if (d.first <= at)
                        owner = d;
                CHECK(owner.has_value());
                if (!owner)
                    continue;
                std::uint32_t const start = owner->first;
                Drill::DreamStep const& d = owner->second;
                std::uint32_t const firstIn = d.all ? start : start + d.humansMs + 3000;
                std::uint32_t const earliestTimer = (d.all ? start : start + d.humansMs) + d.limitMs;
                if (tag == Drill::kWcTagDreamZone || tag == Drill::kWcTagDreamSoak)
                {
                    ++dreamShapes;
                    CHECK(at >= firstIn);
                    CHECK(static_cast<float>(at) + WarnMs(line) <= static_cast<float>(earliestTimer));
                }
                else if (tag == Drill::kWcTagAwakeZone)
                {
                    ++awakeShapes;
                    CHECK(!d.all);      // with everyone dreaming nobody is awake
                    CHECK(at >= start + d.humansMs && at <= start + d.humansMs + d.limitMs);
                }
            }
            CHECK(dreamShapes >= 4 && (cycle == 1 || awakeShapes >= 4));
            CHECK(awakeShapes >= 2);
        }
        // Cycle 0: two places, then one; cycle 1: four places (three bots may go in a group of five) and everyone.
        std::vector<std::uint32_t> places;
        for (Drill::Step const& s : Shapes().steps)
            if (ShapeOf(s.line) == "dream")
                if (std::optional<Drill::DreamStep> const d = Drill::ParseDream(Drill::StripPlanKeys(s.line)))
                    places.push_back(d->all ? 99u : d->places);
        CHECK((places == std::vector<std::uint32_t>{ 2, 1, 4, 99 }));
    }

    // ---- ParseDream ------------------------------------------------------------------------------------------------

    void TestParseDream()
    {
        std::optional<Drill::DreamStep> d = Drill::ParseDream("dream 2 10000 aura=219440 tag=640");
        CHECK(d && !d->all && d->places == 2 && d->windowMs == 10000 && d->aura == 219440 && d->tag == 640);
        CHECK(d && d->humansMs == 3000 && d->limitMs == Drill::kDefaultDreamLimitMs && d->jobYd == 0.f
            && d->mark == 1 && d->woundPct == 0 && d->ahead == 0.f && d->left == 0.f && d->radiusYd == 3.f);
        d = Drill::ParseDream("dream 0 10000 aura=219440 at=-8:10.5 r=4 humans=2000 limit=24000 job=12 jobtag=643 "
            "jobat=10000 jobr=2.5 dwell=1000 wound=50 mark=0 tag=640");
        CHECK(d && d->places == 0 && Drill::DreamPlacesLeft(d->places, 40) > 0);
        CHECK(d && std::fabs(d->ahead + 8.f) < kEps && std::fabs(d->left - 10.5f) < kEps && d->radiusYd == 4.f);
        CHECK(d && d->humansMs == 2000 && d->limitMs == 24000 && d->jobYd == 12.f && d->jobTag == 643
            && d->jobAtMs == 10000 && std::fabs(d->jobReachYd - 2.5f) < kEps && d->dwellMs == 1000 && d->woundPct == 50
            && d->mark == 0);
        d = Drill::ParseDream("dream all 0 aura=219440 limit=8000 tag=640");
        CHECK(d && d->all && d->windowMs == 0 && d->places == 0 && Drill::DreamSpanMs(*d) == 8000u);
        d = Drill::ParseDream("dream all 0 aura=219440 limit=8000 job=5 jobtag=641 tag=640");
        CHECK(d && d->all && d->jobYd == 5.f);

        for (char const* bad : {
            "dream 2 10000 tag=640",                                            // no aura
            "dream 2 10000 aura=219440",                                        // no tag
            "dream 2 10000 aura=219440 tag=640 nosuch=1",                       // unknown key
            "dream 2 10000 aura=219440 tag=640 tag=641",                        // a key twice
            "dream 11 10000 aura=219440 tag=640",                               // more than ten places
            "dream 2 500 aura=219440 tag=640",                                  // the window too short
            "dream 2 70000 aura=219440 tag=640",                                // too long
            "dream 2 10000 aura=219440 humans=10000 tag=640",                   // humans the whole window
            "dream 2 10000 aura=219440 limit=500 tag=640",                      // the limit too short
            "dream 2 10000 aura=219440 limit=130000 tag=640",
            "dream 2 10000 aura=219440 job=12 tag=640",                         // a job needs its tag
            "dream 2 10000 aura=219440 job=12 jobtag=640 tag=640",              // not the portal's
            "dream 2 10000 aura=219440 job=12 jobtag=643 jobat=19500 dwell=1000 tag=640",   // never before the timer
            "dream 2 10000 aura=219440 job=50 jobtag=643 tag=640",              // too far
            "dream 2 10000 aura=219440 jobtag=643 tag=640",                     // job keys without a job
            "dream 2 10000 aura=219440 dwell=500 tag=640",
            "dream 2 10000 aura=219440 jobr=2 tag=640",
            "dream 2 10000 aura=219440 mark=2 tag=640",
            "dream 2 10000 aura=219440 wound=100 tag=640",
            "dream 2 10000 aura=219440 r=0.5 tag=640",
            "dream 2 10000 aura=219440 r=12 tag=640",
            "dream 2 10000 aura=219440 at=8 tag=640",                           // at= needs ahead:left
            "dream 2 10000 aura=219440 at=50:0 tag=640",
            "dream 2 10000 aura=219440 job=12 jobtag=643 jobr=0.2 tag=640",
            "dream 2 10000 aura=219440 job=12 jobtag=643 dwell=20000 limit=60000 tag=640",
            "dream all 5000 aura=219440 tag=640",                               // everyone: no window
            "dream all 0 aura=219440 at=1:1 tag=640",                           // and no portal
            "dream all 0 aura=219440 humans=1000 tag=640",
            "dream all 0 aura=219440 r=3 tag=640",
            "dream x 10000 aura=219440 tag=640",
            "dream 2",
            "circle 2 10000 aura=219440 tag=640" })
            CHECK(!Drill::ParseDream(bad));
        // The step is drill-only and never a damage step.
        CHECK(!Drill::DamageShape("dream") && !Drill::DamageStep("dream 2 10000 aura=219440 tag=640"));
    }

    // ---- the portal's bot order (the kit's PortalBotOrder: the kit_dream_test cases, default rules) ---------------

    void TestPortalOrder()
    {
        using Drill::PortalRole;
        // Ranged first, then melee; never the tank; humans never named.
        std::vector<Drill::PortalCandidate> g{ Bot(1, PortalRole::Tank, 1.f), Bot(2, PortalRole::Healer),
            Bot(3, PortalRole::Melee, 2.f), Bot(4, PortalRole::Ranged, 30.f), Human(5, PortalRole::Ranged, 1.f) };
        std::vector<std::uint64_t> o = Drill::PortalBotOrder(g, 1);
        CHECK(o.size() == 1 && o[0] == 4);
        o = Drill::PortalBotOrder(g, 5);
        CHECK(o.size() == 2 && o[0] == 4 && o[1] == 3);             // the only healer and the tank stay
        CHECK(!Contains(o, 1) && !Contains(o, 2) && !Contains(o, 5));

        // Two healers: one may go, never both (the second would leave none awake).
        std::vector<Drill::PortalCandidate> two{ Bot(1, PortalRole::Healer, 5.f), Bot(2, PortalRole::Healer, 6.f),
            Bot(3, PortalRole::Tank) };
        o = Drill::PortalBotOrder(two, 5);
        CHECK(o.size() == 1 && o[0] == 1);
        // A human healer awake counts: both bot healers may not go, one may.
        std::vector<Drill::PortalCandidate> three{ Bot(1, PortalRole::Healer, 5.f), Bot(2, PortalRole::Healer, 6.f),
            Human(3, PortalRole::Healer) };
        CHECK(Drill::PortalBotOrder(three, 5).size() == 2);
        // A healer already dreaming: the other is the only awake one and stays.
        std::vector<Drill::PortalCandidate> dreamt{ Bot(1, PortalRole::Healer), Bot(2, PortalRole::Healer) };
        dreamt[0].dreaming = true;
        CHECK(Drill::PortalBotOrder(dreamt, 5).empty());
        CHECK(Drill::AwakeHealers(dreamt) == 1);

        // The stand-in's victim is never named, whatever the role provider said; the dead and the dreaming neither.
        std::vector<Drill::PortalCandidate> v{ Bot(1, PortalRole::Ranged), Bot(2, PortalRole::Ranged),
            Bot(3, PortalRole::Ranged) };
        v[0].victim = true;
        v[1].alive = false;
        v[2].dreaming = true;
        CHECK(Drill::PortalBotOrder(v, 5).empty());

        // Nearest first within a role, then the lowest guid (deterministic).
        std::vector<Drill::PortalCandidate> near{ Bot(9, PortalRole::Ranged, 20.f), Bot(7, PortalRole::Ranged, 5.f),
            Bot(8, PortalRole::Ranged, 5.f) };
        o = Drill::PortalBotOrder(near, 3);
        CHECK(o.size() == 3 && o[0] == 7 && o[1] == 8 && o[2] == 9);
        // Count 0 names nobody (no place left).
        CHECK(Drill::PortalBotOrder(near, 0).empty());

        // The sweep's group of five (tank, healer, three DPS): four places name the three DPS only (cycle 1), two
        // places the two ranged (cycle 0, the melee nearest or not).
        std::vector<Drill::PortalCandidate> five{ Bot(1, PortalRole::Tank, 2.f), Bot(2, PortalRole::Healer, 3.f),
            Bot(3, PortalRole::Melee, 1.f), Bot(4, PortalRole::Ranged, 9.f), Bot(5, PortalRole::Ranged, 8.f) };
        o = Drill::PortalBotOrder(five, Drill::DreamPlacesLeft(4, 0));
        CHECK((o == std::vector<std::uint64_t>{ 5, 4, 3 }));
        o = Drill::PortalBotOrder(five, Drill::DreamPlacesLeft(2, 0));
        CHECK((o == std::vector<std::uint64_t>{ 5, 4 }));
        CHECK(Drill::PortalBotOrder(five, Drill::DreamPlacesLeft(2, 2)).empty());
    }

    // ---- the judges ------------------------------------------------------------------------------------------------

    void TestJudges()
    {
        using Drill::PortalRole;
        // The wrong taker: a bot the rule forbids that went in anyway; humans and `dream all` never.
        CHECK(Drill::WrongTaker(false, Bot(1, PortalRole::Tank), 1));
        Drill::PortalCandidate victim = Bot(2, PortalRole::Ranged);
        victim.victim = true;
        CHECK(Drill::WrongTaker(false, victim, 1));
        CHECK(Drill::WrongTaker(false, Bot(3, PortalRole::Healer), 1));         // the only awake healer
        CHECK(!Drill::WrongTaker(false, Bot(3, PortalRole::Healer), 2));        // one of two
        CHECK(!Drill::WrongTaker(false, Bot(4, PortalRole::Ranged), 1));
        CHECK(!Drill::WrongTaker(false, Bot(5, PortalRole::Melee), 0));
        CHECK(!Drill::WrongTaker(false, Human(6, PortalRole::Tank), 1));
        CHECK(!Drill::WrongTaker(true, Bot(1, PortalRole::Tank), 1));
        Drill::PortalCandidate dreaming = Bot(7, PortalRole::Ranged);
        dreaming.dreaming = true;                   // read as it went in: dreaming already is no fault
        CHECK(!Drill::WrongTaker(false, dreaming, 1));

        // The cast watch: only a unit on the map in another phase counts; helpful at a member = a cross pick,
        // harmful = a stale cast, helpful at a non-member = nothing.
        using Drill::CrossCast;
        CHECK(Drill::CrossCastOf(false, true, false, true, true) == CrossCast::Pick);
        CHECK(Drill::CrossCastOf(false, true, false, false, false) == CrossCast::Stale);
        CHECK(Drill::CrossCastOf(false, true, false, false, true) == CrossCast::Stale);
        CHECK(Drill::CrossCastOf(false, true, false, true, false) == CrossCast::None);
        CHECK(Drill::CrossCastOf(false, true, true, true, true) == CrossCast::None);     // the same phase
        CHECK(Drill::CrossCastOf(true, true, false, true, true) == CrossCast::None);     // itself
        CHECK(Drill::CrossCastOf(false, false, false, true, true) == CrossCast::None);   // another map
        CHECK(Drill::CrossCastTag(CrossCast::Pick) == Drill::kDreamTagCrossPick);
        CHECK(Drill::CrossCastTag(CrossCast::Stale) == Drill::kDreamTagStaleCast);
        CHECK(Drill::CrossCastTag(CrossCast::None) == 0u);

        // The combat judge: gated on a dungeon map, reported in the open world (the core's range check).
        CHECK(Drill::CombatLostTag(true) == Drill::kDreamTagCombatLost);
        CHECK(Drill::CombatLostTag(false) == Drill::kDreamTagCombatLostOpenWorld);

        // The wake reasons: only the timer of a dreamer with a dream object fails.
        for (Drill::DreamWake why : { Drill::DreamWake::Job, Drill::DreamWake::Timer, Drill::DreamWake::Died,
            Drill::DreamWake::Left, Drill::DreamWake::Lost, Drill::DreamWake::End })
        {
            CHECK(Drill::DreamWakeFails(why, true) == (why == Drill::DreamWake::Timer));
            CHECK(!Drill::DreamWakeFails(why, false));
            CHECK(std::string_view(Drill::DreamWakeName(why)).size() >= 3);
        }
    }

    // ---- the dream object's hold, the places, the geometry ----------------------------------------------------------

    void TestHoldAndGeometry()
    {
        // Held dwell= ms without a break: four 250 ms polls inside hold 1 s; a step out starts again.
        std::uint32_t held = 0;
        for (int k = 0; k < 3; ++k)
            held = Drill::DwellAfter(held, true, Drill::kDreamTickMs);
        CHECK(held == 750 && held < Drill::kWcJobDwellMs);
        held = Drill::DwellAfter(held, false, Drill::kDreamTickMs);
        CHECK(held == 0);
        for (int k = 0; k < 4; ++k)
            held = Drill::DwellAfter(held, true, Drill::kDreamTickMs);
        CHECK(held >= Drill::kWcJobDwellMs);

        CHECK(Drill::DreamPlacesLeft(2, 0) == 2 && Drill::DreamPlacesLeft(2, 1) == 1);
        CHECK(Drill::DreamPlacesLeft(2, 2) == 0 && Drill::DreamPlacesLeft(2, 3) == 0);
        CHECK(Drill::DreamPlacesLeft(0, 0) >= 5 * Drill::kMaxDreamPlaces / 2 && Drill::DreamPlacesLeft(0, 39) > 0);

        // The portal: at=<ahead>:<left> from the stand-in along the run's facing (facing +x: left is +y).
        Drill::DreamStep d;
        d.ahead = -8.f;
        d.left = 10.f;
        Geo::Vec3 const p = Drill::PortalSpot({ 100.f, 50.f, 3.f }, 0.f, d);
        CHECK(std::fabs(p.x - 92.f) < kEps && std::fabs(p.y - 60.f) < kEps && std::fabs(p.z - 3.f) < kEps);
        Geo::Vec3 const q = Drill::PortalSpot({ 0.f, 0.f, 0.f }, Geo::kPi / 2.f, d);
        CHECK(std::fabs(q.x + 10.f) < kEps && std::fabs(q.y + 8.f) < kEps);
        // A dream object `yd` from the portal at the bearing.
        Geo::Vec3 const j = Drill::DreamJobSpot(p, Geo::kPi / 2.f, 12.f);
        CHECK(std::fabs(j.x - 92.f) < kEps && std::fabs(j.y - 72.f) < kEps);
        CHECK(Drill::DreamWithin({ 93.f, 61.f, 4.f }, p, 3.f) && !Drill::DreamWithin({ 96.f, 60.f, 3.f }, p, 3.f));
        CHECK(!Drill::DreamWithin({ 92.f, 60.f, 3.f + Drill::kDreamZBandYd + 0.5f }, p, 3.f));     // a floor below

        // The polls: one every 250 ms to the span, then the closing one.
        Drill::DreamStep span;
        span.windowMs = 10000;
        span.limitMs = 24000;
        CHECK(Drill::DreamSpanMs(span) == 34000u && Drill::DreamTicks(span) == 34000u / 250u + 2u);
        CHECK((Drill::DreamTicks(span) - 1) * Drill::kDreamTickMs == Drill::DreamSpanMs(span) + Drill::kDreamTickMs);
        // The aura outlives every dream by the slack (a dropped schedule still wakes everyone).
        CHECK(Drill::kDreamAuraSlackMs >= 2 * Drill::kDreamTickMs);
    }
}

int main()
{
    TestTags();
    TestDef();
    TestTimeline();
    TestParseDream();
    TestPortalOrder();
    TestJudges();
    TestHoldAndGeometry();
    return Report("wc_drill_test");
}
