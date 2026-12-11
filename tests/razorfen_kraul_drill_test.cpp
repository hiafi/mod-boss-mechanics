// Standalone tests for the Razorfen Kraul drills (Razorfen Kraul build §3.9 rows 1-11, WP G1):
// `razorfen-kraul-shapes` in src/MechanicDrill.h (one 60 s cycle a row, rows 10 and 11 sharing cycle 9: the tag
// blocks, the bar arrays, each row's timeline and geometry), the drill-only step `clone` with its pure rules
// (ParseClone, the body and totem verdicts), the `cast` keys by=twin and flip=1 (FlipPriority), the cone sampler the
// Belch's judge=clear reads (ConeSamples), and the program drill `razorfen-kraul-banner` with its preset (row 5's
// Pass, BM-R1's RankByStacks). Every step's parse through the live `.mech test` parser is drill_parse_test's and the
// generic checks (start order, every step over inside its cycle) are drill_test's.
// Build: tests/run.sh (or the same g++ line by hand).

#include "check.h"
#include "BossMechanicsIds.h"
#include "MechanicDescriptorPresets.h"
#include "MechanicDrill.h"
#include "MechanicDrillPlan.h"
#include "MechanicGeometry.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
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

    Drill::Def const& Shapes()
    {
        Drill::Def const* d = Drill::Find("razorfen-kraul-shapes");
        CHECK(d != nullptr);
        return *d;
    }

    // The cycle a step runs in (its `cycle=<k>/kRfkCycles`); 99 when it has none or another divisor.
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
        return k && m && *m == Drill::kRfkCycles && *k < *m ? *k : 99u;
    }

    struct Timed
    {
        std::uint32_t at;
        std::string_view line;
    };

    // The steps of one cycle, with their start offsets inside it.
    std::vector<Timed> Cycle(std::uint32_t cycle)
    {
        Drill::Def const& d = Shapes();
        std::vector<std::optional<std::uint32_t>> const at = Drill::StepOffsets(d, cycle);
        std::vector<Timed> out;
        for (std::size_t i = 0; i < d.steps.size(); ++i)
            if (at[i])
                out.push_back({ *at[i], std::string_view(d.steps[i].line) });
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

    std::vector<Timed> WithShape(std::vector<Timed> const& steps, std::string_view shape)
    {
        std::vector<Timed> out;
        for (Timed const& s : steps)
            if (ShapeOf(s.line) == shape)
                out.push_back(s);
        return out;
    }

    // When a step stops mattering: its warning, plus its lasting window (`clone`: its length).
    std::uint32_t EndOf(Timed const& s)
    {
        float const persist = Num(s.line, "persist", 0.f);
        return s.at + static_cast<std::uint32_t>(std::max(0.f, WarnMs(s.line))) + static_cast<std::uint32_t>(persist);
    }

    Drill::RfkRowBlock const* BlockOfTag(std::uint32_t tag)
    {
        for (Drill::RfkRowBlock const& b : Drill::kRfkRowBlocks)
            if (tag >= b.firstTag && tag <= b.lastTag)
                return &b;
        return nullptr;
    }

    std::optional<Drill::CloneStep> Clone(std::string_view line)
    {
        return Drill::ParseClone(Drill::StripPlanKeys(line));
    }

    std::optional<Drill::CastStep> Cast(std::string_view line)
    {
        return Drill::ParseCast(Drill::StripPlanKeys(line));
    }

    float Dist(Geo::Vec3 const& a, Geo::Vec3 const& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    Geo::Vec3 Shift(std::pair<float, float> s)
    {
        return Drill::Shifted({ 0.f, 0.f, 0.f }, 0.f, s.first, s.second);
    }

    // ---- the tag block and the bars --------------------------------------------------------------------------------

    void TestTags()
    {
        CHECK(Drill::kRfkFirstTag == 750u && Drill::kRfkLastTag == 859u);
        CHECK(Drill::kRfkFirstTag == Drill::kWcLastTag + 11);
        // The Belch's clear judge posts on DropJudgeTag(760): the row's 761.
        CHECK(Drill::DropJudgeTag(Drill::kRfkTagRgBelch) == Drill::kRfkTagRgBelchCross);

        std::set<std::uint32_t> const bar = SetOf(Drill::kRfkBarTags);
        std::set<std::uint32_t> const refs = SetOf(Drill::kRfkReferenceTags);
        std::set<std::uint32_t> const group = SetOf(Drill::kRfkGroupTags);
        std::set<std::uint32_t> const reported = SetOf(Drill::kRfkReportedTags);
        CHECK(refs == bar);

        // The tags the steps name (tag= and loose=), plus the Belch's judge tag: exactly the barred tags, each once.
        std::set<std::uint32_t> used{ Drill::kRfkTagRgBelchCross };
        for (Drill::Step const& s : Shapes().steps)
        {
            std::uint32_t const cycle = CycleOfStep(s.line);
            CHECK(cycle < Drill::kRfkCycles);
            std::vector<std::uint32_t> tags;
            if (std::uint32_t const t = Tag(s.line))
                tags.push_back(t);
            if (std::optional<std::string_view> const l = Drill::Value(s.line, "loose"))
                tags.push_back(Drill::DigitsNumber(*l).value_or(0u));
            for (std::uint32_t const t : tags)
            {
                used.insert(t);
                CHECK(t >= Drill::kRfkFirstTag && t <= Drill::kRfkLastTag);
                // A row's step names its own block, in its own cycle.
                Drill::RfkRowBlock const* b = BlockOfTag(t);
                CHECK(b != nullptr && b->cycle == cycle);
            }
        }
        for (std::uint32_t t = Drill::kRfkFirstTag; t <= Drill::kRfkLastTag; ++t)
        {
            std::size_t const bars = bar.count(t) + group.count(t) + reported.count(t);
            CHECK(bars == (used.count(t) ? 1u : 0u));
        }
        // Row 11 (the hard mode's allies) is reported only; row 1's unlit slicks and row 2's too.
        for (std::uint32_t const t : { 750u, 762u, 850u, 851u, 852u })
            CHECK(reported.count(t));
        // The rows' blocks: rows 1-11 in order, ten tags each, from 750; rows 10 and 11 share cycle 9.
        std::uint32_t expect = Drill::kRfkFirstTag;
        std::uint32_t row = 1;
        for (Drill::RfkRowBlock const& b : Drill::kRfkRowBlocks)
        {
            CHECK(b.row == row++ && b.firstTag == expect && b.lastTag == expect + 9);
            CHECK(b.cycle == std::min<std::uint32_t>(b.row - 1, 9u));
            expect += 10;
        }
        CHECK(expect - 1 == Drill::kRfkLastTag && row == 12u);
        // No other drill names one of the block's tags (S0's 740-749 included: they are the bosses').
        for (Drill::Def const& d : Drill::All())
        {
            for (Drill::Step const& s : d.steps)
            {
                std::uint32_t const t = Tag(s.line);
                CHECK(t < 740u || t > 749u);
                if (&d != &Shapes())
                    CHECK(t < Drill::kRfkFirstTag || t > Drill::kRfkLastTag);
            }
        }
    }

    // ---- the drill's cycles ----------------------------------------------------------------------------------------

    void TestDef()
    {
        Drill::Def const& d = Shapes();
        CHECK(d.cycleMs == Drill::kRfkCycleMs && d.defaultCycles == Drill::kRfkCycles && !d.ownerAtCreature);
        CHECK(d.cycleMs * d.defaultCycles == 600000u && d.defaultCycles <= Drill::kMaxDrillCycles);
        for (std::uint32_t cycle = 0; cycle < Drill::kRfkCycles; ++cycle)
        {
            std::vector<Timed> const steps = Cycle(cycle);
            CHECK(!steps.empty());
            for (Timed const& s : steps)
            {
                // Over inside its cycle (a clone's length is its warning token).
                CHECK(EndOf(s) <= d.cycleMs);
                // No step uses an AvoidTag (§7 #9 A).
                CHECK(!Drill::Value(s.line, "avoidtag"));
            }
        }
        // Rows 10 and 11 split cycle 9: row 10's steps are over by 30 s, row 11's start there.
        for (Timed const& s : Cycle(9))
        {
            Drill::RfkRowBlock const* b = BlockOfTag(Tag(s.line));
            if (ShapeOf(s.line) == "marker")
            {
                CHECK(s.at < 30000u);
                continue;
            }
            CHECK(b != nullptr);
            if (b && b->row == 10)
                CHECK(EndOf(s) <= 30000u);
            else if (b)
                CHECK(b->row == 11 && s.at >= 30000u);
        }
    }

    // ---- row 1: Roogug heroic -------------------------------------------------------------------------------------

    void TestRow1()
    {
        std::vector<Timed> const c = Cycle(0);
        // A 10 yd Spread 1.5 s before each Pour.
        std::vector<Timed> const spreads = WithTag(c, Drill::kRfkTagRgSpread, "spread");
        std::vector<Timed> const pours = WithTag(c, Drill::kRfkTagRgPour);
        CHECK(spreads.size() == 4u);
        for (Timed const& s : spreads)
        {
            CHECK(SizeOf(s.line) == 10.f && WarnMs(s.line) == 1500.f);
            bool poured = false;
            for (Timed const& p : pours)
                poured = poured || p.at == s.at + 1500u;
            CHECK(poured);
        }
        // Every Pour slick is unlit (pct=0) and 5 yd.
        for (Timed const& p : pours)
            CHECK(Is(p.line, "pct", "0") && SizeOf(p.line) == Drill::kRfkSlickYd);
        // The Sparks: one spell, switched per cast (flip=1): chain-1 nokick and lit under its slick, chain-2+ kicked.
        std::vector<Timed> const casts = WithShape(c, "cast");
        CHECK(casts.size() == 4u);
        for (Timed const& s : casts)
        {
            std::optional<Drill::CastStep> const cs = Cast(s.line);
            CHECK(cs && cs->spell == Ids::SPELL_DRILL_CAST_HIGH && cs->flip);
            if (!cs)
                continue;
            bool const hold = Tag(s.line) == Drill::kRfkTagRgSparkHold;
            CHECK(hold ? cs->noKick && !cs->kick : cs->kick && !cs->noKick);
            // A held Spark lights its slick (the Pour's spot) as it ends; a kicked one lights nothing.
            bool lit = false;
            for (Timed const& l : WithTag(c, Drill::kRfkTagRgLight))
                lit = lit || (l.at == s.at && Is(l.line, "at", "prev") && WarnMs(l.line) == Drill::kRfkSparkMs);
            CHECK(lit == hold);
        }
        // The chain: three fixed unlit slicks 8 yd apart (each touches the next: centers within 10 yd), the first
        // in the 50 s Belch's cone and the other two not: the touch lights them.
        std::vector<std::pair<float, float>> chain;
        for (Timed const& p : pours)
            if (std::optional<std::pair<float, float>> const sh = ShiftOf(p.line))
                chain.push_back(*sh);
        CHECK(chain.size() == 3u);
        if (chain.size() == 3u)
        {
            for (std::size_t i = 1; i < chain.size(); ++i)
            {
                float const apart = Dist(Shift(chain[i - 1]), Shift(chain[i]));
                CHECK(std::fabs(apart - Drill::kRfkChainApartYd) < kEps && apart <= Drill::kRfkTouchYd);
            }
            std::vector<Timed> const belch = WithTag(c, Drill::kRfkTagRgChainBelch, "cone");
            CHECK(belch.size() == 1u);
            if (belch.size() == 1u)
            {
                Shape cone = Shape::Cone(Num(belch[0].line, "angle"), SizeOf(belch[0].line));
                cone.facingOffsetDeg = Num(belch[0].line, "offset", 0.f);
                Geo::Pose const owner{ 0.f, 0.f, 0.f, 0.f };
                CHECK(Geo::Contains(cone, owner, Shift(chain[0])));
                CHECK(!Geo::Contains(cone, owner, Shift(chain[1])) && !Geo::Contains(cone, owner, Shift(chain[2])));
                // Every slick of the chain lights with the Belch, then burns.
                CHECK(WithTag(c, Drill::kRfkTagRgChain).size() == 3u);
                for (Timed const& l : WithTag(c, Drill::kRfkTagRgChain))
                    CHECK(l.at == belch[0].at && SizeOf(l.line) == Drill::kRfkSlickYd);
                std::uint32_t burnsAfter = 0;
                for (Timed const& b : WithTag(c, Drill::kRfkTagRgBurn))
                    burnsAfter += b.at >= belch[0].at + 2000u ? 1u : 0u;
                CHECK(burnsAfter == 3u);
                // The fixed slicks are still down when the Belch lands.
                for (Timed const& p : pours)
                    if (ShiftOf(p.line))
                        CHECK(EndOf(p) >= belch[0].at + 2000u);
            }
        }
        // A held Spark's slick burns 20 s.
        for (Timed const& b : WithTag(c, Drill::kRfkTagRgBurn))
            if (Is(b.line, "at", "prev"))
                CHECK(WarnMs(b.line) + Num(b.line, "persist", 0.f) == static_cast<float>(Drill::kRfkBurnMs));
    }

    // ---- row 2: the Belch kept off live slicks ---------------------------------------------------------------------

    void TestRow2()
    {
        std::vector<Timed> const c = Cycle(1);
        std::vector<Timed> const belches = WithTag(c, Drill::kRfkTagRgBelch, "cone");
        CHECK(belches.size() == 5u);
        std::uint32_t last = 0;
        for (Timed const& b : belches)
        {
            CHECK(Is(b.line, "to", "member") && Is(b.line, "drop", "avoid,clear") && Is(b.line, "judge", "clear"));
            CHECK(SizeOf(b.line) == Drill::kRfkBelchYd && Num(b.line, "angle") == Drill::kRfkBelchAngleDeg);
            // The tank too (any member): tankpct= as pct=.
            CHECK(Num(b.line, "tankpct") == Num(b.line, "pct"));
            CHECK(b.at == 6000u || b.at == last + 12000u);
            last = b.at;
        }
        // The slicks are live for every Belch, none on the owner (the Belch's apex).
        std::vector<Timed> const slicks = WithTag(c, Drill::kRfkTagRgBelchSlick);
        CHECK(slicks.size() == 5u);
        for (Timed const& s : slicks)
        {
            CHECK(Is(s.line, "pct", "0"));
            if (std::optional<std::pair<float, float>> const sh = ShiftOf(s.line))
            {
                CHECK(std::hypot(sh->first, sh->second) > Drill::kRfkSlickYd + 5.f);
                CHECK(s.at == 0u && EndOf(s) >= belches.back().at + 2000u);
            }
            else
                CHECK(Is(s.line, "at", "member") && EndOf(s) >= belches.back().at + 2000u);
        }
    }

    // ---- row 3: Jargba's bodies ------------------------------------------------------------------------------------

    void TestRow3()
    {
        std::vector<Timed> const c = Cycle(2);
        std::vector<std::pair<Timed, Drill::CloneStep>> bodies;
        for (Timed const& s : WithShape(c, "clone"))
        {
            std::optional<Drill::CloneStep> const cl = Clone(s.line);
            CHECK(cl.has_value());
            if (!cl)
                continue;
            CHECK(cl->entry == Ids::NPC_DRILL_CASTER && cl->look == Drill::kRfkCloneLook && !cl->kill);
            CHECK(cl->ledgerTag == Drill::kRfkTagJbDpsOnBody && cl->looseTag == Drill::kRfkTagJbLoose);
            CHECK(cl->pick == Drill::PickRule::Fresh && !cl->same);
            bodies.emplace_back(s, *cl);
        }
        CHECK(bodies.size() == 3u);
        // How many bodies stand at `t`.
        auto alive = [&bodies](std::uint32_t t) {
            std::uint32_t n = 0;
            for (auto const& [s, cl] : bodies)
                n += t >= s.at && t < s.at + cl.ms ? 1u : 0u;
            return n;
        };
        // Two at once from 12 to 28 s (the tank holds both).
        CHECK(alive(20000) == 2u && alive(5000) == 1u && alive(38000) == 0u && alive(45000) == 1u);
        // Each body's kit lands while it stands; twin:1 (the older) only while two do.
        for (Timed const& s : c)
        {
            std::optional<std::string_view> const a = Drill::Value(s.line, "anchor");
            if (!a)
                continue;
            CHECK(*a == "twin" || *a == "twin:1");
            CHECK(alive(s.at) >= 1u && alive(s.at + static_cast<std::uint32_t>(WarnMs(s.line))) >= 1u);
            if (*a == "twin:1")
                CHECK(alive(s.at) == 2u && alive(s.at + static_cast<std::uint32_t>(WarnMs(s.line))) == 2u);
            CHECK(SizeOf(s.line) == Drill::kRfkBodyKitYd);
        }
        // Mending: the newest body casts (by=twin), kicked; never while no body stands.
        std::vector<Timed> const mendings = WithTag(c, Drill::kRfkTagJbMending, "cast");
        CHECK(mendings.size() == 3u);
        for (Timed const& m : mendings)
        {
            std::optional<Drill::CastStep> const cs = Cast(m.line);
            CHECK(cs && cs->byTwin && cs->kick && !cs->twin && !cs->flip);
            CHECK(alive(m.at) >= 1u && alive(m.at + static_cast<std::uint32_t>(WarnMs(m.line))) >= 1u);
        }
        // Reclaim: the fallen body's owner (pick=same) holds a 6 s owner-only Soak where it fell (at=prev), just
        // after each body ends.
        std::vector<Timed> const reclaims = WithTag(c, Drill::kRfkTagJbReclaim, "soak");
        CHECK(reclaims.size() == bodies.size());
        for (std::size_t i = 0; i < reclaims.size() && i < bodies.size(); ++i)
        {
            Timed const& r = reclaims[i];
            CHECK(Is(r.line, "at", "prev") && Is(r.line, "only", "member") && Is(r.line, "pick", "same"));
            CHECK(WarnMs(r.line) == static_cast<float>(Drill::kRfkReclaimMs));
            bool after = false;
            for (auto const& [s, cl] : bodies)
                after = after || (r.at > s.at + cl.ms && r.at <= s.at + cl.ms + 1000u);
            CHECK(after);
        }
    }

    // ---- row 4: Aggem's carriers -----------------------------------------------------------------------------------

    void TestRow4()
    {
        std::vector<Timed> const c = Cycle(3);
        std::vector<Timed> const lanes = WithTag(c, Drill::kRfkTagAgLane, "line");
        std::vector<Timed> const stacks = WithTag(c, Drill::kRfkTagAgOnBoar, "stack");
        CHECK(lanes.size() == 6u && stacks.size() == lanes.size());
        for (std::size_t i = 0; i < lanes.size() && i < stacks.size(); ++i)
        {
            CHECK(Num(lanes[i].line, "width") == Drill::kRfkLaneWidthYd && WarnMs(lanes[i].line) == Drill::kRfkLaneMs);
            CHECK(Is(lanes[i].line, "to", "member") && Is(lanes[i].line, "reach", "1"));
            // The carriers on the dazed boar where the lane ended.
            CHECK(stacks[i].at == lanes[i].at + Drill::kRfkLaneMs && Is(stacks[i].line, "at", "last"));
            CHECK(Is(stacks[i].line, "aura", "205009:1") && WarnMs(stacks[i].line) == Drill::kRfkDazeMs);
            CHECK(SizeOf(stacks[i].line) == Drill::kRfkThornsYd);
        }
        // Thorns: a self-keyed 5 yd Spread on the carriers, one then two (the tank among them).
        std::vector<Timed> const thorns = WithTag(c, Drill::kRfkTagAgThorns, "spread");
        CHECK(thorns.size() == 2u);
        for (Timed const& t : thorns)
            CHECK(Is(t.line, "self", "205009:1") && SizeOf(t.line) == Drill::kRfkThornsYd);
        std::uint32_t tankMarks = 0;
        for (Timed const& m : WithShape(c, "marker"))
            tankMarks += Is(m.line, "pick", "tank") ? 1u : 0u;
        CHECK(tankMarks == 1u);
    }

    // ---- row 5: Ramtusk's holder -----------------------------------------------------------------------------------

    void TestRow5()
    {
        std::vector<Timed> const c = Cycle(4);
        std::vector<Timed> const casts = WithTag(c, Drill::kRfkTagRtReclaim, "cast");
        std::vector<Timed> const charges = WithTag(c, Drill::kRfkTagRtCharge, "line");
        std::vector<Timed> const retakes = WithTag(c, Drill::kRfkTagRtRetake, "soak");
        CHECK(casts.size() == 3u && charges.size() == 3u && retakes.size() == 3u);
        for (std::size_t i = 0; i < casts.size() && i < charges.size() && i < retakes.size(); ++i)
        {
            std::optional<Drill::CastStep> const cs = Cast(casts[i].line);
            // The deadline cast is a bar that must land (no kick) and its charge follows it at the holder.
            CHECK(cs && cs->spell == Ids::SPELL_DRILL_CAST_NO_KICK && cs->noKick && !cs->flip);
            CHECK(charges[i].at == casts[i].at + Drill::kRfkReclaimCastMs);
            CHECK(Is(charges[i].line, "pick", "marked") && Is(charges[i].line, "reach", "1"));
            // The banner retaken by a held Soak that Marks its taker.
            CHECK(retakes[i].at > charges[i].at + 1000u && Is(retakes[i].line, "mark", "1"));
            CHECK(Is(retakes[i].line, "need", "1") && Is(retakes[i].line, "at", "target"));
        }
        for (Timed const& h : WithTag(c, Drill::kRfkTagRtCatch, "hunt"))
            CHECK(Is(h.line, "pick", "marked") && Num(h.line, "speed") < 1.f);
        CHECK(WithTag(c, Drill::kRfkTagRtSpear).size() == 6u && WithTag(c, Drill::kRfkTagRtClap).size() == 3u);
        for (Timed const& s : WithTag(c, Drill::kRfkTagRtSpear))
            CHECK(Is(s.line, "pick", "marked") && Is(s.line, "at", "member"));
    }

    // ---- row 6: Halmgar's totems -----------------------------------------------------------------------------------

    void TestRow6()
    {
        std::vector<Timed> const c = Cycle(5);
        std::vector<Timed> const slows = WithShape(c, "afflict");
        std::vector<Timed> const totems = WithShape(c, "clone");
        std::vector<Timed> const slams = WithTag(c, Drill::kRfkTagHgSlam, "circle");
        CHECK(slows.size() == 5u && totems.size() == 5u && slams.size() == 5u);
        for (std::size_t i = 0; i < slows.size() && i < totems.size() && i < slams.size(); ++i)
        {
            std::optional<Drill::AfflictStep> const af = Drill::ParseAfflict(Drill::StripPlanKeys(slows[i].line));
            CHECK(af && af->spell == Drill::kRfkEarthbindSpell);
            std::optional<Drill::CloneStep> const t = Clone(totems[i].line);
            CHECK(t && t->kill > 0u && t->health == Drill::kRfkTotemHp && t->same && t->apart == 0.f && !t->look);
            CHECK(t && t->entry == Ids::NPC_DRILL_ADD && t->ledgerTag == Drill::kRfkTagHgTotem);
            // The totem stands through its slam: the slam lands on its member when the totem goes.
            CHECK(totems[i].at == slows[i].at && slams[i].at == slows[i].at);
            CHECK(Is(slams[i].line, "pick", "same") && SizeOf(slams[i].line) == Drill::kRfkSlamYd);
            CHECK(WarnMs(slams[i].line) == static_cast<float>(Drill::kRfkSlamWindUpMs));
            CHECK(t && t->ms >= Drill::kRfkSlamWindUpMs);
        }
        // Heroic's two totems: the last pair 2 s apart.
        if (slows.size() == 5u)
            CHECK(slows[4].at - slows[3].at == 2000u);
    }

    // ---- row 7: Agathelos -------------------------------------------------------------------------------------------

    void TestRow7()
    {
        std::vector<Timed> const c = Cycle(6);
        for (std::uint32_t const tag : { Drill::kRfkTagAtGore, Drill::kRfkTagAtGoreH })
        {
            std::vector<Timed> const gores = WithTag(c, tag, "soak");
            CHECK(gores.size() == 2u);
            for (Timed const& g : gores)
            {
                CHECK(SizeOf(g.line) == Drill::kRfkGoreYd && Num(g.line, "away") == Drill::kRfkGoreAwayYd);
                CHECK(Is(g.line, "need", "1") && Is(g.line, "mark", "1"));
                CHECK(Num(g.line, "health") == static_cast<float>(Drill::kRfkGoreHealthBandPct));
                // Normal: the unmarked only; heroic: the fewest Marked first.
                CHECK(tag == Drill::kRfkTagAtGore ? Is(g.line, "aura", "205009:0:0") && !Drill::Value(g.line, "order")
                    : Is(g.line, "order", "205009:asc") && !Drill::Value(g.line, "aura"));
            }
        }
        for (std::uint32_t const tag : { Drill::kRfkTagAtSweep, Drill::kRfkTagAtSweepH })
            for (Timed const& s : WithTag(c, tag, "soak"))
                CHECK(Is(s.line, "need", "2") && Is(s.line, "holdfacing", "1") && Is(s.line, "along", "target"));
    }

    // ---- row 8: the Blind Hunter -----------------------------------------------------------------------------------

    void TestRow8()
    {
        std::vector<Timed> const c = Cycle(7);
        std::vector<Timed> const screeches = WithTag(c, Drill::kRfkTagBhScreech, "cast");
        std::vector<Timed> const holds = WithTag(c, Drill::kRfkTagBhHold, "holdstill");
        CHECK(screeches.size() == 5u && holds.size() == screeches.size());
        for (std::size_t i = 0; i < screeches.size() && i < holds.size(); ++i)
        {
            std::optional<Drill::CastStep> const cs = Cast(screeches[i].line);
            CHECK(cs && cs->noKick && cs->spell == Ids::SPELL_DRILL_CAST_NO_KICK);
            CHECK(holds[i].at == screeches[i].at && Is(holds[i].line, "strict", "1"));
            CHECK(WarnMs(holds[i].line) == static_cast<float>(Drill::kRfkScreechMs) && SizeOf(holds[i].line) == 2.f);
            if (i > 0)
            {
                std::uint32_t const gap = screeches[i].at - screeches[i - 1].at;
                CHECK(gap >= 8000u && gap <= 14000u);
            }
        }
    }

    // ---- row 9: Charlga's pools ------------------------------------------------------------------------------------

    void TestRow9()
    {
        std::vector<Timed> const c = Cycle(8);
        std::vector<Timed> const pools = WithTag(c, Drill::kRfkTagChPool, "soak");
        std::vector<Timed> const walks = WithShape(c, "walk");
        CHECK(pools.size() == 3u && walks.size() == 6u);
        for (Timed const& p : pools)
        {
            CHECK(Is(p.line, "order", "205009:asc") && Is(p.line, "need", "1") && Is(p.line, "mark", "1"));
            CHECK(Num(p.line, "persist") == static_cast<float>(Drill::kRfkPoolDrinkMs));
            std::optional<std::pair<float, float>> const sh = ShiftOf(p.line);
            CHECK(sh && std::fabs(std::hypot(sh->first, sh->second) - Drill::kRfkPoolAwayYd) < kEps);
            if (!sh)
                continue;
            // She walks out to it (the bearing of its shift) as it rises, then back.
            float const bearing = std::atan2(sh->second, sh->first) * 180.f / Geo::kPi;
            bool out = false;
            bool back = false;
            for (Timed const& w : walks)
            {
                float const off = Num(w.line, "offset", 0.f);
                float const d = std::fmod(std::fabs(off - bearing) + 360.f, 360.f);
                CHECK(SizeOf(w.line) == Drill::kRfkPoolAwayYd
                    && WarnMs(w.line) == static_cast<float>(Drill::kRfkWalkMs));
                out = out || (w.at == p.at && (d < 1.f || d > 359.f));
                back = back || (w.at > p.at && w.at <= p.at + 7000u && std::fabs(d - 180.f) < 1.f);
            }
            CHECK(out && back);
            bool slowed = false;
            for (Timed const& k : WithShape(c, "controls"))
                slowed = slowed || (k.at == p.at && Is(k.line, "kinds", "slow"));
            CHECK(slowed);
        }
        // The human-only pool: nobody here may take it.
        std::vector<Timed> const human = WithTag(c, Drill::kRfkTagChHumanPool, "soak");
        CHECK(human.size() == 1u);
        for (Timed const& h : human)
            CHECK(Is(h.line, "need", "0") && Is(h.line, "keepout", "1"));
        for (Timed const& b : WithTag(c, Drill::kRfkTagChBolt, "cast"))
        {
            std::optional<Drill::CastStep> const cs = Cast(b.line);
            CHECK(cs && cs->kick && !cs->noKick);
        }
    }

    // ---- row 10: the stains ----------------------------------------------------------------------------------------

    void TestRow10()
    {
        std::vector<Timed> const c = Cycle(9);
        std::vector<Timed> const stains = WithTag(c, Drill::kRfkTagChStain, "circle");
        CHECK(stains.size() == 3u * Drill::kRfkMaxStains);
        std::set<std::pair<int, int>> spots;
        for (Timed const& s : stains)
        {
            std::optional<std::pair<float, float>> const sh = ShiftOf(s.line);
            CHECK(sh.has_value());
            if (!sh)
                continue;
            float const r = std::hypot(sh->first, sh->second);
            CHECK(std::fabs(r - 12.f) < 0.1f || std::fabs(r - 22.f) < 0.1f);
            // 1 yd wider each 10 s, from 3 yd.
            CHECK(SizeOf(s.line) == Drill::kRfkStainYd + static_cast<float>(s.at / 10000u));
            spots.emplace(static_cast<int>(std::lround(sh->first * 10.f)), static_cast<int>(std::lround(sh->second
                * 10.f)));
        }
        CHECK(spots.size() == Drill::kRfkMaxStains);
        // Stir the Blood on each stain, twice.
        std::vector<Timed> const stirs = WithTag(c, Drill::kRfkTagChStir, "circle");
        CHECK(stirs.size() == 2u * Drill::kRfkMaxStains);
        for (Timed const& s : stirs)
        {
            std::optional<std::pair<float, float>> const sh = ShiftOf(s.line);
            CHECK(sh && spots.count({ static_cast<int>(std::lround(sh->first * 10.f)),
                static_cast<int>(std::lround(sh->second * 10.f)) }));
            CHECK(SizeOf(s.line) == Drill::kRfkStirYd);
        }
        std::vector<Timed> const purity = WithTag(c, Drill::kRfkTagChPurityH, "spread");
        CHECK(purity.size() == 1u);
        for (Timed const& p : purity)
            CHECK(Is(p.line, "self", "205009:1"));
    }

    // ---- row 11: Our New Allies (reported) -------------------------------------------------------------------------

    void TestRow11()
    {
        std::vector<Timed> const c = Cycle(9);
        std::vector<Timed> const partners = WithShape(c, "partner");
        CHECK(partners.size() == 1u);
        for (Timed const& p : partners)
        {
            std::optional<Drill::PartnerStep> const ps = Drill::ParsePartner(Drill::StripPlanKeys(p.line));
            CHECK(ps.has_value() && Is(p.line, "who", "tank"));
            CHECK(p.at >= 30000u && Tag(p.line) == Drill::kRfkTagHmAbom);
        }
        for (Timed const& cl : WithTag(c, Drill::kRfkTagHmCloud))
            CHECK(Is(cl.line, "anchor", "twin") && cl.at >= 30000u);
        CHECK(WithTag(c, Drill::kRfkTagHmWalker, "crawl").size() == 4u);
    }

    // ---- the drill-only step `clone` --------------------------------------------------------------------------------

    void TestParseClone()
    {
        std::optional<Drill::CloneStep> const body = Drill::ParseClone("clone 300404 26000 pick=fresh look=45204 "
            "loose=771 tag=770");
        CHECK(body && body->entry == 300404u && body->ms == 26000u && body->pick == Drill::PickRule::Fresh);
        CHECK(body && body->look == 45204u && body->looseTag == 771u && body->ledgerTag == 770u && !body->kill);
        CHECK(body && body->graceMs == 3000u && body->tickMs == 1000u && std::fabs(body->apart - 3.f) < kEps);
        std::optional<Drill::CloneStep> const totem = Drill::ParseClone("clone 300405 4000 pick=same apart=0 hp=4000 "
            "kill=5 tag=801");
        CHECK(totem && totem->same && totem->kill == 5u && totem->health == 4000u && totem->apart == 0.f);
        // Kill mode below the grace is fine (no body judge); the defaults otherwise.
        CHECK(Drill::ParseClone("clone 300405 2000 hp=100 kill=1 tag=9").has_value());
        CHECK(Drill::ParseClone("clone 300404 4000 pick=tank tag=9").has_value());
        CHECK(Drill::ParseClone("clone 300404 4000 pick=nontank grace=1000 tick=250 tag=9").has_value());
        // Refused: no tag, no entry, too short, too far, an unknown key or pick, grace past the end, a fast tick,
        // loose= on its own tag, a kill without health or with a body's keys, a priority past the cap.
        for (std::string_view const bad : { "clone 300404 26000", "clone 0 26000 tag=1", "clone 300404 1999 tag=1",
            "clone 300404 4000 apart=11 tag=1", "clone 300404 4000 foo=1 tag=1", "clone 300404 4000 pick=marked tag=1",
            "clone 300404 4000 grace=4000 tag=1", "clone 300404 4000 tick=100 tag=1", "clone 300404 4000 loose=1 tag=1",
            "clone 300405 4000 kill=5 tag=1", "clone 300405 4000 hp=100 kill=5 look=45204 tag=1",
            "clone 300405 4000 hp=100 kill=5 loose=2 tag=1", "clone 300405 4000 hp=100 kill=11 tag=1",
            "clone 300404 4000 look=0 tag=1", "clone 300404 tag=1", "circle 300404 4000 tag=1" })
        {
            CHECK(!Drill::ParseClone(bad).has_value());
            if (Drill::ParseClone(bad))
                std::printf("  accepted: %.*s\n", static_cast<int>(bad.size()), bad.data());
        }
        // The clone step is drill-only: no damage.
        CHECK(!Drill::DamageStep("clone 300404 26000 pick=fresh look=45204 loose=771 tag=770"));
    }

    void TestCloneRules()
    {
        CHECK(!Drill::CloneJudged(2999, 3000) && Drill::CloneJudged(3000, 3000) && Drill::CloneJudged(9000, 3000));
        CHECK(Drill::CloneDpsOnBody(true, true) && !Drill::CloneDpsOnBody(false, true)
            && !Drill::CloneDpsOnBody(true, false));
        CHECK(Drill::CloneLoose(true, false) && !Drill::CloneLoose(true, true) && !Drill::CloneLoose(false, false));
        CHECK(Drill::CloneTotemFails(true, true) && !Drill::CloneTotemFails(true, false)
            && !Drill::CloneTotemFails(false, true));
    }

    // ---- cast by=twin and flip=1 -----------------------------------------------------------------------------------

    void TestCastKeys()
    {
        std::optional<Drill::CastStep> const byTwin = Drill::ParseCast("cast 205011 2500 kick=1 by=twin tag=774");
        CHECK(byTwin && byTwin->byTwin && byTwin->kick && !byTwin->twin && !byTwin->flip);
        std::optional<Drill::CastStep> const flipHold = Drill::ParseCast("cast 205012 3000 nokick=1 flip=1 tag=752");
        CHECK(flipHold && flipHold->flip && flipHold->noKick && !flipHold->byTwin);
        std::optional<Drill::CastStep> const flipKick = Drill::ParseCast("cast 205012 3000 kick=1 flip=1 tag=753");
        CHECK(flipKick && flipKick->flip && flipKick->kick);
        CHECK(Drill::ParseCast("cast 205012 3000 kick=1 flip=0 tag=753").has_value());
        // by= only names a twin, never with twin=1; flip=1 needs a direction.
        for (std::string_view const bad : { "cast 205011 2500 kick=1 by=owner tag=1",
            "cast 205011 2500 kick=1 twin=1 by=twin tag=1", "cast 205012 3000 flip=1 tag=1",
            "cast 205012 3000 kick=1 flip=2 tag=1" })
            CHECK(!Drill::ParseCast(bad).has_value());
        CHECK(Drill::FlipPriority(true) == 1u && Drill::FlipPriority(false) == 0u);
    }

    // ---- the Belch's cone sampler ----------------------------------------------------------------------------------

    void TestConeSamples()
    {
        Geo::Vec3 const apex{ 10.f, -4.f, 2.f };
        for (float const facing : { 0.f, 1.1f, -2.6f })
        {
            std::vector<Geo::Vec3> const pts = Drill::ConeSamples(apex, facing, 60.f, 20.f, 0.5f);
            // The apex, then 13 rays (every 5 degrees, both edges) of 40 points each.
            CHECK(pts.size() == 1u + 13u * 40u);
            if (pts.empty())
                continue;
            CHECK(std::fabs(pts[0].x - apex.x) < kEps && std::fabs(pts[0].y - apex.y) < kEps);
            Shape const cone = Shape::Cone(60.f + 0.1f, 20.f + 0.01f);
            Geo::Pose const pose{ apex.x, apex.y, apex.z, facing };
            for (Geo::Vec3 const& p : pts)
            {
                CHECK(Geo::Contains(cone, pose, p));
                CHECK(std::fabs(p.z - apex.z) < kEps);
            }
            // The far edge points sit on the 20 yd arc, 30 degrees off the facing each way.
            Geo::Vec3 const left = Drill::Shifted(apex, facing + 30.f * Geo::kPi / 180.f, 20.f, 0.f);
            bool hit = false;
            for (Geo::Vec3 const& p : pts)
                hit = hit || Dist(p, left) < 0.05f;
            CHECK(hit);
        }
        CHECK(Drill::ConeSamples(apex, 0.f, 0.f, 20.f, 0.5f).empty());
        CHECK(Drill::ConeSamples(apex, 0.f, 60.f, 0.f, 0.5f).empty());
        CHECK(Drill::ConeSamples(apex, 0.f, 60.f, 20.f, 0.f).empty());
        // A slick 2 yd off the far edge is missed, one on the center line is crossed.
        std::vector<Geo::Vec3> const pts = Drill::ConeSamples({ 0.f, 0.f, 0.f }, 0.f, 60.f, 20.f, 0.5f);
        Shape const slick = Shape::Circle(Drill::kRfkSlickYd);
        auto crosses = [&](Geo::Vec3 const& c) {
            Geo::Pose const at{ c.x, c.y, c.z, 0.f };
            return std::any_of(pts.begin(), pts.end(),
                [&](Geo::Vec3 const& p) { return Geo::Contains(slick, at, p); });
        };
        CHECK(crosses({ 15.f, 0.f, 0.f }));
        CHECK(!crosses({ 27.f, 0.f, 0.f }));
        CHECK(!crosses(Drill::Shifted({ 0.f, 0.f, 0.f }, 75.f * Geo::kPi / 180.f, 12.f, 0.f)));
    }

    // ---- row 5's Pass: the program drill and its preset ------------------------------------------------------------

    void TestBanner()
    {
        Drill::ProgramDef const* pd = Drill::FindProgramDrill("razorfen-kraul-banner");
        CHECK(pd && !pd->listed);
        std::string err;
        std::optional<Drill::Program> const p = Drill::ParseProgram("razorfen-kraul-banner", err);
        CHECK(p.has_value());
        if (p)
        {
            bool marked = false;
            bool cast = false;
            for (Drill::ProgramEntry const& e : p->entries)
            {
                marked = marked || (e.kind == Drill::EntryKind::Debuff && e.spellId == Ids::SPELL_MARKED_DRILL
                    && e.count == 1);
                cast = cast || (e.kind == Drill::EntryKind::Cast && e.spellId == Ids::SPELL_DRILL_CAST_NO_KICK
                    && e.everyMs == 12000);
            }
            CHECK(marked && cast);
            // 48 s plus the program gap (the sweep's cycle_ms 52000).
            CHECK(p->loopMs == 52000u);
        }
        Desc::Preset const* preset = Desc::FindPreset("razorfen-kraul-banner");
        CHECK(preset != nullptr);
        if (!preset)
            return;
        Descriptor const d = preset->build();
        CHECK(d.passes.size() == 1u);
        if (d.passes.empty())
            return;
        PassEntry const& e = d.passes[0];
        CHECK(e.holderAura == Ids::SPELL_MARKED_DRILL && e.how == PassEntry::Throw::MoveAura);
        CHECK(e.afterAura == Ids::SPELL_DRILL_TAUNT_SWAP && e.afterMs == std::chrono::milliseconds(60000));
        CHECK(e.rankAura == Ids::SPELL_DRILL_TAUNT_SWAP && e.rankFewest);
        CHECK(e.triggers.size() == 1u && e.readyCatchers == 1);
        if (!e.triggers.empty())
            CHECK(e.triggers[0].kind == PassTrigger::Kind::Casting && e.triggers[0].id == Ids::SPELL_DRILL_CAST_NO_KICK
                && e.triggers[0].entry == 0u);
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
    TestRow9();
    TestRow10();
    TestRow11();
    TestParseClone();
    TestCloneRules();
    TestCastKeys();
    TestConeSamples();
    TestBanner();
    return Report("razorfen_kraul_drill_test");
}
