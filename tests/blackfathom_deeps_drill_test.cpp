// Standalone tests for the Blackfathom Deeps drills (Blackfathom Deeps build §3.9 rows 1-11, WP G1):
// `blackfathom-deeps-shapes` in src/MechanicDrill.h (one 60 s cycle a row, rows 2-11: the tag blocks, the bar arrays,
// each row's timeline and geometry), `blackfathom-deeps-rocks` (row 1 on Baron's rocks: every shape on its rock, the
// rocks of BM-B1's MechanicLinks.h table), the line light (`lights 0 <ms> width=`, its swept floor and its parse),
// linefront gaps=2 (the second gap's placement), Sarevess's Forked Lightning load (F35) and the program drill
// `blackfathom-deeps-static` with its preset (row 7's hold, BM-B1's BotCondition). Every step's parse through the live
// `.mech test` parser is drill_parse_test's and the generic checks (start order, every step over inside its cycle) are
// drill_test's.
// Build: tests/run.sh (or the same g++ line by hand).

#include "check.h"
#include "BossMechanicsIds.h"
#include "MechanicDescriptorPresets.h"
#include "MechanicDrill.h"
#include "MechanicDrillPlan.h"
#include "MechanicFront.h"
#include "MechanicGeometry.h"
#include "MechanicLinks.h"
#include "MechanicMath.h"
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

    Drill::Def const& Named(char const* name)
    {
        Drill::Def const* d = Drill::Find(name);
        CHECK(d != nullptr);
        return *d;
    }

    Drill::Def const& Shapes()
    {
        return Named("blackfathom-deeps-shapes");
    }

    // The cycle a step runs in (its `cycle=<k>/kBfdCycles`); kBfdNoCycle when it has none or another divisor.
    std::uint32_t CycleOfStep(std::string_view line)
    {
        std::optional<std::string_view> const c = Drill::Value(line, "cycle");
        if (!c)
            return Drill::kBfdNoCycle;
        std::size_t const slash = c->find('/');
        if (slash == std::string_view::npos)
            return Drill::kBfdNoCycle;
        std::optional<std::uint32_t> const k = Drill::DigitsNumber(c->substr(0, slash));
        std::optional<std::uint32_t> const m = Drill::DigitsNumber(c->substr(slash + 1));
        return k && m && *m == Drill::kBfdCycles && *k < *m ? *k : Drill::kBfdNoCycle;
    }

    struct Timed
    {
        std::uint32_t at;
        std::string_view line;
    };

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

    Drill::BfdRowBlock const* BlockOfTag(std::uint32_t tag)
    {
        for (Drill::BfdRowBlock const& b : Drill::kBfdRowBlocks)
            if (tag >= b.firstTag && tag <= b.lastTag)
                return &b;
        return nullptr;
    }

    float Dist(Geo::Vec3 const& a, Geo::Vec3 const& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    // A fixed line's two ends in the run frame (the stand-in at the origin, the run facing 0): shift= in the frame
    // turned by offset=, then `size` yd along it.
    std::pair<Geo::Vec3, Geo::Vec3> LineEnds(std::string_view line)
    {
        float const facing = Geo::DegToRad(Num(line, "offset", 0.f));
        std::optional<std::pair<float, float>> const s = PairOf(line, "shift");
        Geo::Vec3 const from = Drill::Shifted({ 0.f, 0.f, 0.f }, facing, s ? s->first : 0.f, s ? s->second : 0.f);
        return { from, Drill::Shifted(from, facing, SizeOf(line), 0.f) };
    }

    // The rod a point sits on (index into kBfdRods); -1: none within 0.15 yd.
    int RodAt(Geo::Vec3 const& p)
    {
        for (std::size_t i = 0; i < std::size(Drill::kBfdRods); ++i)
            if (Dist(p, { Drill::kBfdRods[i].ahead, Drill::kBfdRods[i].left, 0.f }) <= 0.15f)
                return static_cast<int>(i);
        return -1;
    }

    // ---- the tag block and the bars --------------------------------------------------------------------------------

    void TestTags()
    {
        CHECK(Drill::kBfdFirstTag == 900u && Drill::kBfdLastTag == 1049u);
        CHECK(Drill::kBfdFirstTag > Drill::kRfkLastTag);
        // The lights' floors post on LightsFloorTag: 921 and 928.
        CHECK(Drill::LightsFloorTag(Drill::kBfdTagGhSpout) == Drill::kBfdTagGhSpoutFloor);
        CHECK(Drill::LightsFloorTag(Drill::kBfdTagGhSpoutH) == Drill::kBfdTagGhSpoutFloorH);

        std::set<std::uint32_t> const bar = SetOf(Drill::kBfdBarTags);
        std::set<std::uint32_t> const refs = SetOf(Drill::kBfdReferenceTags);
        std::set<std::uint32_t> const group = SetOf(Drill::kBfdGroupTags);
        std::set<std::uint32_t> const reported = SetOf(Drill::kBfdReportedTags);
        CHECK(refs == bar);

        // The tags the shapes drill names (tag= and jobtag=), plus the lights' floor tags: exactly the barred tags,
        // each in one array.
        std::set<std::uint32_t> used{ Drill::kBfdTagGhSpoutFloor, Drill::kBfdTagGhSpoutFloorH };
        for (Drill::Step const& s : Shapes().steps)
        {
            std::uint32_t const cycle = CycleOfStep(s.line);
            CHECK(cycle < Drill::kBfdCycles);
            std::vector<std::uint32_t> tags;
            if (std::uint32_t const t = Tag(s.line))
                tags.push_back(t);
            if (std::optional<std::string_view> const j = Drill::Value(s.line, "jobtag"))
                tags.push_back(Drill::DigitsNumber(*j).value_or(0u));
            for (std::uint32_t const t : tags)
            {
                used.insert(t);
                CHECK(t >= Drill::kBfdFirstTag && t <= Drill::kBfdLastTag);
                // Never the depth part's tags (no drill line draws them).
                CHECK(t < Drill::kBfdDepthFirstTag || t > Drill::kBfdDepthLastTag);
                Drill::BfdRowBlock const* b = BlockOfTag(t);
                CHECK(b != nullptr && b->cycle == cycle);
            }
        }
        for (std::uint32_t t = Drill::kBfdFirstTag; t <= Drill::kBfdLastTag; ++t)
        {
            std::size_t const bars = bar.count(t) + group.count(t) + reported.count(t);
            CHECK(bars == (used.count(t) ? 1u : 0u));
        }
        // The blocks: rows 1-11 in order, contiguous from 900 to 1049; row 1 is the rocks drill's (no cycle), rows
        // 2-11 cycles 0-9.
        std::uint32_t expect = Drill::kBfdFirstTag;
        std::uint32_t row = 1;
        for (Drill::BfdRowBlock const& b : Drill::kBfdRowBlocks)
        {
            CHECK(b.row == row && b.firstTag == expect && b.lastTag >= b.firstTag);
            CHECK(b.cycle == (row == 1 ? Drill::kBfdNoCycle : row - 2));
            expect = b.lastTag + 1;
            ++row;
        }
        CHECK(expect - 1 == Drill::kBfdLastTag && row == 12u);
        // The depth tags are row 9's.
        Drill::BfdRowBlock const* serrakis = BlockOfTag(Drill::kBfdDepthFirstTag);
        CHECK(serrakis && serrakis->row == 9u && BlockOfTag(Drill::kBfdDepthLastTag) == serrakis);

        // Row 1's drill names row 1's block only; every other drill stays out of 900-1049, but the static marks'
        // Lightning Bolt (row 7's 982).
        Drill::Def const& rocks = Named("blackfathom-deeps-rocks");
        Drill::Def const& marks = Named("blackfathom-deeps-static-marks");
        for (Drill::Def const& d : Drill::All())
            for (Drill::Step const& s : d.steps)
            {
                std::uint32_t const t = Tag(s.line);
                if (&d == &rocks)
                    CHECK(BlockOfTag(t) && BlockOfTag(t)->row == 1u);
                else if (&d == &marks)
                    CHECK(t == 0u || t == Drill::kBfdTagLoBolt);
                else if (&d != &Shapes())
                    CHECK(t < Drill::kBfdFirstTag || t > Drill::kBfdLastTag);
            }
    }

    void TestDef()
    {
        Drill::Def const& d = Shapes();
        CHECK(d.cycleMs == Drill::kBfdCycleMs && d.defaultCycles == Drill::kBfdCycles);
        CHECK(!d.ownerAtCreature);
        // Every cycle has steps (one row a cycle).
        for (std::uint32_t c = 0; c < Drill::kBfdCycles; ++c)
            CHECK(!Cycle(c).empty());
        Drill::Def const& rocks = Named("blackfathom-deeps-rocks");
        CHECK(rocks.cycleMs == 60000u && rocks.defaultCycles == 3u);
        Drill::Def const& marks = Named("blackfathom-deeps-static-marks");
        CHECK(marks.cycleMs == 40000u && marks.defaultCycles == 3u);
    }

    // ---- row 1: Baron's rocks --------------------------------------------------------------------------------------

    void TestRow1()
    {
        Links::LinkMap const& rocks = Links::BlackfathomDeepsRocks();
        float const z = -53.128f;   // the rocks' top
        Geo::Vec3 const gm{ Drill::kBfdRocksGmX, Drill::kBfdRocksGmY, z };
        CHECK(Links::IslandOf(rocks, gm) == Links::kBfdRidge);
        auto const at = [&](float ahead, float left)
        {
            Geo::Vec3 const p = Drill::Shifted(gm, Drill::kBfdRocksGmFacing, ahead, left);
            return Geo::Vec3{ p.x, p.y, z };
        };
        CHECK(Links::IslandOf(rocks, at(Drill::kBfdSmallIslandShift.ahead, Drill::kBfdSmallIslandShift.left))
            == Links::kBfdSmallIsland);
        CHECK(Links::IslandOf(rocks, at(Drill::kBfdBigIslandShift.ahead, Drill::kBfdBigIslandShift.left))
            == Links::kBfdBigIsland);
        // The island boxes' nearest point to a centre (2D).
        auto const gap = [&](Geo::Vec3 const& c, std::uint8_t island)
        {
            for (Links::Island const& i : rocks.islands)
                if (i.id == island)
                    return std::hypot(std::clamp(c.x, i.minX, i.maxX) - c.x, std::clamp(c.y, i.minY, i.maxY) - c.y);
            return -1.f;
        };

        Drill::Def const& d = Named("blackfathom-deeps-rocks");
        std::uint32_t swells = 0;
        std::uint32_t stacks = 0;
        for (Drill::Step const& s : d.steps)
        {
            std::string_view const line = s.line;
            CHECK(!Drill::Value(line, "cycle"));
            std::uint32_t const t = Tag(line);
            if (ShapeOf(line) == "afflict" || ShapeOf(line) == "cast")
                continue;
            // Every shape at the GM (at=gm), shifted onto a rock.
            CHECK(Is(line, "at", "gm"));
            std::optional<std::pair<float, float>> const sh = PairOf(line, "shift");
            CHECK(sh.has_value());
            if (!sh)
                continue;
            Geo::Vec3 const c = at(sh->first, sh->second);
            if (t == Drill::kBfdTagBaSwellRidge)
            {
                // The ridge's line: source and end on the ridge, 12 wide inside its box, clear of the small island.
                ++swells;
                CHECK(ShapeOf(line) == "line" && Num(line, "width") == 12.f);
                CHECK(sh->first == Drill::kBfdRidgeSwellSourceAhead && sh->second == Drill::kBfdRidgeSwellSourceLeft);
                Geo::Vec3 const end = at(sh->first + SizeOf(line), sh->second);
                CHECK(Links::IslandOf(rocks, c) == Links::kBfdRidge && Links::IslandOf(rocks, end) == Links::kBfdRidge);
                CHECK(c.y + 6.f < 47.3f && c.y - 6.f > 31.f);
            }
            else if (t == Drill::kBfdTagBaSwellSmall || t == Drill::kBfdTagBaSwellBig)
            {
                // A flooded island's circle covers its rock and never reaches another (the way out stays dry).
                ++swells;
                std::uint8_t const own = t == Drill::kBfdTagBaSwellSmall ? Links::kBfdSmallIsland
                    : Links::kBfdBigIsland;
                CHECK(ShapeOf(line) == "circle" && Links::IslandOf(rocks, c) == own);
                for (std::uint8_t other : { Links::kBfdRidge, Links::kBfdSmallIsland, Links::kBfdBigIsland })
                    if (other != own)
                        CHECK(gap(c, other) > SizeOf(line) + 1.f);
            }
            else if (t == Drill::kBfdTagBaSurge)
            {
                ++stacks;
                CHECK(ShapeOf(line) == "stack" && Links::IslandOf(rocks, c) != Links::kNoIsland);
            }
            else
                CHECK(false);
        }
        CHECK(swells == 3u && stacks == 2u);
        // The slowed member: Earthbind (Frostbolt's slow), never dispelled (lone 20), as the big island floods.
        bool slowed = false;
        for (Drill::Step const& s : d.steps)
            if (ShapeOf(s.line) == "afflict")
            {
                std::optional<Drill::AfflictStep> const a = Drill::ParseAfflict(Drill::StripPlanKeys(s.line));
                CHECK(a && a->spell == 3600u && a->ledgerTag == Drill::kBfdTagBaSlow);
                slowed = a.has_value();
            }
        CHECK(slowed);
        // Every link's approach (the run-up's start) is on its own island (the navmesh check is the report's).
        for (Links::HopLink const& l : rocks.links)
        {
            CHECK(Links::IslandOf(rocks, l.Approach()) == l.from);
            CHECK(Links::IslandOf(rocks, l.landing) == l.to);
        }
    }

    // ---- row 2 and 3: Ghamoo-ra's line light -----------------------------------------------------------------------

    void TestLineLightParse()
    {
        std::optional<Drill::LightsStep> const l = Drill::ParseLights("lights 0 19000 width=4 len=45 speed=22.5 "
            "dir=1 start=180 lit=3000 ahead=1500 step=500 lethal=1 orbit=5:17.8 tag=920");
        CHECK(l.has_value());
        if (l)
        {
            CHECK(l->widthYd == 4.f && l->lengthYd == 45.f && l->degPerSec == 22.5f && l->lethal);
            CHECK(l->orbitInner == 5.f && std::fabs(l->orbitOuter - 17.8f) < 1e-4f);
            CHECK(l->litMs == 3000u && l->aheadMs == 1500u);
        }
        // A cone light stays as it was (no width, no band, not lethal).
        std::optional<Drill::LightsStep> const cone = Drill::ParseLights("lights 30 8000 tag=5");
        CHECK(cone && cone->widthYd == 0.f && !cone->lethal && cone->orbitOuter == 0.f);
        // Refused: a width with an angle, a width out of range, a cone of 0, a bad band or lethal, width with turn=.
        CHECK(!Drill::ParseLights("lights 30 8000 width=4 tag=5"));
        CHECK(!Drill::ParseLights("lights 0 8000 width=13 tag=5"));
        CHECK(!Drill::ParseLights("lights 0 8000 width=0 tag=5"));
        CHECK(!Drill::ParseLights("lights 0 8000 tag=5"));
        CHECK(!Drill::ParseLights("lights 0 8000 width=4 orbit=5 tag=5"));
        CHECK(!Drill::ParseLights("lights 0 8000 width=4 orbit=18:5 tag=5"));
        CHECK(!Drill::ParseLights("lights 0 8000 width=4 orbit=5:61 tag=5"));
        CHECK(!Drill::ParseLights("lights 0 8000 width=4 lethal=2 tag=5"));
        CHECK(!Drill::ParseLights("lights 0 8000 width=4 turn=3000:1000 tag=5"));
        CHECK(Drill::ParseLights("lights 30 8000 lethal=1 orbit=5:17.8 tag=5").has_value());
    }

    void TestLineLightGeometry()
    {
        Geo::Vec3 const apex{ 0.f, 0.f, 0.f };
        // The line: 45 ahead, 4 across, nothing behind the apex.
        CHECK(Drill::InLightLine(apex, 0.f, 45.f, 4.f, { 44.9f, 1.9f, 0.f }));
        CHECK(!Drill::InLightLine(apex, 0.f, 45.f, 4.f, { 45.2f, 0.f, 0.f }));
        CHECK(!Drill::InLightLine(apex, 0.f, 45.f, 4.f, { 10.f, 2.1f, 0.f }));
        CHECK(!Drill::InLightLine(apex, 0.f, 45.f, 4.f, { -0.5f, 0.f, 0.f }));
        CHECK(Drill::InLightLine(apex, Geo::kPi / 2.f, 45.f, 4.f, { 0.f, 20.f, 0.f }));

        // The swept floor covers every point the line passes over in the look ahead (sampled 0.05 yd inside the
        // line's edges, its back edge at the apex excluded: a rounding edge), from either direction and across the
        // wrap.
        float const len = Drill::kBfdSpoutLengthYd;
        float const width = Drill::kBfdSpoutWidthYd;
        for (int dir : { 1, -1 })
            for (float start : { 0.f, 170.f, -175.f })
            {
                Drill::LightsClock clock(Geo::DegToRad(start), Drill::kBfdSpoutDegPerSec, dir, 0);
                Drill::LightSector const swept = clock.Swept(0, 1, 0.f, Drill::kBfdSpoutAheadMs);
                CHECK(std::fabs(swept.angleDeg - Drill::kBfdSpoutDegPerSec * 1.5f) < 1e-3f);
                Drill::LineLightFloor const f = Drill::LineLightFloorOf(swept, len, width);
                CHECK(f.sector && std::fabs(f.sectorYd - std::hypot(len, width / 2.f)) < 1e-4f);
                std::uint32_t misses = 0;
                for (int k = 0; k <= 30; ++k)
                {
                    float const b = Geo::DegToRad(start) + static_cast<float>(dir)
                        * Geo::DegToRad(swept.angleDeg) * static_cast<float>(k) / 30.f;
                    for (float along = 0.25f; along <= len - 0.05f; along += 1.5f)
                        for (float across = -width / 2.f + 0.05f; across <= width / 2.f - 0.05f; across += 0.5f)
                        {
                            Geo::Vec3 const p = Drill::Shifted(apex, b, along, across);
                            if (!Drill::OnLineLightFloor(apex, f, len, width, p))
                                ++misses;
                        }
                }
                CHECK(misses == 0u);
                // ...and it is no wider than the line's sweep: a point 3 yd outside the swept arc is off it.
                float const out = Geo::DegToRad(start) - static_cast<float>(dir) * std::atan2(width / 2.f + 3.f, 20.f);
                CHECK(!Drill::OnLineLightFloor(apex, f, len, width, Drill::Shifted(apex, out, 20.f, 0.f)));
            }
        // A light holding still (the wind-up) is only its line.
        Drill::LightsClock still(0.f, Drill::kBfdSpoutDegPerSec, 1, Drill::kBfdSpoutWindUpMs);
        Drill::LineLightFloor const held = Drill::LineLightFloorOf(still.Swept(0, 1, 0.f, Drill::kBfdSpoutAheadMs),
            len, width);
        CHECK(!held.sector && std::fabs(held.startBearing - held.endBearing) < 1e-5f);
    }

    void TestRow2And3()
    {
        for (std::uint32_t const cycle : { 0u, 1u })
        {
            std::vector<Timed> const steps = Cycle(cycle);
            std::vector<Timed> const lights = WithShape(steps, "lights");
            CHECK(lights.size() == 2u);
            int dirs = 0;
            for (Timed const& s : lights)
            {
                std::optional<Drill::LightsStep> const l = Drill::ParseLights(Drill::StripPlanKeys(s.line));
                CHECK(l.has_value());
                if (!l)
                    continue;
                // D2: 45 by 4, one turn in 16 s after a 3 s wind-up, the floor 1.5 s ahead in the strict orbit band,
                // Lethal; the two Spouts turn opposite ways.
                CHECK(l->widthYd == Drill::kBfdSpoutWidthYd && l->lengthYd == Drill::kBfdSpoutLengthYd);
                CHECK(l->degPerSec == Drill::kBfdSpoutDegPerSec && l->litMs == Drill::kBfdSpoutWindUpMs);
                CHECK(l->aheadMs == Drill::kBfdSpoutAheadMs && l->lethal);
                CHECK(l->orbitInner == Drill::kBfdOrbitInnerYd && l->orbitOuter == Drill::kBfdOrbitOuterYd);
                CHECK(l->ms == Drill::kBfdSpoutWindUpMs + Drill::kBfdSpoutMs);
                CHECK(std::fabs(l->degPerSec * Drill::kBfdSpoutMs / 1000.f - 360.f) < 1e-3f);
                CHECK(l->ledgerTag == (cycle == 0 ? Drill::kBfdTagGhSpout : Drill::kBfdTagGhSpoutH));
                dirs += l->direction;
            }
            CHECK(dirs == 0);
        }
        std::vector<Timed> const c0 = Cycle(0);
        // Shell Spin on him while each Spout turns.
        for (Timed const& s : WithTag(c0, Drill::kBfdTagGhShell))
            CHECK(Is(s.line, "anchor", "target") && SizeOf(s.line) == 5.f && Num(s.line, "persist") >= 16000.f);
        // The heroic Geysers: in the band, at members, in pairs (then threes) 0.5 s apart.
        // (one step a Geyser: a drill step registers once, sm2_drill_test)
        std::vector<Timed> const geysers = WithTag(c0, Drill::kBfdTagGhGeyser);
        CHECK(geysers.size() == 10u);
        for (std::size_t i = 0; i < geysers.size(); ++i)
        {
            CHECK(Is(geysers[i].line, "orbit", "5:17.8") && Is(geysers[i].line, "at", "member"));
            CHECK(!Drill::Value(geysers[i].line, "repeat"));
            if (i > 0 && geysers[i].at - geysers[i - 1].at < 2000u)
                CHECK(geysers[i].at - geysers[i - 1].at == 500u);
        }
        // The orb carried past the 18 yd circle and dropped where it was carried.
        std::vector<Timed> const orb = WithTag(c0, Drill::kBfdTagGhOrb);
        CHECK(orb.size() == 1u && !orb.empty() && Is(orb[0].line, "drop", "edge") && Num(orb[0].line, "room") > 18.f);
        // Row 3 (F28): every carrier drops at the band's edge (room = the band's outer, the band as bounds), and its
        // circle follows the carrier's drop (pick=same) 4 s later.
        std::vector<Timed> const c1 = Cycle(1);
        std::vector<Timed> const carriers = WithTag(c1, Drill::kBfdTagGhOrbH);
        std::vector<Timed> const drops = WithTag(c1, Drill::kBfdTagGhOrbDropH);
        CHECK(carriers.size() == 4u && drops.size() == carriers.size());
        for (std::size_t i = 0; i < std::min(carriers.size(), drops.size()); ++i)
        {
            CHECK(Is(carriers[i].line, "drop", "edge") && Num(carriers[i].line, "room") == Drill::kBfdOrbitOuterYd);
            CHECK(Is(carriers[i].line, "orbit", "5:17.8"));
            CHECK(drops[i].at == carriers[i].at + 4000u && Is(drops[i].line, "pick", "same"));
        }
        // ...while the line turns (each carrier inside a Spout's 16 s turn).
        std::vector<Timed> const lights = WithShape(c1, "lights");
        for (Timed const& c : carriers)
        {
            bool inside = false;
            for (Timed const& l : lights)
                inside = inside || (c.at >= l.at + Drill::kBfdSpoutWindUpMs
                    && c.at + 4000u <= l.at + Drill::kBfdSpoutWindUpMs + Drill::kBfdSpoutMs);
            CHECK(inside);
        }
    }

    // ---- row 4: Sarevess's rods and forked lines (F33, F35) --------------------------------------------------------

    void TestRow4()
    {
        std::vector<Timed> const c2 = Cycle(2);
        std::vector<Timed> const rods = WithTag(c2, Drill::kBfdTagSaRod);
        CHECK(rods.size() == 7u);  // 3 normal, then 4 heroic
        for (Timed const& r : rods)
        {
            std::optional<std::pair<float, float>> const sh = PairOf(r.line, "shift");
            CHECK(sh && RodAt({ sh->first, sh->second, 0.f }) >= 0);
            CHECK(Num(r.line, "pct") == 0.f);
        }
        Geo::Vec3 const boss{ 0.f, 0.f, 0.f };
        // The nearest rod to her is R1 (or its mirror R2, equally near): the normal cast starts there.
        CHECK(std::fabs(Dist(boss, { -4.f, 10.f, 0.f }) - Dist(boss, { -4.f, -10.f, 0.f })) < 1e-4f);
        for (Drill::BfdRod const& r : Drill::kBfdRods)
            CHECK(Dist(boss, { r.ahead, r.left, 0.f }) >= Dist(boss, { -4.f, 10.f, 0.f }) - 1e-4f);

        // Each forked line joins her or a rod to a rod; normal: her to R1 and R1 to each other live rod; heroic: every
        // pair of the four, plus her to R1.
        for (std::uint32_t const tag : { Drill::kBfdTagSaFork, Drill::kBfdTagSaForkH })
        {
            std::vector<Timed> const lines = WithTag(c2, tag);
            bool const heroic = tag == Drill::kBfdTagSaForkH;
            std::uint32_t const rodsLive = heroic ? 4u : 3u;
            CHECK(lines.size() == Drill::BfdForkLines(rodsLive, 0, heroic));
            std::set<std::pair<int, int>> pairs;
            for (Timed const& l : lines)
            {
                CHECK(Num(l.line, "width") == Drill::kBfdForkWidthYd);
                auto const [from, to] = LineEnds(l.line);
                int const a = Dist(from, boss) < 0.15f ? -1 : RodAt(from);
                int const b = RodAt(to);
                CHECK(b >= 0 && (a == -1 || a >= 0) && a != b);
                CHECK(a != -2);
                pairs.insert({ std::min(a, b), std::max(a, b) });
                // Struck 1 s after the rods land, inside their 10 s.
                bool landed = false;
                for (Timed const& r : rods)
                    landed = landed || (l.at == r.at + 1000u);
                CHECK(landed);
                // F35: one marker piece a layer (a 3 yd line up to 192 yd).
                Shape line;
                line.type = ShapeType::Line;
                line.length = SizeOf(l.line);
                line.width = Drill::kBfdForkWidthYd;
                CHECK(DefaultLineSteps(line).size() == 1u);
            }
            CHECK(pairs.size() == lines.size());
            CHECK(pairs.count({ -1, 0 }) == 1u);
            if (!heroic)
                CHECK(pairs.count({ 0, 1 }) && pairs.count({ 0, 2 }));
        }
        // The heroic tornado links: live length, the tornado's stand-in spared, aimed at a moving member.
        std::vector<Timed> const links = WithTag(c2, Drill::kBfdTagSaLink);
        CHECK(links.size() == 2u);
        for (Timed const& l : links)
            CHECK(Is(l.line, "livelen", "1") && Is(l.line, "to", "member") && Is(l.line, "exempt", "target"));
        CHECK(WithTag(c2, Drill::kBfdTagSaTornado).size() == 2u);

        // F35, the load per cast (HANDOFF §3.6): normal one line a rod; heroic every pair plus her to the nearest,
        // tornadoes counted as rods. Two tornadoes at the first cast, one more every second cast.
        CHECK(Drill::BfdForkLines(0, 0, true) == 0u);
        CHECK(Drill::BfdForkLines(3, 0, false) == 3u && Drill::BfdForkLines(4, 0, true) == 7u);
        CHECK(Drill::BfdTornadoesAt(0) == 2u && Drill::BfdTornadoesAt(1) == 2u && Drill::BfdTornadoesAt(2) == 3u);
        CHECK(Drill::BfdForkLines(4, Drill::BfdTornadoesAt(0), true) == 16u);
        CHECK(Drill::BfdForkLines(4, Drill::BfdTornadoesAt(4), true) == 29u);
        CHECK(Drill::BfdForkLines(12, 0, true) == 67u);
        // One registry mechanic a line: even 12 nodes stay well under the map's 256 (BossMechanics.MaxActivePerMap),
        // with room for the group's other shapes; two marker objects a line (outline and fill).
        CHECK(Drill::BfdForkLines(12, 0, true) * 2u < 256u);
    }

    // ---- row 5: Gelihast's March, two gaps (F41) -------------------------------------------------------------------

    void TestRow5()
    {
        std::vector<Timed> const c3 = Cycle(3);
        std::vector<Timed> const fronts = WithShape(c3, "linefront");
        CHECK(fronts.size() == 6u);
        for (Timed const& f : fronts)
        {
            CHECK(Is(f.line, "gaps", "2") && Num(f.line, "gap") == Drill::kBfdMarchGapYd);
            CHECK(Num(f.line, "solid") >= 6.f && Num(f.line, "width") == Drill::kBfdMarchTravelYd);
            // 57 yd in 8 s.
            CHECK(std::fabs(SizeOf(f.line) / Num(f.line, "speed") - 8.f) < 0.05f);
        }
        // Heroic rows from different walls at once: two, then three.
        for (std::uint32_t const at : { 22000u, 40000u })
        {
            std::set<float> facings;
            for (Timed const& f : fronts)
                if (f.at == at)
                    facings.insert(Num(f.line, "facing", 0.f));
            CHECK(facings.size() == (at == 22000u ? 2u : 3u));
        }
        // The runner's second gap (MechanicCommand.cpp: PlaceGap with the first gap grown by solid=): it always fits
        // on a 57 yd wall and stands solid= or more from the first.
        float const wall = Drill::kBfdMarchTravelYd;
        float const gap = Drill::kBfdMarchGapYd;
        float const solid = 6.f;
        std::uint32_t placed = 0;
        for (int i = 0; i <= 40; ++i)
            for (int j = 0; j <= 40; ++j)
            {
                std::optional<float> const c1 = Front::PlaceGap(wall, gap, {}, static_cast<float>(i) / 40.f);
                CHECK(c1.has_value());
                if (!c1)
                    continue;
                float const keep = gap * 0.5f + solid;
                std::optional<float> const c2 = Front::PlaceGap(wall, gap, { { *c1 - keep, *c1 + keep } },
                    static_cast<float>(j) / 40.f);
                CHECK(c2.has_value());
                if (!c2)
                    continue;
                ++placed;
                CHECK(std::fabs(*c2 - *c1) >= gap + solid - 1e-3f);
                CHECK(std::fabs(*c2) <= wall / 2.f - gap / 2.f + 1e-3f);
            }
        CHECK(placed == 41u * 41u);
    }

    // ---- rows 6-11 -------------------------------------------------------------------------------------------------

    void TestRow6()
    {
        std::vector<Timed> const c4 = Cycle(4);
        // The kill order: the Oracle (8) above the net (7) above the Puffer Carrier (6).
        std::vector<Timed> const oracle = WithTag(c4, Drill::kBfdTagGeOracle);
        std::vector<Timed> const net = WithTag(c4, Drill::kBfdTagGeNet);
        std::vector<Timed> const puffer = WithTag(c4, Drill::kBfdTagGePufferBody);
        CHECK(oracle.size() == 1u && net.size() == 2u && puffer.size() == 1u);
        if (!oracle.empty() && !net.empty() && !puffer.empty())
            CHECK(Num(oracle[0].line, "kill") > Num(net[0].line, "kill")
                && Num(net[0].line, "kill") > Num(puffer[0].line, "kill"));
        // Every net lands on the netted member (pick=same right after the afflict) with two Muckdwellers on it.
        for (Timed const& n : net)
        {
            CHECK(Is(n.line, "pick", "same") && Num(n.line, "apart") == 0.f);
            bool rooted = false;
            for (Timed const& a : WithTag(c4, Drill::kBfdTagGeRoot))
                rooted = rooted || a.at == n.at;
            CHECK(rooted);
            std::uint32_t mucks = 0;
            for (Timed const& m : WithTag(c4, Drill::kBfdTagGeMuck))
                mucks += m.at >= n.at && m.at <= n.at + 500u && Is(m.line, "pick", "same") ? 1u : 0u;
            CHECK(mucks == 2u);
        }
        for (Timed const& m : WithTag(c4, Drill::kBfdTagGeMending))
            CHECK(Is(m.line, "kick", "1") && Is(m.line, "by", "twin"));
    }

    void TestRow7()
    {
        std::vector<Timed> const c5 = Cycle(5);
        CHECK(WithTag(c5, Drill::kBfdTagLoTotem).size() == 1u);
        CHECK(WithTag(c5, Drill::kBfdTagLoOverload).size() == 2u);
        for (Timed const& c : WithTag(c5, Drill::kBfdTagLoBolt))
            CHECK(Is(c.line, "kick", "1") && SizeOf(c.line) == static_cast<float>(Ids::SPELL_DRILL_CAST_MID));
        for (Timed const& c : WithTag(c5, Drill::kBfdTagLoRecast))
            CHECK(Is(c.line, "kick", "1") && SizeOf(c.line) == static_cast<float>(Ids::SPELL_DRILL_CAST_HIGH));
    }

    void TestRow8()
    {
        std::vector<Timed> const c6 = Cycle(6);
        std::vector<Timed> const dreams = WithTag(c6, Drill::kBfdTagKeDream);
        CHECK(dreams.size() == 2u);
        for (Timed const& d : dreams)
            CHECK(Is(d.line, "jobtag", "1001") && Is(d.line, "aura", "219440"));
        // The nightmares are in the dream only (the phase aura and its mask); the awake seat bars every dreamer.
        for (Timed const& n : WithTag(c6, Drill::kBfdTagKeNightmare))
            CHECK(Is(n.line, "aura", "219440:1") && Is(n.line, "phasemask", "2") && Num(n.line, "pct") == 0.f);
        for (Timed const& s : WithTag(c6, Drill::kBfdTagKeTwin))
            CHECK(Is(s.line, "exclude", "219440") && Is(s.line, "role", "nontank") && Is(s.line, "last", "healer"));
        for (Timed const& w : WithTag(c6, Drill::kBfdTagKeWaking))
            CHECK(Is(w.line, "pick", "healer"));
    }

    void TestRow9()
    {
        std::vector<Timed> const c7 = Cycle(7);
        std::vector<Timed> const rushes = WithTag(c7, Drill::kBfdTagSeRush);
        CHECK(rushes.size() == 7u);
        for (std::size_t i = 0; i < rushes.size(); ++i)
        {
            CHECK(SizeOf(rushes[i].line) == 40.f && Num(rushes[i].line, "width") == Drill::kBfdRushWidthYd);
            CHECK(Is(rushes[i].line, "to", "member"));
            // 3 s apart inside a volley.
            if (i > 0 && rushes[i].at - rushes[i - 1].at < 10000u)
                CHECK(rushes[i].at - rushes[i - 1].at == 3000u);
        }
        for (Timed const& t : WithTag(c7, Drill::kBfdTagSeThrash))
            CHECK(Num(t.line, "spare") == Drill::kBfdThrashSpareDeg && Is(t.line, "anchor", "target"));
    }

    void TestRow10()
    {
        std::vector<Timed> const c8 = Cycle(8);
        std::vector<Timed> const pools = WithTag(c8, Drill::kBfdTagAkPool);
        CHECK(!pools.empty());
        std::set<std::pair<float, float>> spots;
        for (Drill::BfdRod const& p : Drill::kBfdPools)
            spots.insert({ p.ahead, p.left });
        for (Timed const& p : pools)
        {
            std::optional<std::pair<float, float>> const sh = PairOf(p.line, "shift");
            CHECK(sh && spots.count(*sh));
            CHECK(SizeOf(p.line) == Drill::kBfdPoolYd && Is(p.line, "oneclaim", "1"));
            CHECK(Is(p.line, "noclaim", "1030") && Drill::Value(p.line, "claimat").has_value());
            CHECK(Num(p.line, "rank") > 0.f);
        }
        // The dark pool: closed (rank 0) and kept out.
        for (Timed const& d : WithTag(c8, Drill::kBfdTagAkDark))
            CHECK(Num(d.line, "rank") == 0.f && Is(d.line, "keepout", "1") && Num(d.line, "need") == 0.f);
        // The tank's park beside a pool, while she chases it home.
        std::vector<Timed> const park = WithTag(c8, Drill::kBfdTagAkPark);
        CHECK(park.size() == 1u && !park.empty() && Is(park[0].line, "park", "1"));
        CHECK(WithShape(c8, "chase").size() == 1u);
    }

    void TestRow11()
    {
        std::vector<Timed> const c9 = Cycle(9);
        std::vector<Timed> const walkers = WithTag(c9, Drill::kBfdTagHmWalker);
        CHECK(walkers.size() == 4u);
        for (Timed const& w : walkers)
            CHECK(ShapeOf(w.line) == "crawl" && w.at == walkers[0].at);
        CHECK(WithTag(c9, Drill::kBfdTagHmVoidspawn).size() == 4u);
        for (Timed const& s : WithTag(c9, Drill::kBfdTagHmSeep))
            CHECK(Is(s.line, "at", "each") && Num(s.line, "pct") == 2.f);
    }

    // ---- row 7's hold: the program drill and its preset ------------------------------------------------------------

    void TestStatic()
    {
        Drill::ProgramDef const* pd = Drill::FindProgramDrill("blackfathom-deeps-static");
        CHECK(pd && !pd->listed);
        std::string err;
        std::optional<Drill::Program> const p = Drill::ParseProgram("blackfathom-deeps-static", err);
        CHECK(p.has_value());
        if (p)
        {
            bool aiming = false;
            for (Drill::ProgramEntry const& e : p->entries)
                aiming = aiming || (e.kind == Drill::EntryKind::Add && e.unitEntry == Ids::NPC_DRILL_ADD
                    && e.auraId == Ids::SPELL_DRILL_AIMING);
            CHECK(aiming);
            // The marks drill's 40 s plus the program gap (the sweep's cycle_ms 44000).
            CHECK(p->loopMs == 44000u);
        }
        // The marks: the healer and the tank at 1, two more at 2, all cleared before the end.
        Drill::Def const& marks = Named("blackfathom-deeps-static-marks");
        std::uint32_t ones = 0;
        std::uint32_t twos = 0;
        bool cleared = false;
        for (Drill::Step const& s : marks.steps)
            if (ShapeOf(s.line) == "marker")
            {
                float const n = SizeOf(s.line);
                ones += n == 1.f ? 1u : 0u;
                twos += n == 2.f && Is(s.line, "pick", "unmarked") ? 1u : 0u;
                cleared = cleared || (n == 0.f && s.atMs + 1000u < marks.cycleMs);
            }
        CHECK(ones == 2u && twos == 2u && cleared);

        Desc::Preset const* preset = Desc::FindPreset("blackfathom-deeps-static");
        CHECK(preset != nullptr);
        if (!preset)
            return;
        Descriptor const d = preset->build();
        CHECK(d.targets.size() == 1u && d.holds.size() == 1u);
        if (d.targets.empty() || d.holds.empty())
            return;
        CHECK(d.targets[0].entry == Ids::NPC_DRILL_ADD && d.targets[0].priority == 2);
        HoldEntry const& h = d.holds[0];
        CHECK(h.entry == 0u && h.auraId == 0u && h.action == HoldEntry::Action::Attacks);
        // The bot condition: 2 Marked, never the tank (BM-B1's F47 shape), on both entries.
        for (BotCondition const* c : { &d.targets[0].botWhen, &h.botWhen })
        {
            CHECK(c->Set());
            auto const at = [c](bool tank, bool healer, std::uint32_t n)
            {
                return BotConditionHolds(*c, tank, healer, [n](std::uint32_t aura)
                    { return aura == Ids::SPELL_MARKED_DRILL ? n : 0u; });
            };
            CHECK(at(false, false, 2) && at(false, false, 3) && at(false, true, 2) && !at(false, false, 1));
            CHECK(!at(true, false, 2) && !at(true, false, 9));
        }
    }
}

int main()
{
    TestTags();
    TestDef();
    TestRow1();
    TestLineLightParse();
    TestLineLightGeometry();
    TestRow2And3();
    TestRow4();
    TestRow5();
    TestRow6();
    TestRow7();
    TestRow8();
    TestRow9();
    TestRow10();
    TestRow11();
    TestStatic();
    return Report("blackfathom_deeps_drill_test");
}
