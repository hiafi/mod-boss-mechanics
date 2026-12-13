// Standalone tests for the Razorfen Downs drill (Razorfen Downs build §3.9 rows 1-8, WP G1): `razorfen-downs-shapes`
// in src/MechanicDrill.h (one 60 s cycle a row: the tag blocks, the bar arrays, each row's timeline and geometry),
// row 4's crossable strands (the three fixed ones meet at kRfdMeet, the bait and Pounce land there), row 8's ramp
// (every storm leaves a lane, every nova spans the ramp) and the 256-cap measure (Tuten'kash's heroic strands,
// Mordresh's flock, Amnennar's roamers and The Long Cold, HANDOFF §3.5 rule 118, §6 risk 3). Every step's parse
// through the live `.mech test` parser (`crossable=1` included) is drill_parse_test's and the generic checks (start
// order, every step over inside its cycle) are drill_test's.
// Build: tests/run.sh (or the same g++ line by hand).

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

    float MsOf(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        return t.size() >= 3 ? Drill::Number(t[2]).value_or(-1.f) : -1.f;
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
        Drill::Def const* d = Drill::Find("razorfen-downs-shapes");
        CHECK(d != nullptr);
        return *d;
    }

    constexpr std::uint32_t kNoCycle = 99;

    // The cycle a step runs in (its `cycle=<k>/kRfdCycles`); kNoCycle when it has none or another divisor.
    std::uint32_t CycleOfStep(std::string_view line)
    {
        std::optional<std::string_view> const c = Drill::Value(line, "cycle");
        if (!c)
            return kNoCycle;
        std::size_t const slash = c->find('/');
        if (slash == std::string_view::npos)
            return kNoCycle;
        std::optional<std::uint32_t> const k = Drill::DigitsNumber(c->substr(0, slash));
        std::optional<std::uint32_t> const m = Drill::DigitsNumber(c->substr(slash + 1));
        return k && m && *m == Drill::kRfdCycles && *k < *m ? *k : kNoCycle;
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

    Drill::RfdRowBlock const* BlockOfTag(std::uint32_t tag)
    {
        for (Drill::RfdRowBlock const& b : Drill::kRfdRowBlocks)
            if (tag >= b.firstTag && tag <= b.lastTag)
                return &b;
        return nullptr;
    }

    float Dist(Geo::Vec3 const& a, Geo::Vec3 const& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    Geo::Vec3 At(Drill::RfdPoint p)
    {
        return { p.ahead, p.left, 0.f };
    }

    // A point shape's center in the run frame (the stand-in at the origin, the run facing 0).
    std::optional<Geo::Vec3> CenterOf(std::string_view line)
    {
        std::optional<std::pair<float, float>> const s = PairOf(line, "shift");
        if (!s)
            return std::nullopt;
        return Geo::Vec3{ s->first, s->second, 0.f };
    }

    // A fixed line's two ends in the run frame: shift= in the frame turned by offset=, then `size` yd along it.
    std::pair<Geo::Vec3, Geo::Vec3> LineEnds(std::string_view line)
    {
        float const facing = Geo::DegToRad(Num(line, "offset", 0.f));
        std::optional<std::pair<float, float>> const s = PairOf(line, "shift");
        Geo::Vec3 const from = Drill::Shifted({ 0.f, 0.f, 0.f }, facing, s ? s->first : 0.f, s ? s->second : 0.f);
        return { from, Drill::Shifted(from, facing, SizeOf(line), 0.f) };
    }

    // Two segments' crossing point (2D); nullopt when parallel or apart.
    std::optional<Geo::Vec3> Meet(std::pair<Geo::Vec3, Geo::Vec3> const& p, std::pair<Geo::Vec3, Geo::Vec3> const& q)
    {
        float const rx = p.second.x - p.first.x;
        float const ry = p.second.y - p.first.y;
        float const sx = q.second.x - q.first.x;
        float const sy = q.second.y - q.first.y;
        float const den = rx * sy - ry * sx;
        if (std::fabs(den) < 1e-6f)
            return std::nullopt;
        float const qpx = q.first.x - p.first.x;
        float const qpy = q.first.y - p.first.y;
        float const t = (qpx * sy - qpy * sx) / den;
        float const u = (qpx * ry - qpy * rx) / den;
        if (t < 0.f || t > 1.f || u < 0.f || u > 1.f)
            return std::nullopt;
        return Geo::Vec3{ p.first.x + t * rx, p.first.y + t * ry, 0.f };
    }

    // How long a registering step's mechanic lives from its start: the warning plus persist=.
    std::uint32_t LifeMs(std::string_view line)
    {
        return Drill::WarnMs(line) + static_cast<std::uint32_t>(std::max(0.f, Num(line, "persist", 0.f)));
    }

    // The steps that register a registry mechanic (the drill-only steps register none; a hunt and a crawl one each).
    bool Registers(std::string_view line)
    {
        std::string_view const s = ShapeOf(line);
        return !(s == "chase" || s == "walk" || s == "leash" || s == "clone" || s == "cast" || s == "blink"
            || s == "marker");
    }

    // ---- the tag block and the bars --------------------------------------------------------------------------------

    void TestTags()
    {
        CHECK(Drill::kRfdFirstTag == 1050u && Drill::kRfdLastTag == 1199u);
        CHECK(Drill::kRfdFirstTag > Drill::kBfdLastTag);

        std::set<std::uint32_t> const bar = SetOf(Drill::kRfdBarTags);
        std::set<std::uint32_t> const refs = SetOf(Drill::kRfdReferenceTags);
        std::set<std::uint32_t> const group = SetOf(Drill::kRfdGroupTags);
        std::set<std::uint32_t> const reported = SetOf(Drill::kRfdReportedTags);
        CHECK(refs == bar);

        // The tags the drill names (tag=, and the judge=prefer carriers' DropJudgeTag): exactly the barred tags,
        // each in one array.
        std::set<std::uint32_t> used;
        for (Drill::Step const& s : Shapes().steps)
        {
            std::uint32_t const cycle = CycleOfStep(s.line);
            CHECK(cycle < Drill::kRfdCycles);
            std::vector<std::uint32_t> tags;
            if (std::uint32_t const t = Tag(s.line))
                tags.push_back(t);
            if (Is(s.line, "judge", "prefer"))
                tags.push_back(Drill::DropJudgeTag(Tag(s.line)));
            for (std::uint32_t const t : tags)
            {
                used.insert(t);
                CHECK(t >= Drill::kRfdFirstTag && t <= Drill::kRfdLastTag);
                // Never the shared, Ragglesnout or spare blocks (no drill row).
                CHECK(t > Drill::kRfdSharedLastTag);
                CHECK(t < Drill::kRfdRagglesnoutFirstTag || t > Drill::kRfdRagglesnoutLastTag);
                CHECK(t < Drill::kRfdSpareFirstTag);
                Drill::RfdRowBlock const* b = BlockOfTag(t);
                CHECK(b != nullptr && b->cycle == cycle);
            }
        }
        CHECK(Drill::DropJudgeTag(Drill::kRfdTagTkBait) == Drill::kRfdTagTkBaitJudge);
        CHECK(Drill::DropJudgeTag(Drill::kRfdTagGlBile) == Drill::kRfdTagGlBileJudge);
        for (std::uint32_t t = Drill::kRfdFirstTag; t <= Drill::kRfdLastTag; ++t)
        {
            std::size_t const bars = bar.count(t) + group.count(t) + reported.count(t);
            CHECK(bars == (used.count(t) ? 1u : 0u));
        }
        // The blocks: rows 1-8 in order, cycles 0-7, inside the boss slices of RazorfenDownsRework.h (rows 1-3 the
        // Idol's 1060-1079, the heroic row its 1070-1079 half; Ragglesnout's 1140-1149 skipped).
        std::uint32_t row = 1;
        std::uint32_t last = Drill::kRfdSharedLastTag;
        for (Drill::RfdRowBlock const& b : Drill::kRfdRowBlocks)
        {
            CHECK(b.row == row && b.cycle == row - 1 && b.firstTag > last && b.lastTag >= b.firstTag);
            last = b.lastTag;
            ++row;
        }
        CHECK(row == 9u && last == 1189u);
        CHECK(BlockOfTag(1070)->row == 3u && BlockOfTag(1079)->row == 3u && BlockOfTag(1069)->row == 2u);
        CHECK(BlockOfTag(1140) == nullptr && BlockOfTag(1149) == nullptr && BlockOfTag(1190) == nullptr);

        // No other drill names a tag in 1050-1199.
        for (Drill::Def const& d : Drill::All())
            if (&d != &Shapes())
                for (Drill::Step const& s : d.steps)
                {
                    std::uint32_t const t = Tag(s.line);
                    CHECK(t < Drill::kRfdFirstTag || t > Drill::kRfdLastTag);
                }
    }

    void TestDef()
    {
        Drill::Def const& d = Shapes();
        CHECK(d.cycleMs == Drill::kRfdCycleMs && d.defaultCycles == Drill::kRfdCycles);
        CHECK(!d.ownerAtCreature);
        for (std::uint32_t c = 0; c < Drill::kRfdCycles; ++c)
            CHECK(!Cycle(c).empty());
        // Every step in a cycle starts after the one before and ends inside its cycle; no step repeats itself.
        for (std::uint32_t c = 0; c < Drill::kRfdCycles; ++c)
        {
            std::uint32_t prev = 0;
            for (Timed const& s : Cycle(c))
            {
                CHECK(s.at >= prev && s.at < d.cycleMs);
                prev = s.at;
                CHECK(Drill::StepRepeatOffsets(s.line).size() == 1u);
                if (Registers(s.line))
                    CHECK(s.at + LifeMs(s.line) <= d.cycleMs);
            }
        }
        // RB-29: no blink or walk on the instant a shape resolves; a follow-up on the last point or pick (at=prev,
        // pick=same) registers at least 0.5 s after the shape before it resolves.
        for (std::uint32_t c = 0; c < Drill::kRfdCycles; ++c)
        {
            std::vector<Timed> const steps = Cycle(c);
            for (Timed const& m : steps)
            {
                if (ShapeOf(m.line) != "blink" && ShapeOf(m.line) != "walk"
                    && !Is(m.line, "at", "prev") && !Is(m.line, "pick", "same"))
                    continue;
                for (Timed const& s : steps)
                    if (&s != &m && Registers(s.line) && s.at < m.at)
                    {
                        std::uint32_t const resolve = s.at + Drill::WarnMs(s.line);
                        CHECK(resolve != m.at);
                        if (ShapeOf(m.line) != "blink" && ShapeOf(m.line) != "walk")
                            CHECK(resolve > m.at || resolve + 500u <= m.at);
                    }
            }
        }
        // The drill's own load: every cycle's live mechanics at once stay far below the map's cap.
        for (std::uint32_t c = 0; c < Drill::kRfdCycles; ++c)
        {
            std::vector<Timed> const steps = Cycle(c);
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
            CHECK(peak * 4 < Drill::kRfdMaxActivePerMap);
        }
        CHECK(std::string_view(d.name) == "razorfen-downs-shapes");
    }

    // ---- row 1: The Idol's waves ------------------------------------------------------------------------------------

    void TestRow1()
    {
        std::vector<Timed> const c = Cycle(0);
        // Three waves 20 s apart, each a Captain (8), a Flamecaller (7) and a Patron (5), gone before the next.
        std::vector<Timed> const bodies = WithShape(c, "clone");
        CHECK(bodies.size() == 9u);
        for (std::size_t i = 0; i < bodies.size(); ++i)
        {
            std::uint32_t const wave = static_cast<std::uint32_t>(i / 3);
            CHECK(bodies[i].at == 2000u + 20000u * wave && Tag(bodies[i].line) == Drill::kRfdTagIdWave);
            CHECK(Num(bodies[i].line, "kill") == (i % 3 == 0 ? 8.f : i % 3 == 1 ? 7.f : 5.f));
            CHECK(Num(bodies[i].line, "hp") == (i % 3 == 0 ? 5000.f : i % 3 == 1 ? 3000.f : 1500.f));
            CHECK(bodies[i].at + static_cast<std::uint32_t>(MsOf(bodies[i].line)) <= 2000u + 20000u * (wave + 1));
        }
        // Flame Strike kicked by a live wave body, one a wave, 2 s after it arrives.
        std::vector<Timed> const kicks = WithTag(c, Drill::kRfdTagIdStrikeKick);
        CHECK(kicks.size() == 3u);
        for (std::size_t i = 0; i < kicks.size(); ++i)
            CHECK(kicks[i].at == bodies[3 * i].at + 2000u && Is(kicks[i].line, "by", "twin")
                && Is(kicks[i].line, "kick", "1"));
        // Every fat lands at=prev at the resolve of the spit before it (the last point circle), 8 s at 2%.
        std::vector<Timed> const fats = WithTag(c, Drill::kRfdTagIdFat);
        CHECK(fats.size() == 5u);
        for (Timed const& f : fats)
        {
            CHECK(Is(f.line, "at", "prev") && Num(f.line, "persist") == 8000.f && Num(f.line, "pct") == 2.f);
            std::optional<Timed> spit;
            for (Timed const& s : c)
                if (s.at < f.at && ShapeOf(s.line) == "circle" && Tag(s.line) != Drill::kRfdTagIdFat)
                    spit = s;
            CHECK(spit && Tag(spit->line) == Drill::kRfdTagIdSpit);
            CHECK(spit && spit->at + Drill::WarnMs(spit->line) + 500u == f.at);
        }
        // Spits under the pile (at=target): the tank drags it off the fat, the stand-in following it.
        CHECK(WithTag(c, Drill::kRfdTagIdSpit).size() == 5u);
        std::uint32_t underPile = 0;
        for (Timed const& s : WithTag(c, Drill::kRfdTagIdSpit))
            underPile += Is(s.line, "at", "target") ? 1u : 0u;
        CHECK(underPile == 3u);
        std::vector<Timed> const chase = WithShape(c, "chase");
        CHECK(chase.size() == 1u && chase[0].at == 0u && MsOf(chase[0].line) >= 58000.f);
        for (Timed const& s : WithTag(c, Drill::kRfdTagIdSpit))
            CHECK(SizeOf(s.line) == 5.f && Num(s.line, "pct") == 30.f && Is(s.line, "weak", "1"));
    }

    // ---- row 2: The Idol's Breath, Meat Hook, Cleaver, Belch -------------------------------------------------------

    void TestRow2()
    {
        std::vector<Timed> const c = Cycle(1);
        // The Chef: one body the tank holds (body mode: no kill=), living through every Cleaver and Hook.
        std::vector<Timed> const chef = WithShape(c, "clone");
        CHECK(chef.size() == 1u && !Drill::Value(chef[0].line, "kill") && Is(chef[0].line, "pick", "tank"));
        std::uint32_t const chefEnd = chef[0].at + static_cast<std::uint32_t>(MsOf(chef[0].line));
        std::vector<Timed> const cleavers = WithTag(c, Drill::kRfdTagIdCleaver);
        CHECK(cleavers.size() == 5u);
        for (std::size_t i = 0; i < cleavers.size(); ++i)
        {
            CHECK(ShapeOf(cleavers[i].line) == "frontal" && Is(cleavers[i].line, "anchor", "twin"));
            CHECK(SizeOf(cleavers[i].line) == 8.f && Num(cleavers[i].line, "angle") == 90.f);
            CHECK(cleavers[i].at > chef[0].at && cleavers[i].at + 1500u <= chefEnd);
            if (i)
                CHECK(cleavers[i].at - cleavers[i - 1].at == 8000u);
        }
        std::vector<Timed> const hooks = WithTag(c, Drill::kRfdTagIdHook);
        CHECK(hooks.size() == 2u && hooks[1].at - hooks[0].at >= 12000u);
        for (Timed const& h : hooks)
            CHECK(Is(h.line, "anchor", "twin") && Is(h.line, "to", "member") && Num(h.line, "min") == 15.f
                && Num(h.line, "width") == 3.f && Is(h.line, "fix", "1") && h.at + 1500u <= chefEnd);
        // The Breath: a locked 40 yd 30 degree cone from the mouth (11 yd past the stand-in) through a member, every
        // 20 s.
        std::vector<Timed> const breaths = WithTag(c, Drill::kRfdTagIdBreath);
        CHECK(breaths.size() == 3u);
        for (std::size_t i = 0; i < breaths.size(); ++i)
        {
            std::string_view const l = breaths[i].line;
            CHECK(ShapeOf(l) == "cone" && SizeOf(l) == Drill::kRfdBreathLengthYd
                && Num(l, "angle") == Drill::kRfdBreathAngleDeg && Is(l, "fix", "1") && Is(l, "to", "member"));
            std::optional<std::pair<float, float>> const sh = PairOf(l, "shift");
            CHECK(sh && sh->first == Drill::kRfdIdolMouthAheadYd && sh->second == 0.f);
            if (i)
                CHECK(breaths[i].at - breaths[i - 1].at == 20000u);
        }
        // Putrid Belch: 10 yd on Plaguemaw every 15 s.
        std::vector<Timed> const belch = WithTag(c, Drill::kRfdTagIdBelch);
        CHECK(belch.size() == 3u);
        for (std::size_t i = 0; i < belch.size(); ++i)
        {
            CHECK(SizeOf(belch[i].line) == 10.f && Is(belch[i].line, "anchor", "target"));
            if (i)
                CHECK(belch[i].at - belch[i - 1].at == 15000u);
        }
    }

    // ---- row 3: The Idol heroic -------------------------------------------------------------------------------------

    void TestRow3()
    {
        std::vector<Timed> const c = Cycle(2);
        // Three Patrons a wave, three waves; each crawl reaches Plaguemaw inside its life (unmet: a group failure).
        std::vector<Timed> const crawls = WithTag(c, Drill::kRfdTagIdPatron);
        CHECK(crawls.size() == 9u);
        for (Timed const& p : crawls)
        {
            std::string_view const l = p.line;
            CHECK(ShapeOf(l) == "crawl" && Num(l, "need") == 1.f);
            std::optional<std::pair<float, float>> const from = PairOf(l, "from");
            CHECK(from.has_value());
            if (!from)
                continue;
            CHECK(from->second == Num(l, "bearing"));
            float const walk = (from->first - Num(l, "yd")) / Num(l, "speed");
            CHECK(walk * 1000.f < MsOf(l) && walk >= 12.f);
        }
        // Two kick priorities at once: every Bloodlust (by the Captain) overlaps a Stoke the Oven (by the stand-in).
        std::vector<Timed> const lusts = WithTag(c, Drill::kRfdTagIdBloodlust);
        std::vector<Timed> const stokes = WithTag(c, Drill::kRfdTagIdStoke);
        CHECK(lusts.size() == 2u && stokes.size() == 5u);
        std::vector<Timed> const captains = WithTag(c, Drill::kRfdTagIdCaptain);
        CHECK(captains.size() == 2u);
        for (std::size_t i = 0; i < lusts.size(); ++i)
        {
            std::optional<Drill::CastStep> const l = Drill::ParseCast(Drill::StripPlanKeys(lusts[i].line));
            CHECK(l && l->kick && l->byTwin && l->spell == 205011u);
            CHECK(lusts[i].at > captains[i].at && lusts[i].at + 3000u
                <= captains[i].at + static_cast<std::uint32_t>(MsOf(captains[i].line)));
            bool overlap = false;
            for (Timed const& s : stokes)
                overlap = overlap || (s.at >= lusts[i].at && s.at < lusts[i].at + 3000u);
            CHECK(overlap);
        }
        for (std::size_t i = 0; i < stokes.size(); ++i)
        {
            std::optional<Drill::CastStep> const s = Drill::ParseCast(Drill::StripPlanKeys(stokes[i].line));
            CHECK(s && s->kick && !s->byTwin && s->spell == 205012u);
            if (i)
                CHECK(stokes[i].at - stokes[i - 1].at >= 8000u);
        }
        // Heroic numbers: spits three at 50%, the Breath 60%, the Captain 11,000.
        std::vector<Timed> const spits = WithTag(c, Drill::kRfdTagIdSpitH);
        CHECK(spits.size() == 6u);
        for (Timed const& s : spits)
            CHECK(Num(s.line, "pct") == 50.f);
        for (Timed const& b : WithTag(c, Drill::kRfdTagIdBreathH))
            CHECK(Num(b.line, "pct") == 60.f);
        for (Timed const& k : captains)
            CHECK(Num(k.line, "hp") == 11000.f && Num(k.line, "kill") == 8.f);
        CHECK(WithTag(c, Drill::kRfdTagIdFatH).size() == 2u);
    }

    // ---- row 4: Tuten'kash ----------------------------------------------------------------------------------------

    void TestRow4()
    {
        std::vector<Timed> const c = Cycle(3);
        // Every strand: a 2 yd persistent crossable point line, a touch reported (pct=0).
        std::uint32_t strands = 0;
        for (Timed const& s : c)
            if (ShapeOf(s.line) == "line")
            {
                ++strands;
                std::uint32_t const t = Tag(s.line);
                CHECK(t == Drill::kRfdTagTkStrand || t == Drill::kRfdTagTkStrandH || t == Drill::kRfdTagTkFan);
                CHECK(Num(s.line, "width") == Drill::kRfdStrandWidthYd && Is(s.line, "crossable", "1"));
                CHECK(Num(s.line, "persist") > 0.f && Num(s.line, "pct") == 0.f);
                CHECK(!Drill::Value(s.line, "anchor"));
                // A strand through a member is frozen (fix=1): a point line.
                if (Drill::Value(s.line, "to"))
                    CHECK(Is(s.line, "fix", "1") && Is(s.line, "to", "member"));
            }
        CHECK(strands == 12u);
        // Nothing but strands is crossable.
        for (Timed const& s : c)
            if (ShapeOf(s.line) != "line")
                CHECK(!Drill::Value(s.line, "crossable"));

        // The three fixed strands cross at kRfdMeet (within 0.1 yd), each the segment kRfdMeetStrands names.
        std::vector<std::pair<Geo::Vec3, Geo::Vec3>> fixed;
        for (Timed const& s : WithTag(c, Drill::kRfdTagTkStrand))
            if (!Drill::Value(s.line, "to"))
                fixed.push_back(LineEnds(s.line));
        CHECK(fixed.size() == std::size(Drill::kRfdMeetStrands));
        Geo::Vec3 const meet = At(Drill::kRfdMeet);
        for (std::size_t i = 0; i < fixed.size() && i < std::size(Drill::kRfdMeetStrands); ++i)
        {
            CHECK(Dist(fixed[i].first, At(Drill::kRfdMeetStrands[i].a)) < 0.05f);
            CHECK(Dist(fixed[i].second, At(Drill::kRfdMeetStrands[i].b)) < 0.05f);
            for (std::size_t j = i + 1; j < fixed.size(); ++j)
            {
                std::optional<Geo::Vec3> const m = Meet(fixed[i], fixed[j]);
                CHECK(m && Dist(*m, meet) < 0.1f);
            }
        }
        // The bait: a hidden carried circle (pct=0) dropped onto a live point circle and judged, Pounce at the last
        // point circle 2.5 s later: the meet marker, live, at kRfdMeet.
        std::vector<Timed> const baits = WithTag(c, Drill::kRfdTagTkBait);
        std::vector<Timed> const pounces = WithTag(c, Drill::kRfdTagTkPounce);
        CHECK(baits.size() == 2u && pounces.size() == 2u);
        for (std::size_t i = 0; i < baits.size() && i < pounces.size(); ++i)
        {
            std::string_view const b = baits[i].line;
            CHECK(Is(b, "anchor", "member") && Is(b, "drop", "prefer") && Is(b, "judge", "prefer")
                && Num(b, "pct") == 0.f);
            CHECK(pounces[i].at == baits[i].at + Drill::WarnMs(b) + 500u);
            CHECK(Is(pounces[i].line, "at", "prev") && SizeOf(pounces[i].line) == Drill::kRfdPounceYd);
            // The last point circle before the Pounce (strands are lines; the bait rides a member) is a live meet
            // marker; no clone ends in between (a clone's end moves at=prev).
            std::optional<Timed> lastPoint;
            for (Timed const& s : c)
                if (s.at < pounces[i].at && ShapeOf(s.line) == "circle" && CenterOf(s.line))
                    lastPoint = s;
            CHECK(lastPoint && Tag(lastPoint->line) == Drill::kRfdTagTkMeet);
            if (lastPoint)
            {
                CHECK(Dist(*CenterOf(lastPoint->line), meet) < 0.01f);
                CHECK(lastPoint->at + LifeMs(lastPoint->line) > pounces[i].at);
            }
            for (Timed const& k : WithShape(c, "clone"))
            {
                std::uint32_t const end = k.at + static_cast<std::uint32_t>(MsOf(k.line));
                CHECK(!(lastPoint && end > lastPoint->at && end < pounces[i].at));
            }
        }
        // Web Spray twice, each a fixed cone at a member; its fan of three from his feet toward the group.
        CHECK(WithTag(c, Drill::kRfdTagTkSpray).size() == 2u);
        std::vector<Timed> const fan = WithTag(c, Drill::kRfdTagTkFan);
        CHECK(fan.size() == 3u);
        for (Timed const& f : fan)
            CHECK(!PairOf(f.line, "shift") && std::fabs(Num(f.line, "offset") - 180.f) <= 20.f);
        // Spin kicked from a live Reaver; the heroic strands every 6 s; the flood at the group's spot last.
        for (Timed const& k : WithTag(c, Drill::kRfdTagTkSpin))
            CHECK(Is(k.line, "by", "twin") && Is(k.line, "kick", "1"));
        std::vector<Timed> const heroic = WithTag(c, Drill::kRfdTagTkStrandH);
        CHECK(heroic.size() == 4u);
        for (std::size_t i = 1; i < heroic.size(); ++i)
            CHECK(heroic[i].at - heroic[i - 1].at == 6000u);
        std::vector<Timed> const flood = WithTag(c, Drill::kRfdTagTkFlood);
        CHECK(flood.size() == 1u && Is(flood[0].line, "at", "group") && flood[0].at > heroic.back().at);
        // Every strand still stands when the flood resolves (the box it must cross).
        std::uint32_t const floodAt = flood[0].at + Drill::WarnMs(flood[0].line);
        for (Timed const& s : WithShape(c, "line"))
            CHECK(s.at + LifeMs(s.line) >= floodAt);
    }

    // ---- row 5: Mordresh Fire Eye --------------------------------------------------------------------------------

    void TestRow5()
    {
        std::vector<Timed> const c = Cycle(4);
        // Twelve unlit skeletons, three a cluster, each within the spread of its cluster's center.
        std::vector<Timed> const bones = WithTag(c, Drill::kRfdTagMoSkeleton);
        CHECK(bones.size() == 12u);
        std::uint32_t perCluster[std::size(Drill::kRfdClusters)] = {};
        for (Timed const& b : bones)
        {
            CHECK(b.at == 0u && Num(b.line, "pct") == 0.f && Num(b.line, "persist") > 0.f);
            std::optional<Geo::Vec3> const p = CenterOf(b.line);
            CHECK(p.has_value());
            if (!p)
                continue;
            for (std::size_t k = 0; k < std::size(Drill::kRfdClusters); ++k)
                if (Dist(*p, At(Drill::kRfdClusters[k])) <= Drill::kRfdClusterSpreadYd * 1.5f)
                    ++perCluster[k];
        }
        for (std::uint32_t n : perCluster)
            CHECK(n == 3u);
        // He steps to the last cluster registered (blink at=prev), novas 10 yd on himself, and goes home.
        CHECK(Dist(*CenterOf(bones.back().line), At(Drill::kRfdClusters[3])) < 0.01f);
        std::vector<Timed> const blinks = WithShape(c, "blink");
        CHECK(blinks.size() == 2u && Is(blinks[0].line, "at", "prev") && Is(blinks[1].line, "home", "1"));
        std::vector<Timed> const nova = WithTag(c, Drill::kRfdTagMoNova);
        CHECK(nova.size() == 1u && nova[0].at == blinks[0].at && Is(nova[0].line, "anchor", "target")
            && SizeOf(nova[0].line) == 10.f);
        CHECK(blinks[1].at >= nova[0].at + Drill::WarnMs(nova[0].line));
        for (Timed const& s : c)
            if (s.at > 0u && s.at <= blinks[0].at && ShapeOf(s.line) == "circle")
                CHECK(!CenterOf(s.line) && !Is(s.line, "at", "prev"));
        // Fireball: kicked, its splash carried by a non-tank away from the flock; heroic two marks at 50%.
        std::vector<Timed> const balls = WithTag(c, Drill::kRfdTagMoFireball);
        CHECK(balls.size() == 4u);
        for (Timed const& f : balls)
        {
            CHECK(Is(f.line, "anchor", "member") && Is(f.line, "drop", "avoid,away") && SizeOf(f.line) == 5.f);
            CHECK(Is(f.line, "pick", "nontank") || Is(f.line, "pick", "other"));
            bool kicked = false;
            for (Timed const& k : WithTag(c, Drill::kRfdTagMoKick))
                kicked = kicked || k.at == f.at;
            CHECK(kicked);
        }
        // Bone Burst on each Flaming corpse (at=prev) as its body ends.
        std::vector<Timed> const flaming = WithTag(c, Drill::kRfdTagMoFlaming);
        std::vector<Timed> const bursts = WithTag(c, Drill::kRfdTagMoBurst);
        CHECK(flaming.size() == 2u && bursts.size() == 2u);
        for (std::size_t i = 0; i < flaming.size() && i < bursts.size(); ++i)
        {
            std::uint32_t const end = flaming[i].at + static_cast<std::uint32_t>(MsOf(flaming[i].line));
            CHECK(Is(bursts[i].line, "at", "prev") && bursts[i].at > end && bursts[i].at <= end + 1000u);
            for (Timed const& s : c)
                if (s.at > end && s.at < bursts[i].at && ShapeOf(s.line) == "circle")
                    CHECK(!CenterOf(s.line));
        }
        // Heroic park: the tank holds the pile at least 15 yd from every cluster, the stand-in following.
        std::vector<Timed> const park = WithTag(c, Drill::kRfdTagMoPark);
        CHECK(park.size() == 1u && Is(park[0].line, "park", "1"));
        for (Drill::RfdPoint const& k : Drill::kRfdClusters)
            CHECK(Dist(*CenterOf(park[0].line), At(k)) >= 15.f);
        std::vector<Timed> const chase = WithShape(c, "chase");
        CHECK(chase.size() == 1u && chase[0].at <= park[0].at
            && chase[0].at + static_cast<std::uint32_t>(MsOf(chase[0].line)) >= park[0].at + 10000u);
    }

    // ---- row 6: Glutton ------------------------------------------------------------------------------------------

    void TestRow6()
    {
        std::vector<Timed> const c = Cycle(5);
        std::vector<Timed> const corpses = WithTag(c, Drill::kRfdTagGlCorpse);
        CHECK(corpses.size() == std::size(Drill::kRfdCorpses));
        for (std::size_t i = 0; i < corpses.size() && i < std::size(Drill::kRfdCorpses); ++i)
        {
            CHECK(Dist(*CenterOf(corpses[i].line), At(Drill::kRfdCorpses[i])) < 0.01f);
            if (i)
                CHECK(std::fabs(Dist(At(Drill::kRfdCorpses[i]), At(Drill::kRfdCorpses[i - 1])) - 12.f) < 0.01f);
        }
        // The park beside the best corpse (the second): nearer it than any other, at least 8 s before the meal
        // (kRfd: the emote 8 s after the park's start), the stand-in following the tank.
        std::vector<Timed> const park = WithTag(c, Drill::kRfdTagGlPark);
        CHECK(park.size() == 1u && Is(park[0].line, "park", "1"));
        Geo::Vec3 const spot = *CenterOf(park[0].line);
        CHECK(Dist(spot, At(Drill::kRfdGluttonPark)) < 0.01f);
        // The live park's radius (GluttonLogic.h Tune::kParkRadiusYd, F-1d), and every point of the circle nearer the
        // best corpse than any other (the circle's far side toward a neighbor still reads the best one).
        float const parkYd = SizeOf(park[0].line);
        CHECK(parkYd == Drill::kRfdGluttonParkYd && parkYd == 2.5f);
        for (std::size_t i = 0; i < std::size(Drill::kRfdCorpses); ++i)
            if (i != 1)
                CHECK(Dist(spot, At(Drill::kRfdCorpses[1])) + 2.f * parkYd
                    < Dist(spot, At(Drill::kRfdCorpses[i])));
        CHECK(Num(park[0].line, "persist") >= 8000.f);
        std::vector<Timed> const chase = WithShape(c, "chase");
        CHECK(chase.size() == 1u && chase[0].at <= park[0].at);
        // Bile: carried by a non-tank onto a corpse else the edge, judged; its pool there for a while, gone before
        // the next Bile (a pool is a live point circle the next drop would prefer).
        std::vector<Timed> const biles = WithTag(c, Drill::kRfdTagGlBile);
        std::vector<Timed> const pools = WithTag(c, Drill::kRfdTagGlPool);
        CHECK(biles.size() == 2u && pools.size() == 2u);
        for (std::size_t i = 0; i < biles.size() && i < pools.size(); ++i)
        {
            std::string_view const b = biles[i].line;
            CHECK(Is(b, "drop", "prefer,edge,away") && Is(b, "judge", "prefer") && Is(b, "pick", "nontank"));
            CHECK(pools[i].at == biles[i].at + Drill::WarnMs(b) + 500u && Is(pools[i].line, "pick", "same")
                && Num(pools[i].line, "pct") == 2.f);
            if (i + 1 < biles.size())
                CHECK(pools[i].at + LifeMs(pools[i].line) <= biles[i + 1].at);
            // The park is not live while a Bile drops (it is a point circle too).
            CHECK(biles[i].at >= park[0].at + LifeMs(park[0].line) || biles[i].at + 2000u <= park[0].at);
        }
        // Gore to a far member, Frost Breath, two Venom Spits.
        for (Timed const& g : WithTag(c, Drill::kRfdTagGlGore))
            CHECK(Num(g.line, "width") == 4.f && Num(g.line, "min") == 15.f && Is(g.line, "reach", "1"));
        for (Timed const& b : WithTag(c, Drill::kRfdTagGlBreath))
            CHECK(ShapeOf(b.line) == "frontal" && SizeOf(b.line) == 15.f);
        CHECK(WithTag(c, Drill::kRfdTagGlSpit).size() == 2u);
    }

    // ---- row 7: Amnennar ------------------------------------------------------------------------------------------

    void TestRow7()
    {
        std::vector<Timed> const c = Cycle(6);
        auto const spotIndex = [](std::string_view line) -> int
        {
            std::optional<Geo::Vec3> const p = CenterOf(line);
            for (std::size_t i = 0; p && i < std::size(Drill::kRfdSpectreSpots); ++i)
                if (Dist(*p, At(Drill::kRfdSpectreSpots[i])) < 0.01f)
                    return static_cast<int>(i);
            return -1;
        };
        // Four spectres 3 s apart at 8 yd and 30%, two rounds; then eight 1.5 s apart at the heroic 10 yd and 50%,
        // two rounds; each a 2 s glow, jittered (away=3), a spot glowing again only after 12 s.
        std::vector<Timed> const normal = WithTag(c, Drill::kRfdTagAmNova);
        std::vector<Timed> const heroic = WithTag(c, Drill::kRfdTagAmNovaH);
        CHECK(normal.size() == 8u && heroic.size() == 16u);
        for (std::vector<Timed> const* set : { &normal, &heroic })
        {
            std::vector<int> lastAt(std::size(Drill::kRfdSpectreSpots), -1000000);
            for (std::size_t i = 0; i < set->size(); ++i)
            {
                std::string_view const l = (*set)[i].line;
                int const k = spotIndex(l);
                CHECK(k >= 0 && Drill::WarnMs(l) == 2000u && Num(l, "away") == 3.f);
                if (k < 0)
                    continue;
                CHECK(static_cast<int>((*set)[i].at) - lastAt[k] >= 12000);
                lastAt[k] = static_cast<int>((*set)[i].at);
                if (i)
                    CHECK((*set)[i].at - (*set)[i - 1].at == (set == &normal ? 3000u : 1500u)
                        || (set == &normal && i == 4u) || (set == &heroic && i == 8u));
            }
        }
        for (Timed const& n : normal)
            CHECK(SizeOf(n.line) == 8.f && Num(n.line, "pct") == 30.f);
        for (Timed const& n : heroic)
            CHECK(SizeOf(n.line) == 10.f && Num(n.line, "pct") == 50.f);
        // The storm: a hunt at half run speed (3.5 yd/s, KT's storm chaseSpeed) on a non-tank who flees it.
        std::vector<Timed> const storms = WithTag(c, Drill::kRfdTagAmStorm);
        CHECK(storms.size() == 2u);
        for (Timed const& s : storms)
        {
            CHECK(ShapeOf(s.line) == "hunt" && Is(s.line, "flee", "1") && Is(s.line, "pick", "nontank"));
            CHECK(std::fabs(Num(s.line, "speed") * Drill::kPlayerRunYdS - 3.5f) < 1e-4f && SizeOf(s.line) == 6.f);
            CHECK(Num(s.line, "persist") >= 12000.f);
        }
        // Death and Decay under him, dragged out (the stand-in follows the tank through both).
        std::vector<Timed> const decay = WithTag(c, Drill::kRfdTagAmDecay);
        std::vector<Timed> const chase = WithShape(c, "chase");
        CHECK(decay.size() == 2u && chase.size() == 1u);
        for (Timed const& d : decay)
        {
            CHECK(Is(d.line, "at", "target") && SizeOf(d.line) == 8.f);
            CHECK(chase[0].at + static_cast<std::uint32_t>(MsOf(chase[0].line)) >= d.at + LifeMs(d.line));
        }
        // Frostbolt and Shadow Bolt kicked, the stand-in's casts never overlapping.
        std::vector<Timed> const casts = WithShape(c, "cast");
        CHECK(casts.size() == 4u);
        for (std::size_t i = 1; i < casts.size(); ++i)
            CHECK(casts[i].at >= casts[i - 1].at + static_cast<std::uint32_t>(MsOf(casts[i - 1].line)));
    }

    // ---- row 8: The Long Cold's ramp ------------------------------------------------------------------------------

    void TestRow8()
    {
        std::vector<Timed> const c = Cycle(7);
        std::vector<Timed> const walks = WithShape(c, "walk");
        CHECK(walks.size() == 2u && SizeOf(walks[0].line) == 50.f && SizeOf(walks[1].line) == 50.f);
        CHECK(!Drill::Value(walks[0].line, "offset") && Num(walks[1].line, "offset") == 180.f);
        CHECK(walks[1].at >= walks[0].at + static_cast<std::uint32_t>(MsOf(walks[0].line)));
        float const half = Drill::kRfdRampWidthYd / 2.f;
        std::uint32_t storms = 0;
        std::uint32_t novas = 0;
        for (Timed const& s : c)
        {
            std::string_view const shape = ShapeOf(s.line);
            if (shape != "circle")
                continue;
            // Every hazard keeps the bots on the ramp (inbox= 14 wide, 80 long, from 25 yd behind the stand-in).
            CHECK(Is(s.line, "inbox", "14x80:15"));
            std::optional<Geo::Vec3> const p = CenterOf(s.line);
            CHECK(p && p->x >= 0.f && p->x <= 50.f);
            if (!p)
                continue;
            float const r = SizeOf(s.line);
            if (Tag(s.line) == Drill::kRfdTagLcStorm)
            {
                // A storm leaves a lane of at least 5.5 yd beside it (§5: the storm lanes at every ramp station).
                ++storms;
                float const covered = std::min(half, std::fabs(p->y) + r) - std::max(-half, std::fabs(p->y) - r);
                CHECK(Drill::kRfdRampWidthYd - covered >= 5.5f);
                CHECK(r == 5.f && Num(s.line, "pct") == 12.f && Num(s.line, "persist") > 0.f);
            }
            else
            {
                // A nova on the ramp's middle spans it (no way past but to wait).
                ++novas;
                CHECK(Tag(s.line) == Drill::kRfdTagLcNova || Tag(s.line) == Drill::kRfdTagLcShadowNova);
                CHECK(r == Drill::kRfdRampNovaYd && std::fabs(p->y) + half <= r && Num(s.line, "pct") == 50.f);
            }
        }
        CHECK(storms == 11u && novas == 5u);
        // Storms on alternate sides: two in a row never on the same side (a lane opens as another closes).
        std::vector<Timed> const st = WithTag(c, Drill::kRfdTagLcStorm);
        for (std::size_t i = 1; i < st.size(); ++i)
            CHECK(CenterOf(st[i].line)->y * CenterOf(st[i - 1].line)->y < 0.f);
        std::vector<Timed> const leash = WithTag(c, Drill::kRfdTagLcStraggler);
        CHECK(leash.size() == 1u && Is(leash[0].line, "role", "nonhealer") && SizeOf(leash[0].line) == 30.f);
    }

    // ---- the 256-cap measure ---------------------------------------------------------------------------------------

    void TestCapMeasure()
    {
        CHECK(Drill::kRfdMaxActivePerMap == 256u);
        CHECK(Drill::RfdFired(11999, 12000, 12000) == 0u && Drill::RfdFired(12000, 12000, 12000) == 1u
            && Drill::RfdFired(23999, 12000, 12000) == 1u && Drill::RfdFired(24000, 12000, 12000) == 2u);
        // Kill times at the rule 20 basis (1,776): built heroic health (§3.6) and the spec's.
        std::uint32_t const tkBuilt = Drill::RfdKillMs(180000);
        std::uint32_t const tkSpec = Drill::RfdKillMs(260000);
        std::uint32_t const moBuilt = Drill::RfdKillMs(220000);
        std::uint32_t const amBuilt = Drill::RfdKillMs(205000);
        std::uint32_t const amSpec = Drill::RfdKillMs(470000);
        CHECK(tkBuilt == 101351u && tkSpec == 146396u && moBuilt == 123873u && amBuilt == 115427u
            && amSpec == 264639u);
        // Tuten'kash: 8 timed + 25 sprayed + 21 spun strands at the built kill, 74 at the spec's; with Pounce, the
        // cone and the bait 57 and 77 live mechanics.
        CHECK(Drill::RfdTutenkashStrandsAt(tkBuilt, tkBuilt) == 54u && Drill::RfdTutenkashPeak(tkBuilt) == 57u);
        CHECK(Drill::RfdTutenkashStrandsAt(tkSpec, tkSpec) == 74u && Drill::RfdTutenkashPeak(tkSpec) == 77u);
        // Mordresh: 20 skeletons at the built kill, 43 at worst.
        CHECK(Drill::RfdMordreshSkeletonsAt(moBuilt) == 20u && Drill::RfdMordreshPeak(moBuilt) == 43u);
        // Amnennar: 7 spectres and 6 storms at the built kill (15), 9 and 13 at the spec's (24, §3.6's 13 storms).
        CHECK(Drill::RfdAmnennarSpectresAt(amBuilt, amBuilt) == 7u && Drill::RfdAmnennarStormsAt(amBuilt) == 6u);
        CHECK(Drill::RfdAmnennarPeak(amBuilt) == 15u && Drill::RfdAmnennarPeak(amSpec) == 24u);
        CHECK(Drill::RfdAmnennarStormsAt(amSpec) == 13u);
        // The Long Cold at 187 s: 9 spectres, 9 storms, 17 ramp storms, 5 ramp spectres, 7 Death and Decays.
        CHECK(Drill::RfdLongColdPeak(Drill::kRfdLongColdMs) == 49u);
        // Every peak under the cap with room for the rest of the map (each under a third of it).
        for (std::uint32_t peak : { Drill::RfdTutenkashPeak(tkBuilt), Drill::RfdTutenkashPeak(tkSpec),
            Drill::RfdMordreshPeak(moBuilt), Drill::RfdAmnennarPeak(amBuilt), Drill::RfdAmnennarPeak(amSpec),
            Drill::RfdLongColdPeak(Drill::kRfdLongColdMs) })
            CHECK(peak * 3 < Drill::kRfdMaxActivePerMap);
        // How long each heroic fight must last to reach the cap (whole seconds): Tuten'kash about 500 s (five times
        // the built kill), Mordresh and Amnennar never in any real fight.
        auto const capAt = [](auto peakAt)
        {
            std::uint32_t t = 0;
            while (peakAt(t) < Drill::kRfdMaxActivePerMap && t < 10000000u)
                t += 1000;
            return t;
        };
        std::uint32_t const tkCap = capAt([](std::uint32_t t) { return Drill::RfdTutenkashPeak(t); });
        CHECK(tkCap == 500000u && tkCap > 4 * tkBuilt);
        CHECK(capAt([](std::uint32_t t) { return Drill::RfdMordreshPeak(t); }) == 1740000u);
        CHECK(capAt([](std::uint32_t t) { return Drill::RfdAmnennarPeak(t); }) == 3810000u);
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
    return Report("razorfen_downs_drill_test");
}
