// Standalone tests for the Wailing Caverns drills (Wailing Caverns build §3.9 rows 1-10, WPs G1-A and G1-B):
// `wailing-caverns-shapes` in src/MechanicDrill.h (row 1, the phased bot, in cycles 0 and 1; rows 2-10, one heroic
// fight a cycle, rows 9 and 10 sharing cycle 9: the tag blocks, the bars, each row's timeline and geometry) and the
// drill-only step `dream` with its pure rules (ParseDream, the portal's bot order copied from the kit, the dream
// object's hold, the wake reasons, the cast watch's verdicts, the combat judge's tag, the wrong-taker judge). Every
// step's parse through the live `.mech test` parser is drill_parse_test's and the generic checks (start order, every
// step over inside its cycle) are drill_test's; this test adds the tag blocks and the bar arrays, each row's timeline
// (row 1: the dream shapes land on dreamers, the awake shapes on the waking) and the rules the runner
// (MechanicCommand.cpp ScheduleDream, NoteDrillCastCheck) reads.
// Build: tests/run.sh (or the same g++ line by hand).

#include "check.h"
#include "BossMechanicsIds.h"
#include "MechanicDrill.h"
#include "MechanicDrillPlan.h"
#include "MechanicGeometry.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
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

    // ---- helpers for the rows -------------------------------------------------------------------------------------

    // The cycle a step runs in (its `cycle=<k>/kWcCycles`); 99 when it has none or another divisor.
    std::uint32_t CycleOfStep(std::string_view line)
    {
        std::optional<std::string_view> const c = Drill::Value(line, "cycle");
        if (!c)
            return 99;
        std::size_t const slash = c->find('/');
        if (slash == std::string_view::npos)
            return 99;
        std::optional<std::uint32_t> const k = Drill::DigitsNumber(c->substr(0, slash));
        std::optional<std::uint32_t> const m = Drill::DigitsNumber(c->substr(slash + 1));
        return k && m && *m == Drill::kWcCycles && *k < *m ? *k : 99u;
    }

    float Num(std::string_view line, std::string_view key, float fallback = -1.f)
    {
        std::optional<std::string_view> const v = Drill::Value(line, key);
        return v ? Drill::Number(*v).value_or(fallback) : fallback;
    }

    float SizeOf(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        return t.size() >= 2 ? Drill::Number(t[1]).value_or(-1.f) : -1.f;
    }

    // A `shift=<ahead>:<left>` point; nullopt without one.
    std::optional<std::pair<float, float>> ShiftOf(std::string_view line)
    {
        std::optional<std::string_view> const v = Drill::Value(line, "shift");
        if (!v)
            return std::nullopt;
        std::size_t const colon = v->find(':');
        if (colon == std::string_view::npos)
            return std::nullopt;
        std::optional<float> const a = Drill::SignedNumber(v->substr(0, colon));
        std::optional<float> const l = Drill::SignedNumber(v->substr(colon + 1));
        if (!a || !l)
            return std::nullopt;
        return std::make_pair(*a, *l);
    }

    // The row's block (kWcRowBlocks); nullptr for row 1's cycles.
    Drill::WcRowBlock const* BlockOfTag(std::uint32_t tag)
    {
        for (Drill::WcRowBlock const& b : Drill::kWcRowBlocks)
            if (tag >= b.firstTag && tag <= b.lastTag)
                return &b;
        return nullptr;
    }

    struct Timed
    {
        std::uint32_t at;
        std::string_view line;
    };

    std::vector<Timed> Cycle(std::uint32_t cycle)
    {
        std::vector<Timed> out;
        for (auto const& [at, line] : CycleSteps(cycle))
            out.push_back({ at, line });
        return out;
    }

    std::vector<Timed> WithTag(std::vector<Timed> const& steps, std::uint32_t tag, std::string_view shape = {})
    {
        std::vector<Timed> out;
        for (Timed const& s : steps)
            if (Tag(s.line) == tag && (shape.empty() || ShapeOf(s.line) == shape))
                out.push_back(s);
        return out;
    }

    std::vector<std::pair<std::uint32_t, Drill::DreamStep>> Dreams(std::vector<Timed> const& steps)
    {
        std::vector<std::pair<std::uint32_t, Drill::DreamStep>> out;
        for (Timed const& s : steps)
            if (ShapeOf(s.line) == "dream")
                if (std::optional<Drill::DreamStep> const d = Drill::ParseDream(Drill::StripPlanKeys(s.line)))
                    out.emplace_back(s.at, *d);
        return out;
    }

    // When a step stops mattering: its warning, plus its lasting window.
    std::uint32_t EndOf(Timed const& s)
    {
        float const persist = Num(s.line, "persist", 0.f);
        return s.at + static_cast<std::uint32_t>(WarnMs(s.line)) + static_cast<std::uint32_t>(persist);
    }

    bool DreamOnly(std::string_view line)
    {
        return Is(line, "aura", "219440:1") && Is(line, "phasemask", "2");
    }

    // ---- the tag block and the bars --------------------------------------------------------------------------------

    void TestTags()
    {
        CHECK(Drill::kWcTagPortal == 640 && Drill::kWcTagDreamZone == 641 && Drill::kWcTagDreamSoak == 642
            && Drill::kWcTagDreamJob == 643 && Drill::kWcTagAwakeZone == 644 && Drill::kDreamTagStaleCast == 645
            && Drill::kDreamTagCrossPick == 646 && Drill::kDreamTagCombatLost == 647
            && Drill::kDreamTagCombatLostOpenWorld == 648 && Drill::kDreamTagWrongTaker == 649);
        CHECK(Drill::kWcFirstTag == Drill::kDmnLastTag + 1 && Drill::kWcRow1LastTag == 649u);
        CHECK(Drill::kWcLastTag == 739u && Drill::kWcDreamingAura == 219440u);
        // The bosses' live tags (their Logic headers: D1 AnacondraLogic.h, D2 KreshLogic.h, D3 CobrahnLogic.h, D4
        // PythasLogic.h, D5 SkumLogic.h kDrillTags, D7 SerpentisLogic.h, D8 VerdanLogic.h).
        CHECK(Drill::kWcTagAnSow == 650 && Drill::kWcTagAnPatch == 651 && Drill::kWcTagAnPatchDream == 652
            && Drill::kWcTagAnSeed == 654 && Drill::kWcTagAnSprout == 655 && Drill::kWcTagAnPortal == 657);
        CHECK(Drill::kWcTagKrSlide == 660 && Drill::kWcTagKrRicochet == 661 && Drill::kWcTagKrChurn == 662
            && Drill::kWcTagKrSpin == 663 && Drill::kWcTagKrBaitLine == 664);
        CHECK(Drill::kWcTagSkumStampede == 690 && Drill::kWcTagSkumPool == 691 && Drill::kWcTagSkumStalactite == 692
            && Drill::kWcTagSkumChainedBolt == 693 && Drill::kWcTagSkumDischarge == 694
            && Drill::kWcTagSkumOwnDischarge == 695 && Drill::kWcTagSkumDrain == 696 && Drill::kWcTagSkumPark == 697
            && Drill::kWcTagSkumLiveFloor == 698 && Drill::kWcTagSkumJudge == 699);
        CHECK(Drill::kWcTagCbStrike == 670 && Drill::kWcTagCbShimmer == 671 && Drill::kWcTagCbCrossing == 676);
        CHECK(Drill::kWcTagPyStorm == 680 && Drill::kWcTagPyStormDream == 681 && Drill::kWcTagPyCharged == 682
            && Drill::kWcTagPyClap == 683 && Drill::kWcTagPyLeap == 684 && Drill::kWcTagPyEye == 685
            && Drill::kWcTagPyOverload == 686 && Drill::kWcTagPyRod == 687 && Drill::kWcTagPyPortal == 688);
        CHECK(Drill::kWcTagSeBreath == 700 && Drill::kWcTagSePounce == 701 && Drill::kWcTagSeLunge == 702
            && Drill::kWcTagSeSoothe == 703 && Drill::kWcTagSePortal == 704);
        CHECK(Drill::kWcTagVdSlam == 710 && Drill::kWcTagVdEarthshaker == 711 && Drill::kWcTagVdVines == 712
            && Drill::kWcTagVdVineSpot == 713 && Drill::kWcTagVdAimSpot == 714);

        std::set<std::uint32_t> const bar = SetOf(Drill::kWcBarTags);
        std::set<std::uint32_t> const refs = SetOf(Drill::kWcReferenceTags);
        std::set<std::uint32_t> const group = SetOf(Drill::kWcGroupTags);
        std::set<std::uint32_t> const reported = SetOf(Drill::kWcReportedTags);
        CHECK(refs == bar);
        // The judges that are expected to post in the sweep (the open world) are reported, never gated.
        CHECK(reported.count(Drill::kDreamTagCombatLostOpenWorld) && reported.count(Drill::kDreamTagStaleCast));
        CHECK(bar.count(Drill::kDreamTagCrossPick) && bar.count(Drill::kDreamTagCombatLost)
            && bar.count(Drill::kDreamTagWrongTaker) && group.count(Drill::kWcTagDreamSoak));

        // The tags the steps name (tag= and jobtag=), plus row 1's fixed judges: exactly the barred tags, each once.
        std::set<std::uint32_t> used{ Drill::kDreamTagStaleCast, Drill::kDreamTagCrossPick, Drill::kDreamTagCombatLost,
            Drill::kDreamTagCombatLostOpenWorld, Drill::kDreamTagWrongTaker };
        std::set<std::uint32_t> row1;
        for (Drill::Step const& s : Shapes().steps)
        {
            std::uint32_t const cycle = CycleOfStep(s.line);
            CHECK(cycle < Drill::kWcCycles);
            std::vector<std::uint32_t> tags;
            if (std::optional<std::string_view> const v = Drill::Value(s.line, "tag"))
                tags.push_back(Drill::DigitsNumber(*v).value_or(0u));
            if (std::optional<std::string_view> const j = Drill::Value(s.line, "jobtag"))
                tags.push_back(Drill::DigitsNumber(*j).value_or(0u));
            for (std::uint32_t const t : tags)
            {
                used.insert(t);
                CHECK(t >= Drill::kWcFirstTag && t <= Drill::kWcLastTag);
                // D6's live tags (no drill row) are never a step's.
                CHECK(t < Drill::kWcRareFirstTag || t > Drill::kWcRareLastTag);
                if (cycle < Drill::kWcRow1Cycles)
                {
                    row1.insert(t);
                    CHECK(t <= Drill::kWcRow1LastTag);
                    continue;
                }
                // A row's step names its own block, in its own cycle.
                Drill::WcRowBlock const* b = BlockOfTag(t);
                CHECK(b != nullptr && b->cycle == cycle);
            }
        }
        CHECK((row1 == std::set<std::uint32_t>{ 640, 641, 642, 643, 644 }));
        for (std::uint32_t t = Drill::kWcFirstTag; t <= Drill::kWcLastTag; ++t)
        {
            std::size_t const bars = bar.count(t) + group.count(t) + reported.count(t);
            CHECK(bars == (used.count(t) ? 1u : 0u));
        }
        // The rows' blocks: rows 2-10 in order, ten tags each, from 650; rows 9 and 10 share Mutanus's cycle.
        std::uint32_t expect = 650;
        std::uint32_t row = 2;
        for (Drill::WcRowBlock const& b : Drill::kWcRowBlocks)
        {
            CHECK(b.row == row++ && b.firstTag == expect && b.lastTag == expect + 9);
            CHECK(b.cycle == std::min<std::uint32_t>(b.row, 9u));
            expect += 10;
        }
        CHECK(expect - 1 == Drill::kWcLastTag);
        // The live-only tags (a boss posts them, no step does) stay out of the bars.
        for (std::uint32_t const t : { 653u, 656u, 672u, 673u, 674u, 675u, 677u, 694u, 695u, 705u, 715u, 716u, 736u,
            737u, 738u })
            CHECK(!used.count(t) && !bar.count(t) && !group.count(t) && !reported.count(t));
        // No other drill names one of the block's tags.
        for (Drill::Def const& d : Drill::All())
        {
            if (&d == &Shapes())
                continue;
            for (Drill::Step const& s : d.steps)
            {
                std::uint32_t const t = Tag(s.line);
                CHECK(t < Drill::kWcFirstTag || t > Drill::kWcLastTag);
            }
        }
    }

    // ---- the drill's cycles and row 1 -------------------------------------------------------------------------------

    void TestDef()
    {
        Drill::Def const& d = Shapes();
        CHECK(d.cycleMs == Drill::kWcCycleMs && d.defaultCycles == Drill::kWcCycles && !d.ownerAtCreature);
        CHECK(d.cycleMs * d.defaultCycles == 600000u && d.defaultCycles <= Drill::kMaxDrillCycles);
        // Every cycle has steps; every step runs in exactly one cycle.
        for (std::uint32_t cycle = 0; cycle < Drill::kWcCycles; ++cycle)
            CHECK(!CycleSteps(cycle).empty());
        for (Drill::Step const& s : d.steps)
            CHECK(CycleOfStep(s.line) < Drill::kWcCycles);
        for (Drill::Step const& s : d.steps)
        {
            if (CycleOfStep(s.line) >= Drill::kWcRow1Cycles)
                continue;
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
        for (std::uint32_t cycle = 0; cycle < Drill::kWcRow1Cycles; ++cycle)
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
            if (CycleOfStep(s.line) < Drill::kWcRow1Cycles && ShapeOf(s.line) == "dream")
                if (std::optional<Drill::DreamStep> const d = Drill::ParseDream(Drill::StripPlanKeys(s.line)))
                    places.push_back(d->all ? 99u : d->places);
        CHECK((places == std::vector<std::uint32_t>{ 2, 1, 4, 99 }));
    }

    // ---- rows 2-10 (G1-B): the shared rules -------------------------------------------------------------------------

    // Every dream step of rows 2-10: its portal tag in its row's block, its dream object's tag too, over inside the
    // cycle, and every dream-only shape of its cycle lands after its bots can be in and before its earliest timer.
    void TestRowDreams()
    {
        std::uint32_t portals = 0;
        for (std::uint32_t cycle = Drill::kWcRow1Cycles; cycle < Drill::kWcCycles; ++cycle)
        {
            std::vector<Timed> const steps = Cycle(cycle);
            std::vector<std::pair<std::uint32_t, Drill::DreamStep>> const dreams = Dreams(steps);
            for (auto const& [at, d] : dreams)
            {
                ++portals;
                CHECK(d.aura == Drill::kWcDreamingAura && d.mark == 1);
                CHECK(at + Drill::DreamSpanMs(d) + Drill::kDreamTickMs <= Drill::kWcCycleMs);
                Drill::WcRowBlock const* b = BlockOfTag(d.tag);
                CHECK(b != nullptr && b->cycle == cycle);
                if (d.jobYd > 0.f)
                {
                    Drill::WcRowBlock const* j = BlockOfTag(d.jobTag);
                    CHECK(j != nullptr && j == b);
                }
            }
            // The dream steps of a cycle never overlap (each owns Marked on its dreamers).
            for (std::size_t i = 1; i < dreams.size(); ++i)
                CHECK(dreams[i - 1].first + Drill::DreamSpanMs(dreams[i - 1].second) + Drill::kDreamTickMs
                    <= dreams[i].first);
            for (Timed const& s : steps)
            {
                if (!DreamOnly(s.line) || ShapeOf(s.line) == "dream")
                    continue;
                // A lasting dream patch (row 2's garden) may be laid before the portal opens: it waits for them.
                if (Num(s.line, "persist", 0.f) > 0.f)
                {
                    CHECK(EndOf(s) <= Drill::kWcCycleMs);
                    continue;
                }
                std::optional<std::pair<std::uint32_t, Drill::DreamStep>> owner;
                for (auto const& d : dreams)
                    if (d.first <= s.at)
                        owner = d;
                CHECK(owner.has_value());
                if (!owner)
                    continue;
                Drill::DreamStep const& d = owner->second;
                std::uint32_t const start = owner->first;
                std::uint32_t const firstIn = d.all ? start : start + d.humansMs + 3000;
                std::uint32_t const lastWake = (d.all ? start : start + d.windowMs) + d.limitMs;
                CHECK(s.at >= firstIn && EndOf(s) <= lastWake);
            }
            // A pick=marked shape is a dreamer's: it falls inside some dream of its cycle (or Marked is a marker's).
            bool marker = false;
            for (Timed const& s : steps)
                marker = marker || ShapeOf(s.line) == "marker";
            for (Timed const& s : steps)
                if (Is(s.line, "pick", "marked") && !marker)
                    CHECK(DreamOnly(s.line));
        }
        // Rows 2 (2), 4 (2), 5, 7 (2), 9 and 10: nine dream steps.
        CHECK(portals == 9);
    }

    // ---- row 2, Lady Anacondra heroic: the seeds --------------------------------------------------------------------

    void TestRow2()
    {
        std::vector<Timed> const steps = Cycle(2);
        std::vector<std::pair<std::uint32_t, Drill::DreamStep>> const dreams = Dreams(steps);
        CHECK(dreams.size() == 2);
        // The dream patches: every awake patch has a dream twin at the same spot, 5 yd wider, as long.
        std::vector<Timed> const awake = WithTag(steps, Drill::kWcTagAnPatch, "circle");
        std::vector<Timed> const dream = WithTag(steps, Drill::kWcTagAnPatchDream, "circle");
        CHECK(awake.size() == 3 && dream.size() == awake.size());
        for (std::size_t i = 0; i < awake.size() && i < dream.size(); ++i)
        {
            CHECK(awake[i].at == dream[i].at && ShiftOf(awake[i].line) == ShiftOf(dream[i].line));
            CHECK(std::fabs(SizeOf(dream[i].line) - SizeOf(awake[i].line) - Drill::kWcAnPatchDreamWiderYd) < kEps);
            CHECK(Num(awake[i].line, "persist") == Num(dream[i].line, "persist"));
            CHECK(Is(awake[i].line, "exclude", "219440") && Is(awake[i].line, "phasemask", "1"));
            CHECK(DreamOnly(dream[i].line));
        }
        for (auto const& [at, d] : dreams)
        {
            CHECK(d.places == 1 && d.limitMs == Drill::kWcAnDreamMs && d.jobYd == 0.f
                && d.tag == Drill::kWcTagAnPortal);
            // Six seeds for the one dreamer, resolving 1 s apart (a route), the first two within 8 yd of her.
            std::vector<std::uint32_t> resolves;
            std::uint32_t nearHer = 0;
            for (Timed const& s : WithTag(steps, Drill::kWcTagAnSeed, "soak"))
            {
                if (s.at < at || s.at > at + d.windowMs + d.limitMs)
                    continue;
                CHECK(Is(s.line, "need", "1") && Is(s.line, "oneclaim", "1") && DreamOnly(s.line));
                CHECK(SizeOf(s.line) == 2.f);
                resolves.push_back(s.at + static_cast<std::uint32_t>(WarnMs(s.line)));
                if (std::optional<std::pair<float, float>> const p = ShiftOf(s.line))
                {
                    ++nearHer;
                    CHECK(std::hypot(p->first, p->second) <= 8.f);
                    // Clear of every dream patch (seed radius included): the route goes round them.
                    for (Timed const& patch : dream)
                        if (std::optional<std::pair<float, float>> const c = ShiftOf(patch.line))
                            CHECK(std::hypot(p->first - c->first, p->second - c->second)
                                > SizeOf(patch.line) + SizeOf(s.line));
                }
                else
                    CHECK(Is(s.line, "at", "member") && Is(s.line, "pick", "unmarked"));
            }
            CHECK(resolves.size() == Drill::kWcAnSeedsPerPlace && nearHer == 2);
            std::sort(resolves.begin(), resolves.end());
            for (std::size_t i = 1; i < resolves.size(); ++i)
                CHECK(resolves[i] - resolves[i - 1] == 1000u);
            // The last seed resolves by the earliest bot's timer.
            CHECK(!resolves.empty() && resolves.back() <= at + d.humansMs + d.limitMs);
            // The sprouts after it land on the waking only (1.5 s).
            std::uint32_t sprouts = 0;
            for (Timed const& s : WithTag(steps, Drill::kWcTagAnSprout))
                if (s.at > at && s.at < at + 20000)
                {
                    ++sprouts;
                    CHECK(WarnMs(s.line) == 1500.f && Is(s.line, "pick", "unmarked")
                        && Is(s.line, "exclude", "219440"));
                }
            CHECK(sprouts == 2);
        }
        // Sow lands at her feet (where she stands), on the waking world only.
        for (Timed const& s : WithTag(steps, Drill::kWcTagAnSow))
            CHECK(Is(s.line, "at", "target") && SizeOf(s.line) == 5.f && Is(s.line, "phasemask", "1"));
        // The portal is never inside a dream patch.
        for (auto const& [at, d] : dreams)
            for (Timed const& patch : dream)
                if (std::optional<std::pair<float, float>> const c = ShiftOf(patch.line))
                    CHECK(std::hypot(d.ahead - c->first, d.left - c->second) > SizeOf(patch.line) + d.radiusYd);
    }

    // ---- row 3, Kresh heroic: Ricochet -----------------------------------------------------------------------------

    void TestRow3()
    {
        std::vector<Timed> const steps = Cycle(3);
        // Each leg (the first lane or a Ricochet leg) has its churn registered right after it, the same lane: a leg
        // from an impact reads the last end (at=last), its churn the end before the leg's (at=last:1).
        std::uint32_t firsts = 0;
        std::uint32_t legs = 0;
        for (std::size_t i = 0; i < steps.size(); ++i)
        {
            std::uint32_t const tag = Tag(steps[i].line);
            if (tag != Drill::kWcTagKrSlide && tag != Drill::kWcTagKrRicochet)
                continue;
            Timed const& leg = steps[i];
            CHECK(ShapeOf(leg.line) == "line" && Num(leg.line, "width") == Drill::kWcKrLaneWidthYd);
            CHECK(Is(leg.line, "to", "member") && Is(leg.line, "reach", "1") && Num(leg.line, "min") >= 100.f);
            CHECK(i + 1 < steps.size());
            if (i + 1 >= steps.size())
                continue;
            Timed const& churn = steps[i + 1];
            CHECK(Tag(churn.line) == Drill::kWcTagKrChurn && churn.at == leg.at
                && WarnMs(churn.line) == WarnMs(leg.line));
            CHECK(Num(churn.line, "persist") == static_cast<float>(Drill::kWcKrChurnMs)
                && Num(churn.line, "width") == Num(leg.line, "width")
                && Num(churn.line, "past") == Num(leg.line, "past"));
            if (tag == Drill::kWcTagKrSlide)
            {
                ++firsts;
                CHECK(WarnMs(leg.line) == 2500.f && !Drill::Value(leg.line, "at") && !Drill::Value(churn.line, "at"));
            }
            else
            {
                ++legs;
                CHECK(WarnMs(leg.line) == 1500.f && Is(leg.line, "at", "last") && Is(churn.line, "at", "last:1"));
                // Re-aimed at the previous leg's impact, as it lands.
                CHECK(i >= 2 && steps[i - 2].at + static_cast<std::uint32_t>(WarnMs(steps[i - 2].line)) == leg.at);
            }
        }
        CHECK(firsts == 2 && legs == 5);
        // The baiter's carried line on the longest ray comes before each slide: the marked non-tank only, no damage.
        std::vector<Timed> const bait = WithTag(steps, Drill::kWcTagKrBaitLine, "line");
        CHECK(bait.size() == 2);
        for (Timed const& b : bait)
            CHECK(Is(b.line, "drop", "ray") && Is(b.line, "only", "member") && Is(b.line, "pick", "marked")
                && Is(b.line, "pct", "0") && Is(b.line, "tele", "0") && b.at + WarnMs(b.line) <= b.at + 6000.f);
        // Righting Spin lands on the last impact after the chain's last churn started.
        for (Timed const& s : WithTag(steps, Drill::kWcTagKrSpin))
            CHECK(Is(s.line, "at", "last") && SizeOf(s.line) == 8.f);
    }

    // ---- row 4, Lord Cobrahn heroic: two worlds ---------------------------------------------------------------------

    void TestRow4()
    {
        std::vector<Timed> const steps = Cycle(4);
        for (auto const& [at, d] : Dreams(steps))
        {
            // The open door: two DPS by the script's split; the crossing back is the Waking Light on a clock.
            CHECK(d.places == 2 && d.jobYd > 0.f && d.jobYd <= d.radiusYd && d.jobTag == Drill::kWcTagCbCrossLate
                && d.tag == Drill::kWcTagCbCrossing);
            CHECK(d.jobAtMs + d.dwellMs < d.limitMs);
        }
        // Every strike: the dream lane (3 s rear), then the waking shimmer on the same lane (to=last), both
        // resolving together.
        std::vector<Timed> const rear = WithTag(steps, Drill::kWcTagCbStrike, "line");
        std::vector<Timed> const shimmer = WithTag(steps, Drill::kWcTagCbShimmer, "line");
        CHECK(rear.size() == 5 && shimmer.size() == rear.size());
        for (std::size_t i = 0; i < rear.size() && i < shimmer.size(); ++i)
        {
            CHECK(WarnMs(rear[i].line) == static_cast<float>(Drill::kWcCbRearMs)
                && WarnMs(shimmer[i].line) == static_cast<float>(Drill::kWcCbShimmerMs));
            CHECK(rear[i].at + Drill::kWcCbRearMs == shimmer[i].at + Drill::kWcCbShimmerMs);
            CHECK(DreamOnly(rear[i].line) && Is(shimmer[i].line, "phasemask", "1")
                && Is(shimmer[i].line, "to", "last"));
            CHECK(Num(rear[i].line, "width") == Drill::kWcCbLaneWidthYd
                && Num(shimmer[i].line, "width") == Drill::kWcCbLaneWidthYd);
            if (i > 0)
                CHECK(rear[i].at - rear[i - 1].at == 10000u);
        }
        CHECK(WithTag(steps, Drill::kWcTagCbEven, "partner").size() == 1);
    }

    // ---- row 5, Lord Pythas heroic: the storm ----------------------------------------------------------------------

    void TestRow5()
    {
        std::vector<Timed> const steps = Cycle(5);
        std::vector<std::pair<std::uint32_t, Drill::DreamStep>> const dreams = Dreams(steps);
        CHECK(dreams.size() == 1 && dreams[0].second.jobTag == Drill::kWcTagPyRod && dreams[0].second.places == 1
            && dreams[0].second.tag == Drill::kWcTagPyPortal);
        // The first storm: both worlds' circles 0.5 s apart, the dream's as many again.
        std::vector<std::uint32_t> both;
        for (Timed const& s : WithTag(steps, Drill::kWcTagPyStorm, "circle"))
        {
            CHECK(SizeOf(s.line) == 5.f && WarnMs(s.line) == 2000.f && Is(s.line, "phasemask", "3"));
            both.push_back(s.at);
        }
        std::vector<Timed> const dreamOnly = WithTag(steps, Drill::kWcTagPyStormDream, "circle");
        CHECK(dreamOnly.size() == 6);
        for (Timed const& s : dreamOnly)
            CHECK(SizeOf(s.line) == 5.f && WarnMs(s.line) == 2000.f && DreamOnly(s.line));
        std::uint32_t first = 0;
        for (std::size_t i = 1; i < both.size(); ++i)
            if (both[i] - both[i - 1] == Drill::kWcPyStormApartMs)
                ++first;
        CHECK(first >= 10);     // the 6-circle storm and the 8-circle storm
        // Charged ground follows a circle where it landed (at=prev), both worlds.
        for (Timed const& s : WithTag(steps, Drill::kWcTagPyCharged))
            CHECK(Is(s.line, "at", "prev") && Is(s.line, "phasemask", "3") && Num(s.line, "persist") == 5000.f);
        // Each leap: the Bait on the farthest, then the clap's 10 yd where they stood as the leap lands.
        std::vector<Timed> const baits = WithTag(steps, Drill::kWcTagPyLeap, "bait");
        std::vector<Timed> const claps = WithTag(steps, Drill::kWcTagPyClap, "circle");
        CHECK(baits.size() == 2 && claps.size() == 2);
        for (std::size_t i = 0; i < baits.size() && i < claps.size(); ++i)
        {
            // D4: othersRange 30, a 1.5 s warning, awake only; the clap awake only too.
            CHECK(Is(baits[i].line, "rule", "farthest") && Num(baits[i].line, "r") == 10.f
                && SizeOf(baits[i].line) == 30.f && WarnMs(baits[i].line) == 1500.f
                && Is(baits[i].line, "phasemask", "1") && Is(claps[i].line, "phasemask", "1"));
            CHECK(claps[i].at == baits[i].at + 1500u && Is(claps[i].line, "at", "last")
                && SizeOf(claps[i].line) == 10.f);
        }
        // The overload never resolves within 3 s of an Eye; the Eye is the 6-25 yd donut on him.
        std::vector<Timed> const eyes = WithTag(steps, Drill::kWcTagPyEye, "donut");
        std::vector<Timed> const over = WithTag(steps, Drill::kWcTagPyOverload, "circle");
        CHECK(eyes.size() == 2 && over.size() == 1);
        for (Timed const& e : eyes)
        {
            CHECK(SizeOf(e.line) == Drill::kWcPyEyeOuterYd && Num(e.line, "inner") == Drill::kWcPyEyeInnerYd);
            for (Timed const& o : over)
            {
                std::int64_t const gap = static_cast<std::int64_t>(EndOf(e)) - static_cast<std::int64_t>(EndOf(o));
                CHECK(std::llabs(gap) >= static_cast<std::int64_t>(Drill::kWcPyOverloadEyeGapMs));
            }
        }
        // The overload on the rod's spot, after the three storms it swallowed.
        for (Timed const& o : over)
        {
            CHECK(SizeOf(o.line) == Drill::kWcPyOverloadYd
                && WarnMs(o.line) == static_cast<float>(Drill::kWcPyOverloadMs));
            std::uint32_t onRod = 0;
            for (Timed const& s : WithTag(steps, Drill::kWcTagPyStorm, "circle"))
                if (ShiftOf(s.line) && ShiftOf(s.line) == ShiftOf(o.line) && s.at < o.at)
                    ++onRod;
            CHECK(onRod == 3);
            std::optional<std::pair<float, float>> const rod = ShiftOf(o.line);
            CHECK(rod && std::hypot(rod->first, rod->second) >= 20.f && std::hypot(rod->first, rod->second) <= 25.f);
        }
    }

    // ---- row 6, Skum heroic: Static ---------------------------------------------------------------------------------

    void TestRow6()
    {
        std::vector<Timed> const steps = Cycle(6);
        // The move cost for the whole cycle, at the drill's Static threshold.
        bool cost = false;
        for (Timed const& s : steps)
            if (ShapeOf(s.line) == "movecost")
            {
                std::vector<std::string_view> const t = Drill::Tokens(s.line);
                cost = t.size() >= 3 && Drill::Number(t[1]) == static_cast<float>(Drill::kWcSkumStaticAbove)
                    && s.at == 0 && Drill::Number(t[2]).value_or(0.f) >= 56000.f;
            }
        CHECK(cost);
        // Drains: a 3 yd Stack on a stalagmite for the carriers above the threshold, marked just before.
        std::vector<Timed> const drains = WithTag(steps, Drill::kWcTagSkumDrain, "stack");
        CHECK(drains.size() == 2);
        for (Timed const& d : drains)
        {
            CHECK(SizeOf(d.line) == Drill::kWcSkumDrainYd && Is(d.line, "anchor", "point") && ShiftOf(d.line));
            CHECK(Is(d.line, "aura", "205009:" + std::to_string(Drill::kWcSkumStaticAbove + 1)));
            bool marked = false;
            for (Timed const& s : steps)
                if (ShapeOf(s.line) == "marker" && s.at == d.at)
                {
                    std::vector<std::string_view> const t = Drill::Tokens(s.line);
                    marked = t.size() >= 2 && Drill::Number(t[1]).value_or(0.f) > Drill::kWcSkumStaticAbove;
                }
            CHECK(marked);
        }
        // The Stampede: a lane out, the walk, the lane back from where he stands, the walk home; the tank held still
        // (the judge) through both runs; no chase while he runs.
        std::vector<Timed> const lanes = WithTag(steps, Drill::kWcTagSkumStampede, "line");
        CHECK(lanes.size() == 2 && Is(lanes[1].line, "at", "target"));
        std::vector<Timed> walks;
        for (Timed const& s : steps)
            if (ShapeOf(s.line) == "walk")
                walks.push_back(s);
        CHECK(walks.size() == 2);
        std::vector<Timed> const leash = WithTag(steps, Drill::kWcTagSkumJudge, "leash");
        CHECK(leash.size() == 1 && Is(leash[0].line, "role", "tank") && Is(leash[0].line, "anchor", "self"));
        for (std::size_t i = 0; i < walks.size() && i < lanes.size() && !leash.empty(); ++i)
        {
            CHECK(walks[i].at == lanes[i].at + static_cast<std::uint32_t>(WarnMs(lanes[i].line)));
            CHECK(leash[0].at <= lanes[i].at && EndOf(walks[i]) <= EndOf(leash[0]));
            for (Timed const& s : steps)
                if (ShapeOf(s.line) == "chase")
                    CHECK(EndOf(s) <= lanes[0].at || s.at >= EndOf(walks.back()));
        }
        // The stalactite lands at the wall (the lane's far end).
        for (Timed const& s : WithTag(steps, Drill::kWcTagSkumStalactite))
            CHECK(Is(s.line, "at", "last") && SizeOf(s.line) == 4.f);
        // The Live Floor: three live quarters and the blue safe one, the safe quarter moving; no Stampede lane while a
        // floor is live or warned.
        std::map<std::uint32_t, std::set<std::uint32_t>> lit;
        std::map<std::uint32_t, std::uint32_t> safe;
        for (Timed const& s : WithTag(steps, Drill::kWcTagSkumLiveFloor, "cone"))
        {
            CHECK(SizeOf(s.line) == Drill::kWcSkumQuarterYd && Num(s.line, "angle") == 90.f);
            std::uint32_t const off = static_cast<std::uint32_t>(Num(s.line, "offset", 0.f));
            if (Is(s.line, "decoy", "1"))
                safe[s.at] = off;
            else
                lit[s.at].insert(off);
            for (Timed const& lane : lanes)
                CHECK(EndOf(lane) <= s.at || lane.at >= EndOf(s));
        }
        CHECK(lit.size() == 2 && safe.size() == 2);
        std::optional<std::uint32_t> lastSafe;
        for (auto const& [at, offs] : lit)
        {
            CHECK(offs.size() == 3 && safe.count(at) && !offs.count(safe[at]));
            std::set<std::uint32_t> all = offs;
            all.insert(safe[at]);
            CHECK((all == std::set<std::uint32_t>{ 0, 90, 180, 270 }));
            CHECK(!lastSafe || *lastSafe != safe[at]);
            lastSafe = safe[at];
        }
        // The park circle: nobody eligible (the tank's target), the whole cycle.
        std::vector<Timed> const park = WithTag(steps, Drill::kWcTagSkumPark, "circle");
        CHECK(park.size() == 1 && Is(park[0].line, "park", "1") && Is(park[0].line, "aura", "205009:9:9"));
    }

    // ---- row 7, Lord Serpentis heroic: Kill Command and the soothe --------------------------------------------------

    void TestRow7()
    {
        std::vector<Timed> const steps = Cycle(7);
        std::vector<std::pair<std::uint32_t, Drill::DreamStep>> const dreams = Dreams(steps);
        CHECK(dreams.size() == 2);
        for (auto const& [at, d] : dreams)
            CHECK(d.places == 2 && d.dwellMs == Drill::kWcSeSootheDwellMs && d.jobTag == Drill::kWcTagSeSoothe
                && d.tag == Drill::kWcTagSePortal);
        // Kill Command: one name, three shapes at once (the cone's pick, then pick=same), every 10 s.
        std::vector<Timed> const cones = WithTag(steps, Drill::kWcTagSeBreath, "cone");
        std::uint32_t awake = 0;
        for (Timed const& c : cones)
        {
            CHECK(Num(c.line, "angle") == 60.f && SizeOf(c.line) == 20.f && Is(c.line, "fix", "1"));
            bool const dreaming = DreamOnly(c.line);
            CHECK(Is(c.line, "pick", dreaming ? "marked" : "unmarked"));
            if (!dreaming)
                ++awake;
            std::uint32_t same = 0;
            for (Timed const& s : steps)
                if (s.at == c.at && Is(s.line, "pick", "same") && DreamOnly(s.line) == dreaming)
                    ++same;
            CHECK(same == (dreaming ? 1u : 2u));
        }
        CHECK(awake == 5);
        for (Timed const& l : WithTag(steps, Drill::kWcTagSeLunge, "line"))
            CHECK(SizeOf(l.line) == 25.f && Num(l.line, "width") == 6.f && Is(l.line, "phasemask", "1"));
        // Feral once: everyone named.
        std::uint32_t feral = 0;
        for (Timed const& s : WithTag(steps, Drill::kWcTagSePounce, "circle"))
            if (Is(s.line, "at", "each"))
                ++feral;
        CHECK(feral == 1);
        CHECK(WithTag(steps, Drill::kWcTagSeHeal, "cast").size() == 2
            && WithTag(steps, Drill::kWcTagSeKillOrder, "partner").size() == 1);
    }

    // ---- row 8, Verdan heroic: the aimed Slam ----------------------------------------------------------------------

    void TestRow8()
    {
        std::vector<Timed> const steps = Cycle(8);
        std::vector<Timed> const spots = WithTag(steps, Drill::kWcTagVdVineSpot, "spot");
        std::vector<Timed> const vines = WithTag(steps, Drill::kWcTagVdVines, "circle");
        std::vector<Timed> const aims = WithTag(steps, Drill::kWcTagVdAimSpot, "spot");
        std::vector<Timed> const slams = WithTag(steps, Drill::kWcTagVdSlam, "cone");
        CHECK(spots.size() == 4 && vines.size() == 4 && aims.size() == 4 && slams.size() == 4);
        float last = 0.f;
        for (std::size_t i = 0; i < spots.size() && i < vines.size() && i < aims.size() && i < slams.size(); ++i)
        {
            // The named stand on their Spots (inside his reach, 70% of the Slam), the vines land there 3 s later and
            // they leave before the Slam lands.
            CHECK(Is(spots[i].line, "aura", "205009:1") && Is(spots[i].line, "along", "target"));
            std::optional<std::pair<float, float>> const sp = ShiftOf(spots[i].line);
            CHECK(sp && sp->first <= 0.7f * Drill::kWcVdSlamYd + kEps
                && sp->first + Num(spots[i].line, "ring") < SizeOf(slams[i].line));
            CHECK(vines[i].at == spots[i].at + 3000u && Is(vines[i].line, "at", "each")
                && Is(vines[i].line, "aura", "205009:1") && SizeOf(vines[i].line) == 4.f);
            CHECK(EndOf(vines[i]) <= slams[i].at + 1000u);
            CHECK(Is(aims[i].line, "role", "tank") && Is(aims[i].line, "holdfacing", "1") && aims[i].at < slams[i].at);
            CHECK(Is(slams[i].line, "anchor", "target") && Is(slams[i].line, "holdfacing", "1")
                && Num(slams[i].line, "angle") == 90.f);
            CHECK(SizeOf(slams[i].line) >= std::max(last, Drill::kWcVdSlamYd));
            last = SizeOf(slams[i].line);
        }
        for (Timed const& e : WithTag(steps, Drill::kWcTagVdEarthshaker))
            CHECK(Is(e.line, "anchor", "target") && SizeOf(e.line) == Drill::kWcVdEarthshakerYd);
    }

    // ---- rows 9 and 10, Mutanus: the keep-away and the swallow ------------------------------------------------------

    void TestRows9And10()
    {
        std::vector<Timed> const steps = Cycle(9);
        // Row 9: tank-only, no damage, 20 yd; at most a dozen at once; judged by `saturated` while they live.
        std::vector<Timed> const keep = WithTag(steps, Drill::kWcTagMuKeepAway, "circle");
        CHECK(keep.size() >= 6);
        std::uint32_t lastEnd = 0;
        for (Timed const& k : keep)
        {
            CHECK(SizeOf(k.line) == Drill::kWcMuKeepAwayYd && Is(k.line, "role", "tank") && Is(k.line, "pct", "0"));
            lastEnd = std::max(lastEnd, EndOf(k));
        }
        for (std::uint32_t t = 0; t < Drill::kWcCycleMs; t += 250)
        {
            std::uint32_t live = 0;
            for (Timed const& k : keep)
                if (k.at <= t && t < EndOf(k))
                    ++live;
            CHECK(live <= Drill::kWcMuMaxKeepAways);
        }
        std::vector<Timed> const fed = WithTag(steps, Drill::kWcTagMuFed, "saturated");
        CHECK(fed.size() == 1 && !fed.empty() && fed[0].at == 0 && EndOf(fed[0]) >= lastEnd - 1000u);
        // The moving ectoplasm: re-registered closer each time, never reaching him (20 yd from his start).
        std::vector<float> crawl;
        for (Timed const& k : keep)
            if (std::optional<std::pair<float, float>> const p = ShiftOf(k.line))
                if (p->second == 0.f && p->first > 0.f)
                    crawl.push_back(p->first);
        CHECK(crawl.size() == 4 && std::is_sorted(crawl.rbegin(), crawl.rend())
            && crawl.back() > Drill::kWcMuKeepAwayYd);
        // The lunge lands on a dreamer, in the dream.
        for (Timed const& l : WithTag(steps, Drill::kWcTagMuLunge))
            CHECK(DreamOnly(l.line) && Is(l.line, "pick", "marked") && Num(l.line, "angle") == 60.f);

        // Row 10: everyone at once (the tank too), the pull-out is the timer; the safe circle shrinks 30 to 8 yd, one
        // burning donut a second, the bots' bounds with it; every row 10 shape in the dream.
        std::vector<std::pair<std::uint32_t, Drill::DreamStep>> const dreams = Dreams(steps);
        CHECK(dreams.size() == 2 && dreams.back().second.all && dreams.back().second.tag == Drill::kWcTagHmSwallow);
        if (dreams.size() != 2)
            return;
        std::uint32_t const swallow = dreams.back().first;
        std::uint32_t const pullOut = swallow + dreams.back().second.limitMs;
        std::vector<Timed> const donuts = WithTag(steps, Drill::kWcTagHmDevoured, "donut");
        CHECK(donuts.size() == static_cast<std::size_t>(Drill::kWcHmSafeStartYd - Drill::kWcHmSafeEndYd) + 1);
        for (std::size_t i = 0; i < donuts.size(); ++i)
        {
            CHECK(donuts[i].at == swallow + 1000u + 1000u * i && WarnMs(donuts[i].line) == 1000.f);
            CHECK(Num(donuts[i].line, "inner") == Drill::kWcHmSafeStartYd - static_cast<float>(i));
            CHECK(DreamOnly(donuts[i].line) && ShiftOf(donuts[i].line) == std::make_pair(-8.f, 0.f));
            CHECK(Is(donuts[i].line, "inside", std::to_string(static_cast<int>(Num(donuts[i].line, "inner")) - 1)
                + ":-8"));
            CHECK(EndOf(donuts[i]) <= pullOut);
        }
        CHECK(!donuts.empty() && Num(donuts.back().line, "inner") == Drill::kWcHmSafeEndYd);
        for (Timed const& s : steps)
        {
            Drill::WcRowBlock const* b = BlockOfTag(Tag(s.line));
            if (!b || b->row != 10 || ShapeOf(s.line) == "dream")
                continue;
            CHECK(DreamOnly(s.line) && s.at >= swallow && EndOf(s) <= pullOut);
        }
        // Row 9's shapes end before the swallow.
        for (Timed const& s : steps)
        {
            Drill::WcRowBlock const* b = BlockOfTag(Tag(s.line));
            if (b && b->row == 9 && ShapeOf(s.line) != "dream")
                CHECK(EndOf(s) <= swallow);
        }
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
        // The aura outlives every dream by the slack (the backstop behind the drop sweep).
        CHECK(Drill::kDreamAuraSlackMs >= 2 * Drill::kDreamTickMs);
    }

    // R-1-FW m2: a `dream` step whose polls are dropped (StopProgram, a new program, the encounter's end) still wakes
    // its dreamers and ends its cast watch. The model mirrors MechanicCommand.cpp: the run lives only in its polls
    // (shared_ptr captures), its DreamDropSweep is the last member, the first poll arms it, the last poll wakes
    // everyone and ends the watch; the registry's tasks are swapped out before they are destroyed.
    struct SweepLog
    {
        int calls = 0;
        std::vector<std::uint64_t> woken;
        std::uint32_t watch = 0;
        std::size_t tasksLeftAtSweep = 99;
    };

    struct ModelRun
    {
        std::map<std::uint64_t, int> dreamers;
        std::uint32_t watch = 0;
        Drill::DreamDropSweep drop;     // last, as in DreamRun
    };

    struct ModelOwner
    {
        std::vector<std::function<void()>> tasks;   // Registry's Encounter::tasks

        void CancelScheduled()                      // Registry::CancelScheduled
        {
            std::vector<std::function<void()>> dropped;
            dropped.swap(tasks);
        }
    };

    // Schedules `ticks` polls: poll 0 arms the sweep, opens the watch (7) and lets two players in; the last wakes all.
    // `probe` (or null): the owner whose task list the sweep reads, to see it ran after the list emptied.
    void ScheduleModel(ModelOwner& owner, SweepLog& log, int ticks, ModelOwner const* probe)
    {
        auto const run = std::make_shared<ModelRun>();
        for (int k = 0; k < ticks; ++k)
        {
            bool const last = k + 1 == ticks;
            owner.tasks.push_back([run, k, last, &log, probe]()
            {
                ModelRun& r = *run;
                if (k == 0)
                {
                    r.drop.Arm([&r]()
                    {
                        Drill::DreamLeftover left;
                        for (auto const& [guid, n] : r.dreamers)
                            left.dreamers.push_back(guid);
                        left.watch = r.watch;
                        return left;
                    },
                    [&log, probe](Drill::DreamLeftover const& left)
                    {
                        ++log.calls;
                        log.woken = left.dreamers;
                        log.watch = left.watch;
                        log.tasksLeftAtSweep = probe ? probe->tasks.size() : 0;
                    });
                    r.watch = 7;
                    r.dreamers[11] = 0;
                    r.dreamers[12] = 0;
                }
                if (k == 1)
                    r.dreamers.erase(11);       // woke on its own (its job, the timer)
                if (last)
                {
                    r.dreamers.clear();
                    r.watch = 0;
                }
            });
        }
    }

    // Runs the first `n` scheduled polls as RunTasks does (moved out, run, destroyed).
    void RunPolls(ModelOwner& owner, std::size_t n)
    {
        std::vector<std::function<void()>> due(std::make_move_iterator(owner.tasks.begin()),
            std::make_move_iterator(owner.tasks.begin() + static_cast<std::ptrdiff_t>(n)));
        owner.tasks.erase(owner.tasks.begin(), owner.tasks.begin() + static_cast<std::ptrdiff_t>(n));
        for (auto& fn : due)
            fn();
    }

    void TestDreamDrop()
    {
        // Dropped mid-step: the one player still dreaming and the watch, once, after the task list emptied.
        {
            ModelOwner owner;
            SweepLog log;
            ScheduleModel(owner, log, 10, &owner);
            RunPolls(owner, 3);
            CHECK(log.calls == 0);
            owner.CancelScheduled();
            CHECK(log.calls == 1 && log.woken == std::vector<std::uint64_t>{ 12 } && log.watch == 7u);
            CHECK(log.tasksLeftAtSweep == 0);
        }
        // The step ran to its end: nothing left, no sweep.
        {
            ModelOwner owner;
            SweepLog log;
            ScheduleModel(owner, log, 10, nullptr);
            RunPolls(owner, 10);
            CHECK(owner.tasks.empty() && log.calls == 0);
        }
        // Dropped before its first poll: never armed, nothing entered.
        {
            ModelOwner owner;
            SweepLog log;
            ScheduleModel(owner, log, 10, nullptr);
            owner.CancelScheduled();
            CHECK(log.calls == 0);
        }
        // The owner itself goes (the encounter erased, a test owner's scheduler destroyed) with its polls: once.
        {
            SweepLog log;
            {
                ModelOwner owner;
                ScheduleModel(owner, log, 10, nullptr);
                RunPolls(owner, 1);
            }
            CHECK(log.calls == 1 && log.woken.size() == 2u && log.watch == 7u);
        }
        // Run() sweeps once; the destructor then does nothing; an unarmed sweep is inert.
        {
            int calls = 0;
            {
                Drill::DreamDropSweep drop;
                CHECK(!drop.Armed());
                drop.Run();
                drop.Arm([]() { return Drill::DreamLeftover{ { 5 }, 0 }; },
                    [&calls](Drill::DreamLeftover const&) { ++calls; });
                CHECK(drop.Armed());
                drop.Run();
                CHECK(calls == 1 && !drop.Armed());
            }
            CHECK(calls == 1);
            Drill::DreamLeftover const none;
            Drill::DreamLeftover watchOnly;
            watchOnly.watch = 3;
            CHECK(none.Empty() && !watchOnly.Empty());
        }
    }
}

int main()
{
    TestTags();
    TestDef();
    TestTimeline();
    TestRowDreams();
    TestRow2();
    TestRow3();
    TestRow4();
    TestRow5();
    TestRow6();
    TestRow7();
    TestRow8();
    TestRows9And10();
    TestParseDream();
    TestPortalOrder();
    TestJudges();
    TestHoldAndGeometry();
    TestDreamDrop();
    return Report("wc_drill_test");
}
