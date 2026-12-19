// Standalone tests for the Maraudon drills (Maraudon build §3.9 rows 1-10, WP G1): `maraudon-shapes` (rows 1-9, one
// 60 s cycle a row) and the GM drill `maraudon-mother` (row 10) in src/MechanicDrill.h: the tag blocks (20 a boss,
// MaraudonRework.h's kDrillTags*), the bar arrays, each row's timeline and geometry (Rupture's ring, the hedges from
// 6 yd out, the clouds' timed get-in, the lane patterns, the bond feet), the new grammar's lines (open=, crossopen=,
// window=, lift=near, ally=1) and the 256-cap measure (Gizlock's heroic field at 60 mines, rule 137; Razorlash's
// hedges and Rotgrip's slicks). Every step's parse through the live `.mech test` parser is drill_parse_test's and the
// generic checks (start order, every step over inside its cycle) are drill_test's.
// Build: tests/run.sh mara (or the same g++ line by hand).

#include "check.h"
#include "MechanicDrill.h"
#include "MechanicGeometry.h"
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

    // A `<key>=<i>+<j>..` list of lane numbers (1-based); empty without one.
    std::vector<std::uint32_t> LanesOf(std::string_view line, std::string_view key)
    {
        std::vector<std::uint32_t> out;
        std::optional<std::string_view> v = Drill::Value(line, key);
        if (!v)
            return out;
        std::string_view rest = *v;
        while (!rest.empty())
        {
            std::size_t const plus = rest.find('+');
            out.push_back(Drill::DigitsNumber(rest.substr(0, plus)).value_or(0u));
            if (plus == std::string_view::npos)
                break;
            rest.remove_prefix(plus + 1);
        }
        return out;
    }

    Drill::Def const& Shapes()
    {
        Drill::Def const* d = Drill::Find("maraudon-shapes");
        CHECK(d != nullptr);
        return *d;
    }

    Drill::Def const& Mother()
    {
        Drill::Def const* d = Drill::Find("maraudon-mother");
        CHECK(d != nullptr);
        return *d;
    }

    constexpr std::uint32_t kNoCycle = 99;

    // The cycle a step runs in (its `cycle=<k>/kMaraCycles`); kNoCycle when it has none or another divisor.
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
        return k && m && *m == Drill::kMaraCycles && *k < *m ? *k : kNoCycle;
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

    Drill::MaraRowBlock const* BlockOfTag(std::uint32_t tag)
    {
        for (Drill::MaraRowBlock const& b : Drill::kMaraRowBlocks)
            if (tag >= b.firstTag && tag <= b.lastTag)
                return &b;
        return nullptr;
    }

    float Dist(Geo::Vec3 const& a, Geo::Vec3 const& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    Geo::Vec3 At(Drill::MaraPoint p)
    {
        return { p.ahead, p.left, 0.f };
    }

    std::optional<Geo::Vec3> CenterOf(std::string_view line)
    {
        std::optional<std::pair<float, float>> const s = PairOf(line, "shift");
        if (!s)
            return std::nullopt;
        return Geo::Vec3{ s->first, s->second, 0.f };
    }

    // How long a registering step's mechanic lives from its start: the warning plus persist=.
    std::uint32_t LifeMs(std::string_view line)
    {
        return Drill::WarnMs(line) + static_cast<std::uint32_t>(std::max(0.f, Num(line, "persist", 0.f)));
    }

    std::uint32_t ResolveOf(Timed const& s)
    {
        return s.at + Drill::WarnMs(s.line);
    }

    // The steps that register a registry mechanic (the drill-only steps register none; a zoneset is ONE mechanic).
    bool Registers(std::string_view line)
    {
        std::string_view const s = ShapeOf(line);
        return !(s == "chase" || s == "walk" || s == "leash" || s == "clone" || s == "cast" || s == "blink"
            || s == "marker");
    }

    // A step that picks a member (and so becomes the last pick for a later pick=same).
    bool Picks(std::string_view line)
    {
        return Drill::Value(line, "pick").has_value();
    }

    // The generic per-cycle checks shared by both drills: start order, inside the cycle, one repeat a step, RB-29
    // (a follow-up on the last point or pick at least 0.5 s after the resolve before it), and the drill's own load.
    void CheckCycle(Drill::Def const& d, std::vector<Timed> const& steps)
    {
        CHECK(!steps.empty());
        std::uint32_t prev = 0;
        for (Timed const& s : steps)
        {
            CHECK(s.at >= prev && s.at < d.cycleMs);
            prev = s.at;
            // Only the mine steps repeat (a Bomb's two or three mines, 100 ms apart).
            CHECK(Drill::StepRepeatOffsets(s.line).size() == 1u || ShapeOf(s.line) == "mine");
            if (Registers(s.line))
                CHECK(s.at + LifeMs(s.line) <= d.cycleMs);
            else if (ShapeOf(s.line) == "clone" || ShapeOf(s.line) == "cast" || ShapeOf(s.line) == "chase")
                CHECK(s.at + static_cast<std::uint32_t>(MsOf(s.line)) <= d.cycleMs);
        }
        for (Timed const& m : steps)
        {
            if (ShapeOf(m.line) != "blink" && ShapeOf(m.line) != "walk"
                && !Is(m.line, "at", "prev") && !Is(m.line, "pick", "same"))
                continue;
            for (Timed const& s : steps)
                if (&s != &m && Registers(s.line) && s.at < m.at)
                {
                    std::uint32_t const resolve = ResolveOf(s);
                    CHECK(resolve != m.at);
                    if (ShapeOf(m.line) != "blink" && ShapeOf(m.line) != "walk")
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
        CHECK(peak * 4 < Drill::kMaraMaxActivePerMap);
    }

    // The last step before `before` that picks a member (pick=same lands on its member).
    std::optional<Timed> LastPickBefore(std::vector<Timed> const& steps, Timed const& before)
    {
        std::optional<Timed> last;
        for (Timed const& s : steps)
            if (&s.line != &before.line && s.at <= before.at && s.line != before.line && Picks(s.line))
                last = s;
        return last;
    }

    // ---- the tag blocks and the bars --------------------------------------------------------------------------------

    void TestTags()
    {
        CHECK(Drill::kMaraFirstTag == 1200u && Drill::kMaraLastTag == 1399u);
        CHECK(Drill::kMaraFirstTag > Drill::kRfdLastTag);

        std::set<std::uint32_t> const bar = SetOf(Drill::kMaraBarTags);
        std::set<std::uint32_t> const refs = SetOf(Drill::kMaraReferenceTags);
        std::set<std::uint32_t> const group = SetOf(Drill::kMaraGroupTags);
        std::set<std::uint32_t> const reported = SetOf(Drill::kMaraReportedTags);
        std::set<std::uint32_t> const ticked = SetOf(Drill::kMaraTickedTags);
        std::set<std::uint32_t> const mother = SetOf(Drill::kMaraMotherTags);
        std::set<std::uint32_t> const liveOnly = SetOf(Drill::kMaraLiveOnlyTags);
        CHECK(refs == bar);
        for (std::uint32_t t : ticked)
            CHECK(bar.count(t) == 1u);

        // The shapes drill: every tag it names (tag=, the judge=prefer carriers' DropJudgeTag, a light's swept floor)
        // in its row's block and cycle, and in exactly one of the three arrays.
        std::set<std::uint32_t> used;
        for (Drill::Step const& s : Shapes().steps)
        {
            std::uint32_t const cycle = CycleOfStep(s.line);
            CHECK(cycle < Drill::kMaraCycles);
            std::vector<std::uint32_t> tags;
            if (std::uint32_t const t = Tag(s.line))
                tags.push_back(t);
            if (Is(s.line, "judge", "prefer"))
                tags.push_back(Drill::DropJudgeTag(Tag(s.line)));
            if (ShapeOf(s.line) == "lights")
                tags.push_back(Tag(s.line) + 1);
            for (std::uint32_t const t : tags)
            {
                used.insert(t);
                Drill::MaraRowBlock const* b = BlockOfTag(t);
                CHECK(b != nullptr && b->row <= 9u && b->cycle == cycle);
            }
        }
        CHECK(Drill::DropJudgeTag(Drill::kMaraTagThBoulder) == Drill::kMaraTagThBoulderJudge);
        CHECK(Drill::kMaraTagGzGun + 1 == Drill::kMaraTagGzGunFloor);
        for (std::uint32_t t = Drill::kMaraFirstTag; t <= Drill::kMaraLastTag; ++t)
        {
            std::size_t const arrays = bar.count(t) + group.count(t) + reported.count(t);
            CHECK(arrays == (used.count(t) ? 1u : 0u));
            CHECK(!(liveOnly.count(t) && (used.count(t) || mother.count(t))));
        }
        // The mother drill: its tags only, all in row 10's block, none in the sweep's arrays.
        std::set<std::uint32_t> motherUsed;
        for (Drill::Step const& s : Mother().steps)
        {
            CHECK(!Drill::Value(s.line, "cycle"));
            if (std::uint32_t const t = Tag(s.line))
                motherUsed.insert(t);
        }
        CHECK(motherUsed == mother);
        for (std::uint32_t t : mother)
            CHECK(BlockOfTag(t) && BlockOfTag(t)->row == 10u && !bar.count(t) && !group.count(t)
                && !reported.count(t));
        // Every live-only number sits in its boss's block.
        for (std::uint32_t t : liveOnly)
            CHECK(BlockOfTag(t) != nullptr);

        // The blocks: rows 1-10, 20 tags each from 1200 with no gap (MaraudonRework.h kDrillTags*), cycles 0-8, row
        // 10 the mother drill's.
        std::uint32_t row = 1;
        for (Drill::MaraRowBlock const& b : Drill::kMaraRowBlocks)
        {
            CHECK(b.row == row && b.firstTag == 1200u + Drill::kMaraBlockSize * (row - 1)
                && b.lastTag == b.firstTag + Drill::kMaraBlockSize - 1);
            CHECK(b.cycle == (row == 10u ? 0u : row - 1));
            ++row;
        }
        CHECK(row == 11u);

        // No other drill names a tag in 1200-1399.
        for (Drill::Def const& d : Drill::All())
            if (&d != &Shapes() && &d != &Mother())
                for (Drill::Step const& s : d.steps)
                {
                    std::uint32_t const t = Tag(s.line);
                    CHECK(t < Drill::kMaraFirstTag || t > Drill::kMaraLastTag);
                }
    }

    void TestDef()
    {
        Drill::Def const& d = Shapes();
        CHECK(std::string_view(d.name) == "maraudon-shapes");
        CHECK(d.cycleMs == Drill::kMaraCycleMs && d.defaultCycles == Drill::kMaraCycles && !d.ownerAtCreature);
        for (std::uint32_t c = 0; c < Drill::kMaraCycles; ++c)
            CheckCycle(d, Cycle(c));
        // Each row has heroic shapes after kMaraHeroicFromMs.
        for (std::uint32_t c = 0; c < Drill::kMaraCycles; ++c)
        {
            bool heroic = false;
            for (Timed const& s : Cycle(c))
                heroic = heroic || (s.at >= Drill::kMaraHeroicFromMs && Registers(s.line));
            CHECK(heroic);
        }
        Drill::Def const& m = Mother();
        CHECK(m.cycleMs == 60000u && m.defaultCycles == 3u && !m.ownerAtCreature);
        CheckCycle(m, CycleOf(m, 0));
        // pick=same always follows a pick of the same row (never a step that picks nobody).
        for (std::uint32_t c = 0; c < Drill::kMaraCycles; ++c)
        {
            std::vector<Timed> const steps = Cycle(c);
            for (Timed const& s : steps)
                if (Is(s.line, "pick", "same"))
                    CHECK(LastPickBefore(steps, s).has_value());
        }
    }

    // ---- row 1: Noxxion ---------------------------------------------------------------------------------------------

    void TestRow1()
    {
        std::vector<Timed> const c = Cycle(0);
        std::vector<Timed> const chase = WithShape(c, "chase");
        CHECK(chase.size() == 1u && chase[0].at == 0u && MsOf(chase[0].line) >= 58000.f);
        // Sheds: 5 yd at a member, 35% then 60% heroic; each followed by its Spawn from 4 yd off that member.
        std::vector<Timed> const sheds = WithTag(c, Drill::kMaraTagNxShed);
        CHECK(sheds.size() == 4u);
        for (Timed const& s : sheds)
        {
            CHECK(SizeOf(s.line) == Drill::kMaraShedYd && Is(s.line, "at", "member"));
            CHECK(Num(s.line, "pct") == (s.at >= Drill::kMaraHeroicFromMs ? 60.f : 35.f));
            bool spawn = false;
            for (Timed const& w : WithTag(c, Drill::kMaraTagNxSpawn))
                spawn = spawn || (w.at == ResolveOf(s) + 500u && Is(w.line, "pick", "same")
                    && Num(w.line, "off") == 4.f && Num(w.line, "yd") == 3.f);
            CHECK(spawn);
        }
        // Rupture: five 5 yd circles on a 20 yd ring, then a Spawn from each of five evenly spaced bearings.
        std::vector<Timed> const rupture = WithTag(c, Drill::kMaraTagNxRupture);
        CHECK(rupture.size() == 1u);
        std::optional<std::pair<float, float>> const ring = PairOf(rupture[0].line, "around");
        CHECK(ring && ring->first == Drill::kMaraRuptureRingYd
            && ring->second == static_cast<float>(Drill::kMaraRuptureCount));
        std::vector<float> bearings;
        for (Timed const& w : WithTag(c, Drill::kMaraTagNxSpawn))
            if (std::optional<std::pair<float, float>> const from = PairOf(w.line, "from"))
            {
                CHECK(from->first == Drill::kMaraRuptureRingYd && w.at == ResolveOf(rupture[0]) + 500u);
                CHECK(Num(w.line, "bearing") == from->second);
                bearings.push_back(from->second);
            }
        CHECK(bearings.size() == Drill::kMaraRuptureCount);
        for (std::size_t i = 1; i < bearings.size(); ++i)
            CHECK_NEAR(bearings[i] - bearings[i - 1], 360.f / Drill::kMaraRuptureCount, 0.01f);
        // Puddles: 4 yd lasting, 5% a second, heroic 20% on kMaraHeroicPuddles; each heroic puddle re-forms into a
        // Spawn starting on it after it ends (the polar start equals the puddle's spot).
        std::vector<Timed> const puddles = WithTag(c, Drill::kMaraTagNxPuddle);
        std::vector<Timed> const reforms = WithTag(c, Drill::kMaraTagNxReform);
        CHECK(puddles.size() == 5u && reforms.size() == 2u);
        std::size_t heroic = 0;
        for (Timed const& p : puddles)
        {
            CHECK(SizeOf(p.line) == Drill::kMaraPuddleYd && Num(p.line, "persist") > 0.f);
            if (p.at < Drill::kMaraHeroicFromMs)
            {
                CHECK(Num(p.line, "pct") == 5.f);
                continue;
            }
            CHECK(Num(p.line, "pct") == 20.f);
            std::optional<Geo::Vec3> const at = CenterOf(p.line);
            CHECK(at && Dist(*at, At(Drill::kMaraHeroicPuddles[heroic])) < 0.01f);
            if (heroic >= reforms.size())
                break;
            Timed const& reform = reforms[heroic];
            std::optional<std::pair<float, float>> const from = PairOf(reform.line, "from");
            CHECK(from.has_value());
            if (at && from)
            {
                float const rad = Geo::DegToRad(from->second);
                Geo::Vec3 const start{ from->first * std::cos(rad), from->first * std::sin(rad), 0.f };
                CHECK(Dist(start, *at) < 0.05f);
            }
            CHECK(reform.at >= p.at + LifeMs(p.line));
            ++heroic;
        }
        CHECK(heroic == 2u);
    }

    // ---- row 2: Razorlash -------------------------------------------------------------------------------------------

    void TestRow2()
    {
        std::vector<Timed> const c = Cycle(1);
        std::vector<Timed> const lashes = WithTag(c, Drill::kMaraTagRzLash);
        CHECK(lashes.size() == 5u);
        for (std::size_t i = 0; i < lashes.size(); ++i)
        {
            std::string_view const l = lashes[i].line;
            CHECK(ShapeOf(l) == "line" && SizeOf(l) == Drill::kMaraLashLengthYd
                && Num(l, "width") == Drill::kMaraLashWidthYd && Is(l, "to", "member") && Is(l, "fix", "1"));
            CHECK(Num(l, "pct") == (lashes[i].at >= Drill::kMaraHeroicFromMs ? 70.f : 40.f));
            if (i)
                CHECK(lashes[i].at - lashes[i - 1].at >= 10000u);
        }
        // Hedges: lasting not-crossable lines 6 yd out on a fixed bearing (offset= turns shift='s axes), 39 yd on
        // normal; heroic growth re-registers the same bearing longer.
        std::vector<Timed> const hedges = WithTag(c, Drill::kMaraTagRzHedge);
        CHECK(hedges.size() == 6u);
        std::set<float> bearings;
        for (Timed const& h : hedges)
        {
            std::optional<std::pair<float, float>> const s = PairOf(h.line, "shift");
            CHECK(s && s->first == Drill::kMaraHedgeStartYd && s->second == 0.f);
            // Bot pool crossing A: a damage-only lasting line is crossable by default; the hedge opts out.
            CHECK(!Drill::Value(h.line, "crossable") && Is(h.line, "nocross", "1") && Num(h.line, "persist") > 0.f);
            CHECK(Num(h.line, "width") == Drill::kMaraLashWidthYd);
            if (h.at < Drill::kMaraHeroicFromMs)
                CHECK(SizeOf(h.line) == Drill::kMaraHedgeLengthYd);
            float const b = Num(h.line, "offset");
            CHECK(std::find(std::begin(Drill::kMaraHedgeBearings), std::end(Drill::kMaraHedgeBearings), b)
                != std::end(Drill::kMaraHedgeBearings));
            bearings.insert(b);
            // Toward the group (negative ahead): every hedge's far end behind the stand-in.
            CHECK(std::cos(Geo::DegToRad(b)) < 0.f);
        }
        CHECK(bearings.size() == 5u);
        // The heroic growth: the bearing-200 hedge grows by 10 yd (5 per end) without a gap.
        std::vector<Timed> grow;
        for (Timed const& h : hedges)
            if (Num(h.line, "offset") == 200.f)
                grow.push_back(h);
        CHECK(grow.size() == 2u && SizeOf(grow[1].line) - SizeOf(grow[0].line) == 10.f
            && grow[1].at <= grow[0].at + LifeMs(grow[0].line));
        // Reap: 120 degrees, 25 yd, never resolving within 3 s of a Lash's resolve.
        std::vector<Timed> const reaps = WithTag(c, Drill::kMaraTagRzReap);
        CHECK(reaps.size() == 2u);
        for (Timed const& r : reaps)
        {
            CHECK(SizeOf(r.line) == Drill::kMaraReapYd && Num(r.line, "angle") == Drill::kMaraReapAngleDeg
                && MsOf(r.line) == 3000.f);
            for (Timed const& l : lashes)
            {
                std::uint32_t const a = ResolveOf(r);
                std::uint32_t const b = ResolveOf(l);
                CHECK((a > b ? a - b : b - a) >= 3000u);
            }
        }
        // The heroic Hedgeroot: listed only while five or more hedges live.
        std::vector<Timed> const roots = WithTag(c, Drill::kMaraTagRzRoot);
        CHECK(roots.size() == 1u && roots[0].at >= Drill::kMaraHeroicFromMs && Num(roots[0].line, "kill") > 0.f);
        std::uint32_t const rootEnd = roots[0].at + static_cast<std::uint32_t>(MsOf(roots[0].line));
        for (std::uint32_t t = roots[0].at; t < rootEnd; t += 250)
        {
            std::set<float> live;
            for (Timed const& h : hedges)
                if (t >= h.at && t < h.at + LifeMs(h.line))
                    live.insert(Num(h.line, "offset"));
            CHECK(live.size() >= 5u);
        }
    }

    // ---- row 3: Lord Vyletongue -------------------------------------------------------------------------------------

    void TestRow3()
    {
        std::vector<Timed> const c = Cycle(2);
        std::vector<Timed> const clouds = WithTag(c, Drill::kMaraTagVySmoke);
        CHECK(clouds.size() == 5u);
        // Every Barrage soak sits on a cloud live through its resolve, with the timed window and the lift; the
        // fills add up to the five members.
        std::vector<Timed> const soaks = WithTag(c, Drill::kMaraTagVyBarrage);
        CHECK(soaks.size() == 5u);
        std::uint32_t normalNeed = 0;
        std::uint32_t heroicNeed = 0;
        for (Timed const& s : soaks)
        {
            // The soak is D3's 5 yd one, a yard inside its 6 yd cloud (R-1-BOT Minor 3).
            CHECK(ShapeOf(s.line) == "soak" && SizeOf(s.line) == Drill::kMaraBarrageSoakYd
                && Drill::kMaraBarrageSoakYd < Drill::kMaraCloudYd && MsOf(s.line) == 4000.f);
            // The window: 1.5 s lead on normal, D3's 1.2 s on heroic (under the Ambush's 2 s), 0.1 s stay.
            std::optional<std::pair<float, float>> const w = PairOf(s.line, "window");
            std::uint32_t const lead = s.at < Drill::kMaraHeroicFromMs ? Drill::kMaraClaimLeadMs
                : Drill::kMaraHeroicClaimLeadMs;
            CHECK(w && w->first == static_cast<float>(lead)
                && w->second == static_cast<float>(Drill::kMaraClaimStayMs));
            CHECK(Is(s.line, "lift", "near") && Is(s.line, "oneclaim", "1"));
            (s.at < Drill::kMaraHeroicFromMs ? normalNeed : heroicNeed) += static_cast<std::uint32_t>(
                Num(s.line, "need"));
            std::optional<Geo::Vec3> const at = CenterOf(s.line);
            bool onCloud = false;
            for (Timed const& cl : clouds)
            {
                std::optional<Geo::Vec3> const cc = CenterOf(cl.line);
                onCloud = onCloud || (at && cc && Dist(*at, *cc) < 0.01f && cl.at + Drill::WarnMs(cl.line) <= s.at
                    && cl.at + LifeMs(cl.line) >= ResolveOf(s) + Drill::kMaraClaimStayMs);
            }
            CHECK(onCloud);
        }
        CHECK(normalNeed == 5u && heroicNeed == 5u);
        // The clouds' spots are kMaraClouds then kMaraHeroicClouds.
        std::size_t i = 0;
        for (Timed const& cl : clouds)
        {
            std::optional<Geo::Vec3> const cc = CenterOf(cl.line);
            Drill::MaraPoint const p = i < 3 ? Drill::kMaraClouds[i] : Drill::kMaraHeroicClouds[i - 3];
            CHECK(cc && Dist(*cc, At(p)) < 0.01f && SizeOf(cl.line) == Drill::kMaraCloudYd);
            ++i;
        }
        // Heroic Backstab rings (15 yd round each heroic cloud): the stand-in (the tank) outside both, and a gap
        // between them on the group's side.
        std::vector<Timed> const rings = WithTag(c, Drill::kMaraTagVyBackstab);
        CHECK(rings.size() == 2u);
        for (Timed const& r : rings)
        {
            std::optional<Geo::Vec3> const cc = CenterOf(r.line);
            CHECK(cc && SizeOf(r.line) == Drill::kMaraBackstabYd && Dist(*cc, { 0.f, 0.f, 0.f }) > 15.f + 5.f);
        }
        CHECK(Dist(At(Drill::kMaraHeroicClouds[0]), At(Drill::kMaraHeroicClouds[1])) > 2 * Drill::kMaraBackstabYd);
        // Ambush: a 6 yd circle on each heroic cloud resolving 0.65 s after the heroic Barrage: inside past 2 s with
        // the heroic 1.2 s lead plus the 0.15 s a claimer spends crossing the cloud's last yard to the 5 yd soak
        // (R-1-BOT Minor 3), still after the claimers' 0.1 s stay.
        std::vector<Timed> const ambush = WithTag(c, Drill::kMaraTagVyAmbush);
        CHECK(ambush.size() == 2u);
        std::uint32_t heroicResolve = 0;
        for (Timed const& s : soaks)
            if (s.at >= Drill::kMaraHeroicFromMs)
                heroicResolve = ResolveOf(s);
        for (Timed const& a : ambush)
            CHECK(ResolveOf(a) == heroicResolve + Drill::kMaraAmbushInsideMs - Drill::kMaraHeroicClaimLeadMs
                    - Drill::kMaraCloudEdgeLeadMs
                && Num(a.line, "pct") == 80.f && SizeOf(a.line) == Drill::kMaraCloudYd
                && Drill::kMaraHeroicClaimLeadMs + Drill::kMaraCloudEdgeLeadMs + Drill::kMaraClaimStayMs
                < Drill::kMaraAmbushInsideMs);
        // Images: kill bodies with a 5 yd stun on each (anchor=twin) right after it stands.
        std::vector<Timed> const images = WithTag(c, Drill::kMaraTagVyImage);
        std::vector<Timed> const pops = WithTag(c, Drill::kMaraTagVyPop);
        CHECK(images.size() == 3u && pops.size() == 3u);
        for (std::size_t k = 0; k < images.size(); ++k)
            CHECK(pops[k].at == images[k].at + 500u && Is(pops[k].line, "anchor", "twin")
                && SizeOf(pops[k].line) == 5.f && Num(images[k].line, "kill") > 0.f);
    }

    // ---- row 4: Meshlok ---------------------------------------------------------------------------------------------

    void TestRow4()
    {
        std::vector<Timed> const c = Cycle(3);
        std::vector<Timed> const sows = WithTag(c, Drill::kMaraTagMsSow);
        CHECK(sows.size() == 3u);
        for (Timed const& s : sows)
            CHECK(ShapeOf(s.line) == "runout" && SizeOf(s.line) == Drill::kMaraSowYd && Is(s.line, "from", "owner")
                && MsOf(s.line) == 6000.f);
        // A pod where each normal seed dropped (pick=same), a kill body.
        std::vector<Timed> const pods = WithTag(c, Drill::kMaraTagMsPod);
        CHECK(pods.size() == 3u);
        for (std::size_t i = 0; i < 2; ++i)
            CHECK(Is(pods[i].line, "pick", "same") && pods[i].at >= ResolveOf(sows[i]) + 500u
                && Num(pods[i].line, "kill") > 0.f);
        // The tank's seed: a tank-only 17 yd hidden zone, no damage, under the pile (the stand-in follows: chase).
        std::vector<Timed> const seed = WithTag(c, Drill::kMaraTagMsTankSeed);
        CHECK(seed.size() == 1u && SizeOf(seed[0].line) == Drill::kMaraTankSeedYd && Is(seed[0].line, "role", "tank")
            && Is(seed[0].line, "tele", "0") && Num(seed[0].line, "pct") == 0.f && Is(seed[0].line, "at", "target"));
        CHECK(WithShape(c, "chase").size() == 1u);
        // Heroic Bumper Crop: one stack 16 yd out (D4's pile), beyond the Sow's reach.
        std::vector<Timed> const crop = WithTag(c, Drill::kMaraTagMsCrop);
        CHECK(crop.size() == 1u && ShapeOf(crop[0].line) == "stack" && crop[0].at >= Drill::kMaraHeroicFromMs);
        std::optional<Geo::Vec3> const spot = CenterOf(crop[0].line);
        CHECK(spot && std::fabs(Dist(*spot, { 0.f, 0.f, 0.f }) - Drill::kMaraCropYd) < 0.01f
            && Drill::kMaraCropYd >= Drill::kMaraSowYd);
        // War Stomp: 8 yd on him, 35% then 60%.
        std::vector<Timed> const stomps = WithTag(c, Drill::kMaraTagMsStomp);
        CHECK(stomps.size() == 2u);
        for (Timed const& s : stomps)
            CHECK(SizeOf(s.line) == Drill::kMaraStompYd && Is(s.line, "anchor", "target") && MsOf(s.line) == 2000.f
                && Num(s.line, "pct") == (s.at >= Drill::kMaraHeroicFromMs ? 60.f : 35.f));
    }

    // ---- row 5: Celebras --------------------------------------------------------------------------------------------

    void TestRow5()
    {
        std::vector<Timed> const c = Cycle(4);
        std::vector<Timed> const keeper = WithTag(c, Drill::kMaraTagCeKeeper);
        CHECK(keeper.size() == 3u);
        for (std::size_t i = 0; i < keeper.size(); ++i)
        {
            std::optional<Geo::Vec3> const at = CenterOf(keeper[i].line);
            CHECK(at && at->x == Drill::kMaraSpiritAheadYd && at->y == 0.f);
            CHECK(SizeOf(keeper[i].line) == Drill::kMaraKeeperYd && Num(keeper[i].line, "pct") == 0.f
                && Num(keeper[i].line, "persist") == 10000.f);
            if (i)
                CHECK(keeper[i].at - keeper[i - 1].at == 20000u);
        }
        // Treants: crawls from 33 yd (18 beyond the spirit) to the spirit, 3.5 yd/s, inside a 120 degree arc behind it.
        std::vector<Timed> const treants = WithTag(c, Drill::kMaraTagCeTreant);
        CHECK(treants.size() == 8u);
        for (Timed const& t : treants)
        {
            std::optional<std::pair<float, float>> const from = PairOf(t.line, "from");
            CHECK(from && from->first == Drill::kMaraTreantFromYd && from->second >= 120.f && from->second <= 240.f);
            CHECK(Num(t.line, "yd") == -Drill::kMaraSpiritAheadYd && Num(t.line, "bearing") == 180.f
                && Num(t.line, "speed") == 3.5f);
        }
        // Twisted Tranquility 4 s into each spirit, kicked; heroic the Shade beside it (twin=1, a kill body).
        std::vector<Timed> const body = WithTag(c, Drill::kMaraTagCeTranq);
        std::vector<Timed> const shade = WithTag(c, Drill::kMaraTagCeShade);
        CHECK(body.size() == 2u && shade.size() == 1u);
        for (std::size_t i = 0; i < body.size(); ++i)
            CHECK(body[i].at == keeper[i].at + 4000u && Is(body[i].line, "kick", "1") && MsOf(body[i].line) == 6000.f);
        CHECK(shade[0].at == keeper[2].at + 4000u && Is(shade[0].line, "twin", "1") && Is(shade[0].line, "kick", "1")
            && Num(shade[0].line, "kill") > 0.f);
    }

    // ---- row 6: Rotgrip ---------------------------------------------------------------------------------------------

    void TestRow6()
    {
        std::vector<Timed> const c = Cycle(5);
        CHECK(WithShape(c, "chase").size() == 1u);
        std::vector<Timed> const slicks = WithTag(c, Drill::kMaraTagRgSlick);
        std::vector<Timed> const snaps = WithTag(c, Drill::kMaraTagRgSnap);
        CHECK(snaps.size() == 4u);
        for (Timed const& s : snaps)
        {
            CHECK(ShapeOf(s.line) == "cone" && SizeOf(s.line) == Drill::kMaraSnapYd && Num(s.line, "angle") == 90.f
                && MsOf(s.line) == 2000.f && Num(s.line, "pct") == (s.at >= Drill::kMaraHeroicFromMs ? 70.f : 40.f));
            // Its victim spills a slick 0.5 s after the bite (pick=same).
            bool spill = false;
            for (Timed const& k : slicks)
                spill = spill || (k.at == ResolveOf(s) + 500u && Is(k.line, "pick", "same"));
            CHECK(spill);
        }
        // Slicks under the tank every 6 s on normal; heroic ones last to the cycle's end and grow a yard after the
        // first heroic Thrash (20 s in), 5% a second.
        std::uint32_t underTank = 0;
        for (Timed const& k : slicks)
        {
            underTank += Is(k.line, "at", "target") ? 1u : 0u;
            if (k.at < Drill::kMaraHeroicFromMs)
                CHECK(SizeOf(k.line) == Drill::kMaraSlickYd && Num(k.line, "pct") == 1.f);
            else
            {
                CHECK(Num(k.line, "pct") == 5.f && k.at + LifeMs(k.line) >= 58000u);
                CHECK(SizeOf(k.line) == Drill::kMaraSlickYd + (k.at >= 40000u ? 1.f : 0.f));
            }
        }
        CHECK(underTank == 7u);
        std::vector<Timed> const rotjaws = WithTag(c, Drill::kMaraTagRgRotjaw);
        CHECK(rotjaws.size() == 2u);
        for (Timed const& r : rotjaws)
            CHECK(r.at >= Drill::kMaraHeroicFromMs && Num(r.line, "kill") > 0.f && Num(r.line, "hp") == 5000.f);
    }

    // ---- row 7: Landslide -------------------------------------------------------------------------------------------

    void TestRow7()
    {
        std::vector<Timed> const c = Cycle(6);
        std::vector<Timed> const lanes = WithShape(c, "lanes");
        CHECK(lanes.size() == 4u);
        // D7's frame (§10 D7 Q1 A): five 14.0 yd lanes across it, five 14.2 yd heroic rows along it.
        CHECK_NEAR(Drill::kMaraFrameAcrossYd, Drill::kMaraLaneYd * Drill::kMaraLaneCount, 0.001f);
        CHECK_NEAR(Drill::kMaraFrameAlongYd, Drill::kMaraRowYd * Drill::kMaraLaneCount, 0.001f);
        // The design's pattern list (open lanes 1+4, 2+4, 2+5) in turn; slide 3 on both axes from the heroic half.
        std::vector<std::vector<std::uint32_t>> const list = { { 1, 4 }, { 2, 4 }, { 2, 5 } };
        for (std::size_t i = 0; i < lanes.size(); ++i)
        {
            std::string_view const l = lanes[i].line;
            CHECK(SizeOf(l) == Drill::kMaraLaneYd && Num(l, "count") == static_cast<float>(Drill::kMaraLaneCount)
                && Is(l, "frame", "71x70") && MsOf(l) == 3000.f);
            std::vector<std::uint32_t> const open = LanesOf(l, "open");
            CHECK(open == list[i % list.size()]);
            bool const heroic = lanes[i].at >= Drill::kMaraHeroicFromMs;
            CHECK(heroic == (i >= 2));
            CHECK(Tag(l) == (heroic ? Drill::kMaraTagLsCross : Drill::kMaraTagLsLane));
            CHECK(Num(l, "pct") == (heroic ? 80.f : 40.f));
            std::vector<std::uint32_t> const cross = LanesOf(l, "crossopen");
            CHECK(heroic == !cross.empty());
            CHECK(heroic ? Num(l, "crosswidth") == Drill::kMaraRowYd : Num(l, "crosswidth") < 0.f);
            // Through the pure pattern rules: five whole lanes tile the frame, three closed and two open per axis.
            for (std::vector<std::uint32_t> const* o : { &open, &cross })
            {
                if (o->empty())
                    continue;
                bool const rows = o == &cross;   // the rows tile the frame along the lanes (FrameSpanAcross)
                std::vector<std::uint32_t> zero;
                for (std::uint32_t n : *o)
                    zero.push_back(n - 1);
                PatternReport rep;
                std::vector<TiledLane> const tiles = PatternLanes(rows ? Drill::kMaraFrameAlongYd
                    : Drill::kMaraFrameAcrossYd, rows ? Axis::Y : Axis::X, Drill::kMaraLaneCount,
                    rows ? Drill::kMaraRowYd : Drill::kMaraLaneYd, 0.f, PatternClosedFromOpen(Drill::kMaraLaneCount,
                    zero), &rep);
                CHECK(tiles.size() == Drill::kMaraLaneCount && rep.clipped == 0u && rep.dropped == 0u
                    && rep.badIndices == 0u);
                std::uint32_t closed = 0;
                for (TiledLane const& t : tiles)
                    closed += t.closed ? 1u : 0u;
                CHECK(closed == 3u);
            }
            if (i)
                CHECK(lanes[i].at - lanes[i - 1].at == 15000u);
        }
        // Shardlings (kill bodies) after each slide; Trample to a member beyond 15 yd 10 s after a slide, in place
        // 10 yd on him.
        CHECK(WithTag(c, Drill::kMaraTagLsShard).size() == 5u);
        std::vector<Timed> const tramples = WithTag(c, Drill::kMaraTagLsTrample);
        std::vector<Timed> const inPlace = WithTag(c, Drill::kMaraTagLsTrampleIn);
        CHECK(tramples.size() == 2u && inPlace.size() == 2u);
        for (Timed const& t : tramples)
            CHECK(Num(t.line, "width") == Drill::kMaraTrampleWidthYd && Num(t.line, "min") == 15.f
                && Is(t.line, "to", "member"));
        for (Timed const& t : inPlace)
            CHECK(SizeOf(t.line) == Drill::kMaraTrampleInYd && Is(t.line, "anchor", "target"));
        for (Timed const& t : tramples)
        {
            bool afterSlide = false;
            for (Timed const& l : lanes)
                afterSlide = afterSlide || t.at == l.at + 10000u;
            CHECK(afterSlide);
        }
    }

    // ---- row 8: Tinkerer Gizlock ------------------------------------------------------------------------------------

    void TestRow8()
    {
        std::vector<Timed> const c = Cycle(7);
        std::vector<Timed> const bombs = WithTag(c, Drill::kMaraTagGzBomb);
        CHECK(bombs.size() == 3u);
        for (Timed const& b : bombs)
            CHECK(SizeOf(b.line) == Drill::kMaraBombYd && Is(b.line, "at", "member")
                && Num(b.line, "pct") == (b.at >= Drill::kMaraHeroicFromMs ? 60.f : 30.f));
        // Normal mines: two a Bomb on it (at=prev, scatter 8), capped at 16, arming 3 s; heroic three unseen.
        std::vector<Timed> const mines = WithShape(c, "mine");
        CHECK(mines.size() == 3u);
        for (Timed const& m : mines)
        {
            CHECK(SizeOf(m.line) == Drill::kMaraMineYd && MsOf(m.line) == 3000.f && Is(m.line, "at", "prev")
                && Num(m.line, "scatter") == 8.f);
            bool const heroic = m.at >= Drill::kMaraHeroicFromMs;
            CHECK(Tag(m.line) == (heroic ? Drill::kMaraTagGzField : Drill::kMaraTagGzMine));
            CHECK(Num(m.line, "repeat") == (heroic ? 3.f : 2.f));
            if (heroic)
                CHECK(Is(m.line, "tele", "0"));
            else
                CHECK(Num(m.line, "cap") == static_cast<float>(Drill::kMaraNormalMineCap));
        }
        // The 60-mine heroic field: ONE zoneset line (one registry mechanic).
        std::vector<Timed> const field = WithShape(c, "zoneset");
        CHECK(field.size() == 1u && Num(field[0].line, "count") == 60.f && Tag(field[0].line) == Drill::kMaraTagGzField
            && SizeOf(field[0].line) == Drill::kMaraMineYd);
        // The Dragon Gun: a 30 degree cone light 20 yd long turning 30 degrees a second for 8 s from a member.
        std::vector<Timed> const guns = WithTag(c, Drill::kMaraTagGzGun);
        CHECK(guns.size() == 2u);
        for (Timed const& g : guns)
            CHECK(ShapeOf(g.line) == "lights" && SizeOf(g.line) == Drill::kMaraGunAngleDeg
                && MsOf(g.line) == static_cast<float>(Drill::kMaraGunMs) && Num(g.line, "len") == Drill::kMaraGunYd
                && Num(g.line, "speed") == Drill::kMaraGunDegPerSec && Is(g.line, "pick", "any"));
        // Mine, Not Yours: two mines digging at one beacon member at 3.5 yd/s (half a 7 yd/s run).
        std::vector<Timed> const dig = WithTag(c, Drill::kMaraTagGzDig);
        CHECK(dig.size() == 2u && Is(dig[1].line, "pick", "same"));
        for (Timed const& d : dig)
            CHECK(ShapeOf(d.line) == "hunt" && Num(d.line, "speed") * 7.f == 3.5f && d.at >= Drill::kMaraHeroicFromMs);
    }

    // ---- row 9: Princess Theradras ----------------------------------------------------------------------------------

    void TestRow9()
    {
        std::vector<Timed> const c = Cycle(8);
        // The bond feet: 20 yd from the Remains, 120 degrees apart round it (each pair 20 x sqrt 3 apart); she stands
        // 20 yd from the Remains (§7 #24 B).
        for (Drill::MaraPoint const& f : Drill::kMaraBondFeet)
            CHECK_NEAR(Dist(At(f), At(Drill::kMaraRemains)), Drill::kMaraBondRingYd, 0.01f);
        for (std::size_t i = 0; i < 3; ++i)
            CHECK_NEAR(Dist(At(Drill::kMaraBondFeet[i]), At(Drill::kMaraBondFeet[(i + 1) % 3])),
                Drill::kMaraBondRingYd * std::sqrt(3.f), 0.01f);
        CHECK_NEAR(Dist(At(Drill::kMaraRemains), { 0.f, 0.f, 0.f }), Drill::kMaraBondRingYd, 0.01f);
        std::vector<Timed> const feet = WithTag(c, Drill::kMaraTagThFoot);
        CHECK(feet.size() == 3u);
        for (std::size_t i = 0; i < feet.size(); ++i)
        {
            std::optional<Geo::Vec3> const at = CenterOf(feet[i].line);
            // Stone (index 0), Dust (index 1), then the heroic Sight (index 2).
            CHECK(at && Dist(*at, At(Drill::kMaraBondFeet[i])) < 0.01f && Num(feet[i].line, "pct") == 0.f);
        }
        // Each judged Boulder: exactly one foot live through its 4 s carry (the named bond).
        std::vector<Timed> const boulders = WithTag(c, Drill::kMaraTagThBoulder);
        CHECK(boulders.size() == 5u);
        for (Timed const& b : boulders)
        {
            CHECK(SizeOf(b.line) == Drill::kMaraBoulderYd && MsOf(b.line) == 4000.f && Is(b.line, "anchor", "member")
                && Is(b.line, "drop", "prefer"));
            CHECK(Num(b.line, "pct") == (b.at >= Drill::kMaraHeroicFromMs ? 80.f : 40.f));
            std::uint32_t live = 0;
            for (Timed const& f : feet)
                live += f.at + Drill::WarnMs(f.line) <= b.at && f.at + LifeMs(f.line) >= ResolveOf(b) ? 1u : 0u;
            CHECK(live == 1u);
            CHECK(Is(b.line, "judge", "prefer") != Is(b.line, "ally", "1"));
        }
        // Heroic Stone Crust: the ally Boulder right after the crust, pick=other (the crusted member is in the chain).
        std::vector<Timed> const crusts = WithTag(c, Drill::kMaraTagThCrust);
        CHECK(crusts.size() == 2u);
        for (Timed const& b : boulders)
            if (Is(b.line, "ally", "1"))
            {
                CHECK(Is(b.line, "pick", "other"));
                std::optional<Timed> const last = LastPickBefore(c, b);
                CHECK(last && Tag(last->line) == Drill::kMaraTagThCrust);
                CHECK(b.at < crusts[0].at + LifeMs(crusts[0].line));
            }
        // The second crust bursts 10 yd on its member (pick=same, nobody picked in between).
        std::vector<Timed> const burst = WithTag(c, Drill::kMaraTagThCrustBurst);
        CHECK(burst.size() == 1u && Is(burst[0].line, "pick", "same")
            && SizeOf(burst[0].line) == Drill::kMaraCrustBurstYd);
        std::optional<Timed> const owner = LastPickBefore(c, burst[0]);
        CHECK(owner && owner->at == crusts[1].at);
        // Dust Field on her (tank included: no role key) 20 yd then heroic 30 yd; Gaze 40 yd; Devils 5 yd hunts at
        // 3 yd/s.
        std::vector<Timed> const dust = WithTag(c, Drill::kMaraTagThDust);
        CHECK(dust.size() == 2u && SizeOf(dust[0].line) == 20.f && SizeOf(dust[1].line) == 30.f);
        for (Timed const& d : dust)
            CHECK(Is(d.line, "anchor", "target") && !Drill::Value(d.line, "role") && Num(d.line, "persist") == 8000.f);
        std::vector<Timed> const gaze = WithTag(c, Drill::kMaraTagThGaze);
        CHECK(gaze.size() == 2u && SizeOf(gaze[0].line) == 40.f && Num(gaze[1].line, "pct") == 60.f);
        // A gaze never resolves within 3 s after a Boulder lands (the spec's delay).
        for (Timed const& g : gaze)
            for (Timed const& b : boulders)
                CHECK(!(ResolveOf(g) >= ResolveOf(b) && ResolveOf(g) < ResolveOf(b) + 3000u));
        std::vector<Timed> const devils = WithTag(c, Drill::kMaraTagThDevil);
        CHECK(devils.size() == 2u);
        for (Timed const& d : devils)
            CHECK(ShapeOf(d.line) == "hunt" && SizeOf(d.line) == Drill::kMaraDevilYd
                && std::fabs(Num(d.line, "speed") * 7.f - 3.f) < 0.02f);
    }

    // ---- row 10: Mother of the Centaur (the GM drill) ---------------------------------------------------------------

    void TestRow10()
    {
        std::vector<Timed> const c = CycleOf(Mother(), 0);
        // Four Khans as kill bodies 13 s apart, the War Standard above them (kill 9 > 7).
        std::vector<Timed> const khans = WithTag(c, Drill::kMaraTagMoKhan);
        std::vector<Timed> const standard = WithTag(c, Drill::kMaraTagMoStandard);
        CHECK(khans.size() == 4u && standard.size() == 1u);
        for (Timed const& k : khans)
            CHECK(Num(k.line, "kill") < Num(standard[0].line, "kill"));
        // Gelk's Mending kicked (by=twin), inside his life.
        std::vector<Timed> const mending = WithTag(c, Drill::kMaraTagMoMending);
        CHECK(mending.size() == 2u);
        for (Timed const& m : mending)
            CHECK(Is(m.line, "by", "twin") && Is(m.line, "kick", "1") && m.at > khans[0].at
                && m.at + 3000u <= khans[0].at + static_cast<std::uint32_t>(MsOf(khans[0].line)));
        // Kolk's Stampede a 6 yd line from him at a far member; Magra's Sweep a frontal on her; Veng's three circles.
        for (Timed const& s : WithTag(c, Drill::kMaraTagMoStampede))
            CHECK(Num(s.line, "width") == 6.f && Is(s.line, "anchor", "twin") && Num(s.line, "min") == 15.f);
        for (Timed const& s : WithTag(c, Drill::kMaraTagMoSweep))
            CHECK(ShapeOf(s.line) == "frontal" && Is(s.line, "anchor", "twin") && MsOf(s.line) == 2000.f);
        std::vector<Timed> const volley = WithTag(c, Drill::kMaraTagMoVolley);
        CHECK(volley.size() == 3u);
        for (Timed const& v : volley)
            CHECK(SizeOf(v.line) == 8.f && Num(v.line, "pct") == 60.f && v.at == volley[0].at);
    }

    // ---- the 256-cap measure ----------------------------------------------------------------------------------------

    void TestCapMeasure()
    {
        CHECK(Drill::kMaraMaxActivePerMap == 256u);
        CHECK(Drill::MaraFired(5999, 6000, 12000) == 0u && Drill::MaraFired(6000, 6000, 12000) == 1u
            && Drill::MaraFired(18000, 6000, 12000) == 2u);
        // Kill times at the pinned basis (3,930 effective, §3.6): Gizlock 480,000, Razorlash 400,000, Rotgrip 350,000.
        std::uint32_t const gz = Drill::MaraKillMs(480000);
        std::uint32_t const rz = Drill::MaraKillMs(400000);
        std::uint32_t const rg = Drill::MaraKillMs(350000);
        CHECK(gz == 122137u && rz == 101781u && rg == 89058u);
        // Gizlock heroic: 10 Bomb casts, 60 mines by the kill (§3.6's "about 60 by 2 min"), and the field ONE
        // ZoneSet: 5 live mechanics at the peak (the set, two Bombs, the Gun, the beacon). One Zone per mine instead
        // would be 124. Normal: the cap's 16 mines, two mechanics each, 35.
        CHECK(Drill::MaraGizlockMinesAt(gz, true) == 60u);
        CHECK(Drill::MaraGizlockPeak(gz, true) == 5u);
        CHECK(Drill::MaraGizlockPeakPerMine(gz) == 124u);
        CHECK(Drill::MaraGizlockMinesAt(gz, false) == Drill::kMaraNormalMineCap);
        CHECK(Drill::MaraGizlockPeak(gz, false) == 35u);
        // Razorlash heroic: 10 hedges by the kill (12 live); Rotgrip heroic: 14 Puncture and 7 Snap slicks (22).
        CHECK(Drill::MaraRazorlashPeak(rz) == 12u);
        CHECK(Drill::MaraRotgripPeak(rg) == 22u);
        for (std::uint32_t peak : { Drill::MaraGizlockPeak(gz, true), Drill::MaraGizlockPeakPerMine(gz),
            Drill::MaraGizlockPeak(gz, false), Drill::MaraRazorlashPeak(rz), Drill::MaraRotgripPeak(rg) })
            CHECK(peak * 2 < Drill::kMaraMaxActivePerMap);
        // The ZoneSet build never reaches the cap; the uncapped persistent loads only in fights many times the kill.
        auto const capAt = [](auto peakAt)
        {
            std::uint32_t t = 0;
            while (peakAt(t) < Drill::kMaraMaxActivePerMap && t < 10000000u)
                t += 1000;
            return t;
        };
        CHECK(capAt([](std::uint32_t t) { return Drill::MaraGizlockPeak(t, true); }) == 10000000u);
        // One Zone per mine would reach the cap at 246 s (21 Bomb casts), about twice the built heroic kill: the
        // reason the field is one ZoneSet (§7 #8 A, rule 137).
        std::uint32_t const perMineCap = capAt([](std::uint32_t t) { return Drill::MaraGizlockPeakPerMine(t); });
        CHECK(perMineCap == 246000u && perMineCap > 2 * gz);
        CHECK(capAt([](std::uint32_t t) { return Drill::MaraRazorlashPeak(t); }) > 20 * rz);
        CHECK(capAt([](std::uint32_t t) { return Drill::MaraRotgripPeak(t); }) > 10 * rg);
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
    TestCapMeasure();
    return Report("mara_drill_test");
}
