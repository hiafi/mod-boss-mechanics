// Standalone tests for the Stormwind Stockade drills (Stormwind Stockade build §3.9, WP-G1): `stockade-shapes` (rows
// 1-7, one boss a 60 s cycle), `stockade-lights` (row 8's steps) in src/MechanicDrill.h, and the program drills
// `stockade-risen` (row 4's kill order) and `stockade-duels` (row 8) in src/MechanicDescriptorDrills.h. Every step's
// parse is drill_parse_test's (it runs every drill through the live parser) and the generic checks (start order, a
// step over inside its cycle for cycles 0-5, no Weakened selector) are drill_test's; this test adds every cycle's end,
// the bar arrays, and the geometry and timing each row copies from HANDOFF §3.5 and §3.8: the Execution's shield and
// break, the Cuffed windows, the chain's re-registrations, the Risen's walk, Kam's trails (a lane's ends on its spark's
// start and keg, a lit spark within 1 yd of its trail, every spark's keg blast), Hamhock's catches inside the hall,
// Bazil's never-fading clouds and his dashes, and the program drills' timelines.
// Build: tests/run.sh (or the same g++ line by hand).

#include "check.h"
#include "MechanicDescriptorDrills.h"
#include "MechanicDescriptorPresets.h"
#include "MechanicDrill.h"
#include "MechanicDrillPlan.h"
#include "MechanicGeometry.h"
#include "MechanicSpreadRange.h"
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
    constexpr float kEps = 0.01f;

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

    // `<a>:<b>` of a key (shift=, from=): both numbers, signed.
    std::pair<float, float> Pair(std::string_view line, std::string_view key)
    {
        std::string_view const v = Drill::Value(line, key).value_or("");
        std::size_t const colon = v.find(':');
        if (colon == std::string_view::npos)
            return { -999.f, -999.f };
        return { Drill::SignedNumber(v.substr(0, colon)).value_or(-999.f),
            Drill::SignedNumber(v.substr(colon + 1)).value_or(-999.f) };
    }

    Drill::Def const& Shapes()
    {
        static Drill::Def const* d = Drill::Find("stockade-shapes");
        return *d;
    }

    Drill::Def const& Lights()
    {
        static Drill::Def const* d = Drill::Find("stockade-lights");
        return *d;
    }

    struct At
    {
        std::string_view line;
        std::uint32_t startMs = 0;
    };

    std::vector<At> Cycle(Drill::Def const& d, std::uint32_t cycle)
    {
        std::vector<At> out;
        std::vector<std::optional<std::uint32_t>> const offsets = Drill::StepOffsets(d, cycle);
        for (std::size_t i = 0; i < d.steps.size(); ++i)
            if (offsets[i])
                out.push_back({ d.steps[i].line, *offsets[i] });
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

    // When the step is over (from the cycle start): the warning (a cast's or crawl's own length, a chase's and a
    // saturated judge's window), the last repeat's offset and a persistent shape's life.
    float EndMs(At const& a)
    {
        std::string_view const s = ShapeOf(a.line);
        if (s == "marker" || s == "blink")
            return static_cast<float>(a.startMs);
        float end = static_cast<float>(a.startMs) + std::max(WarnMs(a.line), 0.f);
        end += static_cast<float>(Drill::StepRepeatOffsets(a.line).back());
        end += Key(a.line, "persist", 0.f);
        return end;
    }

    Geo::Vec3 Polar(float yd, float bearingDeg)
    {
        float const b = Geo::DegToRad(bearingDeg);
        return { yd * std::cos(b), yd * std::sin(b), 0.f };
    }

    float Dist(Geo::Vec3 const& a, Geo::Vec3 const& b)
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    float SegmentDist(Geo::Vec3 const& p, Geo::Vec3 const& a, Geo::Vec3 const& b)
    {
        float const dx = b.x - a.x;
        float const dy = b.y - a.y;
        float const len2 = dx * dx + dy * dy;
        float const u = len2 > 0.f ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.f, 1.f) : 0.f;
        return Dist(p, { a.x + dx * u, a.y + dy * u, 0.f });
    }

    template <std::size_t N>
    std::set<std::uint32_t> Set(std::uint32_t const (&a)[N])
    {
        return std::set<std::uint32_t>(a, a + N);
    }

    std::set<std::uint32_t> UsedTags(Drill::Def const& d)
    {
        std::set<std::uint32_t> out;
        for (Drill::Step const& s : d.steps)
        {
            std::string_view const shape = ShapeOf(s.line);
            if (shape != "marker" && shape != "chase" && shape != "blink")
                out.insert(Tag(s.line));
        }
        return out;
    }

    bool Disjoint(std::set<std::uint32_t> const& a, std::set<std::uint32_t> const& b)
    {
        for (std::uint32_t t : a)
            if (b.count(t))
                return false;
        return true;
    }

    // ---- the drills and the bars ----

    void TestDefs()
    {
        CHECK(Drill::Find("stockade-shapes") != nullptr);
        CHECK(Drill::Find("stockade-lights") != nullptr);
        CHECK(Shapes().cycleMs == Drill::kStkCycleMs && Shapes().defaultCycles == Drill::kStkCycles);
        CHECK(Drill::RunLengthMs(Shapes(), Shapes().defaultCycles) == 420000u);
        CHECK(Lights().cycleMs == Drill::kStkLightsCycleMs);
        CHECK(!Shapes().ownerAtCreature && !Lights().ownerAtCreature);
        // Every step of the shapes drill runs in exactly one of the seven cycles (one boss a cycle) and is over
        // before that cycle ends (drill_test reads cycles 0-5 only).
        for (Drill::Step const& s : Shapes().steps)
        {
            std::string_view const c = Drill::Value(s.line, "cycle").value_or("");
            CHECK(c.size() == 3 && c.substr(1) == "/7");
        }
        for (std::uint32_t c = 0; c < Drill::kStkCycles; ++c)
        {
            std::vector<At> const steps = Cycle(Shapes(), c);
            CHECK(!steps.empty());
            std::uint32_t last = 0;
            for (At const& a : steps)
            {
                CHECK(a.startMs >= last);
                last = a.startMs;
                CHECK(EndMs(a) <= static_cast<float>(Drill::kStkCycleMs));
                // crawls: their life too
                if (ShapeOf(a.line) == "crawl")
                    CHECK(static_cast<float>(a.startMs) + WarnMs(a.line) <= static_cast<float>(Drill::kStkCycleMs));
            }
        }
        for (At const& a : Cycle(Lights(), 0))
            CHECK(EndMs(a) <= static_cast<float>(Drill::kStkLightsCycleMs));
        // Program entry names, not descriptor entries; the program drills are not shapes drills.
        CHECK(!Drill::DescriptorEntryKind("stockade-shapes"));
        CHECK(Drill::FindProgramDrill("stockade-shapes") == nullptr);
        CHECK(Drill::Find("stockade-risen") == nullptr && Drill::Find("stockade-duels") == nullptr);
    }

    void TestBarArrays()
    {
        std::set<std::uint32_t> const bar = Set(Drill::kStkBarTags);
        std::set<std::uint32_t> const ref = Set(Drill::kStkReferenceTags);
        std::set<std::uint32_t> const group = Set(Drill::kStkGroupTags);
        std::set<std::uint32_t> const reported = Set(Drill::kStkReportedTags);
        std::set<std::uint32_t> const posted = UsedTags(Shapes());
        std::set<std::uint32_t> judged = bar;
        judged.insert(group.begin(), group.end());
        judged.insert(reported.begin(), reported.end());
        // Every posted tag is judged (gated, a group tag or reported) and every judged tag is posted.
        CHECK(posted == judged);
        CHECK(ref == bar);
        CHECK(Disjoint(bar, group) && Disjoint(bar, reported) && Disjoint(group, reported));
        // The lights drill posts the duels' reported tags only.
        std::set<std::uint32_t> const duels = Set(Drill::kStkDuelsReportedTags);
        CHECK(UsedTags(Lights()) == duels);
        CHECK(Disjoint(duels, posted));
        // One block, above Zul'Gurub's (200-449): every tag inside 450..kStkLastTag.
        std::set<std::uint32_t> const& all = judged;
        for (std::set<std::uint32_t> const* s : { &all, &duels })
            for (std::uint32_t t : *s)
                CHECK(t >= Drill::kStkFirstTag && t <= Drill::kStkLastTag && t > 449);
        // The named tags are the posted ones.
        for (std::uint32_t t : { Drill::kStkTagChop, Drill::kStkTagChopChain, Drill::kStkTagShieldKick,
            Drill::kStkTagExecution, Drill::kStkTagCuffed, Drill::kStkTagHaymaker, Drill::kStkTagChain,
            Drill::kStkTagChainShort, Drill::kStkTagHaymakerPair, Drill::kStkTagHaymakerShort, Drill::kStkTagRisen,
            Drill::kStkTagGraveDust, Drill::kStkTagSpark, Drill::kStkTagTrail, Drill::kStkTagBomb,
            Drill::kStkTagLitSpark, Drill::kStkTagCatch, Drill::kStkTagBody, Drill::kStkTagStatic,
            Drill::kStkTagStaticStacks, Drill::kStkTagSmoke, Drill::kStkTagShrouded, Drill::kStkTagMark,
            Drill::kStkTagFlurry, Drill::kStkTagKegBlast })
            CHECK(posted.count(t) == 1);
        // KD2 (R-1-B m-5): the keg blast is reported (a drill circle cannot be canceled by the stamp)
        CHECK(reported.count(Drill::kStkTagKegBlast) == 1 && Drill::kStkLastTag == Drill::kStkTagKegBlast);
        // The judges that post group failures: the casts, the crawls, the catches.
        for (std::uint32_t t : group)
        {
            bool groupKind = false;
            for (Drill::Step const& s : Shapes().steps)
                if (Tag(s.line) == t)
                    groupKind = ShapeOf(s.line) == "cast" || ShapeOf(s.line) == "crawl" || ShapeOf(s.line) == "soak";
            CHECK(groupKind);
        }
    }

    // ---- row 1, Targorr ----

    void TestTargorr()
    {
        std::vector<At> const c = Cycle(Shapes(), 0);
        std::vector<At> const chops = Shaped(c, "line", Drill::kStkTagChop);
        CHECK(chops.size() == 5);
        for (std::size_t i = 0; i < chops.size(); ++i)
        {
            CHECK(chops[i].startMs == i * Drill::kStkChopEveryMs);
            CHECK_NEAR(Size(chops[i].line), Drill::kStkChopYd, kEps);
            CHECK_NEAR(Key(chops[i].line, "width", 0.f), Drill::kStkChopWidthYd, kEps);
            CHECK(WarnMs(chops[i].line) == static_cast<float>(Drill::kStkChopMs));
            // from him through a fresh member's spot (the tank included), frozen there
            CHECK(Is(chops[i].line, "to", "member") && Is(chops[i].line, "pick", "fresh"));
            CHECK(Is(chops[i].line, "fix", "1") && Is(chops[i].line, "weak", "1"));
        }
        std::vector<At> casts = Shaped(c, "cast");
        CHECK(casts.size() == 6);
        std::vector<At> const chains = Shaped(c, "line", Drill::kStkTagChopChain);
        CHECK(chains.size() == 3);
        for (std::size_t e = 0; e + 1 < casts.size() && e / 2 < chains.size(); e += 2)
        {
            At const& shield = casts[e];
            At const& brk = casts[e + 1];
            std::optional<Drill::CastStep> const s = Drill::ParseCast(Drill::StripPlanKeys(shield.line));
            std::optional<Drill::CastStep> const b = Drill::ParseCast(Drill::StripPlanKeys(brk.line));
            CHECK(s && b);
            if (!s || !b)
                continue;
            // The shield: Ritual (drill), a do-not-kick entry and a must-play bar; the break: Fireball (drill), kicked.
            CHECK(s->spell == 205013 && s->noKick && !s->kick && s->ms == Drill::kStkShieldMs);
            CHECK(b->spell == 205012 && b->kick && !b->noKick && b->ms == Drill::kStkBreakMs);
            CHECK(s->ledgerTag == Drill::kStkTagShieldKick && b->ledgerTag == Drill::kStkTagExecution);
            CHECK(brk.startMs == shield.startMs + Drill::kStkShieldMs + Drill::kStkBreakGapMs);
            // The whole channel is about the 5 s Execution (one tick of slack between the parts).
            CHECK(Drill::kStkShieldMs + Drill::kStkBreakGapMs + Drill::kStkBreakMs
                <= Drill::kStkExecutionMs + 1000);
            CHECK(e == 0 || shield.startMs == casts[e - 2].startMs + Drill::kStkExecutionEveryMs);
            // TG4: three chained Chops 1.5 s apart inside the channel.
            At const& chain = chains[e / 2];
            std::vector<std::uint32_t> const reps = Drill::StepRepeatOffsets(chain.line);
            CHECK(reps.size() == 3 && reps[1] == Drill::kStkChainEveryMs && reps[2] == 2 * Drill::kStkChainEveryMs);
            CHECK(chain.startMs > shield.startMs);
            CHECK(EndMs(chain) <= static_cast<float>(brk.startMs + b->ms));
        }
        // Every damage shape is bounded by the room's box (26.4 x 15).
        for (At const& a : c)
            if (Drill::DamageStep(a.line))
                CHECK(Is(a.line, "inbox", "15x26.4:0.4"));
    }

    // ---- rows 2 and 3, Bruegal ----

    void TestCuffs()
    {
        std::vector<At> const c = Cycle(Shapes(), 1);
        std::vector<At> const stacks = Shaped(c, "stack", Drill::kStkTagCuffed);
        std::vector<At> const hay = Shaped(c, "circle", Drill::kStkTagHaymaker);
        CHECK(stacks.size() == 4 && hay.size() == 4);
        bool tankAnchor = false;
        bool tankCarrier = false;
        for (std::size_t i = 0; i < stacks.size() && i < hay.size(); ++i)
        {
            At const& s = stacks[i];
            CHECK_NEAR(Size(s.line), Drill::kStkCuffYd, kEps);
            CHECK(WarnMs(s.line) == static_cast<float>(Drill::kStkCuffCloseMs));
            CHECK(WarnMs(s.line) + Key(s.line, "persist", 0.f) == static_cast<float>(Drill::kStkCuffMs));
            // carried on the anchor for the carrier only (Marked exactly 1)
            CHECK(Is(s.line, "anchor", "member") && Is(s.line, "aura", "205009:1:1"));
            tankAnchor = tankAnchor || Is(s.line, "pick", "tank");
            // the Haymaker on the carrier's spot 2 s after the cuffs closed, resolving while they hold
            CHECK(hay[i].startMs == s.startMs + Drill::kStkCuffCloseMs + Drill::kStkHaymakerAfterMs);
            CHECK_NEAR(Size(hay[i].line), Drill::kStkHaymakerYd, kEps);
            CHECK(Is(hay[i].line, "at", "member") && Is(hay[i].line, "pick", "marked"));
            CHECK(EndMs(hay[i]) <= EndMs(s));
        }
        // one carrier marked before each cuffing, cleared after it; once the carrier is the tank
        std::vector<At> const markers = Shaped(c, "marker");
        CHECK(markers.size() == 8);
        for (std::size_t i = 0; i + 1 < markers.size() && i / 2 < stacks.size(); i += 2)
        {
            CHECK(Size(markers[i].line) == 1.f && markers[i].startMs == stacks[i / 2].startMs);
            CHECK(Size(markers[i + 1].line) == 0.f);
            CHECK(static_cast<float>(markers[i + 1].startMs) >= EndMs(stacks[i / 2]));
            tankCarrier = tankCarrier || Is(markers[i].line, "pick", "tank");
        }
        CHECK(tankAnchor && tankCarrier);
    }

    void TestChain()
    {
        std::vector<At> const c = Cycle(Shapes(), 2);
        std::vector<At> const markers = Shaped(c, "marker");
        CHECK(markers.size() == Drill::kStkChainLinks + 2);
        for (std::uint32_t k = 1; k <= Drill::kStkChainLinks + 1 && k - 1 < markers.size(); ++k)
            CHECK(markers[k - 1].startMs == 0 && Size(markers[k - 1].line) == static_cast<float>(k)
                && Is(markers[k - 1].line, "pick", "unmarked"));
        std::vector<At> links = Shaped(c, "stack");
        CHECK(links.size() == 4 * Drill::kStkChainLinks);
        // Stage by stage: the four links on the holders of 1-4 stacks for the holders of 2-5, at 8, 6, 5, 4 yd; each
        // stage's links live until the next stage's are armed (Cancel and re-register, no gap).
        for (std::size_t stage = 0; stage < 4 && (stage + 1) * 4 <= links.size(); ++stage)
        {
            for (std::uint32_t k = 1; k <= Drill::kStkChainLinks; ++k)
            {
                At const& l = links[stage * 4 + k - 1];
                CHECK_NEAR(Size(l.line), Drill::kStkChainYd[stage], kEps);
                CHECK(Is(l.line, "pick", "marked:" + std::to_string(k)));
                CHECK(Is(l.line, "aura", "205009:" + std::to_string(k + 1) + ":" + std::to_string(k + 1)));
                CHECK(Tag(l.line) == (stage == 3 ? Drill::kStkTagChainShort : Drill::kStkTagChain));
                CHECK(l.startMs == links[stage * 4].startMs);
            }
            if (stage + 1 < 4 && (stage + 2) * 4 <= links.size())
            {
                At const& now = links[stage * 4];
                At const& next = links[(stage + 1) * 4];
                CHECK_NEAR(EndMs(now), static_cast<float>(next.startMs) + WarnMs(next.line), kEps);
            }
        }
        // Two Haymakers 1.5 s apart on chained members per stage at 8, 6 (gated) and 4 yd (reported).
        std::vector<At> const pairs = Shaped(c, "circle", Drill::kStkTagHaymakerPair);
        std::vector<At> const shortPairs = Shaped(c, "circle", Drill::kStkTagHaymakerShort);
        CHECK(pairs.size() == 4 && shortPairs.size() == 2);
        for (std::vector<At> const* v : { &pairs, &shortPairs })
            for (std::size_t i = 0; i + 1 < v->size(); i += 2)
            {
                CHECK((*v)[i + 1].startMs == (*v)[i].startMs + 1500);
                CHECK(Is((*v)[i].line, "pick", "marked") && Is((*v)[i + 1].line, "pick", "marked"));
            }
        // the 4 yd pair falls inside the 4 yd stage
        CHECK(!shortPairs.empty() && links.size() == 16 && shortPairs[0].startMs >= links[12].startMs);
    }

    // ---- row 4, Dextren ----

    void TestDextren()
    {
        std::vector<At> const c = Cycle(Shapes(), 3);
        std::vector<At> const risen = Shaped(c, "crawl", Drill::kStkTagRisen);
        CHECK(risen.size() == 9);
        Geo::Vec3 const corner = Polar(Drill::kStkCornerYd, Drill::kStkCornerBearing);
        for (At const& a : risen)
        {
            std::pair<float, float> const from = Pair(a.line, "from");
            // rising at a body spot 25-32 yd off, walking to the corner
            CHECK(from.first >= 25.f && from.first <= 32.f);
            CHECK_NEAR(Key(a.line, "yd", 0.f), Drill::kStkCornerYd, kEps);
            CHECK_NEAR(Key(a.line, "bearing", 0.f), Drill::kStkCornerBearing, kEps);
            float const walk = Dist(Polar(from.first, from.second), corner);
            CHECK(walk >= 20.f && walk <= 28.5f);   // straight; live 26.1 yd by path from the bodies' middle
            float const speed = Key(a.line, "speed", 0.f);
            CHECK_NEAR(speed, Drill::kStkRisenSpeedYdS, kEps);
            // the walk ends before the crawl's life (reaching the corner is the failure, not the life running out)
            CHECK(walk / speed * 1000.f < WarnMs(a.line));
            CHECK(WarnMs(a.line) == static_cast<float>(Drill::kStkRisenLifeMs));
        }
        // three waves 20 s apart: two, three, four
        std::set<std::uint32_t> waves;
        for (At const& a : risen)
            waves.insert(a.startMs);
        CHECK(waves == std::set<std::uint32_t>({ 2000, 22000, 42000 }));
        std::vector<At> const cones = Shaped(c, "cone", Drill::kStkTagGraveDust);
        CHECK(cones.size() == 5);
        for (std::size_t i = 0; i < cones.size(); ++i)
        {
            CHECK(cones[i].startMs == 6000 + 12000 * i);
            CHECK_NEAR(Size(cones[i].line), Drill::kStkGraveDustYd, kEps);
            CHECK_NEAR(Key(cones[i].line, "angle", 0.f), Drill::kStkGraveDustDeg, kEps);
            CHECK(Is(cones[i].line, "fix", "1") && Is(cones[i].line, "to", "member"));
            CHECK(Is(cones[i].line, "school", "shadow"));
        }
    }

    // ---- row 5, Kam ----

    void TestKam()
    {
        std::vector<At> const c = Cycle(Shapes(), 4);
        std::vector<At> const lanes = Shaped(c, "line", Drill::kStkTagTrail);
        std::vector<At> const sparks = Shaped(c, "crawl", Drill::kStkTagSpark);
        CHECK(lanes.size() == 3 && sparks.size() == 9);
        std::vector<std::pair<Geo::Vec3, Geo::Vec3>> trails;
        for (std::size_t i = 0; i < lanes.size(); ++i)
        {
            At const& l = lanes[i];
            CHECK_NEAR(Size(l.line), Drill::kStkTrailYd[i], kEps);
            CHECK_NEAR(Key(l.line, "width", 0.f), Drill::kStkTrailWidthYd, kEps);
            CHECK(Is(l.line, "color", "white") && Is(l.line, "pct", "0"));
            CHECK(l.startMs == 0 && EndMs(l) >= 55000.f);
            // the lane's source: shift= read along the turned facing (offset=), the run's facing as +x
            float const off = Geo::DegToRad(Key(l.line, "offset", 0.f));
            std::pair<float, float> const sh = Pair(l.line, "shift");
            Geo::Vec3 const src = Drill::Shifted({ 0.f, 0.f, 0.f }, off, sh.first, sh.second);
            Geo::Vec3 const end = Drill::Shifted(src, off, Size(l.line), 0.f);
            trails.push_back({ src, end });
        }
        // every spark starts on its trail's start and crawls to its keg (the lane's far end), in 8, 7, then 6 s
        for (std::size_t v = 0; v < 3; ++v)
            for (std::size_t i = 0; i < 3 && v * 3 + i < sparks.size() && i < trails.size(); ++i)
            {
                At const& s = sparks[v * 3 + i];
                std::pair<float, float> const from = Pair(s.line, "from");
                Geo::Vec3 const start = Polar(from.first, from.second);
                Geo::Vec3 const keg = Polar(Key(s.line, "yd", 0.f), Key(s.line, "bearing", 0.f));
                CHECK(Dist(start, trails[i].first) < 0.3f);
                CHECK(Dist(keg, trails[i].second) < 0.3f);
                float const travelMs = Dist(start, keg) / Key(s.line, "speed", 1.f) * 1000.f;
                CHECK(std::fabs(travelMs - static_cast<float>(Drill::kStkSparkMs[v])) < 100.f);
                CHECK(travelMs < WarnMs(s.line));
                if (v == 0)
                    CHECK_NEAR(Key(s.line, "speed", 0.f), Drill::kStkSparkSpeedYdS[i], kEps);
                // the Singed order: the stamper gains Marked 1 and is out of the next claim
                CHECK(Is(s.line, "mark", "1") && Is(s.line, "aura", "205009:0:0"));
                CHECK(s.startMs == 1500 + 20000 * v);
            }
        // Singed cleared before every volley after the first
        std::vector<At> const markers = Shaped(c, "marker");
        CHECK(markers.size() == 3);
        // a bomb on a trail (within 1 yd of it, KD3) lights a spark there that crawls to that trail's keg
        std::vector<At> const lit = Shaped(c, "crawl", Drill::kStkTagLitSpark);
        std::vector<At> bombs;
        for (At const& a : Shaped(c, "circle", Drill::kStkTagBomb))
            if (Drill::Value(a.line, "shift"))
                bombs.push_back(a);
        CHECK(lit.size() == 2 && bombs.size() == 2);
        for (std::size_t i = 0; i < lit.size() && i < bombs.size(); ++i)
        {
            std::pair<float, float> const sh = Pair(bombs[i].line, "shift");
            Geo::Vec3 const bomb{ sh.first, sh.second, 0.f };
            std::pair<float, float> const from = Pair(lit[i].line, "from");
            Geo::Vec3 const start = Polar(from.first, from.second);
            Geo::Vec3 const keg = Polar(Key(lit[i].line, "yd", 0.f), Key(lit[i].line, "bearing", 0.f));
            CHECK(Dist(bomb, start) < 0.1f);
            std::size_t const trail = i == 0 ? 1 : 2;   // trail 2, then trail 3
            if (trail < trails.size())
            {
                CHECK(SegmentDist(bomb, trails[trail].first, trails[trail].second) <= 1.f);
                CHECK(Dist(keg, trails[trail].second) < 0.3f);
            }
            // lit as the bomb lands
            CHECK(lit[i].startMs == bombs[i].startMs + static_cast<std::uint32_t>(WarnMs(bombs[i].line)));
            CHECK(Dist(start, keg) / Key(lit[i].line, "speed", 1.f) * 1000.f < WarnMs(lit[i].line));
        }
        // heroic: two bombs every 3 s, the rest of the cycle
        std::vector<At> volleys;
        for (At const& a : Shaped(c, "circle", Drill::kStkTagBomb))
            if (Is(a.line, "at", "member"))
                volleys.push_back(a);
        CHECK(volleys.size() == 2);
        for (At const& a : volleys)
        {
            CHECK(Key(a.line, "every", 0.f) == static_cast<float>(Drill::kStkBombEveryMs));
            CHECK_NEAR(Size(a.line), Drill::kStkBombYd, kEps);
            CHECK(Is(a.line, "pick", "fresh"));
        }
        // KD2 (R-1-B m-5): every spark, a volley's or a bomb-lit one, carries its keg's 8 yd blast, lit with it at
        // the keg, its warning the run plus the 0.5 s margin, 60% plus Weakened (fire)
        std::vector<At> const blasts = Shaped(c, "circle", Drill::kStkTagKegBlast);
        std::vector<At> all = sparks;
        all.insert(all.end(), lit.begin(), lit.end());
        CHECK(blasts.size() == all.size() && blasts.size() == 11);
        std::size_t matched = 0;
        for (At const& s : all)
        {
            std::pair<float, float> const from = Pair(s.line, "from");
            Geo::Vec3 const start = Polar(from.first, from.second);
            Geo::Vec3 const keg = Polar(Key(s.line, "yd", 0.f), Key(s.line, "bearing", 0.f));
            float const runMs = Dist(start, keg) / Key(s.line, "speed", 1.f) * 1000.f;
            for (At const& b : blasts)
            {
                std::pair<float, float> const sh = Pair(b.line, "shift");
                if (b.startMs != s.startMs || Dist({ sh.first, sh.second, 0.f }, keg) > 0.1f)
                    continue;
                ++matched;
                CHECK_NEAR(Size(b.line), Drill::kStkKegBlastYd, kEps);
                CHECK(std::fabs(WarnMs(b.line) - (runMs + Drill::kStkKegBlastMarginMs)) < 50.f);
                CHECK_NEAR(Key(b.line, "pct", 0.f), Drill::kStkKegBlastPct, kEps);
                CHECK_NEAR(Key(b.line, "tankpct", 0.f), Drill::kStkKegBlastPct, kEps);
                CHECK(Is(b.line, "weak", "1") && Is(b.line, "school", "fire"));
                // the spark enters the circle 35-44% before its keg (R-1-B's measure on the live trails; 56-65% of
                // the straight drill run is outside it)
                float const outside = (Dist(start, keg) - Drill::kStkKegBlastYd) / Dist(start, keg);
                if (s.startMs % 20000 == 1500)
                    CHECK(outside > 0.55f && outside < 0.66f);
            }
        }
        CHECK(matched == 11);
        for (At const& a : c)
            if (ShapeOf(a.line) != "marker")
                CHECK(Is(a.line, "inbox", "24x27.6:1.4"));
    }

    // ---- row 6, Hamhock ----

    void TestHamhock()
    {
        std::vector<At> const c = Cycle(Shapes(), 5);
        std::vector<At> const normal = Shaped(c, "spread", Drill::kStkTagStatic);
        std::vector<At> const heroic = Shaped(c, "spread", Drill::kStkTagStaticStacks);
        CHECK(normal.size() == 1 && heroic.size() == 1);
        if (normal.size() == 1 && heroic.size() == 1)
        {
            CHECK_NEAR(Size(normal[0].line), Drill::kStkStaticYd, kEps);
            CHECK(!Drill::Value(normal[0].line, "perstack"));
            CHECK(Is(heroic[0].line, "perstack", "205009:1.2"));
            CHECK(EndMs(normal[0]) <= static_cast<float>(heroic[0].startMs));
            CHECK(Is(normal[0].line, "pct", "0") && Is(heroic[0].line, "pct", "0"));
        }
        // §7 #19 A: five players fit through stack 5 (8 + 6 = 14 yd), not at 6; the drill's stacks 1, 2, 4
        SpreadRange::ByAura const rule{ 205009, Drill::kStkStaticPerStackYd, 0.f };
        CHECK_NEAR(SpreadRange::RadiusFor(Drill::kStkStaticYd, rule, 5), 14.f, kEps);
        CHECK_NEAR(SpreadRange::RadiusFor(Drill::kStkStaticYd, rule, 4), 12.8f, kEps);
        std::multiset<float> stacks;
        for (At const& a : Shaped(c, "marker"))
            if (Size(a.line) > 0.f)
                stacks.insert(Size(a.line));
        CHECK(stacks == std::multiset<float>({ 1.f, 2.f, 4.f }));
        // the catches: a 1-body gold soak, 3.5 s, 10 yd off the group and inside the hall
        std::vector<At> const catches = Shaped(c, "soak", Drill::kStkTagCatch);
        CHECK(catches.size() == 6);
        for (At const& a : catches)
        {
            CHECK_NEAR(Size(a.line), Drill::kStkCatchYd, kEps);
            CHECK(WarnMs(a.line) == static_cast<float>(Drill::kStkCatchMs) && Is(a.line, "need", "1"));
            CHECK(Is(a.line, "color", "yellow") && Is(a.line, "at", "group"));
            CHECK(Key(a.line, "away", 0.f) + Size(a.line) <= Drill::kStkHallYd);
            CHECK(Key(a.line, "inside", 0.f) == Drill::kStkHallYd);
        }
        // normal: the catcher Winded (Marked 1, out of the next catch)
        CHECK(Is(catches[0].line, "mark", "1") && Is(catches[0].line, "aura", "205009:0:0"));
        // the bodies: one, then one, then two
        std::vector<At> const bodies = Shaped(c, "circle", Drill::kStkTagBody);
        CHECK(bodies.size() == 4);
        for (At const& a : bodies)
        {
            CHECK_NEAR(Size(a.line), Drill::kStkBodyYd, kEps);
            CHECK(Key(a.line, "away", 0.f) + Size(a.line) <= Drill::kStkHallYd + 1.f);
        }
    }

    // ---- row 7, Bazil ----

    void TestBazil()
    {
        std::vector<At> const c = Cycle(Shapes(), 6);
        std::vector<At> const chase = Shaped(c, "chase");
        std::vector<At> const sat = Shaped(c, "saturated", Drill::kStkTagShrouded);
        CHECK(chase.size() == 1 && sat.size() == 1);
        if (chase.size() == 1)
            CHECK(chase[0].startMs == 0 && Size(chase[0].line) == Drill::kStkChaseYd && Is(chase[0].line, "home", "1"));
        std::vector<At> const clouds = Shaped(c, "circle", Drill::kStkTagSmoke);
        CHECK(clouds.size() == 4);
        for (std::size_t i = 0; i < clouds.size(); ++i)
        {
            CHECK(clouds[i].startMs == 5000 + i * Drill::kStkSmokeEveryMs);
            CHECK_NEAR(Size(clouds[i].line), Drill::kStkSmokeYd, kEps);
            CHECK(Is(clouds[i].line, "at", "target"));
            CHECK(Key(clouds[i].line, "tick", 0.f) == static_cast<float>(Drill::kStkSmokeTickMs));
            // heroic: never fades: every cloud lasts to the same end, inside the cycle
            CHECK_NEAR(EndMs(clouds[i]), EndMs(clouds[0]), kEps);
            CHECK(EndMs(clouds[i]) <= static_cast<float>(Drill::kStkCycleMs));
        }
        // the judges and the chase cover every cloud
        if (sat.size() == 1 && !clouds.empty())
            CHECK(EndMs(sat[0]) >= EndMs(clouds.back()) - 2000.f);
        // each dash lands on the newest cloud: no other point circle registers between that cloud and the dash
        std::vector<At> const blinks = Shaped(c, "blink");
        CHECK(blinks.size() == 2);
        for (At const& b : blinks)
        {
            CHECK(Is(b.line, "at", "prev"));
            std::string_view lastPoint;
            for (At const& a : c)
                if (a.startMs < b.startMs && ShapeOf(a.line) == "circle")
                {
                    // a repeated circle registers its repeats later: the newest point circle is the latest of them
                    std::vector<std::uint32_t> const reps = Drill::StepRepeatOffsets(a.line);
                    if (a.startMs + reps.back() < b.startMs)
                        lastPoint = a.line;
                }
            CHECK(Tag(lastPoint) == Drill::kStkTagSmoke);
        }
        // Out of the Smoke: 2, 3, then 4 marks 1.5 s apart
        std::vector<At> const marks = Shaped(c, "circle", Drill::kStkTagMark);
        CHECK(marks.size() == 3);
        for (std::size_t i = 0; i < marks.size(); ++i)
        {
            CHECK(Key(marks[i].line, "repeat", 0.f) == static_cast<float>(2 + i));
            CHECK(Key(marks[i].line, "every", 0.f) == static_cast<float>(Drill::kStkMarkEveryMs));
            CHECK_NEAR(Size(marks[i].line), Drill::kStkMarkYd, kEps);
        }
        std::vector<At> const flurries = Shaped(c, "frontal", Drill::kStkTagFlurry);
        CHECK(flurries.size() == 3);
        for (At const& a : flurries)
        {
            CHECK_NEAR(Size(a.line), Drill::kStkFlurryYd, kEps);
            CHECK_NEAR(Key(a.line, "angle", 0.f), Drill::kStkFlurryDeg, kEps);
            CHECK(WarnMs(a.line) == static_cast<float>(Drill::kStkFlurryWindupMs));
            CHECK(Key(a.line, "persist", 0.f) == static_cast<float>(Drill::kStkFlurryMs));
            CHECK(Key(a.line, "tick", 0.f) == static_cast<float>(Drill::kStkFlurryTickMs));
        }
        for (At const& a : c)
            if (ShapeOf(a.line) == "circle")
                CHECK(Key(a.line, "inside", 0.f) == Drill::kStkHallYd);
    }

    // ---- row 8 and the program drills ----

    void TestLights()
    {
        std::vector<At> const c = Cycle(Lights(), 0);
        std::vector<At> const lanterns = Shaped(c, "stack", Drill::kStkTagLantern);
        CHECK(lanterns.size() == 5);
        int tank = 0;
        int others = 0;
        for (At const& a : lanterns)
        {
            CHECK_NEAR(Size(a.line), Drill::kStkLanternYd, kEps);
            CHECK(Is(a.line, "only", "member") && Is(a.line, "anchor", "point"));
            std::pair<float, float> const sh = Pair(a.line, "shift");
            float const r = std::hypot(sh.first, sh.second);
            if (Is(a.line, "pick", "tank"))
            {
                ++tank;
                CHECK(r < Drill::kStkLanternYd);    // the tank's lantern holds the boss's spot
            }
            else
            {
                ++others;
                CHECK(Is(a.line, "pick", "other"));
                CHECK_NEAR(r, Drill::kStkLanternRingYd, 0.05f);
                CHECK(r + Drill::kStkLanternYd <= Drill::kStkHallYd);
            }
        }
        CHECK(tank == 1 && others == 4);
        // no drill damage on the Descriptor Training Dummy (drill_plan_test's rule for a program drill's steps)
        for (Drill::Step const& s : Lights().steps)
            CHECK(!Drill::DamageStep(s.line) || Is(s.line, "pct", "0"));
        CHECK(Shaped(c, "frontal", Drill::kStkTagLightsFlurry).size() == 2);
    }

    void TestProgramDrills()
    {
        for (char const* name : { "stockade-risen", "stockade-duels" })
        {
            Drill::ProgramDef const* pd = Drill::FindProgramDrill(name);
            CHECK(pd != nullptr && pd && !pd->listed);
            std::string err;
            std::optional<Drill::Program> const p = Drill::ParseProgram(name, err);
            CHECK(p.has_value() && err.empty());
            if (!p)
            {
                std::printf("  %s: %s\n", name, err.c_str());
                continue;
            }
            // 60 s of content and the program gap: DRILL_BARS cycle_ms 64000
            CHECK(p->loopMs == 64000u);
        }
        std::string err;
        std::optional<Drill::Program> const risen = Drill::ParseProgram("stockade-risen", err);
        if (risen)
        {
            std::vector<std::uint32_t> counts;
            for (Drill::ProgramEntry const& e : risen->entries)
            {
                if (e.kind == Drill::EntryKind::Describe)
                    CHECK(e.preset && std::string_view(e.preset->name) == "targets");
                if (e.kind == Drill::EntryKind::Add)
                {
                    counts.push_back(e.count);
                    CHECK(e.unitEntry == 300405 && e.ttlMs == 13000);
                }
            }
            CHECK(counts == std::vector<std::uint32_t>({ 2, 3, 4 }));
        }
        std::optional<Drill::Program> const duels = Drill::ParseProgram("stockade-duels", err);
        if (duels)
        {
            std::vector<std::uint32_t> stream;
            std::uint32_t copies = 0;
            std::uint32_t lightsAt = 0;
            std::uint32_t protectAt = 0;
            for (Drill::ProgramEntry const& e : duels->entries)
            {
                if (e.kind == Drill::EntryKind::Add && e.unitEntry == 300405)
                {
                    stream.push_back(e.startMs);
                    CHECK(e.count == 1 && e.ttlMs == 30000);
                }
                if (e.kind == Drill::EntryKind::Add && e.unitEntry == 300406)
                    copies = e.count;
                if (e.kind == Drill::EntryKind::Describe && std::string_view(e.preset->name) == "frontal-protect")
                    protectAt = e.startMs;
                if (e.kind == Drill::EntryKind::Drill && e.drill == &Lights())
                {
                    lightsAt = e.startMs;
                    CHECK(e.cycles == 1);
                }
            }
            // one rioter every 5 s for 30 s, then Lights Out with four copies on the protect list
            CHECK(stream.size() == 6);
            for (std::size_t i = 0; i < stream.size(); ++i)
                CHECK(stream[i] == 5000 * i);
            CHECK(copies == 4 && protectAt == 30000 && lightsAt == 30000);
        }
        // the presets the programs name (frontal-protect is BM-S's: Drill Copies ignored and protected)
        Desc::Preset const* fp = Desc::FindPreset("frontal-protect");
        CHECK(fp != nullptr);
        if (fp)
        {
            Descriptor const d = fp->build();
            CHECK(d.frontalProtects.size() == 1 && d.frontalProtects[0].entry == 300406);
        }
        CHECK(Desc::FindPreset("targets") != nullptr);
    }
}

int main()
{
    TestDefs();
    TestBarArrays();
    TestTargorr();
    TestCuffs();
    TestChain();
    TestDextren();
    TestKam();
    TestHamhock();
    TestBazil();
    TestLights();
    TestProgramDrills();
    return Report("stockade_drill_test");
}
