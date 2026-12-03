// Standalone tests for the T1 world bosses' drills of src/MechanicDrill.h (T1 world bosses build §3.9, WP-G1):
// `world-bosses-shapes` at 20 bots (rows 1-4, 6 and 7: the baseline, the Vacuum ring and Azuregos's three answers
// never twice running, Manastorms and Living Bombs in a crowd, the overloaded Arcane Blast kicks, Lord Kazzak's
// shuffle of Mark run-outs and split Brand Stacks, the fel rift landings and the Immolation zone) and
// `world-bosses-shapes-10`, the 10-bot pass for the counts, against the build spec rows they reproduce (§3.6 counts,
// §3.7.1, §3.7.2, §7 #10, #11, #22) and the tag table src/WorldBossesDrillTags.h shares with the boss Logic headers.
// Every step's parse is drill_parse_test's (it runs every drill); every step ending inside its cycle is drill_test's.
// Build: tests/run.sh (or the same g++ line by hand).

#include "check.h"
#include "MechanicDrill.h"
#include "MechanicDrillPlan.h"
#include "WorldBossesDrillTags.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using namespace BossMechanics;

namespace
{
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

    Drill::Def const& Wb()
    {
        static Drill::Def const* d = Drill::Find("world-bosses-shapes");
        return *d;
    }

    Drill::Def const& Wb10()
    {
        static Drill::Def const* d = Drill::Find("world-bosses-shapes-10");
        return *d;
    }

    struct At
    {
        std::string_view line;
        std::uint32_t startMs = 0;
    };

    // The steps of one cycle in start order (the drill lists them so).
    std::vector<At> Cycle(Drill::Def const& d, std::uint32_t cycle)
    {
        std::vector<At> out;
        std::vector<std::optional<std::uint32_t>> const offsets = Drill::StepOffsets(d, cycle);
        for (std::size_t i = 0; i < d.steps.size(); ++i)
            if (offsets[i])
                out.push_back({ d.steps[i].line, *offsets[i] });
        return out;
    }

    std::vector<At> Tagged(std::vector<At> const& steps, std::uint32_t tag)
    {
        std::vector<At> out;
        for (At const& a : steps)
            if (ShapeOf(a.line) != "marker" && Tag(a.line) == tag)
                out.push_back(a);
        return out;
    }

    std::set<std::uint32_t> Set(std::uint32_t const* first, std::uint32_t const* last)
    {
        return std::set<std::uint32_t>(first, last);
    }

    template <std::size_t N>
    std::set<std::uint32_t> Set(std::uint32_t const (&a)[N])
    {
        return Set(a, a + N);
    }

    // The tags a drill's steps post.
    std::set<std::uint32_t> UsedTags(Drill::Def const& d)
    {
        std::set<std::uint32_t> out;
        for (Drill::Step const& s : d.steps)
            if (ShapeOf(s.line) != "marker")
                out.insert(Tag(s.line));
        return out;
    }

    // The answers in time order over the cycles that run them.
    std::vector<std::uint32_t> AnswerOrder(Drill::Def const& d, std::uint32_t cycles)
    {
        std::vector<std::uint32_t> out;
        for (std::uint32_t c = 0; c < cycles; ++c)
            for (At const& a : Cycle(d, c))
            {
                std::uint32_t const t = Tag(a.line);
                if (ShapeOf(a.line) != "marker"
                    && (t == Drill::kWbTagFrostBreath || t == Drill::kWbTagFlameNova || t == Drill::kWbTagImplosion))
                    out.push_back(t);
            }
        return out;
    }

    // ---- the drills and the tag table ----

    void TestDefsAndTags()
    {
        CHECK(Drill::Find("world-bosses-shapes") != nullptr);
        CHECK(Drill::Find("world-bosses-shapes-10") != nullptr);
        CHECK(Wb().cycleMs == Drill::kWbCycleMs && Wb10().cycleMs == Drill::kWbCycleMs);
        CHECK(Wb().defaultCycles == Drill::kWbCycles && Wb10().defaultCycles == Drill::kWb10Cycles);
        CHECK(!Wb().ownerAtCreature && !Wb10().ownerAtCreature);
        // A program entry name, not a descriptor entry's.
        CHECK(!Drill::DescriptorEntryKind(Wb().name) && !Drill::DescriptorEntryKind(Wb10().name));
        CHECK(Drill::ClampCycles(0, Wb()) == 4u && Drill::ClampCycles(0, Wb10()) == 2u);

        // Every tag a step posts is barred (gated, group or reported), and every barred tag is posted: the sweep's
        // DRILL_BARS mirror (mod-dpssim tools/test_mechanics_sweep.py test_bar_arrays) reads these arrays.
        for (bool ten : { false, true })
        {
            std::set<std::uint32_t> const gated = ten ? Set(Drill::kWb10BarTags) : Set(Drill::kWbBarTags);
            std::set<std::uint32_t> const refs = ten ? Set(Drill::kWb10ReferenceTags) : Set(Drill::kWbReferenceTags);
            std::set<std::uint32_t> const group = ten ? Set(Drill::kWb10GroupTags) : Set(Drill::kWbGroupTags);
            std::set<std::uint32_t> const reported = ten ? Set(Drill::kWb10ReportedTags)
                : Set(Drill::kWbReportedTags);
            std::set<std::uint32_t> known = gated;
            known.insert(group.begin(), group.end());
            known.insert(reported.begin(), reported.end());
            CHECK(UsedTags(ten ? Wb10() : Wb()) == known);
            CHECK(refs == gated);
            for (std::uint32_t t : group)
                CHECK(!gated.count(t) && !reported.count(t));
            for (std::uint32_t t : reported)
                CHECK(!gated.count(t));
            for (std::uint32_t t : known)
                CHECK(t >= 1 && t <= Drill::kWbLastTag);
        }
        // The 10-bot pass is a subset of the 20-bot drill's tags (one key space, one table).
        std::set<std::uint32_t> const all20 = UsedTags(Wb());
        for (std::uint32_t t : UsedTags(Wb10()))
            CHECK(all20.count(t) == 1);

        // The named tags (the boss Logic headers read these names) are the numbers the steps post.
        CHECK(Drill::kWbTagBaseSpread == 1 && Drill::kWbTagBaseCircle == 2);
        CHECK(Drill::kWbTagVacuum == 10 && Drill::kWbTagFrostBreath == 11 && Drill::kWbTagFlameNova == 12
            && Drill::kWbTagImplosion == 13 && Drill::kWbTagManastorm == 14 && Drill::kWbTagLivingBomb == 15
            && Drill::kWbTagArcaneBlast == 16);
        CHECK(Drill::kWbTagMarkOfKazzak == 50 && Drill::kWbTagBrand == 51 && Drill::kWbTagFelRift == 52
            && Drill::kWbTagImmolation == 53);
        // Blocks: Azuregos below Kazzak; each boss gated by its own tags.
        CHECK(std::string_view(Drill::WbGateOf(Drill::kWbTagBaseSpread)) == "W1+W2");
        CHECK(std::string_view(Drill::WbGateOf(Drill::kWbTagLivingBomb)) == "W1");
        CHECK(std::string_view(Drill::WbGateOf(Drill::kWbTagImmolation)) == "W2");
        CHECK(Drill::kWbFirstAzuregosTag < Drill::kWbFirstKazzakTag && Drill::kWbFirstKazzakTag <= Drill::kWbLastTag);

        // No step repeats itself (one registration per line: sm2_drill_test's rule for the older drills), no step
        // names Weakened, and every selector reads Marked (drill).
        for (Drill::Def const* d : { &Wb(), &Wb10() })
            for (Drill::Step const& s : d->steps)
            {
                CHECK(!Drill::Value(s.line, "repeat"));
                CHECK(std::string_view(s.line).find("205000") == std::string_view::npos);
                for (char const* key : { "aura", "self" })
                    if (std::optional<std::string_view> v = Drill::Value(s.line, key))
                        CHECK(v->substr(0, 6) == "205009");
            }
    }

    // ---- Azuregos ----

    // AZ1-AZ4: each answer 0.5 s after the ring's 4 s Stack, a 3 s bar; never the same answer twice running; the
    // shapes as §3.7.1 (Cone(me, 120, 30) tank exempt as a frontal, Circle(me, 15), Donut(me, 10, 50): ratio 0.20).
    void TestAnswers()
    {
        for (Drill::Def const* d : { &Wb(), &Wb10() })
        {
            std::uint32_t const cycles = d == &Wb() ? 2u : 1u;     // the Azuregos cycles
            for (std::uint32_t c = 0; c < cycles; ++c)
            {
                std::vector<At> const steps = Cycle(*d, c);
                std::vector<At> const rings = Tagged(steps, Drill::kWbTagVacuum);
                CHECK(rings.size() == 2);
                for (At const& r : rings)
                {
                    CHECK(ShapeOf(r.line) == "stack" && Size(r.line) == Drill::kWbRingYd);
                    CHECK(Drill::WarnMs(r.line) == Drill::kWbRingWarnMs);
                    bool answered = false;
                    for (At const& a : steps)
                    {
                        std::uint32_t const t = ShapeOf(a.line) == "marker" ? 0 : Tag(a.line);
                        if (t != Drill::kWbTagFrostBreath && t != Drill::kWbTagFlameNova && t != Drill::kWbTagImplosion)
                            continue;
                        if (a.startMs != r.startMs + Drill::kWbRingWarnMs + Drill::kWbAnswerDelayMs)
                            continue;
                        answered = true;
                        CHECK(Drill::WarnMs(a.line) == Drill::kWbAnswerMs);
                    }
                    CHECK(answered);
                }
                // The Vacuums 30 s apart (cycle 1's second waits 1 s for the last Blast).
                CHECK(rings[1].startMs - rings[0].startMs >= Drill::kWbVacuumEveryMs);
                CHECK(rings[1].startMs - rings[0].startMs <= Drill::kWbVacuumEveryMs + 1000);
            }
        }
        // Never twice running, every answer seen at 20.
        std::vector<std::uint32_t> const order = AnswerOrder(Wb(), Drill::kWbCycles);
        CHECK(order.size() == 4);
        for (std::size_t i = 1; i < order.size(); ++i)
            CHECK(order[i] != order[i - 1]);
        CHECK(std::set<std::uint32_t>(order.begin(), order.end()).size() == 3);
        std::vector<std::uint32_t> const order10 = AnswerOrder(Wb10(), Drill::kWb10Cycles);
        CHECK(order10.size() == 2 && order10[0] != order10[1]);

        for (Drill::Step const& s : Wb().steps)
        {
            std::string_view const line = s.line;
            if (ShapeOf(line) == "marker")
                continue;
            if (Tag(line) == Drill::kWbTagFrostBreath)
            {
                CHECK(ShapeOf(line) == "frontal");     // on the stand-in, its victim (the tank) exempt
                CHECK(Size(line) == Drill::kWbBreathYd && Key(line, "angle", 0.f) == Drill::kWbBreathDeg);
                CHECK(Key(line, "pct", 0.f) == 50.f && Is(line, "school", "frost"));
            }
            if (Tag(line) == Drill::kWbTagFlameNova)
            {
                CHECK(ShapeOf(line) == "circle" && Size(line) == Drill::kWbNovaYd && Is(line, "at", "target"));
                CHECK(Key(line, "pct", 0.f) == 50.f && Key(line, "tankpct", 0.f) == 50.f);
                CHECK(!Drill::Value(line, "weak"));     // §3.7.1: no Weakened
            }
            if (Tag(line) == Drill::kWbTagImplosion)
            {
                CHECK(ShapeOf(line) == "donut" && Size(line) == Drill::kWbImplosionOuterYd);
                CHECK(Key(line, "inner", 0.f) == Drill::kWbImplosionInnerYd && Is(line, "at", "target"));
                // §7 #22: the 0.20 ring (BM-W's donut step draws its hole)
                CHECK(Key(line, "inner", 0.f) / Size(line) < 0.25f);
                CHECK(Key(line, "pct", 0.f) == 50.f && Key(line, "tankpct", 0.f) == 50.f);
            }
        }
    }

    // AZ5: storms 8 yd, 2 s marker, 20 s, 10% a second, on random members (pick=fresh: distinct spots); waves 10 and
    // 22 s after the cycle's first Vacuum: 2 a wave at 20 (cycle 0), 4 at the 40-player count (cycle 1: 8 live), 1 at
    // 10.
    void TestStorms()
    {
        struct Case
        {
            Drill::Def const* d;
            std::uint32_t cycle;
            std::uint32_t perWave;
        };
        for (Case const& k : { Case{ &Wb(), 0, Drill::kWbPer10At20 }, Case{ &Wb(), 1, Drill::kWbPer10At40 },
            Case{ &Wb10(), 0, Drill::kWbPer10At10 } })
        {
            std::vector<At> const steps = Cycle(*k.d, k.cycle);
            std::vector<At> const storms = Tagged(steps, Drill::kWbTagManastorm);
            std::uint32_t const vacuum = Tagged(steps, Drill::kWbTagVacuum).front().startMs;
            CHECK(storms.size() == 2 * k.perWave);
            for (std::uint32_t wave : Drill::kWbStormWavesMs)
            {
                std::uint32_t n = 0;
                for (At const& s : storms)
                    n += s.startMs == vacuum + wave ? 1u : 0u;
                CHECK(n == k.perWave);
            }
            for (At const& s : storms)
            {
                CHECK(ShapeOf(s.line) == "circle" && Size(s.line) == Drill::kWbStormYd);
                CHECK(Drill::WarnMs(s.line) == Drill::kWbStormWarnMs);
                CHECK(Key(s.line, "persist", 0.f) == static_cast<float>(Drill::kWbStormMs));
                CHECK(Key(s.line, "tick", 0.f) == 1000.f && Key(s.line, "pct", 0.f) == 10.f);
                CHECK(Is(s.line, "at", "member") && Is(s.line, "pick", "fresh"));
                CHECK(!Drill::Value(s.line, "weak"));   // a lasting zone: no Weakened
            }
            // The most live at once: both waves overlap from the second wave's landing to the first's end.
            std::uint32_t const firstEnd = vacuum + Drill::kWbStormWavesMs[0] + Drill::kWbStormWarnMs
                + Drill::kWbStormMs;
            std::uint32_t const secondLands = vacuum + Drill::kWbStormWavesMs[1] + Drill::kWbStormWarnMs;
            CHECK(secondLands < firstEnd);
        }
        CHECK(2 * Drill::kWbPer10At40 == 8 && 2 * Drill::kWbPer10At20 == 4);    // "2 to 8 storms"
    }

    // AZ9: Living Bombs 8 and 18 s after the Fire answer lands (W1 Q7, R-1 AZ N3), 1 per 10, never the current tank
    // (marker pick=nontank), a 6 s fuse, RunOut(10), bystanders 40% and Weakened; the carriers' Marked cleared before
    // each wave and held through the fuse; the bombs land while storms are down (a crowd with ground to dodge).
    void TestLivingBombs()
    {
        for (Drill::Def const* d : { &Wb(), &Wb10() })
        {
            std::uint32_t const perWave = d == &Wb() ? Drill::kWbPer10At20 : Drill::kWbPer10At10;
            std::vector<At> const steps = Cycle(*d, 0);
            std::vector<At> const nova = Tagged(steps, Drill::kWbTagFlameNova);
            CHECK(nova.size() == 1);
            std::vector<At> const bombs = Tagged(steps, Drill::kWbTagLivingBomb);
            CHECK(bombs.size() == 2);
            for (std::size_t i = 0; i < bombs.size() && i < 2; ++i)
            {
                At const& b = bombs[i];
                CHECK(ShapeOf(b.line) == "runout" && Size(b.line) == Drill::kWbBombYd);
                CHECK(Drill::WarnMs(b.line) == Drill::kWbBombFuseMs);
                CHECK(Is(b.line, "self", "205009:1") && Is(b.line, "weak", "1"));
                CHECK(Key(b.line, "pct", 0.f) == 40.f && Key(b.line, "tankpct", 0.f) == 40.f);
                CHECK(b.startMs == nova[0].startMs + Drill::kWbAnswerMs + Drill::kWbBombAfterMs[i]);
                // The carriers' Marked (read live by self=) holds until the burst: no marker 0 inside the fuse.
                for (At const& a : steps)
                    CHECK(!(ShapeOf(a.line) == "marker" && Size(a.line) == 0.f && a.startMs > b.startMs
                        && a.startMs <= b.startMs + Drill::kWbBombFuseMs));
                // The carriers: marker 0, then perWave markers of 1 stack, never the stand-in's victim, all within
                // the second before the bomb.
                std::uint32_t carriers = 0;
                bool cleared = false;
                for (At const& a : steps)
                {
                    if (ShapeOf(a.line) != "marker" || a.startMs > b.startMs || a.startMs + 1000 < b.startMs)
                        continue;
                    if (Size(a.line) == 0.f)
                        cleared = carriers == 0;
                    else
                    {
                        CHECK(Size(a.line) == 1.f && Is(a.line, "pick", "nontank"));
                        ++carriers;
                    }
                }
                CHECK(cleared && carriers == perWave);
                // A storm stands at the burst.
                bool storm = false;
                std::uint32_t const burst = b.startMs + Drill::kWbBombFuseMs;
                for (At const& s : Tagged(steps, Drill::kWbTagManastorm))
                    storm = storm || (s.startMs + Drill::kWbStormWarnMs <= burst
                        && burst <= s.startMs + Drill::kWbStormWarnMs + Drill::kWbStormMs);
                CHECK(storm);
            }
        }
    }

    // AZ10: from the Arcane answer to the next Vacuum, a 2 s kickable cast every 3 s (the restart 1 s after a stop):
    // eight at 20, seven at 10; every one a group failure when nobody stopped it.
    void TestArcaneBlasts()
    {
        struct Case
        {
            Drill::Def const* d;
            std::uint32_t cycle;
            std::uint32_t casts;
        };
        for (Case const& k : { Case{ &Wb(), 1, Drill::kWbBlasts }, Case{ &Wb10(), 0, Drill::kWb10Blasts } })
        {
            std::vector<At> const steps = Cycle(*k.d, k.cycle);
            std::vector<At> const blasts = Tagged(steps, Drill::kWbTagArcaneBlast);
            std::vector<At> const implosion = Tagged(steps, Drill::kWbTagImplosion);
            CHECK(blasts.size() == k.casts && implosion.size() == 1);
            if (blasts.empty() || implosion.empty())
                continue;
            for (std::size_t i = 0; i < blasts.size(); ++i)
            {
                std::optional<Drill::CastStep> const c = Drill::ParseCast(Drill::StripPlanKeys(blasts[i].line));
                CHECK(c && c->spell == Ids::SPELL_DRILL_CAST_LOW && c->ms == Drill::kWbBlastMs && c->kick);
                CHECK(c && c->ledgerTag == Drill::kWbTagArcaneBlast);
                if (i)
                    CHECK(blasts[i].startMs - blasts[i - 1].startMs == Drill::kWbBlastEveryMs);
            }
            // After the Arcane bar, done before the next Vacuum (or the cycle's end).
            CHECK(blasts.front().startMs >= implosion[0].startMs + Drill::kWbAnswerMs);
            std::uint32_t nextVacuum = Drill::kWbCycleMs;
            for (At const& r : Tagged(steps, Drill::kWbTagVacuum))
                if (r.startMs > implosion[0].startMs)
                    nextVacuum = std::min(nextVacuum, r.startMs);
            CHECK(blasts.back().startMs + Drill::kWbBlastMs <= nextVacuum);
            // An overloaded window: at least 20 s of casts.
            CHECK(blasts.back().startMs + Drill::kWbBlastMs - blasts.front().startMs >= 20000u);
        }
        CHECK(Ids::SPELL_DRILL_CAST_LOW == 205010u);
    }

    // ---- Lord Kazzak ----

    // KZ5-KZ7: every 20 s from 0:10 (the markers half a second earlier): Brand bearers (Marked 1 = the tank, 2), the
    // Reflection bearers (3), the Mark carriers (4, unmarked picks after the tank is marked: never the tank); the Mark
    // a 10 yd RunOut of the 4-stack holders with an 8 s fuse (others 50%), the Brand Soaks (need 3 others, as live) on
    // their bearers with the same 8 s, eligible Marked 0 only (§7 #10 and the live excludeAuras: bearers, Mark and
    // Reflection carriers out), one claim per bot and keepout=1 (the ineligible keep out); enough eligible players
    // for three others inside each Brand.
    void TestShuffle()
    {
        struct Case
        {
            Drill::Def const* d;
            std::uint32_t cycle;
            std::uint32_t group;
            std::uint32_t bearers;
            std::uint32_t reflections;
            std::uint32_t marks;
        };
        for (Case const& k : { Case{ &Wb(), 2, Drill::kWbGroup, Drill::kWbPer10At20, Drill::kWbPer5At20,
            Drill::kWbPer5At20 }, Case{ &Wb10(), 1, Drill::kWb10Group, Drill::kWbPer10At10, Drill::kWbPer5At10,
            Drill::kWbPer5At10 } })
        {
            std::vector<At> const steps = Cycle(*k.d, k.cycle);
            std::vector<At> const marks = Tagged(steps, Drill::kWbTagMarkOfKazzak);
            std::vector<At> const brands = Tagged(steps, Drill::kWbTagBrand);
            CHECK(marks.size() == 3 && brands.size() == 3 * k.bearers);
            for (std::size_t w = 0; w < marks.size(); ++w)
            {
                At const& m = marks[w];
                CHECK(m.startMs == 10000u + static_cast<std::uint32_t>(w) * Drill::kWbMarkEveryMs);
                CHECK(ShapeOf(m.line) == "runout" && Size(m.line) == Drill::kWbMarkYd);
                CHECK(Drill::WarnMs(m.line) == Drill::kWbMarkFuseMs && Is(m.line, "self", "205009:4"));
                CHECK(Key(m.line, "pct", 0.f) == 50.f && !Drill::Value(m.line, "weak"));
                // This wave's markers: one marker 0 first, then each value as many times as its role's count.
                std::uint32_t count[11] = {};
                bool clearedFirst = false;
                bool first = true;
                for (At const& a : steps)
                {
                    if (ShapeOf(a.line) != "marker" || a.startMs + 500 != m.startMs)
                        continue;
                    std::uint32_t const n = static_cast<std::uint32_t>(Size(a.line));
                    if (first)
                        clearedFirst = n == 0;
                    first = false;
                    ++count[std::min(n, 10u)];
                    if (n == Drill::kWbBrandStacks)
                        CHECK(Is(a.line, "pick", "tank"));
                    else if (n)
                        CHECK(Is(a.line, "pick", "unmarked"));
                }
                CHECK(clearedFirst && count[0] == 1);
                CHECK(count[1] + count[2] == k.bearers);
                CHECK(count[Drill::kWbReflectionStacks] == k.reflections);
                CHECK(count[Drill::kWbMarkStacks] == k.marks);
                // The Brand Stacks of the wave, one per bearer by its stack value, with the Mark.
                std::set<std::string_view> picks;
                std::uint32_t inWave = 0;
                for (At const& b : brands)
                {
                    if (b.startMs != m.startMs)
                        continue;
                    ++inWave;
                    CHECK(ShapeOf(b.line) == "soak" && Size(b.line) == Drill::kWbBrandYd);
                    CHECK(Key(b.line, "need", 0.f) == static_cast<float>(Drill::kWbBrandNeed));
                    CHECK(Drill::WarnMs(b.line) == Drill::kWbMarkFuseMs && Is(b.line, "anchor", "member"));
                    CHECK(Is(b.line, "aura", "205009:0:0"));
                    CHECK(Is(b.line, "oneclaim", "1") && Is(b.line, "keepout", "1"));
                    picks.insert(*Drill::Value(b.line, "pick"));
                }
                CHECK(inWave == k.bearers && picks.size() == k.bearers && picks.count("marked:1") == 1);
            }
            // The band: only the unmarked are in; the bearers, Reflection and Mark carriers out.
            CHECK(Drill::kWbBrandNeed == 3u);
            for (std::uint32_t stacks : { Drill::kWbBrandStacks, Drill::kWbBrandStacks + 1, Drill::kWbReflectionStacks,
                Drill::kWbMarkStacks })
                CHECK(stacks != 0u);
            // KZ6: fewer than three others inside costs clock time; the eligible split evenly still fills each Brand.
            std::uint32_t const eligible = k.group - k.bearers - k.reflections - k.marks;
            CHECK(eligible / k.bearers >= Drill::kWbBrandNeed);
            CHECK(Tagged(steps, Drill::kWbTagMarkOfKazzak).back().startMs + Drill::kWbMarkFuseMs <= Drill::kWbCycleMs);
        }
    }

    // KZ9 / KZ10: a Frenzy's rifts (1 per 10) 25 yd out, an 8 yd 50% landing 5 s later, then the Immolation zone on
    // the landing for the ranged and the healers (§7 #11), 10% every 2 s; at=prev reads the landing just before it.
    void TestRifts()
    {
        struct Case
        {
            Drill::Def const* d;
            std::uint32_t cycle;
            std::uint32_t perFrenzy;
        };
        for (Case const& k : { Case{ &Wb(), 3, Drill::kWbPer10At20 }, Case{ &Wb10(), 1, Drill::kWbPer10At10 } })
        {
            std::vector<At> const steps = Cycle(*k.d, k.cycle);
            std::vector<At> const landings = Tagged(steps, Drill::kWbTagFelRift);
            std::vector<At> const zones = Tagged(steps, Drill::kWbTagImmolation);
            CHECK(landings.size() == 2 * k.perFrenzy && zones.size() == landings.size());
            for (At const& l : landings)
            {
                CHECK(ShapeOf(l.line) == "circle" && Size(l.line) == Drill::kWbInfernalYd);
                CHECK(Drill::WarnMs(l.line) == Drill::kWbRiftMs && Key(l.line, "away", 0.f) == Drill::kWbRiftYd);
                CHECK(Is(l.line, "at", "target") && Key(l.line, "pct", 0.f) == 50.f);
            }
            for (At const& z : zones)
            {
                CHECK(ShapeOf(z.line) == "circle" && Size(z.line) == Drill::kWbImmolationYd);
                CHECK(Is(z.line, "at", "prev") && Is(z.line, "role", "rangedheal"));
                CHECK(Key(z.line, "tick", 0.f) == static_cast<float>(Drill::kWbImmolationTickMs));
                CHECK(Key(z.line, "pct", 0.f) == 10.f && !Drill::Value(z.line, "weak"));
            }
            // Each zone right at its landing's resolve, and the last point circle before it is that landing (no
            // other landing registered in between).
            for (std::size_t i = 0; i < landings.size(); ++i)
            {
                std::uint32_t const resolve = landings[i].startMs + Drill::kWbRiftMs;
                CHECK(zones[i].startMs == resolve);
                if (i + 1 < landings.size())
                    CHECK(landings[i + 1].startMs > zones[i].startMs);
            }
        }
    }

    // Row 1 (the baseline at 20): a spread for everyone, then a circle under one member, before the first shuffle.
    void TestBaseline()
    {
        std::vector<At> const steps = Cycle(Wb(), 2);
        std::vector<At> const spread = Tagged(steps, Drill::kWbTagBaseSpread);
        std::vector<At> const circle = Tagged(steps, Drill::kWbTagBaseCircle);
        CHECK(spread.size() == 1 && circle.size() == 1);
        if (spread.empty() || circle.empty())
            return;
        CHECK(ShapeOf(spread[0].line) == "spread" && !Drill::Value(spread[0].line, "count"));
        CHECK(ShapeOf(circle[0].line) == "circle" && Is(circle[0].line, "at", "member"));
        std::uint32_t const firstShuffle = Tagged(steps, Drill::kWbTagMarkOfKazzak).front().startMs;
        CHECK(circle[0].startMs + Drill::WarnMs(circle[0].line) < firstShuffle - 500);
        // Not in the 10-bot pass.
        CHECK(Tagged(Cycle(Wb10(), 0), Drill::kWbTagBaseSpread).empty());
        CHECK(Tagged(Cycle(Wb10(), 1), Drill::kWbTagBaseSpread).empty());
    }

    // The run lengths the sweep's DRILL_BARS mirror (cycle_ms, default_cycles) and the schedule the runner keeps.
    void TestSchedule()
    {
        CHECK(Drill::RunLengthMs(Wb(), Drill::kWbCycles) >= 240000u);
        CHECK(Drill::RunLengthMs(Wb10(), Drill::kWb10Cycles) >= 120000u);
        std::vector<Drill::ScheduledStep> const s = Drill::StepSchedule(Wb(), Drill::kWbCycles);
        std::size_t expected = 0;
        for (std::uint32_t c = 0; c < Drill::kWbCycles; ++c)
            for (std::optional<std::uint32_t> const& at : Drill::StepOffsets(Wb(), c))
                expected += at ? 1u : 0u;
        CHECK(s.size() == expected);
        CHECK(expected == Wb().steps.size());      // every step runs in exactly one of the four cycles
        std::size_t expected10 = 0;
        for (std::uint32_t c = 0; c < Drill::kWb10Cycles; ++c)
            for (std::optional<std::uint32_t> const& at : Drill::StepOffsets(Wb10(), c))
                expected10 += at ? 1u : 0u;
        CHECK(expected10 == Wb10().steps.size());
    }
}

int main()
{
    TestDefsAndTags();
    TestAnswers();
    TestStorms();
    TestLivingBombs();
    TestArcaneBlasts();
    TestShuffle();
    TestRifts();
    TestBaseline();
    TestSchedule();
    return Report("world_bosses_drill_test");
}
