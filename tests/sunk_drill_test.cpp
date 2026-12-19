// Standalone tests for the Sunken Temple drills (Sunken Temple build §3.9 rows 1-8, WP G1): `sunken-temple-shapes`
// (rows 1-7, one 60 s cycle a row) and the GM drill `sunken-temple-wardens` (row 8) in src/MechanicDrill.h: the tag
// blocks (SunkenTempleRework.h's kDrillTag* slices), the bar arrays, each row's timeline and geometry (Dreamscythe's
// re-registered strip and BM-ST1's knocks, Weaver's bound pairs and the echo Lance, the two worlds' side combinations,
// the Avatar's carriers in the cone, the Shade's clouds and their get-in Soaks, Atal'alarion's seals), and the
// 256-cap measure on the heroic fields (rule 154). Every step's parse through the live `.mech test` parser is
// drill_parse_test's and the generic checks (start order, every step over inside its cycle) are drill_test's.
// Build: tests/run.sh sunk (or the same g++ line by hand).

#include "check.h"
#include "MechanicDrill.h"
#include "MechanicGeometry.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace BossMechanics;

namespace
{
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

    bool Has(std::string_view line, std::string_view key)
    {
        return Drill::Value(line, key).has_value();
    }

    float Num(std::string_view line, std::string_view key, float fallback = -1.f)
    {
        std::optional<std::string_view> const v = Drill::Value(line, key);
        return v ? Drill::SignedNumber(*v).value_or(fallback) : fallback;
    }

    float SizeOf(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        return t.size() >= 2 ? Drill::Number(t[1]).value_or(-1.f) : -1.f;
    }

    std::uint32_t MsOf(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        return t.size() >= 3 ? static_cast<std::uint32_t>(Drill::Number(t[2]).value_or(0.f)) : 0u;
    }

    template <std::size_t N>
    std::set<std::uint32_t> SetOf(std::uint32_t const (&a)[N])
    {
        return std::set<std::uint32_t>(a, a + N);
    }

    // A `<key>=<a>:<b>` pair of signed numbers; nullopt without one.
    std::optional<std::pair<float, float>> PairOf(std::string_view line, std::string_view key)
    {
        std::optional<std::string_view> const v = Drill::Value(line, key);
        if (!v)
            return std::nullopt;
        std::size_t const colon = v->find(':');
        if (colon == std::string_view::npos)
            return std::nullopt;
        std::optional<float> const a = Drill::SignedNumber(v->substr(0, colon));
        std::optional<float> const b = Drill::SignedNumber(v->substr(colon + 1));
        if (!a || !b)
            return std::nullopt;
        return std::make_pair(*a, *b);
    }

    Drill::Def const& Shapes()
    {
        Drill::Def const* d = Drill::Find("sunken-temple-shapes");
        CHECK(d != nullptr);
        return *d;
    }

    Drill::Def const& Wardens()
    {
        Drill::Def const* d = Drill::Find("sunken-temple-wardens");
        CHECK(d != nullptr);
        return *d;
    }

    // The cycle a step runs in (its `cycle=<k>/kSunkCycles`); kSunkNoCycle when it has none or another divisor.
    std::uint32_t CycleOfStep(std::string_view line)
    {
        std::optional<std::string_view> const c = Drill::Value(line, "cycle");
        if (!c)
            return Drill::kSunkNoCycle;
        std::size_t const slash = c->find('/');
        if (slash == std::string_view::npos)
            return Drill::kSunkNoCycle;
        std::optional<std::uint32_t> const k = Drill::DigitsNumber(c->substr(0, slash));
        std::optional<std::uint32_t> const m = Drill::DigitsNumber(c->substr(slash + 1));
        return k && m && *m == Drill::kSunkCycles && *k < *m ? *k : Drill::kSunkNoCycle;
    }

    struct Timed
    {
        std::uint32_t at;
        std::string_view line;
    };

    std::vector<Timed> CycleOf(Drill::Def const& d, std::uint32_t cycle)
    {
        std::vector<std::optional<std::uint32_t>> const at = Drill::StepOffsets(d, cycle);
        std::vector<Timed> out;
        for (std::size_t i = 0; i < d.steps.size(); ++i)
            if (at[i])
                out.push_back({ *at[i], std::string_view(d.steps[i].line) });
        return out;
    }

    std::vector<Timed> Cycle(std::uint32_t cycle)
    {
        return CycleOf(Shapes(), cycle);
    }

    std::vector<Timed> WithTag(std::vector<Timed> const& steps, std::uint32_t tag)
    {
        std::vector<Timed> out;
        for (Timed const& s : steps)
            if (Tag(s.line) == tag)
                out.push_back(s);
        return out;
    }

    std::vector<Timed> WithShape(std::vector<Timed> const& steps, std::string_view shape)
    {
        std::vector<Timed> out;
        for (Timed const& s : steps)
            if (ShapeOf(s.line) == shape)
                out.push_back(s);
        return out;
    }

    Drill::SunkTagBlock const* BlockOfTag(std::uint32_t tag)
    {
        for (Drill::SunkTagBlock const& b : Drill::kSunkTagBlocks)
            if (tag >= b.firstTag && tag <= b.lastTag)
                return &b;
        return nullptr;
    }

    // The steps that register a registry mechanic (the drill-only steps register none; a zoneset is ONE mechanic).
    bool Registers(std::string_view line)
    {
        std::string_view const s = ShapeOf(line);
        return !(s == "chase" || s == "walk" || s == "clone" || s == "cast" || s == "blink" || s == "marker"
            || s == "knock" || s == "dream" || s == "partner");
    }

    // How long a registering step's mechanic lives from its start: the warning plus persist= (a zoneset: life=).
    std::uint32_t LifeMs(std::string_view line)
    {
        float const lasting = ShapeOf(line) == "zoneset" ? Num(line, "life", 0.f) : Num(line, "persist", 0.f);
        return Drill::WarnMs(line) + static_cast<std::uint32_t>(std::max(0.f, lasting));
    }

    std::uint32_t ResolveOf(Timed const& s)
    {
        return s.at + Drill::WarnMs(s.line);
    }

    // How long a drill-only step runs from its start (a dream: its portal plus the limit, the aura's slack after).
    std::uint32_t DrillOnlyMs(std::string_view line)
    {
        if (ShapeOf(line) == "dream")
        {
            std::optional<Drill::DreamStep> const d = Drill::ParseDream(Drill::StripPlanKeys(line));
            CHECK(d.has_value());
            return d ? d->windowMs + d->limitMs + Drill::kDreamAuraSlackMs : 0u;
        }
        if (ShapeOf(line) == "marker")
            return 0u;
        return MsOf(line);
    }

    // The generic per-cycle checks shared by both drills: start order, inside the cycle, one repeat a step, RB-29
    // (a follow-up on the last point or pick, a walk, at least 0.5 s after the resolve before it), and the load.
    void CheckCycle(Drill::Def const& d, std::vector<Timed> const& steps)
    {
        CHECK(!steps.empty());
        std::uint32_t prev = 0;
        for (Timed const& s : steps)
        {
            CHECK(s.at >= prev && s.at < d.cycleMs);
            prev = s.at;
            CHECK(Drill::StepRepeatOffsets(s.line).size() == 1u);
            if (Registers(s.line))
                CHECK(s.at + LifeMs(s.line) <= d.cycleMs);
            else
                CHECK(s.at + DrillOnlyMs(s.line) <= d.cycleMs);
        }
        for (Timed const& m : steps)
        {
            bool const walker = ShapeOf(m.line) == "blink" || ShapeOf(m.line) == "walk";
            if (!walker && !Is(m.line, "at", "prev") && !Is(m.line, "pick", "same"))
                continue;
            for (Timed const& s : steps)
                if (&s != &m && Registers(s.line) && s.at < m.at)
                {
                    std::uint32_t const resolve = ResolveOf(s);
                    CHECK(resolve != m.at);
                    if (!walker)
                        CHECK(resolve > m.at || resolve + 500u <= m.at);
                }
        }
        std::uint32_t peak = 0;
        for (std::uint32_t t = 0; t < d.cycleMs; t += 250)
        {
            std::uint32_t live = 0;
            for (Timed const& s : steps)
                if (Registers(s.line) && t >= s.at && t < s.at + LifeMs(s.line))
                    ++live;
            peak = std::max(peak, live);
        }
        CHECK(peak > 0u && peak <= 24u);
        CHECK(peak * 4 < Drill::kSunkMaxActivePerMap);
    }

    float Dist(Drill::SunkPoint a, Drill::SunkPoint b)
    {
        return std::hypot(a.ahead - b.ahead, a.left - b.left);
    }

    bool Near(float a, float b, float tol = 0.05f)
    {
        return std::fabs(a - b) <= tol;
    }

    // The newest `clone` that started at or before `at` (the run's newest live twin for anchor=twin, by=twin).
    std::optional<Timed> NewestCloneBefore(std::vector<Timed> const& steps, std::uint32_t at)
    {
        std::optional<Timed> newest;
        for (Timed const& s : steps)
            if (ShapeOf(s.line) == "clone" && s.at <= at && at < s.at + MsOf(s.line))
                newest = s;
        return newest;
    }

    // The Marked (drill) stacks set by `marker <n>` steps at `at` (in step order), with `marker 0` clearing them.
    std::vector<std::uint32_t> MarksAt(std::vector<Timed> const& steps, std::uint32_t at)
    {
        std::vector<std::uint32_t> marks;
        for (Timed const& s : steps)
        {
            if (ShapeOf(s.line) != "marker" || s.at > at)
                continue;
            std::uint32_t const n = static_cast<std::uint32_t>(SizeOf(s.line));
            if (n == 0)
                marks.clear();
            else
                marks.push_back(n);
        }
        return marks;
    }

    // ---- the tag blocks and the bars --------------------------------------------------------------------------------

    void TestTags()
    {
        CHECK(Drill::kSunkFirstTag == 1400u && Drill::kSunkLastTag == 1599u);
        CHECK(Drill::kSunkFirstTag > Drill::kMaraLastTag);

        // The blocks: SunkenTempleRework.h's kDrillTagBlocks, contiguous from 1400 to 1599.
        std::uint32_t next = Drill::kSunkFirstTag;
        for (Drill::SunkTagBlock const& b : Drill::kSunkTagBlocks)
        {
            CHECK(b.firstTag == next && b.lastTag >= b.firstTag);
            next = b.lastTag + 1;
        }
        CHECK(next == Drill::kSunkLastTag + 1);
        std::pair<std::uint32_t, std::uint32_t> const slices[] = { { 1400, 1409 }, { 1410, 1429 }, { 1430, 1449 },
            { 1450, 1469 }, { 1470, 1489 }, { 1490, 1509 }, { 1510, 1529 }, { 1530, 1539 }, { 1540, 1559 },
            { 1560, 1569 }, { 1570, 1589 }, { 1590, 1599 } };
        CHECK(std::size(slices) == std::size(Drill::kSunkTagBlocks));
        for (std::size_t i = 0; i < std::size(slices); ++i)
            CHECK(Drill::kSunkTagBlocks[i].firstTag == slices[i].first
                && Drill::kSunkTagBlocks[i].lastTag == slices[i].second);

        std::set<std::uint32_t> const bar = SetOf(Drill::kSunkBarTags);
        std::set<std::uint32_t> const refs = SetOf(Drill::kSunkReferenceTags);
        std::set<std::uint32_t> const group = SetOf(Drill::kSunkGroupTags);
        std::set<std::uint32_t> const reported = SetOf(Drill::kSunkReportedTags);
        std::set<std::uint32_t> const ticked = SetOf(Drill::kSunkTickedTags);
        std::set<std::uint32_t> const wardens = SetOf(Drill::kSunkWardensTags);
        std::set<std::uint32_t> const liveOnly = SetOf(Drill::kSunkLiveOnlyTags);
        CHECK(refs == bar);
        for (std::uint32_t t : ticked)
            CHECK(bar.count(t) == 1u);

        // The shapes drill: every tag in its row's block and cycle, in exactly one of the three arrays.
        std::set<std::uint32_t> used;
        for (Drill::Step const& s : Shapes().steps)
        {
            std::uint32_t const cycle = CycleOfStep(s.line);
            CHECK(cycle < Drill::kSunkCycles);
            if (std::uint32_t const t = Tag(s.line))
            {
                used.insert(t);
                Drill::SunkTagBlock const* b = BlockOfTag(t);
                CHECK(b != nullptr && b->cycle == cycle);
            }
        }
        for (std::uint32_t t = Drill::kSunkFirstTag; t <= Drill::kSunkLastTag; ++t)
        {
            std::size_t const arrays = bar.count(t) + group.count(t) + reported.count(t);
            CHECK(arrays == (used.count(t) ? 1u : 0u));
            CHECK(!(liveOnly.count(t) && (used.count(t) || wardens.count(t))));
        }
        // Every lasting zone (persist= or a zoneset; a hunt's persist= is its chase) is a ticked bar; a pct=0 shape
        // is never a bar.
        for (Drill::Step const& s : Shapes().steps)
        {
            std::uint32_t const t = Tag(s.line);
            if (!Registers(s.line) || !bar.count(t))
                continue;
            if (Num(s.line, "pct", 20.f) == 0.f)
                CHECK(t == Drill::kSunkTagDfShieldWall);    // the front-half judge: a judge, its hits are the bar
            else if ((Has(s.line, "persist") && ShapeOf(s.line) != "hunt") || ShapeOf(s.line) == "zoneset")
                CHECK(ticked.count(t) == 1u);
        }
        // The wardens drill: its tags only, all in blocks it may use, none in the sweep's arrays except the
        // Defenders' powers that row 7 also runs (Loro's Shield Wall).
        std::set<std::uint32_t> wardensUsed;
        for (Drill::Step const& s : Wardens().steps)
        {
            CHECK(!Drill::Value(s.line, "cycle"));
            if (std::uint32_t const t = Tag(s.line))
            {
                wardensUsed.insert(t);
                CHECK(BlockOfTag(t) && BlockOfTag(t)->wardens);
            }
        }
        CHECK(wardensUsed == wardens);
        for (std::uint32_t t : wardens)
            CHECK(!group.count(t) && !reported.count(t)
                && (!bar.count(t) || t == Drill::kSunkTagDfShieldWall));
        // Every live-only number sits in a boss's block (not the shared one or the spare).
        for (std::uint32_t t : liveOnly)
            CHECK(BlockOfTag(t) != nullptr && BlockOfTag(t)->firstTag > 1409u && BlockOfTag(t)->lastTag < 1590u);
        // The spare block stays untouched.
        for (std::uint32_t t = 1590; t <= 1599; ++t)
            CHECK(!used.count(t) && !wardens.count(t) && !liveOnly.count(t));

        // No other drill names a tag in 1400-1599.
        for (Drill::Def const& d : Drill::All())
            if (&d != &Shapes() && &d != &Wardens())
                for (Drill::Step const& s : d.steps)
                {
                    std::uint32_t const t = Tag(s.line);
                    CHECK(t < Drill::kSunkFirstTag || t > Drill::kSunkLastTag);
                }
        // The named constants match their arrays.
        CHECK(group.count(Drill::kSunkTagWvLance) && group.count(Drill::kSunkTagPrDream)
            && group.count(Drill::kSunkTagShNightmare) && group.count(Drill::kSunkTagHmBed));
        CHECK(reported.count(Drill::kSunkTagAtChain) && reported.count(Drill::kSunkTagJoOrder));
        // F-1b (R-1 BOT M1): the dream step's fixed judges. 645 and 648 always post on open ground (reported, as
        // WC's and BFD's dream rows); 646, 647 and 649 are gated at 0. The wrong-side circles are gated at 0 (N1).
        CHECK(reported.count(Drill::kDreamTagStaleCast) && reported.count(Drill::kDreamTagCombatLostOpenWorld));
        for (std::uint32_t t : { Drill::kDreamTagCrossPick, Drill::kDreamTagCombatLost, Drill::kDreamTagWrongTaker,
                 Drill::kSunkTagSideDreamOnAwake, Drill::kSunkTagSideAwakeOnDream })
            CHECK(bar.count(t) == 1u && !reported.count(t) && !group.count(t));
        {
            std::set<std::uint32_t> const bfd = SetOf(Drill::kBfdReportedTags);
            CHECK(bfd.count(Drill::kDreamTagStaleCast) && bfd.count(Drill::kDreamTagCombatLostOpenWorld));
        }
        CHECK(liveOnly.count(Drill::kSunkTagPrShell) && liveOnly.count(Drill::kSunkTagDsDrivenOut));
        // D2's bar ids (its report's request 1), D5's and D6's own live-only numbers.
        for (std::uint32_t t : { 1437u, 1438u, 1439u, 1497u, 1498u, 1499u, 1519u, 1520u, 1521u })
            CHECK(liveOnly.count(t) == 1u);
    }

    void TestDef()
    {
        Drill::Def const& d = Shapes();
        CHECK(std::string_view(d.name) == "sunken-temple-shapes");
        CHECK(d.cycleMs == Drill::kSunkCycleMs && d.defaultCycles == Drill::kSunkCycles && !d.ownerAtCreature);
        for (std::uint32_t c = 0; c < Drill::kSunkCycles; ++c)
            CheckCycle(d, Cycle(c));
        // Each row has normal shapes before kSunkHeroicFromMs and heroic ones after it.
        for (std::uint32_t c = 0; c < Drill::kSunkCycles; ++c)
        {
            bool normal = false;
            bool heroic = false;
            for (Timed const& s : Cycle(c))
                if (Registers(s.line))
                {
                    normal = normal || s.at < Drill::kSunkHeroicFromMs;
                    heroic = heroic || s.at >= Drill::kSunkHeroicFromMs;
                }
            CHECK(normal && heroic);
        }
        Drill::Def const& w = Wardens();
        CHECK(w.cycleMs == 60000u && w.defaultCycles == 3u && !w.ownerAtCreature);
        CheckCycle(w, CycleOf(w, 0));
        // Row 8's seals draw no telegraph either (R-1 BOT N5).
        for (Drill::Step const& st : w.steps)
            if (Tag(st.line) == Drill::kSunkTagWrSeal)
                CHECK(Is(st.line, "tele", "0"));
        // The parsers of the drill-only steps take every line.
        for (Drill::Def const* def : { &d, &w })
            for (Drill::Step const& s : def->steps)
            {
                std::string_view const shape = ShapeOf(s.line);
                if (shape == "knock")
                    CHECK(Drill::ParseKnock(Drill::StripPlanKeys(s.line)).has_value());
                else if (shape == "dream")
                    CHECK(Drill::ParseDream(Drill::StripPlanKeys(s.line)).has_value());
                else if (shape == "clone")
                    CHECK(Drill::ParseClone(Drill::StripPlanKeys(s.line)).has_value());
                else if (shape == "cast")
                    CHECK(Drill::ParseCast(Drill::StripPlanKeys(s.line)).has_value());
                else if (shape == "walk")
                    CHECK(Drill::ParseWalk(Drill::StripPlanKeys(s.line)).has_value());
                else if (shape == "partner")
                    CHECK(Drill::ParsePartner(Drill::StripPlanKeys(s.line)).has_value());
            }
    }

    // ---- row 1: Dreamscythe -----------------------------------------------------------------------------------------

    void TestRow1()
    {
        std::vector<Timed> const c = Cycle(0);
        bool const h = true;
        (void)h;
        // The Acid Bath: a 16 x 30 yd strip from him away from the group, re-registered where he stands; each strip
        // ends as the next starts (no gap, no overlap), so the field follows his advance.
        std::vector<Timed> const bath = WithTag(c, Drill::kSunkTagDsBath);
        CHECK(bath.size() == 8u);
        for (std::size_t i = 0; i < bath.size(); ++i)
        {
            Timed const& s = bath[i];
            CHECK(ShapeOf(s.line) == "line" && SizeOf(s.line) == Drill::kSunkBathDepthYd
                && Num(s.line, "width") == Drill::kSunkBathWidthYd && Is(s.line, "at", "target"));
            CHECK(!Has(s.line, "offset"));     // along the run's facing: away from the group
            CHECK(Num(s.line, "pct") == (s.at >= Drill::kSunkHeroicFromMs ? 50.f : 25.f));
            if (i + 1 < bath.size() && bath[i + 1].at != Drill::kSunkHeroicFromMs)
                CHECK(s.at + LifeMs(s.line) == bath[i + 1].at);
        }
        // His advance: walks toward the group (offset=180) between strips, each followed by a strip where he
        // stands; 10 yd a half, walked back home before each half ends.
        float walkedNormal = 0.f;
        float walkedHeroic = 0.f;
        for (Timed const& w : WithShape(c, "walk"))
        {
            std::optional<Drill::WalkStep> const ws = Drill::ParseWalk(Drill::StripPlanKeys(w.line));
            CHECK(ws.has_value());
            if (!ws)
                continue;
            float const signedYd = ws->offsetDeg == 180.f ? ws->yd : -ws->yd;
            CHECK(ws->offsetDeg == 180.f || ws->offsetDeg == 0.f);
            (w.at >= Drill::kSunkHeroicFromMs ? walkedHeroic : walkedNormal) += signedYd;
            if (ws->offsetDeg == 180.f)
            {
                bool strip = false;
                for (Timed const& b : bath)
                    strip = strip || b.at == w.at + ws->ms;
                CHECK(strip);
            }
            else
                CHECK(w.at + ws->ms == 29750u || w.at + ws->ms == 59750u);
        }
        CHECK(Near(walkedNormal, 0.f) && Near(walkedHeroic, 0.f));
        // Acid Breath: a 7 x 15 yd line from him toward the group on one half of the hall, its lane right after.
        std::vector<Timed> const breaths = WithTag(c, Drill::kSunkTagDsBreath);
        std::vector<Timed> const lanes = WithTag(c, Drill::kSunkTagDsLane);
        CHECK(breaths.size() == 4u && lanes.size() == 4u);
        for (std::size_t i = 0; i < breaths.size(); ++i)
        {
            Timed const& b = breaths[i];
            CHECK(SizeOf(b.line) == Drill::kSunkBreathLengthYd && Num(b.line, "width") == Drill::kSunkBreathWidthYd);
            CHECK(Num(b.line, "offset") == 180.f && Is(b.line, "weak", "1"));
            std::optional<std::pair<float, float>> const sh = PairOf(b.line, "shift");
            CHECK(sh && sh->first == 0.f && std::fabs(sh->second) == Drill::kSunkBreathHalfYd);
            CHECK(Num(b.line, "pct") == (b.at >= Drill::kSunkHeroicFromMs ? 50.f : 40.f));
            Timed const& l = lanes[i];
            CHECK(l.at == ResolveOf(b) && Drill::Value(l.line, "shift") == Drill::Value(b.line, "shift"));
            CHECK(Num(l.line, "persist") == 6000.f && Num(l.line, "pct") == (l.at >= 30000u ? 25.f : 5.f));
        }
        // Turn Back: a 5 yd Stack on the tank, BM-ST1's knock by cluster at its resolve, a member alone judged;
        // heroic: No Way Back's x1.5.
        std::vector<Timed> const stacks = WithTag(c, Drill::kSunkTagDsTurnBack);
        std::vector<Timed> const throws = WithTag(c, Drill::kSunkTagDsTurnAlone);
        CHECK(stacks.size() == 2u && throws.size() == 2u);
        for (std::size_t i = 0; i < stacks.size(); ++i)
        {
            CHECK(ShapeOf(stacks[i].line) == "stack" && SizeOf(stacks[i].line) == Drill::kSunkTurnBackStackYd
                && Is(stacks[i].line, "pick", "tank"));
            CHECK(throws[i].at == ResolveOf(stacks[i]) && Is(throws[i].line, "after", "resolve"));
            std::optional<Drill::KnockStep> const k = Drill::ParseKnock(Drill::StripPlanKeys(throws[i].line));
            CHECK(k && k->alone && k->yd == 0.f && k->clusterYd == 5.f && k->byCount.size() == 5u);
            float const scale = stacks[i].at >= Drill::kSunkHeroicFromMs ? Drill::kSunkNoWayBack : 1.f;
            for (std::size_t j = 0; k && j < k->byCount.size(); ++j)
                CHECK(Near(k->byCount[j], Drill::kSunkTurnBackThrows[j] * scale));
        }
        // Gale: a 10 yd Stack on him (D1's kGaleStackYd) for the 6 s channel, the four gusts 1.5 s apart from its
        // start (D1 blows at 0, 1.5, 3, 4.5 s), a member past 10 yd judged at its resolve, 1.5 s after the last gust
        // (R-1 BOT M2); heroic 7.5 yd gusts.
        std::vector<Timed> const gale = WithTag(c, Drill::kSunkTagDsGale);
        std::vector<Timed> const gusts = WithTag(c, Drill::kSunkTagDsGaleFar);
        CHECK(gale.size() == 2u && gusts.size() == 2u);
        for (std::size_t i = 0; i < gale.size(); ++i)
        {
            CHECK(ShapeOf(gale[i].line) == "stack" && Is(gale[i].line, "anchor", "target")
                && MsOf(gale[i].line) == Drill::kSunkGaleChannelMs && SizeOf(gale[i].line) == Drill::kSunkGaleFarYd);
            std::optional<Drill::KnockStep> const k = Drill::ParseKnock(Drill::StripPlanKeys(gusts[i].line));
            CHECK(k && k->n == Drill::kSunkGaleGusts && k->gapMs == Drill::kSunkGaleGapMs && k->farYd == 10.f);
            CHECK(k && gusts[i].at == gale[i].at && gusts[i].at + k->ms == ResolveOf(gale[i])
                && k->ms == Drill::kSunkGaleChannelMs && k->ms == k->n * k->gapMs);
            float const scale = gale[i].at >= Drill::kSunkHeroicFromMs ? Drill::kSunkNoWayBack : 1.f;
            CHECK(k && Near(k->yd, Drill::kSunkGaleGustYd * scale));
        }
        // Heroic Acid Pools: one per breath, behind the group, each a zoneset (ONE ZoneSet live), to the end.
        std::vector<Timed> const pools = WithTag(c, Drill::kSunkTagDsPool);
        CHECK(pools.size() == 2u);
        for (Timed const& p : pools)
        {
            CHECK(ShapeOf(p.line) == "zoneset" && SizeOf(p.line) == Drill::kSunkAcidPoolYd && p.at >= 30000u);
            std::optional<std::pair<float, float>> const sh = PairOf(p.line, "shift");
            CHECK(sh && sh->first <= -20.f);
            bool breath = false;
            for (Timed const& b : breaths)
                breath = breath || b.at == p.at;
            CHECK(breath);
        }
    }

    // ---- row 2: Weaver ----------------------------------------------------------------------------------------------

    void TestRow2()
    {
        std::vector<Timed> const c = Cycle(1);
        // Spit and Buffet on both bound players at once (self=205009:1), with the pair marked 2 and 1.
        for (std::uint32_t tag : { Drill::kSunkTagWvSpit, Drill::kSunkTagWvBuffet })
            for (Timed const& s : WithTag(c, tag))
            {
                CHECK(ShapeOf(s.line) == "spread" && Is(s.line, "self", "205009:1") && Is(s.line, "weak", "1"));
                CHECK(SizeOf(s.line) == (tag == Drill::kSunkTagWvSpit ? Drill::kSunkSpitYd : Drill::kSunkBuffetYd));
                std::vector<std::uint32_t> const marks = MarksAt(c, s.at);
                CHECK(marks.size() == (s.at >= 30000u ? 4u : 2u));
                CHECK(Num(s.line, "pct") == (s.at >= 30000u ? 50.f : 40.f));
            }
        // Every pool lands on a marked member as a Spit resolves.
        for (Timed const& p : WithTag(c, Drill::kSunkTagWvPool))
        {
            bool spit = false;
            for (Timed const& s : WithTag(c, Drill::kSunkTagWvSpit))
                spit = spit || ResolveOf(s) == p.at;
            CHECK(spit && SizeOf(p.line) == Drill::kSunkSpitPoolYd && Is(p.line, "at", "member"));
            CHECK(Drill::Value(p.line, "pick").value_or("").substr(0, 7) == "marked:");
        }
        // Dream Lance: a count-1 helper Soak on the target (Marked 2 or 4), the echo on the partner (1 or 3) landing
        // exactly kSunkEchoMs after it; one claim a bot; the pair never helps its own Lance.
        std::vector<Timed> const lances = WithTag(c, Drill::kSunkTagWvLance);
        std::vector<Timed> const crossed = WithTag(c, Drill::kSunkTagWvCrossed);
        CHECK(lances.size() == 4u && crossed.size() == 2u);
        for (Timed const& l : lances)
            CHECK(Is(l.line, "need", "1") && Is(l.line, "oneclaim", "1") && Is(l.line, "aura", "205009:0:0")
                && SizeOf(l.line) == Drill::kSunkLanceYd);
        std::size_t echoes = 0;
        for (Timed const& e : lances)
            for (Timed const& t : lances)
                if (&e != &t && t.at < e.at && ResolveOf(e) == ResolveOf(t) + Drill::kSunkEchoMs)
                {
                    CHECK(Is(t.line, "pick", "marked:2") && Is(e.line, "pick", "marked:1"));
                    ++echoes;
                }
        CHECK(echoes == 1u);
        // Heroic Crossed Threads: the echo's helper from the other pair, in for the last 1.5 s and 0.25 s after
        // (D2's kCrossedLeadMs:kCrossedStayMs, R-1 BOT M3).
        for (Timed const& x : crossed)
        {
            CHECK(x.at >= 30000u && Is(x.line, "window", "1500:250") && Is(x.line, "need", "1"));
            std::optional<Timed> target;
            for (Timed const& t : lances)
                if (ResolveOf(x) == ResolveOf(t) + Drill::kSunkEchoMs)
                    target = t;
            CHECK(target.has_value());
            bool const pairA = Is(x.line, "pick", "marked:1");
            CHECK(pairA ? Is(x.line, "aura", "205009:3:4") : Is(x.line, "aura", "205009:1:2"));
            CHECK(target && Is(target->line, "pick", pairA ? "marked:2" : "marked:4"));
        }
        // A thread is 15 s: the marks are cleared before each new pair.
        for (std::uint32_t at : { 15000u, 30000u, 45000u })
        {
            bool cleared = false;
            for (Timed const& s : WithShape(c, "marker"))
                cleared = cleared || (SizeOf(s.line) == 0.f && s.at < at && s.at + 1000u >= at);
            CHECK(cleared);
        }
    }

    // ---- row 3: Morphaz and Hazzas, the two worlds ------------------------------------------------------------------

    std::uint32_t PhaseMaskOf(std::string_view line)
    {
        return static_cast<std::uint32_t>(Num(line, "phasemask", 1.f));
    }

    void TestRow3()
    {
        std::vector<Timed> const c = Cycle(2);
        // Lucid Dreaming: three places (the DPS; never the tank, the only awake healer), Dreaming, 15 s, Marked 1.
        std::vector<Timed> const dreams = WithShape(c, "dream");
        CHECK(dreams.size() == 2u);
        for (Timed const& d : dreams)
        {
            std::optional<Drill::DreamStep> const ds = Drill::ParseDream(Drill::StripPlanKeys(d.line));
            CHECK(ds && !ds->all && ds->places == 3u && ds->aura == Drill::kSunkDreamingAura
                && ds->limitMs == Drill::kSunkDreamMs && ds->mark == 1u && ds->jobYd == 0.f
                && ds->tag == Drill::kSunkTagPrDream);
        }
        // The awake pair's fire Soak: on a lasting fire of the same centre (the Soak a yard inside), dreamers barred,
        // need 2, in for the last 3 s and 0.5 s after (D3's kLucidLeadMs:kLucidStayMs, R-1 BOT M3), the fire lifted
        // for its claimers; inside a dream (after its portal opened).
        std::vector<Timed> const fires = WithTag(c, Drill::kSunkTagPrFireSoak);
        CHECK(fires.size() == 2u);
        for (Timed const& s : fires)
        {
            CHECK(Is(s.line, "need", "2") && Is(s.line, "exclude", "219440") && PhaseMaskOf(s.line) == 1u
                && Is(s.line, "window", "3000:500") && Is(s.line, "lift", "near") && Is(s.line, "oneclaim", "1"));
            bool fire = false;
            for (Timed const& f : WithTag(c, Drill::kSunkTagPrFlame))
                fire = fire || (Drill::Value(f.line, "shift") == Drill::Value(s.line, "shift")
                    && f.at <= s.at && ResolveOf(s) <= f.at + LifeMs(f.line) && SizeOf(f.line) > SizeOf(s.line));
            CHECK(fire);
            bool inDream = false;
            for (Timed const& d : dreams)
                inDream = inDream || (d.at < s.at && ResolveOf(s) <= d.at + DrillOnlyMs(d.line));
            CHECK(inDream);
        }
        // Falling Rocks: dream-only circles on dreamers every 4 s while a dream lasts.
        std::vector<Timed> const rocks = WithTag(c, Drill::kSunkTagPrRocks);
        CHECK(rocks.size() == 6u);
        for (std::size_t i = 0; i < rocks.size(); ++i)
        {
            CHECK(PhaseMaskOf(rocks[i].line) == 2u && Is(rocks[i].line, "pick", "marked")
                && Is(rocks[i].line, "aura", "219440:1") && SizeOf(rocks[i].line) == Drill::kSunkRocksYd);
            if (i + 1 < rocks.size() && (rocks[i].at < 30000u) == (rocks[i + 1].at < 30000u))
                CHECK(rocks[i + 1].at - rocks[i].at == Drill::kSunkRocksEveryMs);
        }
        // Rule 146: every side combination is drilled while a dream lasts, and the mask rule pins.
        for (Drill::SunkSideCombo const& combo : Drill::kSunkSideCombos)
        {
            bool found = false;
            for (Timed const& s : WithTag(c, combo.tag))
            {
                if (ShapeOf(s.line) != "circle" || PhaseMaskOf(s.line) != combo.phaseMask)
                    continue;
                if (!Is(s.line, "pick", combo.onDreamer ? "marked" : "unmarked"))
                    continue;
                bool inDream = false;
                for (Timed const& d : dreams)
                    inDream = inDream || (d.at + std::uint32_t(4000) < s.at
                        && ResolveOf(s) < d.at + DrillOnlyMs(d.line));
                found = found || inDream;
            }
            CHECK(found);
            // The member the shape lands under is taken exactly when its side is in the mask.
            bool const takes = Drill::SunkSideTakes(combo.phaseMask, combo.onDreamer);
            CHECK(takes == (combo.tag != Drill::kSunkTagSideDreamOnAwake
                && combo.tag != Drill::kSunkTagSideAwakeOnDream));
        }
        CHECK(Drill::SunkSideTakes(1, false) && !Drill::SunkSideTakes(1, true) && Drill::SunkSideTakes(2, true)
            && !Drill::SunkSideTakes(2, false) && Drill::SunkSideTakes(3, true) && Drill::SunkSideTakes(3, false));
        // The two "wrong side" checks are pct>0 shapes nobody there may take: their eligibility is the other side.
        for (Timed const& s : WithTag(c, Drill::kSunkTagSideDreamOnAwake))
            CHECK(Is(s.line, "aura", "219440:1") && Is(s.line, "pick", "unmarked"));
        for (Timed const& s : WithTag(c, Drill::kSunkTagSideAwakeOnDream))
            CHECK(Is(s.line, "exclude", "219440") && Is(s.line, "pick", "marked"));
        // Animate Flame: a landing then its fire on the same spot (at=prev).
        for (Timed const& f : WithTag(c, Drill::kSunkTagPrFlame))
            if (Is(f.line, "at", "prev"))
                CHECK(Num(f.line, "persist") == 20000.f && SizeOf(f.line) == Drill::kSunkFlameYd);
        // The marks the dreams set are cleared after each dream.
        CHECK(MarksAt(c, 29000).empty() && MarksAt(c, 59000).empty());
    }

    // ---- row 4: Jammal'an and Ogom ----------------------------------------------------------------------------------

    void TestRow4()
    {
        std::vector<Timed> const c = Cycle(3);
        std::vector<Timed> const chase = WithShape(c, "chase");
        CHECK(chase.size() == 1u && chase[0].at == 0u && MsOf(chase[0].line) >= 58000u);
        // The kill order: Ogom as a partner beside him, flipped once a half (a human's pick).
        std::vector<Timed> const order = WithTag(c, Drill::kSunkTagJoOrder);
        CHECK(order.size() == 2u);
        for (Timed const& p : order)
        {
            std::optional<Drill::PartnerStep> const ps = Drill::ParsePartner(Drill::StripPlanKeys(p.line));
            CHECK(ps && ps->everyMs * 2 == ps->ms);
        }
        // Smite kicked, every 12 s.
        std::vector<Timed> const smites = WithTag(c, Drill::kSunkTagJoSmite);
        CHECK(smites.size() == 4u);
        for (Timed const& s : smites)
        {
            std::optional<Drill::CastStep> const cs = Drill::ParseCast(Drill::StripPlanKeys(s.line));
            CHECK(cs && cs->kick);
        }
        CHECK(smites[1].at - smites[0].at == 12000u && smites[3].at - smites[2].at == 12000u);
        // Holy Nova: 6 yd under a member, a burst every 2 s; heroic from both of them.
        for (Timed const& n : WithTag(c, Drill::kSunkTagJoNova))
            CHECK(SizeOf(n.line) == Drill::kSunkNovaYd && Num(n.line, "tick") == 2000.f && Is(n.line, "at", "member"));
        std::vector<Timed> const novas = WithTag(c, Drill::kSunkTagJoNova);
        std::size_t heroicNovaPairs = 0;
        for (Timed const& a : novas)
            for (Timed const& b : novas)
                if (&a != &b && a.at == b.at && a.at >= 30000u && Is(a.line, "pick", "any"))
                    ++heroicNovaPairs;
        CHECK(heroicNovaPairs == 1u);
        // Psychic Scream: out of 15 yd round him (the tank too).
        for (Timed const& s : WithTag(c, Drill::kSunkTagJoScream))
            CHECK(ShapeOf(s.line) == "circle" && SizeOf(s.line) == Drill::kSunkScreamYd
                && Is(s.line, "anchor", "target") && MsOf(s.line) == 2500u && Has(s.line, "tankpct"));
        // Consecration: 10 yd where he stands, 10% / 20% (the tank 15% / 30%).
        std::vector<Timed> const cons = WithTag(c, Drill::kSunkTagJoConsecration);
        CHECK(cons.size() == 2u);
        for (Timed const& s : cons)
        {
            bool const h = s.at >= 30000u;
            CHECK(SizeOf(s.line) == Drill::kSunkConsecrationYd && Is(s.line, "at", "target"));
            CHECK(Num(s.line, "pct") == (h ? 20.f : 10.f) && Num(s.line, "tankpct") == (h ? 30.f : 15.f));
        }
    }

    // ---- row 5: the Avatar of Hakkar --------------------------------------------------------------------------------

    void TestRow5()
    {
        std::vector<Timed> const c = Cycle(4);
        std::vector<Timed> const blood = WithTag(c, Drill::kSunkTagAvBlood);
        std::vector<Timed> const drains = WithTag(c, Drill::kSunkTagAvDrain);
        std::vector<Timed> const drinks = WithTag(c, Drill::kSunkTagAvDrink);
        CHECK(blood.size() == 2u && drains.size() == 2u && drinks.size() == 2u);
        for (std::size_t i = 0; i < blood.size(); ++i)
        {
            bool const h = blood[i].at >= 30000u;
            std::vector<std::uint32_t> const marks = MarksAt(c, blood[i].at);
            CHECK(marks.size() == (h ? 3u : 2u));
            for (std::uint32_t m : marks)
                CHECK(m == 1u);
            CHECK(Is(blood[i].line, "self", "205009:1")
                && SizeOf(blood[i].line) == (h ? Drill::kSunkHeroicBloodYd : Drill::kSunkBloodYd));
            // The carriers carry it until the drink lands.
            CHECK(blood[i].at + LifeMs(blood[i].line) == ResolveOf(drains[i]));
            // Drain Blood: the cone on the tank the clean keep out of (carriers exempt), the carriers' Soak registered
            // with it, ahead of him along his facing and inside the cone, need = the carriers.
            CHECK(ShapeOf(drains[i].line) == "frontal" && SizeOf(drains[i].line) == Drill::kSunkDrainYd
                && Is(drains[i].line, "aura", "205009:0:0") && MsOf(drains[i].line) == 3000u);
            CHECK(drinks[i].at == drains[i].at && MsOf(drinks[i].line) == MsOf(drains[i].line));
            CHECK(Is(drinks[i].line, "along", "target") && Is(drinks[i].line, "aura", "205009:1")
                && Is(drinks[i].line, "window", "1000:500"));    // D5's kSoakLeadMs:kSoakStayMs (R-1 BOT M3)
            CHECK(Num(drinks[i].line, "need") == static_cast<float>(marks.size()));
            std::optional<std::pair<float, float>> const sh = PairOf(drinks[i].line, "shift");
            CHECK(sh && sh->first > 0.f && sh->first + SizeOf(drinks[i].line) <= Drill::kSunkDrainYd);
            // Marks cleared (the drink cures) right after.
            CHECK(MarksAt(c, ResolveOf(drains[i]) + 500u).empty());
        }
        // Bloodkeepers: kill bodies of the spec's health, one on normal, two on heroic.
        std::vector<Timed> const keepers = WithTag(c, Drill::kSunkTagAvKeeper);
        CHECK(keepers.size() == 3u);
        for (Timed const& k : keepers)
        {
            std::optional<Drill::CloneStep> const cs = Drill::ParseClone(Drill::StripPlanKeys(k.line));
            CHECK(cs && cs->kill > 0u && cs->ms == 15000u
                && cs->health == (k.at >= 30000u ? Drill::kSunkHeroicBloodkeeperHp : Drill::kSunkBloodkeeperHp));
        }
        // Heroic spat pools: where carriers drank and where a Bloodkeeper died (at=prev after its end).
        std::vector<Timed> const spat = WithTag(c, Drill::kSunkTagAvSpat);
        CHECK(spat.size() == 3u);
        for (Timed const& p : spat)
            CHECK(p.at >= 30000u);
        CHECK(Is(spat[2].line, "at", "prev") && spat[2].at >= keepers[2].at + MsOf(keepers[2].line) + 500u);
    }

    // ---- row 6: the Shade of Eranikus -------------------------------------------------------------------------------

    void TestRow6()
    {
        std::vector<Timed> const c = Cycle(5);
        std::vector<Timed> const clouds = WithTag(c, Drill::kSunkTagShCloud);
        std::vector<Timed> const soaks = WithTag(c, Drill::kSunkTagShNightmare);
        CHECK(clouds.size() == std::size(Drill::kSunkClouds) + std::size(Drill::kSunkHeroicClouds));
        CHECK(soaks.size() == clouds.size());
        // Each get-in Soak sits on a cloud live at its resolve, a yard inside, in for the last 1.5 s (D6's
        // kNightmareLeadMs, R-1 BOT M3), lifted; one claim a bot. Normal: the needs sum to the group (5); heroic: one
        // sleeper a cloud.
        std::uint32_t normalNeed = 0;
        for (Timed const& s : soaks)
        {
            CHECK(Is(s.line, "window", "1500:100") && Is(s.line, "lift", "near") && Is(s.line, "oneclaim", "1"));
            bool cloud = false;
            for (Timed const& k : clouds)
                cloud = cloud || (Drill::Value(k.line, "shift") == Drill::Value(s.line, "shift")
                    && k.at < s.at && ResolveOf(s) <= k.at + LifeMs(k.line) && SizeOf(k.line) == Drill::kSunkCloudYd
                    && SizeOf(s.line) < SizeOf(k.line));
            CHECK(cloud);
            if (s.at < 30000u)
                normalNeed += static_cast<std::uint32_t>(Num(s.line, "need"));
            else
                CHECK(Is(s.line, "need", "1"));
        }
        CHECK(normalNeed == 5u);
        // The clouds' spots are the kSunk* points.
        std::size_t matched = 0;
        for (Timed const& k : clouds)
        {
            std::optional<std::pair<float, float>> const sh = PairOf(k.line, "shift");
            for (Drill::SunkPoint p : k.at < 30000u ? std::vector<Drill::SunkPoint>(std::begin(Drill::kSunkClouds),
                std::end(Drill::kSunkClouds)) : std::vector<Drill::SunkPoint>(std::begin(Drill::kSunkHeroicClouds),
                std::end(Drill::kSunkHeroicClouds)))
                if (sh && sh->first == p.ahead && sh->second == p.left)
                    ++matched;
        }
        CHECK(matched == clouds.size());
        // Bellowing Roar kicked; the Tail Sweep a rear cone; the Dreamwalker a kill body of 12,000.
        for (Timed const& r : WithTag(c, Drill::kSunkTagShRoar))
        {
            std::optional<Drill::CastStep> const cs = Drill::ParseCast(Drill::StripPlanKeys(r.line));
            CHECK(cs && cs->kick && !cs->byTwin);
        }
        for (Timed const& t : WithTag(c, Drill::kSunkTagShTail))
            CHECK(Is(t.line, "rear", "1"));
        std::vector<Timed> const walker = WithTag(c, Drill::kSunkTagShDreamwalker);
        CHECK(walker.size() == 1u);
        std::optional<Drill::CloneStep> const ws = Drill::ParseClone(Drill::StripPlanKeys(walker[0].line));
        CHECK(ws && ws->health == Drill::kSunkDreamwalkerHp && ws->kill > 0u);
        // Heroic and the hard mode's stage 2: whelps crawl at the group, a personal Nightmare hunts, a brood add's
        // Lull kicked and Cleave while it lives, a count-1 bed where it died (at=prev after its end).
        CHECK(WithTag(c, Drill::kSunkTagShWhelp).size() == 2u && WithTag(c, Drill::kSunkTagShPersonal).size() == 1u);
        std::vector<Timed> const brood = WithTag(c, Drill::kSunkTagHmBrood);
        CHECK(brood.size() == 1u);
        for (std::uint32_t tag : { Drill::kSunkTagHmLull, Drill::kSunkTagHmCleave })
            for (Timed const& s : WithTag(c, tag))
            {
                std::optional<Timed> const twin = NewestCloneBefore(c, s.at);
                CHECK(twin && Tag(twin->line) == Drill::kSunkTagHmBrood
                    && ResolveOf(s) <= twin->at + MsOf(twin->line));
            }
        std::vector<Timed> const beds = WithTag(c, Drill::kSunkTagHmBed);
        CHECK(beds.size() == 1u && Is(beds[0].line, "at", "prev") && Is(beds[0].line, "need", "1")
            && beds[0].at >= brood[0].at + MsOf(brood[0].line) + 500u);
        CHECK(WithTag(c, Drill::kSunkTagHmWanderer).size() == 1u);
    }

    // ---- row 7: Atal'alarion ----------------------------------------------------------------------------------------

    void TestRow7()
    {
        std::vector<Timed> const c = Cycle(6);
        std::vector<Timed> const chase = WithShape(c, "chase");
        CHECK(chase.size() == 1u && chase[0].at == 0u && SizeOf(chase[0].line) > Drill::kSunkSealRingYd);
        // The seals: 25 yd out, Park circles nobody may stand in (the tank walks him in), in kSunkSeals order;
        // normal next round the ring (25 yd), heroic across the pit (43-50 yd); one at a time.
        std::vector<Timed> const parks = WithTag(c, Drill::kSunkTagAtChain);
        CHECK(parks.size() == std::size(Drill::kSunkSeals));
        for (std::size_t i = 0; i < parks.size(); ++i)
        {
            Timed const& p = parks[i];
            CHECK(Is(p.line, "park", "1") && Is(p.line, "aura", "205009:9:9") && Num(p.line, "pct") == 0.f
                && SizeOf(p.line) == Drill::kSunkSealYd);
            // No telegraph, as the live seal's NoTelegraph (R-1 BOT N5).
            CHECK(Is(p.line, "tele", "0"));
            std::optional<std::pair<float, float>> const sh = PairOf(p.line, "shift");
            CHECK(sh && Near(sh->first, Drill::kSunkSeals[i].ahead) && Near(sh->second, Drill::kSunkSeals[i].left));
            CHECK(Near(std::hypot(Drill::kSunkSeals[i].ahead, Drill::kSunkSeals[i].left), Drill::kSunkSealRingYd));
            if (i > 0)
            {
                CHECK(p.at >= parks[i - 1].at + LifeMs(parks[i - 1].line));
                float const d = Dist(Drill::kSunkSeals[i - 1], Drill::kSunkSeals[i]);
                if (p.at < 30000u)
                    CHECK(Near(d, Drill::kSunkSealRingYd));
                else if (parks[i - 1].at >= 30000u || i == 3)
                    CHECK(d >= 43.f && d <= 50.1f);
            }
            // Normal: the circle 7-8 s ahead; heroic: registered at the glow (at least 10 s ahead).
            CHECK(p.at < 30000u ? MsOf(p.line) >= 7000u : MsOf(p.line) >= 10000u);
        }
        // The tank's Spot with each Slam, 5 yd from him toward the next seal.
        std::vector<Timed> const slams = WithTag(c, Drill::kSunkTagAtSlam);
        std::vector<Timed> const spots = WithTag(c, Drill::kSunkTagAtSpot);
        CHECK(slams.size() == 4u && spots.size() == 3u);
        for (Timed const& s : spots)
        {
            CHECK(Is(s.line, "role", "tank") && Is(s.line, "at", "target") && Is(s.line, "ring", "0"));
            std::size_t cur = 0;
            for (std::size_t i = 0; i < parks.size(); ++i)
                if (parks[i].at <= s.at)
                    cur = i;
            CHECK(cur + 1 < parks.size());
            Drill::SunkPoint const a = Drill::kSunkSeals[cur];
            Drill::SunkPoint const b = Drill::kSunkSeals[cur + 1];
            float const len = Dist(a, b);
            std::optional<std::pair<float, float>> const sh = PairOf(s.line, "shift");
            CHECK(sh && Near(sh->first, 5.f * (b.ahead - a.ahead) / len, 0.02f)
                && Near(sh->second, 5.f * (b.left - a.left) / len, 0.02f));
            bool slam = false;
            for (Timed const& m : slams)
                slam = slam || m.at == s.at;
            CHECK(slam);
        }
        // Ground Tremor: out of 20 yd round him on a 3 s bar, 50% / 75%; the Slam 10 yd.
        for (Timed const& t : WithTag(c, Drill::kSunkTagAtTremor))
            CHECK(SizeOf(t.line) == Drill::kSunkTremorYd && MsOf(t.line) == 3000u && Is(t.line, "anchor", "target")
                && Num(t.line, "pct") == (t.at >= 30000u ? 75.f : 50.f));
        for (Timed const& s : slams)
            CHECK(SizeOf(s.line) == Drill::kSunkSlamYd && Num(s.line, "pct") == (s.at >= 30000u ? 50.f : 40.f));
        // Heroic: Loro's taken Shield Wall, the front-half judge (180 degrees, tank exempt, no damage).
        std::vector<Timed> const wall = WithTag(c, Drill::kSunkTagDfShieldWall);
        CHECK(wall.size() == 1u && wall[0].at >= 30000u && ShapeOf(wall[0].line) == "frontal"
            && Num(wall[0].line, "angle") == 180.f && Num(wall[0].line, "pct") == 0.f && Has(wall[0].line, "persist"));
    }

    // ---- row 8: The Wardens Return (the GM drill) -------------------------------------------------------------------

    void TestRow8()
    {
        std::vector<Timed> const c = CycleOf(Wardens(), 0);
        // Two pit Defenders (40,000, the first kill target) each on a lit seal the tank walks the boss into.
        std::vector<Timed> const defenders = WithTag(c, Drill::kSunkTagWrDefender);
        std::vector<Timed> const seals = WithTag(c, Drill::kSunkTagWrSeal);
        CHECK(defenders.size() == 2u && seals.size() == 2u);
        for (std::size_t i = 0; i < defenders.size(); ++i)
        {
            std::optional<Drill::CloneStep> const cs = Drill::ParseClone(Drill::StripPlanKeys(defenders[i].line));
            CHECK(cs && cs->health == Drill::kSunkPitDefenderHp && cs->kill == 1u);
            CHECK(Is(seals[i].line, "park", "1") && seals[i].at <= defenders[i].at
                && defenders[i].at + MsOf(defenders[i].line) <= seals[i].at + LifeMs(seals[i].line));
        }
        // The AoE clip measure: a pct=0 8 yd circle on the held Defender (the newest twin) while he is held.
        std::vector<Timed> const clip = WithTag(c, Drill::kSunkTagWrClip);
        CHECK(clip.size() == 2u);
        for (Timed const& s : clip)
        {
            CHECK(Is(s.line, "anchor", "twin") && SizeOf(s.line) == Drill::kSunkClipYd && Num(s.line, "pct") == 0.f);
            // The newest twin stays the Defender for the whole measure.
            for (std::uint32_t t = s.at; t < s.at + LifeMs(s.line); t += 250)
            {
                std::optional<Timed> const twin = NewestCloneBefore(c, t);
                CHECK(twin && Tag(twin->line) == Drill::kSunkTagWrDefender);
            }
        }
        // His powers by=twin and anchor=twin run on a Defender, not on a ward or a Guardian.
        for (std::uint32_t tag : { Drill::kSunkTagDfVolley, Drill::kSunkTagDfCleave })
            for (Timed const& s : WithTag(c, tag))
            {
                std::optional<Timed> const twin = NewestCloneBefore(c, s.at);
                CHECK(twin && Tag(twin->line) == Drill::kSunkTagWrDefender);
            }
        for (Timed const& s : WithTag(c, Drill::kSunkTagDfFork))
            CHECK(ShapeOf(s.line) == "spread" && SizeOf(s.line) == Drill::kSunkForkYd && Is(s.line, "count", "1"));
        CHECK(WithTag(c, Drill::kSunkTagDfGuardians).size() == 3u && WithTag(c, Drill::kSunkTagDfWard).size() == 1u
            && WithTag(c, Drill::kSunkTagDfTotem).size() == 1u && WithTag(c, Drill::kSunkTagDfShieldWall).size() == 1u);
        // The FF flag 11 answer: a Defender on his seal with the boss parked in it stands within the boss's 6 yd
        // circle, so every melee cleave or 8 yd AoE on the boss clips him (the measure counts who stands there).
        CHECK(Drill::kSunkSealYd < Drill::kSunkClipYd);
    }

    // ---- the 256-cap measure (rule 154) -----------------------------------------------------------------------------

    std::uint32_t FirstReach(std::uint32_t (*pools)(std::uint32_t), std::uint32_t others)
    {
        for (std::uint32_t t = 0; t <= 3600000u; t += 500)
            if (Drill::SunkPeak(pools(t), others, false) >= Drill::kSunkMaxActivePerMap)
                return t;
        return 0u;
    }

    std::uint32_t WeaverHeroic(std::uint32_t t)
    {
        return Drill::SunkWeaverPools(t, true);
    }

    std::uint32_t ShadeHeroic(std::uint32_t t)
    {
        return Drill::SunkShadeClouds(t);
    }

    void TestCapMeasure()
    {
        CHECK(Drill::kSunkMaxActivePerMap == 256u);
        std::uint32_t const dreamscythe = Drill::SunkKillMs(355000);
        std::uint32_t const weaver = Drill::SunkKillMs(355000);
        std::uint32_t const pair = Drill::SunkKillMs(390000);
        std::uint32_t const avatar = Drill::SunkKillMs(290000);
        std::uint32_t const shade = Drill::SunkKillMs(315000);
        std::uint32_t const shadeHm = Drill::SunkKillMs(400000, Drill::kSunkHardModeEffectiveDps);
        CHECK(dreamscythe == 90330u && pair == 99236u && avatar == 73791u && shade == 80152u && shadeHm == 84745u);
        // Weaver: the Spit casts k = 0, 3, 6, 9 land at 5, 26, 50 and 71 s; 16 heroic pools at the kill (the FF
        // figure), normal at most 4 live (45 s each).
        CHECK(Drill::SunkWeaverSpitCastMs(0) == 5000u && Drill::SunkWeaverSpitCastMs(3) == 26000u
            && Drill::SunkWeaverSpitCastMs(6) == 50000u && Drill::SunkWeaverSpitCastMs(9) == 71000u);
        CHECK(Drill::SunkWeaverPools(weaver, true) == 16u);
        std::uint32_t normalPeak = 0;
        for (std::uint32_t t = 0; t <= 600000u; t += 500)
            normalPeak = std::max(normalPeak, Drill::SunkWeaverPools(t, false));
        CHECK(normalPeak == 4u);
        CHECK(Drill::SunkDreamscythePools(dreamscythe) == 6u);
        CHECK(Drill::SunkPairFires(pair) == 3u);
        std::uint32_t pairPeak = 0;
        for (std::uint32_t t = 0; t <= 600000u; t += 500)
            pairPeak = std::max(pairPeak, Drill::SunkPairFires(t));
        CHECK(pairPeak == 3u);
        CHECK(Drill::SunkAvatarPools(avatar) == 13u);
        CHECK(Drill::SunkShadeClouds(shade) == 3u && Drill::SunkShadeClouds(shadeHm, 20000) == 3u);
        std::uint32_t shadePeak = 0;
        for (std::uint32_t t = 0; t <= 600000u; t += 500)
            shadePeak = std::max(shadePeak, Drill::SunkShadeClouds(t));
        CHECK(shadePeak == 5u);
        // At the kill, as ONE ZoneSet (the rule 154 build) and as one Zone a pool.
        CHECK(Drill::SunkPeak(Drill::SunkDreamscythePools(dreamscythe), Drill::kSunkDreamscytheOthers, true) == 5u);
        CHECK(Drill::SunkPeak(Drill::SunkDreamscythePools(dreamscythe), Drill::kSunkDreamscytheOthers, false) == 10u);
        CHECK(Drill::SunkPeak(Drill::SunkWeaverPools(weaver, true), Drill::kSunkWeaverOthers, true) == 6u);
        CHECK(Drill::SunkPeak(Drill::SunkWeaverPools(weaver, true), Drill::kSunkWeaverOthers, false) == 21u);
        CHECK(Drill::SunkPeak(Drill::SunkPairFires(pair), Drill::kSunkPairOthers, true) == 9u);
        CHECK(Drill::SunkPeak(Drill::SunkAvatarPools(avatar), Drill::kSunkAvatarOthers, true) == 7u);
        CHECK(Drill::SunkPeak(Drill::SunkAvatarPools(avatar), Drill::kSunkAvatarOthers, false) == 19u);
        // The Shade's clouds are single Circles (each names its claimer's lift): its peak is the clouds themselves.
        CHECK(Drill::SunkPeak(shadePeak, Drill::kSunkShadeOthers + Drill::kSunkShadeHardModeBeds, false) == 28u);
        // Never near 256: one Zone a pool would reach it only past 15 times a heroic kill (Weaver at 1,400 s, the
        // Avatar at 1,160 s); Dreamscythe, the pair and the Shade not within an hour.
        CHECK(FirstReach(WeaverHeroic, Drill::kSunkWeaverOthers) == 1400000u);
        CHECK(FirstReach(Drill::SunkAvatarPools, Drill::kSunkAvatarOthers) == 1160000u);
        CHECK(FirstReach(Drill::SunkDreamscythePools, Drill::kSunkDreamscytheOthers) == 0u);
        CHECK(FirstReach(Drill::SunkPairFires, Drill::kSunkPairOthers) == 0u);
        CHECK(FirstReach(ShadeHeroic, Drill::kSunkShadeOthers + Drill::kSunkShadeHardModeBeds) == 0u);
        CHECK(1400000u > 15u * weaver && 1160000u > 15u * avatar);
    }
}

int main()
{
    TestTags();
    TestDef();
    TestRow1();
    TestRow2();
    TestRow3();
    TestRow4();
    TestRow5();
    TestRow6();
    TestRow7();
    TestRow8();
    TestCapMeasure();
    return Report("sunk_drill_test");
}
