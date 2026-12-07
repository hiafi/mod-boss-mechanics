// Standalone tests for the Dire Maul East drills (Dire Maul build §3.9 rows 1-4, WP G1-E): `dire-maul-east-shapes` in
// src/MechanicDrill.h (rows 1-4, one 60 s cycle a boss, Alzzin's hard mode two) and the program drill
// `dire-maul-pimgib` in src/MechanicDescriptorDrills.h with its preset in src/MechanicDescriptorPresets.h. Every
// step's parse is drill_parse_test's (it runs every drill through the live parser) and the generic checks (start order,
// a step over inside its cycle) are drill_test's; this test adds the cycles, the tag block and the bar arrays, and the
// geometry and timing each row copies from HANDOFF §3.5 and the East Build specs: Zevrim's growing pools and his
// parked lanes with their walls, Hydrospawn's seats and wave sets with the riders in the air, Lethtendris's Web
// (the Park donut and the judged circle nobody is eligible for), Alzzin's tendrils and the runs along them, the
// Dream, the Meteor, Thorn Blades and Bonds, and the Pimgib hold.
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

    std::vector<At> Cycle(std::uint32_t cycle)
    {
        std::vector<At> out;
        std::vector<std::optional<std::uint32_t>> const offsets = Drill::StepOffsets(Shapes(), cycle);
        for (std::size_t i = 0; i < Shapes().steps.size(); ++i)
            if (offsets[i])
                out.push_back({ Shapes().steps[i].line, *offsets[i] });
        return out;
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
        // 4, 5.5, 7 yd by re-registration at the same centre, each step hot as the last ends.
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
        // Geysers under two members, a pair at a time.
        std::vector<At> const geysers = Shaped(c, "circle", Drill::kDmeTagGeyser);
        CHECK(geysers.size() == 10);
        for (std::size_t i = 0; i + 1 < geysers.size(); i += 2)
        {
            CHECK(geysers[i].startMs == geysers[i + 1].startMs && Is(geysers[i + 1].line, "pick", "other"));
            CHECK(Size(geysers[i].line) == 5.f && Is(geysers[i].line, "at", "member"));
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
        // The judged circle (same centre, the clearance, nobody eligible) and `saturated` after a pull's worth.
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
            CHECK(Size(spread[0].line) == Drill::kDmeVoidArcYd && Is(spread[0].line, "role", "ranged")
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
    return Report("dire_maul_drill_test");
}
