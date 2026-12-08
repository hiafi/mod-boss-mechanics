// Standalone tests for the Dire Maul East drills (Dire Maul build §3.9 rows 1-4, WP G1-E): `dire-maul-east-shapes` in
// src/MechanicDrill.h (rows 1-4, one 60 s cycle a boss, Alzzin's hard mode two) and the program drill
// `dire-maul-pimgib` in src/MechanicDescriptorDrills.h with its preset in src/MechanicDescriptorPresets.h. Every
// step's parse is drill_parse_test's (it runs every drill through the live parser) and the generic checks (start order,
// a step over inside its cycle) are drill_test's; this test adds the cycles, the tag block and the bar arrays, and the
// geometry and timing each row copies from HANDOFF §3.5 and the East Build specs: Zevrim's growing pools and his
// parked lanes with their walls, Hydrospawn's seats and wave sets with the riders in the air, Lethtendris's Web
// (the Park donut and the judged circle nobody is eligible for), Alzzin's tendrils and the runs along them, the
// Dream, the Meteor, Thorn Blades and Bonds, and the Pimgib hold.
// The West drills (rows 5-9, WP G1-W) too: `dire-maul-west-shapes` (one 60 s cycle a boss: Tendris's parked beds and
// one-seat seeds, Illyanna's traps, lanes and Ferra's charges, Kalendris's Pain spread and walk, the Prince's streams
// and Counterspell windows, Immol'thar's forge jobs at named pylons) and the program drills `dire-maul-die-together`
// (row 6, Even below 35%) and `dire-maul-kalendris` (row 7, the dispel hold and the weapon/spell split).
// The North drills (rows 10-16, WP G1-N): `dire-maul-north-shapes` (one 60 s cycle a boss, Da Court two: Mol'dar's
// Door and charges into a pillar's shadow, Kreeg's mugs, Rum and Firewater, Fengus's chases under controls,
// Slip'kik's wired traps and the Yank's clear line, Kromcrush's squads and the little one's chaser, Gordok's tag
// teams, Da Court's rounds), the G1-N grammar (controls, stalk mark=1 honor=1) and the program drill
// `dire-maul-kromcrush` (row 14, the squads first and the 12% hold).
// Build: tests/run.sh (or the same g++ line by hand).

#include "check.h"
#include "BossMechanicsIds.h"
#include "MechanicDescriptor.h"
#include "MechanicDescriptorDrills.h"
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
#include <vector>

using namespace BossMechanics;

namespace
{
    constexpr float kEps = 0.02f;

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

    bool Has(std::string_view line, std::string_view key)
    {
        return Drill::Value(line, key).has_value();
    }

    std::string_view ShapeOf(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        return t.empty() ? std::string_view() : t[0];
    }

    float Size(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        return t.size() >= 2 ? Drill::SignedNumber(t[1]).value_or(-1.f) : -1.f;
    }

    float WarnMs(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        return t.size() >= 3 ? Drill::Number(t[2]).value_or(-1.f) : -1.f;
    }

    std::uint32_t Tag(std::string_view line)
    {
        return static_cast<std::uint32_t>(Key(line, "tag", 0.f));
    }

    // `<a>:<b>` of a key (shift=, aura=): both numbers, signed; the second -999 when absent.
    std::pair<float, float> Pair(std::string_view line, std::string_view key)
    {
        std::string_view const v = Drill::Value(line, key).value_or("");
        std::size_t const colon = v.find(':');
        if (colon == std::string_view::npos)
            return { Drill::SignedNumber(v).value_or(-999.f), -999.f };
        std::string_view const rest = v.substr(colon + 1);
        std::size_t const colon2 = rest.find(':');
        return { Drill::SignedNumber(v.substr(0, colon)).value_or(-999.f),
            Drill::SignedNumber(colon2 == std::string_view::npos ? rest : rest.substr(0, colon2)).value_or(-999.f) };
    }

    // The third field of aura=<spell>:<min>:<max> (-1 when absent).
    float AuraMax(std::string_view line)
    {
        std::string_view const v = Drill::Value(line, "aura").value_or("");
        std::size_t const last = v.rfind(':');
        std::size_t const first = v.find(':');
        if (first == std::string_view::npos || last == first)
            return -1.f;
        return Drill::SignedNumber(v.substr(last + 1)).value_or(-1.f);
    }

    Drill::Def const& Shapes()
    {
        static Drill::Def const* d = Drill::Find("dire-maul-east-shapes");
        return *d;
    }

    struct At
    {
        std::string_view line;
        std::uint32_t startMs = 0;
    };

    Drill::Def const& West()
    {
        static Drill::Def const* d = Drill::Find("dire-maul-west-shapes");
        return *d;
    }

    std::vector<At> CycleOf(Drill::Def const& def, std::uint32_t cycle)
    {
        std::vector<At> out;
        std::vector<std::optional<std::uint32_t>> const offsets = Drill::StepOffsets(def, cycle);
        for (std::size_t i = 0; i < def.steps.size(); ++i)
            if (offsets[i])
                out.push_back({ def.steps[i].line, *offsets[i] });
        return out;
    }

    std::vector<At> Cycle(std::uint32_t cycle)
    {
        return CycleOf(Shapes(), cycle);
    }

    std::vector<At> WCycle(std::uint32_t cycle)
    {
        return CycleOf(West(), cycle);
    }

    std::vector<At> Shaped(std::vector<At> const& steps, std::string_view shape, std::uint32_t tag = 0)
    {
        std::vector<At> out;
        for (At const& a : steps)
            if (ShapeOf(a.line) == shape && (!tag || Tag(a.line) == tag))
                out.push_back(a);
        return out;
    }

    // When the step is over (from the cycle start): its warning (a chase's, a saturated judge's window), the last
    // repeat and a persistent shape's life; a holdstill's window after its warning.
    float EndMs(At const& a)
    {
        std::string_view const s = ShapeOf(a.line);
        if (s == "marker")
            return static_cast<float>(a.startMs);
        if (s == "saturated")
            return static_cast<float>(a.startMs) + WarnMs(a.line);
        float end = static_cast<float>(a.startMs) + std::max(WarnMs(a.line), 0.f);
        if (s == "holdstill")
            end += Size(a.line) * 1000.f;
        end += static_cast<float>(Drill::StepRepeatOffsets(a.line).back());
        end += Key(a.line, "persist", 0.f);
        if (s == "mine")                    // a mine lasts until set off or its life= ends
            end += Key(a.line, "life", 0.f);
        return end;
    }

    float HotFrom(At const& a)
    {
        return static_cast<float>(a.startMs) + WarnMs(a.line);
    }

    // A point shift's (ahead, left) as a vector in the run frame.
    Geo::Vec3 ShiftOf(std::string_view line)
    {
        std::pair<float, float> const s = Pair(line, "shift");
        return { s.first, s.second, 0.f };
    }

    float Dist(Geo::Vec3 const& a, Geo::Vec3 const& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    template <std::size_t N>
    std::set<std::uint32_t> Set(std::uint32_t const (&a)[N])
    {
        return std::set<std::uint32_t>(a, a + N);
    }

    bool Disjoint(std::set<std::uint32_t> const& a, std::set<std::uint32_t> const& b)
    {
        for (std::uint32_t t : a)
            if (b.count(t))
                return false;
        return true;
    }

    // ---- the drill, the tag block and the bars ----

    void TestDefs()
    {
        CHECK(Drill::Find("dire-maul-east-shapes") != nullptr);
        CHECK(Shapes().cycleMs == Drill::kDmeCycleMs && Shapes().defaultCycles == Drill::kDmeCycles);
        CHECK(Drill::RunLengthMs(Shapes(), Shapes().defaultCycles) == 300000u);
        CHECK(!Shapes().ownerAtCreature);
        // Every step runs in exactly one of the five cycles and is over before that cycle ends (drill_test reads
        // cycles 0-5 too; this pins each cycle's end).
        for (Drill::Step const& s : Shapes().steps)
        {
            std::string_view const c = Drill::Value(s.line, "cycle").value_or("");
            CHECK(c.size() == 3 && c.substr(1) == "/5" && c[0] >= '0' && c[0] <= '4');
            // no Weakened anywhere: no Build spec row of rows 1-4 gives it
            CHECK(!Is(s.line, "weak", "1"));
        }
        for (std::uint32_t c = 0; c < Drill::kDmeCycles; ++c)
        {
            std::vector<At> const steps = Cycle(c);
            CHECK(!steps.empty());
            std::uint32_t last = 0;
            for (At const& a : steps)
            {
                CHECK(a.startMs >= last);
                last = a.startMs;
                CHECK(EndMs(a) <= static_cast<float>(Drill::kDmeCycleMs));
            }
        }
    }

    void TestTags()
    {
        std::set<std::uint32_t> used;
        for (Drill::Step const& s : Shapes().steps)
        {
            std::string_view const shape = ShapeOf(s.line);
            if (shape == "marker" || shape == "chase")
                continue;
            std::uint32_t const t = Tag(s.line);
            CHECK(t >= Drill::kDmeFirstTag && t <= Drill::kDmeLastTag);
            used.insert(t);
        }
        // Each boss its own block: Zevrim 480-485, Hydrospawn 486-492, Lethtendris 493-497, Alzzin 498-509.
        std::uint32_t const lo[] = { 480, 486, 493, 498, 498 };
        std::uint32_t const hi[] = { 485, 492, 497, 509, 509 };
        for (std::uint32_t c = 0; c < Drill::kDmeCycles; ++c)
            for (At const& a : Cycle(c))
                if (ShapeOf(a.line) != "marker" && ShapeOf(a.line) != "chase")
                    CHECK(Tag(a.line) >= lo[c] && Tag(a.line) <= hi[c]);
        std::set<std::uint32_t> const bar = Set(Drill::kDmeBarTags);
        std::set<std::uint32_t> const group = Set(Drill::kDmeGroupTags);
        std::set<std::uint32_t> const reported = Set(Drill::kDmeReportedTags);
        CHECK(Disjoint(bar, group) && Disjoint(bar, reported) && Disjoint(group, reported));
        std::set<std::uint32_t> all = bar;
        all.insert(group.begin(), group.end());
        all.insert(reported.begin(), reported.end());
        CHECK(all == used);
        CHECK(Set(Drill::kDmeReferenceTags) == bar);
        // Row 4 (the hard mode) is reported only: none of its tags is gated or a group bar.
        for (std::uint32_t t = Drill::kDmeTagTendril; t <= Drill::kDmeLastTag; ++t)
            CHECK(!bar.count(t) && !group.count(t));
        CHECK(reported.count(Drill::kDmeTagRootsTank) && reported.count(Drill::kDmeTagAirborne));
        CHECK(!used.count(Drill::kDmeTagTurned));
        // The block sits above the Stockade's and below West's.
        CHECK(Drill::kDmeFirstTag == Drill::kStkLastTag + 1 && Drill::kDmeLastTag == 509u);
        // No drill but this one names a tag of the block.
        for (Drill::Def const& d : Drill::All())
        {
            if (&d == &Shapes())
                continue;
            for (Drill::Step const& s : d.steps)
            {
                std::uint32_t const t = Tag(s.line);
                CHECK(t < Drill::kDmeFirstTag || t > Drill::kDmeLastTag);
            }
        }
        // Marked (drill) is the only selector, and never 9 stacks (the Web's nobody-eligible band).
        for (Drill::Step const& s : Shapes().steps)
            if (ShapeOf(s.line) == "marker")
                CHECK(Size(s.line) >= 0.f && Size(s.line) <= 5.f);
    }

    // ---- row 1, Zevrim ----

    void TestZevrim()
    {
        std::vector<At> const c = Cycle(0);
        std::vector<At> const pools = Shaped(c, "circle", Drill::kDmeTagPool);
        CHECK(pools.size() == 12);
        // Four Sacrifices 12.5 s apart, each a pool off the altar (the plain point: the stand-in's start) growing
        // 4, 5.5, 7 yd by re-registration at the same center, each step hot as the last ends.
        std::vector<std::uint32_t> sacrifices;
        for (std::size_t i = 0; i + 2 < pools.size(); i += 3)
        {
            At const& a = pools[i];
            At const& b = pools[i + 1];
            At const& cc = pools[i + 2];
            sacrifices.push_back(a.startMs);
            // the spot never within 8 yd of the altar, and the grown pool leaves the altar's spot itself dry
            float const away = Key(a.line, "away", 0.f);
            CHECK(away >= Drill::kDmePoolMinAwayYd && away > Drill::kDmePoolYd[2]);
            CHECK(!Has(a.line, "at") && Is(b.line, "at", "prev") && Is(cc.line, "at", "prev"));
            CHECK(std::fabs(Size(a.line) - Drill::kDmePoolYd[0]) < kEps);
            CHECK(std::fabs(Size(b.line) - Drill::kDmePoolYd[1]) < kEps);
            CHECK(std::fabs(Size(cc.line) - Drill::kDmePoolYd[2]) < kEps);
            CHECK(WarnMs(a.line) == static_cast<float>(Drill::kDmeSacrificeCastMs));
            // a step every kDmePoolStepMs of the bind; no two steps hot at once, never a gap over a tick
            CHECK(HotFrom(b) - HotFrom(a) == static_cast<float>(Drill::kDmePoolStepMs));
            CHECK(HotFrom(cc) - HotFrom(b) == static_cast<float>(Drill::kDmePoolStepMs));
            CHECK(EndMs(a) <= HotFrom(b) && HotFrom(b) - EndMs(a) < 250.f);
            CHECK(EndMs(b) <= HotFrom(cc) && HotFrom(cc) - EndMs(b) < 250.f);
            // the grown pool stays for the rest of the fight (the cycle)
            CHECK(EndMs(cc) >= static_cast<float>(Drill::kDmeCycleMs) - 1000.f);
            // 25% heroic, shadow, no Weakened
            CHECK(Is(a.line, "pct", "25") && Is(cc.line, "school", "shadow"));
            // no other point circle between a pool's steps (at=prev reads the last one)
            for (At const& x : Shaped(c, "circle"))
                if (Tag(x.line) != Drill::kDmeTagPool)
                    CHECK(x.startMs < a.startMs || x.startMs > cc.startMs);
        }
        CHECK(sacrifices.size() == 4);
        for (std::size_t i = 1; i < sacrifices.size(); ++i)
            CHECK(sacrifices[i] - sacrifices[i - 1] == Drill::kDmeSacrificeEveryMs);
        // The stand-in chases its tank between Sacrifices and is home (the altar) at each: every chase ends (home=1)
        // at or before the next Sacrifice and starts after the last one's cast.
        std::vector<At> const chases = Shaped(c, "chase");
        CHECK(chases.size() == 5);
        for (At const& ch : chases)
        {
            CHECK(Is(ch.line, "home", "1"));
            float const end = EndMs(ch);
            for (std::uint32_t s : sacrifices)
                CHECK(end <= static_cast<float>(s) || static_cast<float>(ch.startMs) >= s + Drill::kDmeSacrificeCastMs);
        }
        // Roots: 25 s apart; each cast a lane through the tank (parked, ParkClear) and one through a non-tank, each
        // with its wall on the same member, hot as the 3 s root ends, to the cycle's end.
        std::vector<At> const tankLanes = Shaped(c, "line", Drill::kDmeTagRootsTank);
        std::vector<At> const lanes = Shaped(c, "line", Drill::kDmeTagRoots);
        std::vector<At> const walls = Shaped(c, "line", Drill::kDmeTagWall);
        CHECK(tankLanes.size() == 2 && lanes.size() == 2 && walls.size() == 4);
        if (tankLanes.size() == 2)
            CHECK(tankLanes[1].startMs - tankLanes[0].startMs == Drill::kDmeRootsEveryMs);
        for (At const& l : tankLanes)
        {
            CHECK(Is(l.line, "pick", "tank") && Is(l.line, "park", "1") && Is(l.line, "parkclear", "1"));
            CHECK(!Has(l.line, "persist"));     // ParkClear on the short-lived lane, never the wall (F-1 QUEUE)
        }
        for (At const& l : lanes)
            CHECK(Is(l.line, "pick", "nontank") && !Has(l.line, "park"));
        for (At const& l : walls)
        {
            CHECK(Is(l.line, "pick", "same") && !Has(l.line, "park"));
            CHECK(WarnMs(l.line) == static_cast<float>(Drill::kDmeLaneMs + Drill::kDmeRootMs));
            CHECK(EndMs(l) >= static_cast<float>(Drill::kDmeCycleMs) - 1000.f);
            CHECK(Is(l.line, "pct", "30"));
        }
        for (At const& l : Shaped(c, "line"))
        {
            CHECK(Size(l.line) == Drill::kDmeLaneYd && Key(l.line, "width", 0.f) == Drill::kDmeLaneWidthYd);
            CHECK(Is(l.line, "to", "member") && Is(l.line, "fix", "1") && !Has(l.line, "at") && !Has(l.line, "shift"));
        }
        // every wall right after its lane (pick=same reads the lane's member)
        std::vector<At> const lines = Shaped(c, "line");
        for (std::size_t i = 0; i < lines.size(); ++i)
            if (Tag(lines[i].line) == Drill::kDmeTagWall)
                CHECK(i > 0 && Tag(lines[i - 1].line) != Drill::kDmeTagWall
                    && lines[i - 1].startMs == lines[i].startMs);
        // The fed judge covers the fight from the first pool on, and only point circles count (the walls are lines).
        std::vector<At> const fed = Shaped(c, "saturated", Drill::kDmeTagFed);
        CHECK(fed.size() == 1);
        if (!fed.empty())
        {
            CHECK(static_cast<float>(fed[0].startMs) <= HotFrom(pools[0]));
            CHECK(EndMs(fed[0]) >= static_cast<float>(Drill::kDmeCycleMs) - 1500.f);
        }
    }

    // ---- row 2, Hydrospawn ----

    void TestHydrospawn()
    {
        std::vector<At> const c = Cycle(1);
        // Normal: three spouts at once on a 12 yd ring round him asking 2, 2 and 1 (five members; a count is a
        // minimum), each marking its riders.
        std::vector<At> const normal = Shaped(c, "soak", Drill::kDmeTagSpout);
        CHECK(normal.size() == 3);
        float seats = 0.f;
        for (At const& s : normal)
        {
            CHECK(s.startMs == normal[0].startMs && WarnMs(s.line) == static_cast<float>(Drill::kDmeFloodCastMs));
            CHECK(std::fabs(Dist(ShiftOf(s.line), {}) - Drill::kDmeSpoutRingYd) < 0.05f);
            CHECK(Size(s.line) == Drill::kDmeSpoutYd && Is(s.line, "oneclaim", "1") && Is(s.line, "mark", "1"));
            seats += Key(s.line, "need", 0.f);
        }
        CHECK(seats == 5.f);
        for (std::size_t i = 0; i < normal.size(); ++i)
            for (std::size_t j = i + 1; j < normal.size(); ++j)
                CHECK(Dist(ShiftOf(normal[i].line), ShiftOf(normal[j].line)) >= 2.f * Drill::kDmeSpoutYd);

        // Heroic: sets of five one-seat spouts; each later set rises as the wave before lands with a 3.5 s warning.
        std::vector<At> const wave = Shaped(c, "soak", Drill::kDmeTagSpoutWave);
        CHECK(wave.size() == 25);
        std::vector<std::vector<At>> sets;
        for (At const& s : wave)
        {
            if (sets.empty() || sets.back().front().startMs != s.startMs)
                sets.push_back({});
            sets.back().push_back(s);
            CHECK(Key(s.line, "need", 0.f) == 1.f && Is(s.line, "oneclaim", "1") && Is(s.line, "mark", "1"));
            CHECK(std::fabs(Dist(ShiftOf(s.line), {}) - Drill::kDmeWaveRingYd) < 0.05f);
        }
        CHECK(sets.size() == 5);
        std::vector<std::uint32_t> waves;      // spout sets per flood
        for (std::size_t k = 0; k < sets.size(); ++k)
        {
            std::vector<At> const& set = sets[k];
            CHECK(set.size() == 5);
            for (std::size_t i = 0; i < set.size(); ++i)
                for (std::size_t j = i + 1; j < set.size(); ++j)
                    CHECK(Dist(ShiftOf(set[i].line), ShiftOf(set[j].line)) >= 2.f * Drill::kDmeSpoutYd);
            float const resolve = HotFrom(set[0]);
            bool const later = k > 0 && sets[k - 1][0].startMs + WarnMs(sets[k - 1][0].line)
                + Drill::kDmeWaveAfterMs == set[0].startMs;
            if (later)
            {
                CHECK(WarnMs(set[0].line) == static_cast<float>(Drill::kDmeLaterSetMs));
                ++waves.back();
                // each new spout 6-10 yd from an old one
                for (At const& s : set)
                {
                    float best = 1e9f;
                    for (At const& o : sets[k - 1])
                        best = std::min(best, Dist(ShiftOf(s.line), ShiftOf(o.line)));
                    CHECK(best >= 6.f && best <= 10.f);
                }
            }
            else
            {
                CHECK(WarnMs(set[0].line) == static_cast<float>(Drill::kDmeFloodCastMs));
                waves.push_back(1);
            }
            (void)resolve;
        }
        CHECK(waves == std::vector<std::uint32_t>({ 2, 3 }));     // one more wave a cast

        // Every set's (normal and heroic) wave: 0.5 s after it erupts, the whole room (no marker) on the unmarked; the
        // riders hold still for the 2 s flight from the erupt and are unmarked by the time the next set erupts.
        std::vector<float> erupts;
        erupts.push_back(HotFrom(normal[0]));
        for (std::vector<At> const& set : sets)
            erupts.push_back(HotFrom(set[0]));
        std::vector<At> floods = Shaped(c, "circle", Drill::kDmeTagFlood);
        std::vector<At> const heroicFloods = Shaped(c, "circle", Drill::kDmeTagFloodWave);
        floods.insert(floods.end(), heroicFloods.begin(), heroicFloods.end());
        std::vector<At> const holds = Shaped(c, "holdstill", Drill::kDmeTagAirborne);
        std::vector<At> const markers = Shaped(c, "marker");
        CHECK(floods.size() == erupts.size() && holds.size() == erupts.size());
        for (std::size_t i = 0; i < erupts.size() && i < floods.size() && i < holds.size(); ++i)
        {
            At const& f = floods[i];
            CHECK(HotFrom(f) == erupts[i] + Drill::kDmeWaveAfterMs);
            CHECK(Size(f.line) == Drill::kDmeFloodYd && Is(f.line, "tele", "0"));
            CHECK(Pair(f.line, "aura").first == 205009.f && Pair(f.line, "aura").second == 0.f
                && AuraMax(f.line) == 0.f);
            CHECK(Tag(f.line) == (i == 0 ? Drill::kDmeTagFlood : Drill::kDmeTagFloodWave));
            At const& h = holds[i];
            CHECK(static_cast<float>(h.startMs) > erupts[i] && HotFrom(h) < HotFrom(f));
            CHECK(Size(h.line) * 1000.f == static_cast<float>(Drill::kDmeFlightMs));
            CHECK(Pair(h.line, "aura").second == 1.f);
            // unmarked as they land, before the next set erupts
            float const landed = EndMs(h);
            bool cleared = false;
            for (At const& m : markers)
                if (Size(m.line) == 0.f && static_cast<float>(m.startMs) >= landed
                    && (i + 1 >= erupts.size() || static_cast<float>(m.startMs) < erupts[i + 1]))
                    cleared = true;
            CHECK(cleared);
        }
        // Riptide never during a flood (a set rising to its wave).
        std::vector<At> const riptides = Shaped(c, "circle", Drill::kDmeTagRiptide);
        CHECK(riptides.size() == 3);
        for (At const& r : riptides)
        {
            CHECK(Size(r.line) == 10.f && !Has(r.line, "at") && !Has(r.line, "shift"));
            for (std::size_t i = 0; i < floods.size(); ++i)
            {
                float const floodFrom = erupts[i] - Drill::kDmeFloodCastMs;
                CHECK(EndMs(r) <= floodFrom || static_cast<float>(r.startMs) >= HotFrom(floods[i]));
            }
        }
        // Geysers under two members, a pair at a time; the normal flood's pair at the normal 50%, the rest at the
        // heroic 70% (R-1-E: the live NH 50 / 70).
        std::vector<At> const geysers = Shaped(c, "circle", Drill::kDmeTagGeyser);
        CHECK(geysers.size() == 10);
        for (std::size_t i = 0; i + 1 < geysers.size(); i += 2)
        {
            CHECK(geysers[i].startMs == geysers[i + 1].startMs && Is(geysers[i + 1].line, "pick", "other"));
            CHECK(Size(geysers[i].line) == 5.f && Is(geysers[i].line, "at", "member"));
            bool const normal = !floods.empty() && geysers[i].startMs < floods[0].startMs;
            for (std::size_t k : { i, i + 1 })
                CHECK(Key(geysers[k].line, "pct", 0.f) == (normal ? Drill::kDmeGeyserPctNormal
                    : Drill::kDmeGeyserPctHeroic) && Key(geysers[k].line, "tankpct", 0.f)
                    == Key(geysers[k].line, "pct", 0.f));
        }
    }

    // ---- row 3, Lethtendris ----

    void TestLethtendris()
    {
        std::vector<At> const c = Cycle(2);
        Geo::Vec3 const web{ -Drill::kDmeWebBehindYd, 0.f, 0.f };
        // The Park donut round the Web: the tank's target only (nobody holds 9 Marked), its hole the 15 yd clearance,
        // the stand-in starting inside it and chasing its tank all cycle.
        std::vector<At> const park = Shaped(c, "donut", Drill::kDmeTagWebPark);
        CHECK(park.size() == 1);
        if (!park.empty())
        {
            std::string_view const l = park[0].line;
            CHECK(Is(l, "park", "1") && Key(l, "inner", 0.f) == Drill::kDmeWebClearYd && Is(l, "tele", "0"));
            CHECK(Dist(ShiftOf(l), web) < kEps && Is(l, "aura", "205009:9:9") && Is(l, "pct", "0"));
            CHECK(Dist(web, {}) < Drill::kDmeWebClearYd);       // she starts too close: the tank must move her
            CHECK(EndMs(park[0]) >= static_cast<float>(Drill::kDmeCycleMs) - 4000.f);
        }
        // The judged circle (same center, the clearance, nobody eligible) and `saturated` after a pull's worth.
        std::vector<At> const judged = Shaped(c, "circle", Drill::kDmeTagNearWeb);
        std::vector<At> const sat = Shaped(c, "saturated", Drill::kDmeTagNearWeb);
        CHECK(judged.size() == 1 && sat.size() == 1);
        if (judged.size() == 1 && sat.size() == 1)
        {
            std::string_view const l = judged[0].line;
            CHECK(Size(l) == Drill::kDmeWebClearYd && Dist(ShiftOf(l), web) < kEps && Is(l, "aura", "205009:9:9"));
            CHECK(Has(l, "persist") && !Has(l, "at") && !Has(l, "anchor"));
            CHECK(static_cast<float>(sat[0].startMs) >= HotFrom(judged[0]) + 4000.f);
            CHECK(EndMs(sat[0]) <= EndMs(judged[0]));
        }
        std::vector<At> const chase = Shaped(c, "chase");
        CHECK(chase.size() == 1);
        if (chase.size() == 1 && sat.size() == 1)
            CHECK(chase[0].startMs == 0 && EndMs(chase[0]) >= EndMs(sat[0]) && Size(chase[0].line) >= 25.f);
        // The 10 yd ranged Spread all cycle (a judge).
        std::vector<At> const spread = Shaped(c, "spread", Drill::kDmeTagVoidArc);
        CHECK(spread.size() == 1);
        if (!spread.empty())
            CHECK(Size(spread[0].line) == Drill::kDmeVoidArcYd && Is(spread[0].line, "role", "rangedheal")
                && Is(spread[0].line, "pct", "0") && Key(spread[0].line, "persist", 0.f) >= 50000.f);
        // Blast Wave on Pimgib at the Web every 12 s.
        std::vector<At> const blast = Shaped(c, "circle", Drill::kDmeTagBlastWave);
        CHECK(blast.size() == 4);
        for (std::size_t i = 0; i < blast.size(); ++i)
        {
            CHECK(Size(blast[i].line) == Drill::kDmeBlastWaveYd && Dist(ShiftOf(blast[i].line), web) < kEps);
            if (i)
                CHECK(blast[i].startMs - blast[i - 1].startMs == 12000u);
        }
        // Nothing else in the cycle is a lasting point circle (the judge would read it as the Web).
        for (At const& a : Shaped(c, "circle"))
            CHECK(Tag(a.line) == Drill::kDmeTagNearWeb || !Has(a.line, "persist"));
    }

    // ---- row 4, Alzzin hard mode ----

    void TestAlzzin()
    {
        Geo::Vec3 const vine{ -Drill::kDmeVineBehindYd, 0.f, 0.f };
        static_assert(Drill::kDmeMaxTendrils == Drill::kMaxLineEnds);
        // Cycle 3: up to eight tendrils from the Vine, then the run along every one of them, newest first.
        std::vector<At> const c = Cycle(3);
        std::vector<At> const tendrils = Shaped(c, "line", Drill::kDmeTagTendril);
        std::vector<At> const runs = Shaped(c, "line", Drill::kDmeTagRunVine);
        CHECK(tendrils.size() == Drill::kDmeMaxTendrils && runs.size() == Drill::kDmeMaxTendrils);
        for (At const& t : tendrils)
        {
            CHECK(Size(t.line) == Drill::kDmeTendrilYd && Key(t.line, "width", 0.f) == 3.f);
            CHECK(Dist(ShiftOf(t.line), vine) < kEps && Is(t.line, "to", "member") && Is(t.line, "fix", "1")
                && Is(t.line, "pick", "fresh"));
            // alive through the last run
            if (!runs.empty())
                CHECK(EndMs(t) >= HotFrom(runs.back()));
            CHECK(Is(t.line, "pct", "30"));
        }
        // 2, then 2 more at the next form, then 4 (the forks): 8 at once from the third registration
        std::vector<std::uint32_t> waves;
        for (std::size_t i = 0; i < tendrils.size(); ++i)
            if (!i || tendrils[i].startMs != tendrils[i - 1].startMs)
                waves.push_back(1);
            else
                ++waves.back();
        CHECK(waves == std::vector<std::uint32_t>({ 2, 2, 4 }));
        // the runs: every recorded end, 1.5 s apart, from the Vine, 10 yd past each tip, after the last tendril; no
        // other fixed line in between (it would shift the ends)
        for (std::size_t k = 0; k < runs.size(); ++k)
        {
            std::string_view const l = runs[k].line;
            CHECK(Is(l, "to", "last:" + std::to_string(k)));
            CHECK(Size(l) == Drill::kDmeRunYd && Dist(ShiftOf(l), vine) < kEps);
            CHECK(WarnMs(l) == static_cast<float>(Drill::kDmeRunEveryMs));
            if (k)
                CHECK(runs[k].startMs - runs[k - 1].startMs == Drill::kDmeRunEveryMs);
            CHECK(runs[k].startMs > tendrils.back().startMs);
        }
        CHECK(Drill::kDmeRunYd - Drill::kDmeTendrilYd == 10.f);
        for (At const& l : Shaped(c, "line"))
            CHECK(Tag(l.line) == Drill::kDmeTagTendril || Tag(l.line) == Drill::kDmeTagRunVine);
        // Corruption as Marked 1-5 on five members, then the Dream (3 seats, most first) and the Meteor (3 bodies,
        // fewest first), after the runs.
        std::vector<At> const markers = Shaped(c, "marker");
        std::vector<At> const dream = Shaped(c, "soak", Drill::kDmeTagDream);
        std::vector<At> const meteor = Shaped(c, "soak", Drill::kDmeTagMeteor);
        CHECK(dream.size() == 1 && meteor.size() == 1);
        if (dream.size() == 1 && meteor.size() == 1)
        {
            std::set<float> stacks;
            for (At const& m : markers)
                if (m.startMs < dream[0].startMs && Size(m.line) > 0.f)
                {
                    stacks.insert(Size(m.line));
                    CHECK(Is(m.line, "pick", "unmarked"));
                }
            CHECK(stacks == std::set<float>({ 1.f, 2.f, 3.f, 4.f, 5.f }));
            CHECK(Size(dream[0].line) == Drill::kDmeDreamYd && Key(dream[0].line, "need", 0.f) == 3.f
                && Is(dream[0].line, "order", "205009:desc"));
            CHECK(Size(meteor[0].line) == Drill::kDmeMeteorYd && Key(meteor[0].line, "need", 0.f) == 3.f
                && Is(meteor[0].line, "order", "205009:asc") && Is(meteor[0].line, "at", "member"));
            CHECK(dream[0].startMs > runs.back().startMs && HotFrom(dream[0]) <= meteor[0].startMs);
            // Marked off again once the Meteor lands
            bool cleared = false;
            for (At const& m : markers)
                if (Size(m.line) == 0.f && static_cast<float>(m.startMs) >= HotFrom(meteor[0]))
                    cleared = true;
            CHECK(cleared);
        }

        // Cycle 4: two tendrils; Thorn Blades twice: a pair Marked 1 and 2 holds still 3 s, then a hidden decoy line
        // ends on the first and the blades run from there through the second and 10 yd past it, 1.5 s; Bonds twice.
        std::vector<At> const d = Cycle(4);
        CHECK(Shaped(d, "line", Drill::kDmeTagTendril).size() == 2);
        std::vector<At> const holds = Shaped(d, "holdstill", Drill::kDmeTagBladesHold);
        std::vector<At> const blades = Shaped(d, "line", Drill::kDmeTagBlades);
        CHECK(holds.size() == 2 && blades.size() == 4);
        for (std::size_t i = 0; i < holds.size() && 2 * i + 1 < blades.size(); ++i)
        {
            At const& h = holds[i];
            At const& guide = blades[2 * i];
            At const& line = blades[2 * i + 1];
            CHECK(Size(h.line) * 1000.f == static_cast<float>(Drill::kDmeBladesHoldMs));
            CHECK(Is(h.line, "aura", "205009:1:2"));
            CHECK(guide.startMs == line.startMs && static_cast<float>(guide.startMs) <= EndMs(h)
                && static_cast<float>(guide.startMs) >= EndMs(h) - 250.f);
            CHECK(Is(guide.line, "decoy", "1") && Is(guide.line, "tele", "0") && Is(guide.line, "reach", "1")
                && Is(guide.line, "pick", "marked:1") && Is(guide.line, "to", "member") && !Has(guide.line, "at"));
            CHECK(Size(guide.line) <= 1.f);        // reach=1 ends it on the member (a line is at least size long)
            CHECK(Is(line.line, "at", "last") && Is(line.line, "to", "member") && Is(line.line, "pick", "marked:2")
                && Is(line.line, "reach", "1") && Key(line.line, "past", 0.f) == Drill::kDmeBladesPastYd);
            CHECK(Size(line.line) <= 1.f && Key(line.line, "width", 0.f) == 3.f);
            CHECK(WarnMs(line.line) == static_cast<float>(Drill::kDmeBladesMs) && Is(line.line, "pct", "90"));
            // the pair is marked 1 and 2 at the hold's start, and unmarked after the blades
            bool one = false;
            bool two = false;
            bool off = false;
            for (At const& m : Shaped(d, "marker"))
            {
                if (m.startMs == h.startMs && Size(m.line) == 1.f)
                    one = true;
                if (m.startMs == h.startMs && Size(m.line) == 2.f)
                    two = true;
                if (Size(m.line) == 0.f && static_cast<float>(m.startMs) >= HotFrom(line))
                    off = true;
            }
            CHECK(one && two && off);
        }
        std::vector<At> const bonds = Shaped(d, "stack", Drill::kDmeTagBonds);
        CHECK(bonds.size() == 2);
        for (std::size_t i = 0; i < bonds.size(); ++i)
        {
            std::string_view const l = bonds[i].line;
            CHECK(Size(l) == Drill::kDmeBondsYd && Is(l, "anchor", "member") && Is(l, "pick", "marked:1")
                && Is(l, "aura", "205009:2:2") && Has(l, "persist"));
            // the first pair is anchored on the tank (the other comes to him)
            bool tank = false;
            for (At const& m : Shaped(d, "marker"))
                if (m.startMs == bonds[i].startMs && Size(m.line) == 1.f && Is(m.line, "pick", "tank"))
                    tank = true;
            CHECK(tank == (i == 0));
        }
        // a Bonds pair and a Blades pair never overlap (both read Marked 1 and 2)
        for (At const& b : bonds)
            for (At const& h : holds)
                CHECK(EndMs(b) <= static_cast<float>(h.startMs)
                    || static_cast<float>(b.startMs) >= EndMs(h) + Drill::kDmeBladesMs);
    }

    // ---- row 3's kill order: the program drill and its preset ----

    void TestPimgib()
    {
        Drill::ProgramDef const* pd = Drill::FindProgramDrill("dire-maul-pimgib");
        CHECK(pd != nullptr && pd && !pd->listed);
        std::string err;
        std::optional<Drill::Program> const p = Drill::ParseProgram("dire-maul-pimgib", err);
        CHECK(p.has_value() && err.empty());
        if (!p)
        {
            std::printf("  dire-maul-pimgib: %s\n", err.c_str());
            return;
        }
        // 40 s of content and the program gap: DRILL_BARS cycle_ms 44000
        CHECK(p->loopMs == 44000u);
        std::vector<std::uint32_t> phases;
        std::vector<std::uint32_t> phaseAt;
        std::uint32_t adds = 0;
        for (Drill::ProgramEntry const& e : p->entries)
        {
            if (e.kind == Drill::EntryKind::Describe)
            {
                CHECK(e.preset && std::string_view(e.preset->name) == "dire-maul-pimgib");
                phases.push_back(e.phase.value_or(0));
                phaseAt.push_back(e.startMs);
            }
            if (e.kind == Drill::EntryKind::Add)
            {
                ++adds;
                CHECK(e.unitEntry == Ids::NPC_DRILL_ADD && e.count == 1 && e.ttlMs == 40000);
            }
        }
        CHECK(adds == 1 && phases == std::vector<std::uint32_t>({ 1, 2 }));
        if (phaseAt.size() == 2)
            CHECK(phaseAt[1] - phaseAt[0] == 20000u);

        // The preset: phase 1 as built; the add ignored until phase 2, then the DPS's first target (above the dummy).
        Desc::Preset const* preset = Desc::FindPreset("dire-maul-pimgib");
        CHECK(preset != nullptr);
        if (!preset)
            return;
        Descriptor const d = preset->build();
        CHECK(d.phase == 1);
        Desc::UnitFacts add;
        add.guid = 7;
        add.entry = Ids::NPC_DRILL_ADD;
        Desc::BotFacts dps;
        Desc::BotFacts tank;
        tank.tank = true;
        Desc::BotFacts healer;
        healer.healer = true;
        Desc::Context low;
        low.phase = 1;
        Desc::Context high;
        high.phase = 2;
        CHECK(Desc::IsIgnored(d, add, low));
        CHECK(!Desc::IsIgnored(d, add, high));
        CHECK(!Desc::MatchTarget(d, add, dps, low));
        CHECK(Desc::MatchTarget(d, add, dps, high).has_value());
        CHECK(!Desc::MatchTarget(d, add, tank, high));          // the tank stays on her
        CHECK(!Desc::MatchTarget(d, add, healer, high));
        if (std::optional<std::size_t> const m = Desc::MatchTarget(d, add, dps, high))
            CHECK(d.targets[*m].priority > 0);
    }

    // ==== Dire Maul West (WP G1-W: §3.9 rows 5-9) ====

    float Bearing(Geo::Vec3 const& v)
    {
        float deg = std::atan2(v.y, v.x) * 180.f / 3.14159265f;
        return deg < 0.f ? deg + 360.f : deg;
    }

    // ---- the drill, the tag block and the bars ----

    void TestWestDefs()
    {
        CHECK(West().cycleMs == Drill::kDmwCycleMs && West().defaultCycles == Drill::kDmwCycles);
        CHECK(Drill::RunLengthMs(West(), West().defaultCycles) == 300000u);
        CHECK(!West().ownerAtCreature);
        for (Drill::Step const& s : West().steps)
        {
            std::string_view const c = Drill::Value(s.line, "cycle").value_or("");
            CHECK(c.size() == 3 && c.substr(1) == "/5" && c[0] >= '0' && c[0] <= '4');
            CHECK(!Is(s.line, "weak", "1"));        // no Build spec row of rows 5-9 gives Weakened
        }
        for (std::uint32_t c = 0; c < Drill::kDmwCycles; ++c)
        {
            std::vector<At> const steps = WCycle(c);
            CHECK(!steps.empty());
            std::uint32_t last = 0;
            for (At const& a : steps)
            {
                CHECK(a.startMs >= last);
                last = a.startMs;
                CHECK(EndMs(a) <= static_cast<float>(Drill::kDmwCycleMs));
            }
        }
    }

    bool DrillOnly(std::string_view shape)
    {
        return shape == "marker" || shape == "chase" || shape == "blink";
    }

    void TestWestTags()
    {
        std::set<std::uint32_t> used;
        for (Drill::Step const& s : West().steps)
        {
            if (DrillOnly(ShapeOf(s.line)))
                continue;
            std::uint32_t const t = Tag(s.line);
            CHECK(t >= Drill::kDmwFirstTag && t <= Drill::kDmwLastTag);
            used.insert(t);
        }
        // Each boss its own block: Tendris 510-519, Illyanna 520-527, Kalendris 528-535, the Prince 536-543,
        // Immol'thar 544-549.
        std::uint32_t const lo[] = { 510, 520, 528, 536, 544 };
        std::uint32_t const hi[] = { 519, 527, 535, 543, 549 };
        for (std::uint32_t c = 0; c < Drill::kDmwCycles; ++c)
            for (At const& a : WCycle(c))
                if (!DrillOnly(ShapeOf(a.line)))
                    CHECK(Tag(a.line) >= lo[c] && Tag(a.line) <= hi[c]);
        std::set<std::uint32_t> const bar = Set(Drill::kDmwBarTags);
        std::set<std::uint32_t> const group = Set(Drill::kDmwGroupTags);
        std::set<std::uint32_t> const reported = Set(Drill::kDmwReportedTags);
        CHECK(Disjoint(bar, group) && Disjoint(bar, reported) && Disjoint(group, reported));
        std::set<std::uint32_t> all = bar;
        all.insert(group.begin(), group.end());
        all.insert(reported.begin(), reported.end());
        CHECK(all == used);
        CHECK(Set(Drill::kDmwReferenceTags) == bar);
        // Row 9 (the hard mode) is reported only; the Park target never posts (nobody is eligible).
        for (std::uint32_t t = Drill::kDmwTagForge; t <= Drill::kDmwLastTag; ++t)
            CHECK(!bar.count(t) && !group.count(t));
        CHECK(reported.count(Drill::kDmwTagBedPark) && reported.count(Drill::kDmwTagForge));
        // D5 picked 510-516 first (TendrisLogic.h kTag*): the drill keeps its numbers; 515, 516 and 524 stay live only.
        CHECK(Drill::kDmwTagBedPark == 510 && Drill::kDmwTagTrample == 511 && Drill::kDmwTagEntangle == 512
            && Drill::kDmwTagProtTrample == 513 && Drill::kDmwTagSeed == 514);
        CHECK(!used.count(515) && !used.count(516) && !used.count(524));
        // The block follows East's and ends below North's (550).
        CHECK(Drill::kDmwFirstTag == Drill::kDmeLastTag + 1 && Drill::kDmwLastTag == 549u);
        for (Drill::Def const& d : Drill::All())
        {
            if (&d == &West())
                continue;
            for (Drill::Step const& s : d.steps)
            {
                std::uint32_t const t = Tag(s.line);
                CHECK(t < Drill::kDmwFirstTag || t > Drill::kDmwLastTag);
            }
        }
        for (Drill::Step const& s : West().steps)
            if (ShapeOf(s.line) == "marker")
                CHECK(Size(s.line) >= 0.f && Size(s.line) <= 1.f);
    }

    // ---- row 5, Tendris ----

    void TestTendris()
    {
        std::vector<At> const c = WCycle(0);
        std::vector<At> const beds = Shaped(c, "circle", Drill::kDmwTagBedPark);
        std::vector<At> const tramples = Shaped(c, "circle", Drill::kDmwTagTrample);
        CHECK(beds.size() == 4 && tramples.size() == 4);
        for (std::size_t i = 0; i < tramples.size(); ++i)
        {
            std::string_view const l = tramples[i].line;
            CHECK(tramples[i].startMs == Drill::kDmwTrampleFirstMs + i * Drill::kDmwTrampleEveryMs);
            CHECK(Size(l) == Drill::kDmwTrampleYd && WarnMs(l) == static_cast<float>(Drill::kDmwTrampleCastMs));
            CHECK(Is(l, "anchor", "target") && !Has(l, "persist") && Is(l, "pct", "90"));
        }
        // Each bed a Park circle nobody is eligible for, 15-25 yd off his start, 15 s apart; hot after its 2 s
        // marker and over exactly as his next Trample starts casting.
        for (std::size_t i = 0; i < beds.size(); ++i)
        {
            std::string_view const l = beds[i].line;
            CHECK(beds[i].startMs == i * Drill::kDmwBedEveryMs);
            CHECK(Size(l) == Drill::kDmwBedYd && WarnMs(l) == static_cast<float>(Drill::kDmwBedMarkerMs));
            CHECK(Is(l, "park", "1") && Is(l, "aura", "205009:9:9") && Is(l, "pct", "0") && Is(l, "tele", "0"));
            CHECK(!Has(l, "at") && !Has(l, "anchor"));       // a fixed spot in the hall (the run frame)
            float const d = Dist(ShiftOf(l), {});
            CHECK(d >= Drill::kDmwBedMinYd && d <= Drill::kDmwBedMaxYd);
            std::optional<float> next;
            for (At const& t : tramples)
                if (static_cast<float>(t.startMs) > HotFrom(beds[i]) && !next)
                    next = static_cast<float>(t.startMs);
            CHECK(next.has_value() && next && EndMs(beds[i]) == *next);
        }
        // The stand-in chases its tank all cycle.
        std::vector<At> const chase = Shaped(c, "chase");
        CHECK(chase.size() == 1 && chase[0].startMs == 0 && EndMs(chase[0]) >= EndMs(tramples.back()) - 1000.f);
        // Seeds: eight as the first Trample lands (two sets of four, the second resolving after the first's dwell),
        // four as the third lands; one seat each, never the tank, held 2 s, 16 yd round him (outside his Trample).
        std::vector<At> const seeds = Shaped(c, "soak", Drill::kDmwTagSeed);
        CHECK(seeds.size() == 12);
        std::uint32_t first = 0;
        std::uint32_t third = 0;
        for (At const& s : seeds)
        {
            std::string_view const l = s.line;
            CHECK(Size(l) == Drill::kDmwSeedYd && Key(l, "need", 0.f) == 1.f && Is(l, "role", "nontank"));
            CHECK(Is(l, "oneclaim", "1") && Is(l, "at", "target") && !Has(l, "mark"));
            CHECK(Key(l, "persist", 0.f) == static_cast<float>(Drill::kDmwSeedDwellMs));
            CHECK(std::fabs(Dist(ShiftOf(l), {}) - Drill::kDmwSeedRingYd) < 0.05f);
            CHECK(Drill::kDmwSeedRingYd - Drill::kDmwSeedYd > Drill::kDmwTrampleYd);
            if (static_cast<float>(s.startMs) == HotFrom(tramples[0]))
                ++first;
            else if (tramples.size() > 2 && static_cast<float>(s.startMs) == HotFrom(tramples[2]))
                ++third;
        }
        CHECK(first == Drill::kDmwMaxSeeds && third == 4);
        // The first eight: four resolve first, four after the first four's dwell plus a 2 s walk; seeds resolving
        // together stand at least two radii apart.
        std::vector<At> early;
        std::vector<At> late;
        for (At const& s : seeds)
            if (static_cast<float>(s.startMs) == HotFrom(tramples[0]))
                (WarnMs(s.line) == 5000.f ? early : late).push_back(s);
        CHECK(early.size() == 4 && late.size() == 4);
        if (!early.empty() && !late.empty())
            CHECK(HotFrom(late[0]) >= EndMs(early[0]) + 2000.f);
        for (std::vector<At> const* set : { &early, &late })
            for (std::size_t i = 0; i < set->size(); ++i)
                for (std::size_t j = i + 1; j < set->size(); ++j)
                    CHECK(WarnMs((*set)[i].line) == WarnMs((*set)[j].line)
                        && Dist(ShiftOf((*set)[i].line), ShiftOf((*set)[j].line)) >= 2.f * Drill::kDmwSeedYd);
        // Entangle: two fresh members every 15 s from 10 s; the Protector's Trample on the first bed every 10 s.
        std::vector<At> const entangles = Shaped(c, "circle", Drill::kDmwTagEntangle);
        CHECK(entangles.size() == 8);
        for (std::size_t i = 0; i < entangles.size(); ++i)
        {
            CHECK(entangles[i].startMs == 10000u + (i / 2) * Drill::kDmwEntangleEveryMs);
            CHECK(Size(entangles[i].line) == Drill::kDmwEntangleYd && Is(entangles[i].line, "at", "member")
                && Is(entangles[i].line, "pick", "fresh"));
        }
        std::vector<At> const prot = Shaped(c, "circle", Drill::kDmwTagProtTrample);
        CHECK(prot.size() == 4);
        for (std::size_t i = 0; i < prot.size(); ++i)
        {
            CHECK(prot[i].startMs == 25000u + i * 10000u && Size(prot[i].line) == Drill::kDmwProtTrampleYd);
            if (!beds.empty())
                CHECK(Dist(ShiftOf(prot[i].line), ShiftOf(beds[0].line)) < kEps);
        }
    }

    // ---- row 6's shapes, Illyanna and Ferra ----

    void TestIllyanna()
    {
        std::vector<At> const c = WCycle(1);
        std::vector<At> const traps = Shaped(c, "mine", Drill::kDmwTagTrap);
        CHECK(traps.size() == 6);
        for (std::size_t i = 0; i < traps.size(); ++i)
        {
            std::string_view const l = traps[i].line;
            CHECK(traps[i].startMs == 4000u + i * Drill::kDmwTrapEveryMs);
            CHECK(traps[i].startMs < Drill::kDmwUnleashedAtMs);         // she throws them while she lives
            CHECK(Size(l) == Drill::kDmwTrapYd && WarnMs(l) == static_cast<float>(Drill::kDmwTrapArmMs));
            CHECK(Is(l, "at", "member") && Key(l, "away", 0.f) == Drill::kDmwTrapAwayYd);
            CHECK(Drill::kDmwTrapAwayYd + Drill::kDmwTrapYd <= 9.f);    // within 8 yd of the member, edge in
            CHECK(EndMs(traps[i]) == static_cast<float>(Drill::kDmwTrapsUntilMs));
        }
        std::vector<At> const sicem = Shaped(c, "line", Drill::kDmwTagSicEm);
        CHECK(sicem.size() == 2);
        for (At const& a : sicem)
        {
            std::string_view const l = a.line;
            CHECK(Key(l, "width", 0.f) == Drill::kDmwSicEmWidthYd && Key(l, "past", 0.f) == Drill::kDmwSicEmPastYd);
            CHECK(Is(l, "at", "target") && Is(l, "to", "member") && Is(l, "pick", "nontank") && Is(l, "reach", "1"));
            CHECK(WarnMs(l) == static_cast<float>(Drill::kDmwSicEmMs) && Size(l) <= 1.f);
        }
        std::vector<At> const volleys = Shaped(c, "circle", Drill::kDmwTagVolley);
        CHECK(volleys.size() == 2);
        for (At const& a : volleys)
            CHECK(Size(a.line) == Drill::kDmwVolleyYd && Key(a.line, "persist", 0.f) == Drill::kDmwVolleyMs
                && Is(a.line, "at", "member"));
        if (volleys.size() == 2)
            CHECK(volleys[1].startMs - volleys[0].startMs == 20000u);
        // Unleashed: Ferra's charges every 8 s once Illyanna is dead.
        std::vector<At> const charges = Shaped(c, "line", Drill::kDmwTagCharge);
        CHECK(charges.size() == 3);
        for (std::size_t i = 0; i < charges.size(); ++i)
        {
            std::string_view const l = charges[i].line;
            CHECK(charges[i].startMs == Drill::kDmwUnleashedAtMs + 2000u + i * Drill::kDmwChargeEveryMs);
            CHECK(WarnMs(l) == static_cast<float>(Drill::kDmwChargeMs) && Is(l, "at", "target")
                && Is(l, "to", "member") && Is(l, "reach", "1"));
            // R-1-W n4: the live heroic charge (70%, any member, the tank too, 5 yd past the mark)
            CHECK(Is(l, "pick", "any") && Key(l, "past", 0.f) == Drill::kDmwSicEmPastYd
                && Key(l, "pct", 0.f) == Drill::kDmwChargePct && Key(l, "tankpct", 0.f) == Drill::kDmwChargePct);
        }
        std::vector<At> const chase = Shaped(c, "chase");
        CHECK(chase.size() == 1 && chase[0].startMs == 0);
    }

    // ---- row 7's shapes, Kalendris ----

    void TestKalendris()
    {
        std::vector<At> const c = WCycle(2);
        std::vector<At> const spreads = Shaped(c, "spread", Drill::kDmwTagPainSpread);
        std::vector<At> const jumps = Shaped(c, "runout", Drill::kDmwTagPainRunOut);
        std::vector<At> const walks = Shaped(c, "stack", Drill::kDmwTagPainWalk);
        std::vector<At> const markers = Shaped(c, "marker");
        CHECK(spreads.size() == 2 && jumps.size() == 3 && walks.size() == 1);
        for (At const& s : spreads)
        {
            CHECK(Size(s.line) == Drill::kDmwPainSpreadYd && Is(s.line, "role", "rangedheal")
                && Is(s.line, "pct", "0"));
            // a Pain is out from the Spread's start: a marker 1 at the same moment
            bool pain = false;
            for (At const& m : markers)
                if (m.startMs == s.startMs && Size(m.line) == 1.f)
                    pain = true;
            CHECK(pain);
        }
        for (std::size_t i = 0; i < jumps.size(); ++i)
        {
            std::string_view const l = jumps[i].line;
            CHECK(Size(l) == Drill::kDmwPainSpreadYd && Is(l, "self", "205009:1") && Is(l, "rider", "205009"));
            // every jump inside a Spread window, 12 s after the Pain or the last jump
            bool inside = false;
            for (At const& s : spreads)
                if (jumps[i].startMs >= s.startMs && EndMs(jumps[i]) <= EndMs(s))
                    inside = true;
            CHECK(inside);
        }
        CHECK(jumps.size() == 3 && jumps[1].startMs - jumps[0].startMs == Drill::kDmwPainJumpEveryMs);
        if (!walks.empty())
        {
            std::string_view const l = walks[0].line;
            CHECK(walks[0].startMs == Drill::kDmwSplitAtMs);
            CHECK(Size(l) == Drill::kDmwMagisterYd && Is(l, "anchor", "target") && Is(l, "aura", "205009:1"));
            CHECK(AuraMax(l) == -1.f && Has(l, "persist"));        // every carrier, however many jumps it took
            // no jump and no Spread while the carriers walk in; dispelled (Marked off) once the walk ends
            for (At const& j : jumps)
                CHECK(EndMs(j) <= static_cast<float>(walks[0].startMs) || j.startMs >= EndMs(walks[0]));
            for (At const& s : spreads)
                CHECK(EndMs(s) <= static_cast<float>(walks[0].startMs) || s.startMs >= EndMs(walks[0]));
            bool dispelled = false;
            for (At const& m : markers)
                if (Size(m.line) == 0.f && static_cast<float>(m.startMs) == EndMs(walks[0]))
                    dispelled = true;
            CHECK(dispelled);
        }
        CHECK(!markers.empty() && Size(markers.back().line) == 0.f);
    }

    // ---- row 8, the Prince ----

    void TestPrince()
    {
        std::vector<At> const c = WCycle(3);
        std::vector<At> const streams = Shaped(c, "soak", Drill::kDmwTagStream);
        CHECK(streams.size() == 5);
        for (At const& s : streams)
        {
            std::string_view const l = s.line;
            CHECK(Size(l) == Drill::kDmwStreamWidthYd && Is(l, "shape", "line") && Is(l, "to", "target"));
            CHECK(Key(l, "need", 0.f) == 1.f && Is(l, "oneclaim", "1") && Is(l, "aura", "205009:0:0")
                && Is(l, "mark", "1"));
            CHECK(Key(l, "persist", 0.f) == static_cast<float>(Drill::kDmwStreamHoldMs));
            CHECK(std::fabs(Dist(ShiftOf(l), {}) - Drill::kDmwStreamYd) < kEps);
        }
        if (streams.size() == 5)
        {
            // heroic pairs on opposite sides, 25 s apart; then one normal stream with the healer last
            for (std::size_t i = 0; i < 4; i += 2)
            {
                CHECK(streams[i].startMs == streams[i + 1].startMs);
                Geo::Vec3 const a = ShiftOf(streams[i].line);
                Geo::Vec3 const b = ShiftOf(streams[i + 1].line);
                CHECK(std::fabs(a.x + b.x) < kEps && std::fabs(a.y + b.y) < kEps);
                CHECK(!Has(streams[i].line, "last"));
            }
            CHECK(streams[2].startMs - streams[0].startMs == Drill::kDmwStreamEveryMs);
            CHECK(Is(streams[4].line, "last", "healer"));
            // Overcharged ends between the second pair and the normal stream
            bool cleared = false;
            for (At const& m : Shaped(c, "marker"))
                if (Size(m.line) == 0.f && static_cast<float>(m.startMs) >= EndMs(streams[2])
                    && m.startMs < streams[4].startMs)
                    cleared = true;
            CHECK(cleared);
        }
        std::vector<At> const quiets = Shaped(c, "quiet", Drill::kDmwTagCounterspell);
        CHECK(quiets.size() == 3);
        for (std::size_t i = 0; i < quiets.size(); ++i)
            CHECK(quiets[i].startMs == 14000u + i * Drill::kDmwCounterspellEveryMs && Size(quiets[i].line) == 0.f);
        // R2 B: Flame Sweep hits the tank: a cone on the stand-in turning with it, never a tank-exempt frontal.
        CHECK(Shaped(c, "frontal", Drill::kDmwTagFlameSweep).empty());
        std::vector<At> const sweeps = Shaped(c, "cone", Drill::kDmwTagFlameSweep);
        std::vector<At> const lances = Shaped(c, "line", Drill::kDmwTagFrostLance);
        std::vector<At> const steps = Shaped(c, "circle", Drill::kDmwTagArcaneStep);
        CHECK(sweeps.size() == 3 && lances.size() == 3 && steps.size() == 1);
        for (At const& a : sweeps)
            CHECK(Size(a.line) == Drill::kDmwFlameSweepYd && Is(a.line, "angle", "180")
                && Is(a.line, "anchor", "target") && Is(a.line, "follow", "1") && Is(a.line, "tankpct", "90")
                && !Has(a.line, "exempt"));
        for (At const& a : lances)
            CHECK(Size(a.line) == Drill::kDmwFrostLanceYd && Key(a.line, "width", 0.f) == Drill::kDmwFrostLanceWidthYd
                && Is(a.line, "to", "member") && Is(a.line, "pick", "tank") && Is(a.line, "fix", "1"));
        // Arcane Step: he appears behind a member, the circle on him, then home before the next stream
        std::vector<At> const blinks = Shaped(c, "blink");
        CHECK(blinks.size() == 2);
        if (steps.size() == 1 && blinks.size() == 2)
        {
            CHECK(Size(steps[0].line) == Drill::kDmwArcaneStepYd && Is(steps[0].line, "anchor", "target"));
            CHECK(blinks[0].startMs == steps[0].startMs && Is(blinks[1].line, "home", "1"));
            CHECK(static_cast<float>(blinks[1].startMs) >= HotFrom(steps[0]));
            for (At const& s : streams)
                CHECK(s.startMs >= blinks[1].startMs || EndMs(s) <= static_cast<float>(blinks[0].startMs));
        }
        // No finisher lands while a stream is held, and none inside a Quiet window's end.
        std::vector<At> finishers = sweeps;
        finishers.insert(finishers.end(), lances.begin(), lances.end());
        finishers.insert(finishers.end(), steps.begin(), steps.end());
        for (At const& f : finishers)
            for (At const& s : streams)
                CHECK(HotFrom(f) <= static_cast<float>(s.startMs) || HotFrom(f) >= EndMs(s));
    }

    // ---- row 9, Immol'thar hard mode ----

    void TestImmolthar()
    {
        std::vector<At> const c = WCycle(4);
        std::vector<At> const forges = Shaped(c, "soak", Drill::kDmwTagForge);
        CHECK(forges.size() == 4);
        for (At const& f : forges)
        {
            std::string_view const l = f.line;
            CHECK(Size(l) == Drill::kDmwForgeYd && Key(l, "need", 0.f) == 1.f && Is(l, "role", "dps")
                && Is(l, "aura", "205009:0:0"));
            CHECK(Key(l, "persist", 0.f) == static_cast<float>(Drill::kDmwForgeMs));
            Geo::Vec3 const p = ShiftOf(l);
            CHECK(std::fabs(Dist(p, {}) - Drill::kDmwPylonRingYd) < 0.05f);
            float const b = std::fmod(Bearing(p) + 0.5f, Drill::kDmwPylonApartDeg);
            CHECK(b < 1.f);                         // on one of the five pylons
        }
        // one dwell job at a time
        for (std::size_t i = 1; i < forges.size(); ++i)
            CHECK(static_cast<float>(forges[i].startMs) >= EndMs(forges[i - 1]));
        // The gaze is out (Marked 1) from the start and off at the end.
        std::vector<At> const markers = Shaped(c, "marker");
        CHECK(markers.size() == 2 && markers[0].startMs == 0 && Size(markers[0].line) == 1.f
            && Size(markers.back().line) == 0.f);
        // A Portal lands on the second pylon while it is held; the same pylon is named again after the Trample.
        std::vector<At> const portals = Shaped(c, "circle", Drill::kDmwTagPortal);
        std::vector<At> const tramples = Shaped(c, "circle", Drill::kDmwTagImTrample);
        CHECK(portals.size() == 2 && tramples.size() == 6);
        if (portals.size() == 2 && forges.size() == 4 && tramples.size() == 6)
        {
            CHECK(Size(portals[0].line) == Drill::kDmwPortalYd && Size(portals[1].line) == Drill::kDmwPortalYd);
            CHECK(Dist(ShiftOf(portals[0].line), ShiftOf(forges[1].line)) < kEps);
            CHECK(HotFrom(portals[0]) > HotFrom(forges[1]) && HotFrom(portals[0]) < EndMs(forges[1]));
            CHECK(Dist(ShiftOf(forges[2].line), ShiftOf(forges[1].line)) < kEps);
            CHECK(static_cast<float>(forges[2].startMs) >= EndMs(tramples[2]));
            CHECK(Is(portals[1].line, "at", "member"));
            // Each Portal's Trample: three stomps 2 s apart, 3 yd wider each, 4 s after it lands.
            for (std::size_t p = 0; p < 2; ++p)
                for (std::size_t k = 0; k < 3; ++k)
                {
                    At const& t = tramples[3 * p + k];
                    CHECK(static_cast<float>(t.startMs) == HotFrom(portals[p]) + Drill::kDmwImTrampleAfterPortalMs
                        + k * Drill::kDmwImTrampleApartMs);
                    CHECK(Size(t.line) == Drill::kDmwImTrampleYd + k * Drill::kDmwImTrampleGrowYd);
                    CHECK(Is(t.line, "anchor", "target"));
                }
            // No forge is held while a Trample reaches its pylon.
            for (At const& f : forges)
                for (At const& t : tramples)
                    if (Size(t.line) >= Drill::kDmwPylonRingYd - Drill::kDmwForgeYd)
                        CHECK(HotFrom(t) < HotFrom(f) || HotFrom(t) > EndMs(f));
        }
        // Chain Snap: from him toward the first forged pylon (bearing 0), 30 s after that forge.
        std::vector<At> const snaps = Shaped(c, "line", Drill::kDmwTagChainSnap);
        CHECK(snaps.size() == 1);
        if (snaps.size() == 1 && !forges.empty())
        {
            std::string_view const l = snaps[0].line;
            CHECK(Size(l) == Drill::kDmwPylonRingYd && Key(l, "width", 0.f) == Drill::kDmwChainSnapWidthYd);
            CHECK(!Has(l, "to") && !Has(l, "offset") && !Has(l, "shift"));
            CHECK(Bearing(ShiftOf(forges[0].line)) < 0.5f);
            CHECK(static_cast<float>(snaps[0].startMs) == EndMs(forges[0]) + Drill::kDmwChainSnapAfterMs);
        }
    }

    // ---- row 6's kill order: Die Together ----

    void TestDieTogether()
    {
        Drill::ProgramDef const* pd = Drill::FindProgramDrill("dire-maul-die-together");
        CHECK(pd != nullptr && pd && !pd->listed);
        std::string err;
        std::optional<Drill::Program> const p = Drill::ParseProgram("dire-maul-die-together", err);
        CHECK(p.has_value() && err.empty());
        if (!p)
        {
            std::printf("  dire-maul-die-together: %s\n", err.c_str());
            return;
        }
        CHECK(p->loopMs == 38000u);         // 34 s and the program gap: DRILL_BARS cycle_ms 38000
        std::vector<std::uint32_t> phases;
        std::vector<std::uint32_t> phaseAt;
        std::set<std::uint32_t> adds;
        for (Drill::ProgramEntry const& e : p->entries)
        {
            if (e.kind == Drill::EntryKind::Describe)
            {
                CHECK(e.preset && std::string_view(e.preset->name) == "dire-maul-die-together");
                phases.push_back(e.phase.value_or(0));
                phaseAt.push_back(e.startMs);
            }
            if (e.kind == Drill::EntryKind::Add)
            {
                adds.insert(e.unitEntry);
                CHECK(e.count == 1 && e.ttlMs == 34000);
            }
        }
        CHECK(adds == std::set<std::uint32_t>({ Ids::NPC_DRILL_CASTER, Ids::NPC_DRILL_ADD }));
        CHECK(phases == std::vector<std::uint32_t>({ 1, 2 }));
        if (phaseAt.size() == 2)
            CHECK(phaseAt[1] - phaseAt[0] == 4000u);

        Desc::Preset const* preset = Desc::FindPreset("dire-maul-die-together");
        CHECK(preset != nullptr);
        if (!preset)
            return;
        Descriptor const d = preset->build();
        CHECK(d.phase == 1);
        Desc::UnitFacts ferra;
        ferra.guid = 7;
        ferra.entry = Ids::NPC_DRILL_ADD;
        Desc::UnitFacts illyanna;
        illyanna.guid = 8;
        illyanna.entry = Ids::NPC_DRILL_CASTER;
        Desc::BotFacts dps;
        Desc::BotFacts tank;
        tank.tank = true;
        Desc::BotFacts healer;
        healer.healer = true;
        Desc::Context above;
        above.phase = 1;
        Desc::Context below;
        below.phase = 2;
        // Above 35%: Ferra first, then Illyanna, neither a group.
        std::optional<std::size_t> const f1 = Desc::MatchTarget(d, ferra, dps, above);
        std::optional<std::size_t> const i1 = Desc::MatchTarget(d, illyanna, dps, above);
        CHECK(f1 && i1);
        if (f1 && i1)
        {
            CHECK(d.targets[*f1].priority > d.targets[*i1].priority);
            CHECK(!d.targets[*f1].Together() && !d.targets[*i1].Together());
        }
        // Below: one group by one key (entry), same priority, leveled and evened; never the tank or the healer.
        std::optional<std::size_t> const f2 = Desc::MatchTarget(d, ferra, dps, below);
        std::optional<std::size_t> const i2 = Desc::MatchTarget(d, illyanna, dps, below);
        CHECK(f2 && i2);
        if (f2 && i2)
        {
            TargetEntry const& a = d.targets[*f2];
            TargetEntry const& b = d.targets[*i2];
            CHECK(a.Group() && b.Group() && a.priority == b.priority);
            CHECK(a.partnerEntries == std::vector<std::uint32_t>({ Ids::NPC_DRILL_CASTER }));
            CHECK(b.partnerEntries == std::vector<std::uint32_t>({ Ids::NPC_DRILL_ADD }));
            CHECK(a.partnerUnits.empty() && b.partnerUnits.empty());
            CHECK(a.togetherPct == Desc::DrillPresets::kDieTogetherLevelPct
                && a.evenPct == Desc::DrillPresets::kDieTogetherEvenPct && b.evenPct == a.evenPct);
            CHECK(a.evenPct > 0.f && a.evenPct < a.togetherPct);
        }
        CHECK(!Desc::MatchTarget(d, ferra, tank, below) && !Desc::MatchTarget(d, illyanna, healer, below));
    }

    // ---- row 7's descriptor: the dispel hold and the body split ----

    void TestKalendrisProgram()
    {
        Drill::ProgramDef const* pd = Drill::FindProgramDrill("dire-maul-kalendris");
        CHECK(pd != nullptr && pd && !pd->listed);
        std::string err;
        std::optional<Drill::Program> const p = Drill::ParseProgram("dire-maul-kalendris", err);
        CHECK(p.has_value() && err.empty());
        if (!p)
        {
            std::printf("  dire-maul-kalendris: %s\n", err.c_str());
            return;
        }
        CHECK(p->loopMs == 52000u);         // 48 s and the program gap: DRILL_BARS cycle_ms 52000
        std::vector<std::uint32_t> phases;
        std::vector<std::uint32_t> phaseAt;
        std::uint32_t debuffs = 0;
        std::uint32_t adds = 0;
        for (Drill::ProgramEntry const& e : p->entries)
        {
            if (e.kind == Drill::EntryKind::Describe)
            {
                CHECK(e.preset && std::string_view(e.preset->name) == "dire-maul-kalendris");
                phases.push_back(e.phase.value_or(0));
                phaseAt.push_back(e.startMs);
            }
            if (e.kind == Drill::EntryKind::Debuff)
            {
                ++debuffs;
                CHECK(e.spellId == Ids::SPELL_DRILL_DEBUFF_MAGIC && e.count == 2);
            }
            if (e.kind == Drill::EntryKind::Add)
            {
                ++adds;
                CHECK(e.unitEntry == Ids::NPC_DRILL_ADD && e.ttlMs == 12000);
                CHECK(phaseAt.size() == 3 && e.startMs >= phaseAt.back());     // the Magister: phase 3 only
            }
        }
        CHECK(phases == std::vector<std::uint32_t>({ 1, 2, 3 }) && debuffs == 4 && adds == 2);
        if (phaseAt.size() == 3)
            CHECK(phaseAt[1] - phaseAt[0] == 12000u && phaseAt[2] - phaseAt[1] == 12000u);

        Desc::Preset const* preset = Desc::FindPreset("dire-maul-kalendris");
        CHECK(preset != nullptr);
        if (!preset)
            return;
        Descriptor const d = preset->build();
        CHECK(d.phase == 1);
        std::optional<std::size_t> const di = Desc::FindDispel(d, Ids::SPELL_DRILL_DEBUFF_MAGIC);
        CHECK(di.has_value());
        if (di)
        {
            Condition const& when = d.dispels[*di].when;
            std::uint32_t const pain = Ids::SPELL_DRILL_DEBUFF_MAGIC;
            Desc::UnitFacts alone;
            alone.player = true;
            Desc::UnitFacts crowded = alone;
            crowded.nearLacking = { { pain, 12.f } };
            Desc::UnitFacts atMagister = alone;
            atMagister.near = { { Ids::NPC_DRILL_ADD, 8.f } };
            Desc::UnitFacts farMagister = alone;
            farMagister.near = { { Ids::NPC_DRILL_ADD, 12.f } };
            Desc::UnitFacts crowdedAtMagister = atMagister;
            crowdedAtMagister.nearLacking = { { pain, 5.f } };
            Desc::Context normal;
            normal.phase = 1;
            Desc::Context shadow;
            shadow.phase = Desc::DrillPresets::kKalendrisShadowPhase;
            Desc::Context split;
            split.phase = Desc::DrillPresets::kKalendrisSplitPhase;
            // the normal hold: dispelled alone, held with a Pain-free player within 15 yd
            CHECK(Desc::Holds(when, alone, normal) && !Desc::Holds(when, crowded, normal));
            Desc::UnitFacts edge = alone;
            edge.nearLacking = { { pain, 16.f } };
            CHECK(Desc::Holds(when, edge, normal));
            // Shadowform: never
            CHECK(!Desc::Holds(when, alone, shadow) && !Desc::Holds(when, atMagister, shadow));
            // from 75%: only within 10 yd of the Magister, and still never into a Pain-free player
            CHECK(!Desc::Holds(when, alone, split) && !Desc::Holds(when, farMagister, split));
            CHECK(Desc::Holds(when, atMagister, split) && !Desc::Holds(when, crowdedAtMagister, split));
        }
        // Weapon users (melee, hunters) on the Magister add first; spell users keep the owner (the Shade) above it.
        Desc::UnitFacts magister;
        magister.guid = 9;
        magister.entry = Ids::NPC_DRILL_ADD;
        Desc::BotFacts melee;
        melee.melee = true;
        Desc::BotFacts hunter;
        hunter.hunter = true;
        Desc::BotFacts caster;
        Desc::BotFacts tank;
        tank.tank = true;
        Desc::Context ctx;
        ctx.phase = Desc::DrillPresets::kKalendrisSplitPhase;
        for (Desc::BotFacts const* b : { &melee, &hunter })
        {
            std::optional<std::size_t> const m = Desc::MatchTarget(d, magister, *b, ctx);
            CHECK(m && d.targets[*m].priority > 0);
        }
        std::optional<std::size_t> const m = Desc::MatchTarget(d, magister, caster, ctx);
        CHECK(m && d.targets[*m].priority < 0);
        CHECK(!Desc::MatchTarget(d, magister, tank, ctx));
    }

    // ---- Dire Maul North (rows 10-16, WP G1-N) ----

    Drill::Def const& North()
    {
        static Drill::Def const* d = Drill::Find("dire-maul-north-shapes");
        return *d;
    }

    std::vector<At> NCycle(std::uint32_t cycle)
    {
        return CycleOf(North(), cycle);
    }

    bool NorthDrillOnly(std::string_view shape)
    {
        return shape == "marker" || shape == "chase" || shape == "stalk" || shape == "controls";
    }

    // A drill-only step's end: a chase's or a stalk's walk, a controls window (`<ms>` is its first number).
    float NEndMs(At const& a)
    {
        std::string_view const s = ShapeOf(a.line);
        if (s == "controls")
            return static_cast<float>(a.startMs) + Size(a.line);
        return EndMs(a);
    }

    // A fixed line's two ends in the run frame: `offset=` turns its facing and the axes of its shift=.
    std::pair<Geo::Vec3, Geo::Vec3> LineEnds(std::string_view line)
    {
        float const th = Key(line, "offset", 0.f) * Geo::kPi / 180.f;
        std::pair<float, float> const s = Pair(line, "shift");
        float const c = std::cos(th);
        float const n = std::sin(th);
        Geo::Vec3 const from{ s.first * c - s.second * n, s.first * n + s.second * c, 0.f };
        Geo::Vec3 const to{ from.x + Size(line) * c, from.y + Size(line) * n, 0.f };
        return { from, to };
    }

    bool OnAny(Geo::Vec3 const& p, std::vector<At> const& traps)
    {
        for (At const& t : traps)
            if (Dist(p, ShiftOf(t.line)) < 0.05f)
                return true;
        return false;
    }

    void TestNorthDefs()
    {
        CHECK(North().cycleMs == Drill::kDmnCycleMs && North().defaultCycles == Drill::kDmnCycles);
        CHECK(Drill::RunLengthMs(North(), North().defaultCycles) == 480000u);
        CHECK(!North().ownerAtCreature);
        for (Drill::Step const& s : North().steps)
        {
            std::string_view const c = Drill::Value(s.line, "cycle").value_or("");
            CHECK(c.size() == 3 && c.substr(1) == "/8" && c[0] >= '0' && c[0] <= '7');
            CHECK(!Is(s.line, "weak", "1"));        // no Build spec row of rows 10-16 gives Weakened
            // The selectors read Marked (drill) only.
            for (char const* key : { "aura", "self", "order" })
                if (std::optional<std::string_view> v = Drill::Value(s.line, key))
                    CHECK(v->substr(0, 6) == "205009");
        }
        for (std::uint32_t c = 0; c < Drill::kDmnCycles; ++c)
        {
            std::vector<At> const steps = NCycle(c);
            CHECK(!steps.empty());
            std::uint32_t last = 0;
            for (At const& a : steps)
            {
                CHECK(a.startMs >= last);
                last = a.startMs;
                CHECK(NEndMs(a) <= static_cast<float>(Drill::kDmnCycleMs));
            }
        }
    }

    void TestNorthTags()
    {
        std::set<std::uint32_t> used;
        for (Drill::Step const& s : North().steps)
        {
            if (NorthDrillOnly(ShapeOf(s.line)))
                continue;
            std::uint32_t const t = Tag(s.line);
            CHECK(t >= Drill::kDmnFirstTag && t <= Drill::kDmnLastTag);
            used.insert(t);
            // A judge=clear line posts its crossings under the next tag.
            if (Is(s.line, "judge", "clear"))
                used.insert(Drill::DropJudgeTag(t));
        }
        // Each boss its own block: Mol'dar 550-557, Kreeg 558-567, Fengus 568-575, Slip'kik 576-587, Kromcrush
        // 588-599, Gordok 600-615, Da Court 616-639 (two cycles).
        std::uint32_t const lo[] = { 550, 558, 568, 576, 588, 600, 616, 616 };
        std::uint32_t const hi[] = { 557, 567, 575, 587, 599, 615, 639, 639 };
        for (std::uint32_t c = 0; c < Drill::kDmnCycles; ++c)
            for (At const& a : NCycle(c))
                if (!NorthDrillOnly(ShapeOf(a.line)))
                    CHECK(Tag(a.line) >= lo[c] && Tag(a.line) <= hi[c]);
        std::set<std::uint32_t> const bar = Set(Drill::kDmnBarTags);
        std::set<std::uint32_t> const group = Set(Drill::kDmnGroupTags);
        std::set<std::uint32_t> const reported = Set(Drill::kDmnReportedTags);
        CHECK(Disjoint(bar, group) && Disjoint(bar, reported) && Disjoint(group, reported));
        std::set<std::uint32_t> all = bar;
        all.insert(group.begin(), group.end());
        all.insert(reported.begin(), reported.end());
        CHECK(all == used);
        CHECK(Set(Drill::kDmnReferenceTags) == bar);
        // The judges: the Yank's (gated) and the King's Yank's (reported) at DropJudgeTag of the drawn line.
        CHECK(Drill::DropJudgeTag(Drill::kDmnTagYank) == Drill::kDmnTagYankCrossed);
        CHECK(Drill::DropJudgeTag(Drill::kDmnTagKingYank) == Drill::kDmnTagKingYankCrossed);
        CHECK(bar.count(Drill::kDmnTagYankCrossed) && reported.count(Drill::kDmnTagYank));
        // Da Court (the hard mode) is reported only; 610 (the Spare Cleave) is live only.
        for (std::uint32_t t = Drill::kDmnTagOutOfBounds; t <= Drill::kDmnLastTag; ++t)
            CHECK(!bar.count(t) && !group.count(t));
        CHECK(!used.count(Drill::kDmnTagSpareCleave));
        CHECK(group.count(Drill::kDmnTagMug) && group.count(Drill::kDmnTagOrder) && group.count(Drill::kDmnTagSetUp));
        // The block follows West's; the report's fixed numbers (D10-D12 picked theirs from it).
        CHECK(Drill::kDmnFirstTag == Drill::kDmwLastTag + 1 && Drill::kDmnLastTag == 639u);
        CHECK(Drill::kDmnTagDoor == 550 && Drill::kDmnTagMug == 558 && Drill::kDmnTagChase == 568
            && Drill::kDmnTagIceTrap == 576 && Drill::kDmnTagGotcha == 584 && Drill::kDmnTagSmash == 588
            && Drill::kDmnTagGordokCharge == 600 && Drill::kDmnTagOrderCharge == 636);
        for (Drill::Def const& d : Drill::All())
        {
            if (&d == &North())
                continue;
            for (Drill::Step const& s : d.steps)
            {
                std::uint32_t const t = Tag(s.line);
                CHECK(t < Drill::kDmnFirstTag || t > Drill::kDmnLastTag);
            }
        }
        for (Drill::Step const& s : North().steps)
            if (ShapeOf(s.line) == "marker")
                CHECK(Size(s.line) >= 0.f && Size(s.line) <= 1.f);
    }

    // ---- row 10, Mol'dar ----

    void TestMoldar()
    {
        std::vector<At> const c = NCycle(0);
        std::vector<At> const door = Shaped(c, "frontal", Drill::kDmnTagDoor);
        CHECK(door.size() == 1);
        if (door.size() == 1)
        {
            std::string_view const l = door[0].line;
            CHECK(Size(l) == Drill::kDmnDoorYd && Is(l, "angle", "180") && Is(l, "pct", "0"));
            CHECK(EndMs(door[0]) == static_cast<float>(Drill::kDmnDoorBreaksMs));
        }
        // Every charge lane rides a geometric Hide (six pillars 20 yd round him) drawn on the same member, the lane
        // sparing its target.
        std::vector<At> const hides = Shaped(c, "hide", Drill::kDmnTagBait);
        std::vector<At> lanes = Shaped(c, "line", Drill::kDmnTagCharge);
        std::vector<At> const chain = Shaped(c, "line", Drill::kDmnTagChargeChain);
        CHECK(lanes.size() == 1 && chain.size() == 5 && hides.size() == 6);
        lanes.insert(lanes.end(), chain.begin(), chain.end());
        for (At const& l : lanes)
        {
            CHECK(Is(l.line, "pick", "same") && Is(l.line, "exempt", "target") && Is(l.line, "to", "member"));
            CHECK(Key(l.line, "width", 0.f) == Drill::kDmnChargeWidthYd);
            bool paired = false;
            for (At const& h : hides)
                paired = paired || h.startMs == l.startMs;
            CHECK(paired);
        }
        for (At const& h : hides)
        {
            CHECK(Is(h.line, "geo", "1") && Is(h.line, "only", "member"));
            CHECK(Key(h.line, "blockers", 0.f) == static_cast<float>(Drill::kDmnPillars)
                && Key(h.line, "apart", 0.f) == Drill::kDmnPillarRingYd);
        }
        // The chains: two lanes, then three, 1.5 s apart, a new player each (pick=other after the first).
        CHECK(chain[1].startMs - chain[0].startMs == Drill::kDmnChainApartMs);
        CHECK(chain[3].startMs - chain[2].startMs == Drill::kDmnChainApartMs
            && chain[4].startMs - chain[3].startMs == Drill::kDmnChainApartMs);
        std::vector<At> const bash = Shaped(c, "frontal", Drill::kDmnTagShieldBash);
        CHECK(bash.size() == 2);
        for (At const& b : bash)
            CHECK(b.startMs >= Drill::kDmnDoorBreaksMs && Size(b.line) == Drill::kDmnShieldBashYd);
    }

    // ---- row 11, Kreeg ----

    void TestKreeg()
    {
        std::vector<At> const c = NCycle(1);
        std::vector<At> const mugs = Shaped(c, "soak", Drill::kDmnTagMug);
        CHECK(mugs.size() == 8);        // rounds of 1, 2 and 3, then the Rum and the Firewater
        for (At const& m : mugs)
        {
            std::string_view const l = m.line;
            CHECK(Size(l) == Drill::kDmnMugYd && Key(l, "need", 0.f) == 1.f && Is(l, "oneclaim", "1"));
            CHECK(Is(l, "order", "205009:asc") && Is(l, "later", "tank") && Is(l, "last", "healer")
                && Is(l, "mark", "1"));
        }
        std::uint32_t const rounds[] = { 2000, 14000, 26000 };
        for (std::uint32_t r = 0; r < 3; ++r)
        {
            std::size_t n = 0;
            for (At const& m : mugs)
                n += m.startMs == rounds[r];
            CHECK(n == r + 1);
        }
        // The Rum: its drinker (the only Marked after a clean slate) runs out 8 within 4 s of the mug's resolve.
        std::vector<At> const rum = Shaped(c, "runout", Drill::kDmnTagRum);
        CHECK(rum.size() == 1);
        if (rum.size() == 1)
        {
            CHECK(Size(rum[0].line) == Drill::kDmnRumYd && Is(rum[0].line, "self", "205009:1"));
            bool fed = false;
            for (At const& m : mugs)
                fed = fed || (EndMs(m) <= static_cast<float>(rum[0].startMs)
                    && EndMs(m) + 4000.f >= static_cast<float>(rum[0].startMs));
            CHECK(fed);
        }
        std::vector<At> const fire = Shaped(c, "circle", Drill::kDmnTagFirewater);
        CHECK(fire.size() == 1);
        if (fire.size() == 1)
            CHECK(Size(fire[0].line) == Drill::kDmnFirewaterYd && Is(fire[0].line, "pick", "marked")
                && Is(fire[0].line, "drop", "away") && Is(fire[0].line, "anchor", "member"));
        CHECK(Shaped(c, "cone", Drill::kDmnTagSpit).size() == 2);
        CHECK(Shaped(c, "cone", Drill::kDmnTagLitSpit).size() == 1);
        std::vector<At> const ww = Shaped(c, "circle", Drill::kDmnTagWhirlwind);
        CHECK(ww.size() == 1 && Size(ww[0].line) == Drill::kDmnWhirlwindYd && Is(ww[0].line, "anchor", "target"));
    }

    // ---- row 12, Fengus ----

    void TestFengus()
    {
        std::vector<At> const c = NCycle(2);
        std::vector<At> const controls = Shaped(c, "controls");
        std::vector<At> const stalks = Shaped(c, "stalk");
        std::vector<At> const catches = Shaped(c, "circle", Drill::kDmnTagChase);
        CHECK(controls.size() == 1 && stalks.size() == 4 && catches.size() == 4);
        if (controls.size() != 1 || stalks.size() != 4 || catches.size() != 4)
            return;
        std::optional<Drill::ControlsStep> const ctl = Drill::ParseControls(Drill::StripPlanKeys(controls[0].line));
        CHECK(ctl && ctl->kinds == Drill::kControlsAll && ctl->protectYd == Drill::kDmnProtectYd);
        for (std::size_t i = 0; i < 4; ++i)
        {
            std::optional<Drill::StalkStep> const s = Drill::ParseStalk(Drill::StripPlanKeys(stalks[i].line));
            CHECK(s && s->mark && s->honor && std::fabs(s->speed - Drill::kDmnChaseSpeeds[i]) < 0.01f);
            CHECK(s && s->home == (i == 3));
            // Covered by the controls window; the catch circle rides the stand-in for the whole stalk.
            CHECK(stalks[i].startMs >= controls[0].startMs && NEndMs(stalks[i]) <= NEndMs(controls[0]));
            std::string_view const l = catches[i].line;
            CHECK(catches[i].startMs == stalks[i].startMs && EndMs(catches[i]) == NEndMs(stalks[i]));
            CHECK(Is(l, "flee", "1") && Is(l, "only", "member") && Is(l, "pick", "marked")
                && Is(l, "anchor", "target") && Size(l) == Drill::kDmnCatchYd);
        }
        // A marker hands out the chase 500 ms ahead; the tank and the healer are chased once each.
        std::vector<At> const markers = Shaped(c, "marker");
        std::size_t marks = 0;
        for (At const& m : markers)
            if (Size(m.line) == 1.f)
            {
                ++marks;
                bool leads = false;
                for (At const& s : stalks)
                    leads = leads || s.startMs == m.startMs + 500;
                CHECK(leads);
            }
        CHECK(marks == 4);
        for (At const& l : Shaped(c, "line", Drill::kDmnTagFengusCharge))
            CHECK(Is(l.line, "pick", "marked") && Key(l.line, "width", 0.f) == Drill::kDmnFengusChargeWidthYd);
    }

    // ---- row 13, Slip'kik ----

    void TestSlipkik()
    {
        std::vector<At> const c = NCycle(3);
        CHECK(Shaped(c, "chase").empty() && Shaped(c, "stalk").empty());     // the web stays where it was laid
        std::vector<At> traps = Shaped(c, "mine", Drill::kDmnTagIceTrap);
        for (std::uint32_t t : { Drill::kDmnTagFireTrap, Drill::kDmnTagSpringTrap })
            for (At const& a : Shaped(c, "mine", t))
                traps.push_back(a);
        CHECK(traps.size() == 5);
        for (At const& t : traps)
            CHECK(Size(t.line) == Drill::kDmnTrapYd && EndMs(t) == static_cast<float>(Drill::kDmnTrapsUntilMs));
        // Each wire runs from its new trap to an older one (both ends on trap centers) and lasts as long.
        std::vector<At> const wires = Shaped(c, "line", Drill::kDmnTagTripwire);
        CHECK(wires.size() == 4);
        for (At const& w : wires)
        {
            auto const [from, to] = LineEnds(w.line);
            CHECK(OnAny(from, traps) && OnAny(to, traps));
            CHECK(Key(w.line, "width", 0.f) == Drill::kDmnWireWidthYd && EndMs(w) == float(Drill::kDmnTrapsUntilMs));
        }
        // The Yank: a 2 yd line to the farthest (min=100), its target spared, carried along a clear line, judged.
        std::vector<At> const yanks = Shaped(c, "line", Drill::kDmnTagYank);
        CHECK(yanks.size() == 3);
        for (At const& y : yanks)
        {
            CHECK(Is(y.line, "judge", "clear") && Is(y.line, "drop", "clear,far") && Is(y.line, "pct", "0"));
            CHECK(Key(y.line, "min", 0.f) >= 100.f && Is(y.line, "exempt", "target")
                && Key(y.line, "width", 0.f) == Drill::kDmnYankWidthYd);
            bool hazard = false;        // something lasting to cross when it lands
            for (At const& t : traps)
                hazard = hazard || HotFrom(t) <= static_cast<float>(y.startMs);
            CHECK(hazard);
        }
        std::vector<At> const gotcha = Shaped(c, "circle", Drill::kDmnTagGotcha);
        CHECK(gotcha.size() == 1 && Is(gotcha[0].line, "exempt", "member") && Is(gotcha[0].line, "pick", "marked"));
        std::vector<At> const patch = Shaped(c, "circle", Drill::kDmnTagFirePatch);
        CHECK(patch.size() == 1 && Size(patch[0].line) == Drill::kDmnFirePatchYd && Key(patch[0].line, "persist", 0.f)
            == 20000.f);
    }

    // ---- row 14, Kromcrush ----

    void TestKromcrush()
    {
        std::vector<At> const c = NCycle(4);
        std::vector<At> const controls = Shaped(c, "controls");
        std::vector<At> const stalks = Shaped(c, "stalk");
        std::vector<At> const catches = Shaped(c, "circle", Drill::kDmnTagLittleOne);
        CHECK(controls.size() == 1 && stalks.size() == 1 && catches.size() == 1);
        if (controls.size() != 1 || stalks.size() != 1 || catches.size() != 1)
            return;
        std::optional<Drill::ControlsStep> const ctl = Drill::ParseControls(Drill::StripPlanKeys(controls[0].line));
        CHECK(ctl && ctl->kinds == (Drill::kControlsAll & ~Drill::kControlsTaunt)
            && ctl->protectYd == Drill::kDmnLittleOneProtectYd);
        CHECK(controls[0].startMs == Drill::kDmnLittleOneAtMs && NEndMs(stalks[0]) <= NEndMs(controls[0]));
        std::optional<Drill::StalkStep> const s = Drill::ParseStalk(Drill::StripPlanKeys(stalks[0].line));
        CHECK(s && s->mark && s->honor && s->home && s->speed == Drill::kDmnLittleOneSpeed);
        CHECK(Is(catches[0].line, "flee", "1") && EndMs(catches[0]) == NEndMs(stalks[0]));
        // The chases never overlap the stalk (one stand-in).
        for (At const& ch : Shaped(c, "chase"))
            CHECK(NEndMs(ch) <= static_cast<float>(stalks[0].startMs) || ch.startMs >= NEndMs(stalks[0]));
        std::vector<At> const orders = Shaped(c, "cast", Drill::kDmnTagOrder);
        CHECK(orders.size() == 3);
        for (At const& o : orders)
            CHECK(Is(o.line, "kick", "1"));
        CHECK(Shaped(c, "circle", Drill::kDmnTagSmash).size() == 6);
        CHECK(Shaped(c, "frontal", Drill::kDmnTagMortalCleave).size() == 3);
    }

    // ---- row 15, Gordok ----

    void TestGordok()
    {
        std::vector<At> const c = NCycle(5);
        // Tag team 1: 6 beats 2 s apart, stomps then paths; tag team 2: 7 beats.
        std::set<std::uint32_t> beats1;
        std::set<std::uint32_t> beats2;
        for (std::uint32_t t : { Drill::kDmnTagThunderStomp, Drill::kDmnTagBurningPath, Drill::kDmnTagSpareCharge,
            Drill::kDmnTagPainBurst })
            for (At const& a : c)
                if (!NorthDrillOnly(ShapeOf(a.line)) && Tag(a.line) == t)
                    (a.startMs < Drill::kDmnTagTeam2AtMs ? beats1 : beats2).insert(a.startMs);
        CHECK(beats1.size() == 6 && beats2.size() == 7);
        CHECK(*beats1.begin() == Drill::kDmnTagTeam1AtMs && *beats2.begin() == Drill::kDmnTagTeam2AtMs);
        for (std::set<std::uint32_t> const* b : { &beats1, &beats2 })
        {
            std::uint32_t prev = 0;
            for (std::uint32_t ms : *b)
            {
                CHECK(prev == 0 || ms - prev == Drill::kDmnBeatMs);
                prev = ms;
            }
        }
        for (At const& s : Shaped(c, "circle", Drill::kDmnTagThunderStomp))
            CHECK(Size(s.line) == Drill::kDmnStompYd && Is(s.line, "pick", "fresh"));
        CHECK(Shaped(c, "circle", Drill::kDmnTagTotem).size() == 6);   // two totems a stomp beat
        for (At const& p : Shaped(c, "line", Drill::kDmnTagBurningPath))
            CHECK(Key(p.line, "past", 0.f) == Drill::kDmnPathPastYd && Is(p.line, "pick", "fresh"));
        CHECK(Shaped(c, "circle", Drill::kDmnTagPathFlame).size() == 5);
        for (At const& p : Shaped(c, "circle", Drill::kDmnTagPathFlame))
            CHECK(Is(p.line, "at", "each"));
        for (At const& s : Shaped(c, "line", Drill::kDmnTagSpareCharge))
            CHECK(Key(s.line, "past", 0.f) == Drill::kDmnSparePastYd && Is(s.line, "pick", "marked")
                && Is(s.line, "exempt", "target"));
        for (At const& p : Shaped(c, "runout", Drill::kDmnTagPainBurst))
            CHECK(Size(p.line) == Drill::kDmnPainYd && Is(p.line, "self", "205009:1"));
        // The Spread holds through both tag teams.
        std::vector<At> const spread = Shaped(c, "spread", Drill::kDmnTagTagSpread);
        CHECK(spread.size() == 1);
        if (spread.size() == 1)
        {
            CHECK(Is(spread[0].line, "pct", "0") && Size(spread[0].line) == Drill::kDmnTagSpreadYd);
            CHECK(HotFrom(spread[0]) <= static_cast<float>(Drill::kDmnTagTeam1AtMs) + 2000.f
                && EndMs(spread[0]) >= static_cast<float>(*beats2.rbegin()) + 2000.f);
        }
        CHECK(Shaped(c, "cast", Drill::kDmnTagSetUp).size() == 2);
    }

    // ---- row 16, Da Court ----

    void TestDaCourt()
    {
        for (std::uint32_t cycle : { 6u, 7u })
        {
            std::vector<At> const c = NCycle(cycle);
            std::vector<At> const oob = Shaped(c, "donut", Drill::kDmnTagOutOfBounds);
            CHECK(oob.size() == 1);
            if (oob.size() == 1)
            {
                CHECK(Key(oob[0].line, "inner", 0.f) == Drill::kDmnCourtYd);
                CHECK(Size(oob[0].line) == Drill::kDmnCourtOuterYd);
                CHECK(oob[0].startMs == 0 && EndMs(oob[0]) >= 58000.f && !Has(oob[0].line, "anchor"));
            }
            // The full Stomp: a 330 degree cone and the donut beyond 10 yd; the gather spot inside the rear hole.
            std::vector<At> const cone = Shaped(c, "cone", Drill::kDmnTagFullStomp);
            std::vector<At> const ring = Shaped(c, "donut", Drill::kDmnTagFullStomp);
            std::vector<At> const gather = Shaped(c, "stack", Drill::kDmnTagDoorGather);
            CHECK(cone.size() == 1 && ring.size() == 1 && gather.size() == 1);
            if (cone.size() == 1 && ring.size() == 1 && gather.size() == 1)
            {
                CHECK(Key(cone[0].line, "angle", 0.f) == Drill::kDmnFullStompAngleDeg);
                CHECK(Key(ring[0].line, "inner", 0.f) == Drill::kDmnStompHoleYd);
                CHECK(cone[0].startMs == gather[0].startMs && ring[0].startMs == gather[0].startMs);
                Geo::Vec3 const g = ShiftOf(gather[0].line);
                float const behind = std::fabs(std::atan2(g.y, -g.x)) * 180.f / Geo::kPi;
                CHECK(Dist(g, {}) + Size(gather[0].line) <= Drill::kDmnStompHoleYd
                    && behind <= (360.f - Drill::kDmnFullStompAngleDeg) / 2.f);
                // The stand-in is home: no stalk or chase runs through it.
                for (At const& w : c)
                    if (ShapeOf(w.line) == "stalk" || ShapeOf(w.line) == "chase")
                        CHECK(NEndMs(w) <= static_cast<float>(cone[0].startMs));
            }
        }
        std::vector<At> const a = NCycle(6);
        // Round 2's web: two triangles of 4 yd traps, side 10, every side a wire between two traps.
        std::vector<At> const traps = Shaped(a, "mine", Drill::kDmnTagWebTrap);
        std::vector<At> const wires = Shaped(a, "line", Drill::kDmnTagWebWire);
        CHECK(traps.size() == 6 && wires.size() == 6);
        for (At const& w : wires)
        {
            auto const [from, to] = LineEnds(w.line);
            CHECK(OnAny(from, traps) && OnAny(to, traps) && std::fabs(Size(w.line) - Drill::kDmnWebSideYd) < 0.05f);
            CHECK(EndMs(w) == EndMs(traps[0]));
        }
        // The Yanks fly while the web stands.
        for (At const& y : Shaped(a, "line", Drill::kDmnTagKingYank))
        {
            CHECK(Is(y.line, "judge", "clear") && Is(y.line, "drop", "clear,far"));
            CHECK(static_cast<float>(y.startMs) >= HotFrom(traps[0]) && EndMs(y) <= EndMs(traps[0]));
        }
        CHECK(Shaped(a, "soak", Drill::kDmnTagKreegMug).size() == 5);
        for (At const& k : Shaped(a, "line", Drill::kDmnTagKreegWhirl))
            CHECK(Key(k.line, "width", 0.f) == Drill::kDmnKreegPathWidthYd);
        std::vector<At> const fengus = Shaped(a, "stalk");
        CHECK(fengus.size() == 4);
        for (At const& s : Shaped(a, "circle", Drill::kDmnTagFengusChase))
            CHECK(Is(s.line, "flee", "1"));
        for (At const& l : Shaped(a, "line", Drill::kDmnTagMoldarLane))
            CHECK(Key(l.line, "min", 0.f) >= 100.f && Key(l.line, "width", 0.f) == 8.f);
        CHECK(Shaped(a, "line", Drill::kDmnTagTripleCharge).size() == 3);
        std::vector<At> const after = Shaped(a, "donut", Drill::kDmnTagAftershock);
        CHECK(after.size() == 1 && Key(after[0].line, "inner", 0.f) == Drill::kDmnStompHoleYd
            && Size(after[0].line) == Drill::kDmnCourtYd);
        // Cycle 7: the orders and Royal Whirl.
        std::vector<At> const b = NCycle(7);
        std::vector<At> const whirl = Shaped(b, "cone", Drill::kDmnTagRoyalWhirl);
        CHECK(whirl.size() == 8);
        for (At const& w : whirl)
            CHECK(Size(w.line) == Drill::kDmnRoyalWhirlYd
                && Key(w.line, "angle", 0.f) == Drill::kDmnRoyalWhirlAngleDeg);
        CHECK(!Shaped(b, "circle", Drill::kDmnTagOrderStomp).empty() && !Shaped(b, "donut", Drill::kDmnTagOrderCloseIn)
            .empty() && !Shaped(b, "cone", Drill::kDmnTagOrderSplit).empty()
            && Shaped(b, "line", Drill::kDmnTagOrderCharge).size() == 2);
    }

    // ---- the G1-N grammar: controls, stalk mark/honor ----

    void TestNorthGrammar()
    {
        // The controlled step: stun or root holds it, a slow cuts it (never below 0), a haste never adds.
        CHECK(Drill::ControlledStepYd(2.f, true, false, 0.f) == 0.f);
        CHECK(Drill::ControlledStepYd(2.f, false, true, 0.f) == 0.f);
        CHECK(std::fabs(Drill::ControlledStepYd(2.f, false, false, -50.f) - 1.f) < 1e-5f);
        CHECK(Drill::ControlledStepYd(2.f, false, false, -150.f) == 0.f);
        CHECK(Drill::ControlledStepYd(2.f, false, false, 30.f) == 2.f);
        CHECK(Drill::ControlledStepYd(0.f, false, false, 0.f) == 0.f);
        // Diminishing returns: worth 2, then 1, then 0.
        CHECK(Drill::ControlWorthAfter(0) == 2 && Drill::ControlWorthAfter(1) == 1 && Drill::ControlWorthAfter(2) == 0
            && Drill::ControlWorthAfter(9) == 0);
        std::optional<Drill::ControlsStep> const c = Drill::ParseControls("controls 16000 kinds=slow,stun protect=12");
        CHECK(c && c->ms == 16000 && c->kinds == (Drill::kControlsSlow | Drill::kControlsStun) && c->protectYd == 12.f);
        std::optional<Drill::ControlsStep> const d = Drill::ParseControls("controls 5000");
        CHECK(d && d->kinds == Drill::kControlsAll && d->gapMs == 1500 && d->tickMs == 250);
        for (char const* bad : { "controls", "controls 500", "controls 5000 kinds=fear",
            "controls 5000 kinds=slow,slow", "controls 5000 kinds=slow,", "controls 5000 protect=41",
            "controls 5000 gap=100", "controls 5000 tick=50", "controls 5000 tick=6000", "controls 5000 nope=1" })
            CHECK(!Drill::ParseControls(bad));
        std::optional<Drill::StalkStep> const s = Drill::ParseStalk("stalk 10.5 4000 mark=1 honor=1");
        CHECK(s && s->mark && s->honor && !s->home);
        CHECK(!Drill::ParseStalk("stalk 10.5 4000 mark=2") && !Drill::ParseStalk("stalk 10.5 4000 honor=yes"));
        CHECK(!Drill::DamageShape("controls") && !Drill::DamageStep("controls 5000"));
    }

    // ---- row 14's descriptor: the squads, then the 12% hold ----

    void TestKromcrushProgram()
    {
        Drill::ProgramDef const* pd = Drill::FindProgramDrill("dire-maul-kromcrush");
        CHECK(pd != nullptr && pd && !pd->listed);
        std::string err;
        std::optional<Drill::Program> const p = Drill::ParseProgram("dire-maul-kromcrush", err);
        CHECK(p.has_value() && err.empty());
        if (!p)
        {
            std::printf("  dire-maul-kromcrush: %s\n", err.c_str());
            return;
        }
        CHECK(p->loopMs == 52000u);         // 48 s and the program gap: DRILL_BARS cycle_ms 52000
        std::vector<std::uint32_t> phases;
        std::size_t adds = 0;
        std::size_t casters = 0;
        for (Drill::ProgramEntry const& e : p->entries)
        {
            if (e.kind == Drill::EntryKind::Describe)
            {
                CHECK(e.preset && std::string_view(e.preset->name) == "dire-maul-kromcrush");
                phases.push_back(e.phase.value_or(0));
            }
            if (e.kind == Drill::EntryKind::Add)
            {
                (e.unitEntry == Ids::NPC_DRILL_CASTER ? casters : adds) += e.count;
                CHECK(e.startMs + e.ttlMs <= 48000u);
            }
        }
        CHECK(casters == 1 && adds == 6);
        CHECK(phases == std::vector<std::uint32_t>({ 1, 2 }));

        Desc::Preset const* preset = Desc::FindPreset("dire-maul-kromcrush");
        CHECK(preset != nullptr);
        if (!preset)
            return;
        Descriptor const d = preset->build();
        CHECK(d.phase == 1);
        Desc::UnitFacts squad;
        squad.guid = 7;
        squad.entry = Ids::NPC_DRILL_ADD;
        Desc::UnitFacts lord;
        lord.guid = 8;
        lord.entry = Ids::NPC_DRILL_CASTER;
        Desc::UnitFacts lordNear = lord;
        lordNear.near.emplace_back(Ids::NPC_DRILL_ADD, 20.f);
        Desc::BotFacts dps;
        Desc::BotFacts tank;
        tank.tank = true;
        Desc::Context above;
        above.phase = 1;
        Desc::Context held;
        held.phase = 2;
        // The squads first.
        std::optional<std::size_t> const s1 = Desc::MatchTarget(d, squad, dps, above);
        std::optional<std::size_t> const l1 = Desc::MatchTarget(d, lord, dps, above);
        CHECK(s1 && l1 && d.targets[*s1].priority > d.targets[*l1].priority);
        // At 12%: held while a squad member stands near him, for the DPS only; free once they are gone.
        CHECK(!Desc::IsIgnored(d, lordNear, above, &dps));
        CHECK(Desc::IsIgnored(d, lordNear, held, &dps));
        CHECK(!Desc::IsIgnored(d, lordNear, held, &tank));
        CHECK(!Desc::IsIgnored(d, lord, held, &dps));
        Desc::UnitFacts lordFar = lord;
        lordFar.near.emplace_back(Ids::NPC_DRILL_ADD, Desc::DrillPresets::kKromcrushHoldYd + 5.f);
        CHECK(!Desc::IsIgnored(d, lordFar, held, &dps));
        CHECK(!Desc::IsIgnored(d, squad, held, &dps));
    }
}

int main()
{
    TestDefs();
    TestTags();
    TestZevrim();
    TestHydrospawn();
    TestLethtendris();
    TestAlzzin();
    TestPimgib();
    CHECK(Drill::Find("dire-maul-west-shapes") != nullptr);
    if (Drill::Find("dire-maul-west-shapes"))
    {
        TestWestDefs();
        TestWestTags();
        TestTendris();
        TestIllyanna();
        TestKalendris();
        TestPrince();
        TestImmolthar();
    }
    TestDieTogether();
    TestKalendrisProgram();
    CHECK(Drill::Find("dire-maul-north-shapes") != nullptr);
    if (Drill::Find("dire-maul-north-shapes"))
    {
        TestNorthDefs();
        TestNorthTags();
        TestMoldar();
        TestKreeg();
        TestFengus();
        TestSlipkik();
        TestKromcrush();
        TestGordok();
        TestDaCourt();
    }
    TestNorthGrammar();
    TestKromcrushProgram();
    return Report("dire_maul_drill_test");
}
