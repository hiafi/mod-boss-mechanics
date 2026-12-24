// Standalone tests for src/MechanicDrill.h (STAGE-M3-HANDOFF §3.11, WP-D): the `.mech` landing geometry (group
// centroid, shift, spot ring, centered lane) and a desk check of every `.mech drill` against the boss doc rows it
// reproduces (shapes, sizes, timings, the separations Alexei's pairs need). Build: tests/run.sh.

#include "BossMechanicsIds.h"
#include "brain_model.h"
#include "check.h"
#include "MechanicDescriptorDrills.h"
#include "MechanicDrill.h"
#include "MechanicDrillPlan.h"
#include "MechanicFlee.h"
#include "MechanicSolver.h"
#include "MechanicViewRules.h"
#include "MoltenCoreDrill.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace BossMechanics;
using Geo::Vec3;

namespace
{
    constexpr float kEps = 1e-3f;
    // BossMechanics.Bots.SafetyMarginYd default (M2): the room a bot keeps inside or outside an edge.
    constexpr float kMarginYd = 0.5f;

    std::set<std::string_view> const kTestShapes = { "circle", "donut", "cone", "rearcone", "line", "projectile",
        "mine", "lanes", "spread", "runout", "stack", "soak", "frontal", "bait", "holdstill", "spot", "hunt", "jump",
        "conefront", "linefront", "hide", "gaze", "mound", "crawl", "quiet", "zoneset", "search", "screen",
        "pools", "killspot", "pledge" };

    struct Parsed
    {
        std::string_view shape;
        float size = 0.f;
        float ms = 0.f;
        std::string_view line;
    };

    Parsed Parse(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        Parsed p;
        p.line = line;
        if (!t.empty())
            p.shape = t[0];
        if (t.size() >= 2)
            p.size = Drill::Number(t[1]).value_or(-1.f);
        if (t.size() >= 3)
            p.ms = Drill::Number(t[2]).value_or(-1.f);
        return p;
    }

    float Key(std::string_view line, std::string_view key, float def)
    {
        std::optional<std::string_view> v = Drill::Value(line, key);
        return v ? Drill::Number(*v).value_or(-1.f) : def;
    }

    bool Is(std::string_view line, std::string_view key, std::string_view value)
    {
        std::optional<std::string_view> v = Drill::Value(line, key);
        return v && *v == value;
    }

    // When the step's mechanic is over, relative to the cycle start: resolve, plus a persistent zone's or a hold
    // window's length. `startMs`: when it starts (StepOffsets), default its atMs.
    float EndMs(Drill::Step const& step, std::optional<std::uint32_t> startMs = std::nullopt)
    {
        Parsed const p = Parse(step.line);
        // `holdfacing <ms>` (Scarlet Monastery WP-G2): one number, the hold's length.
        // `controls <ms>` (Dire Maul G1-N) too.
        float end = static_cast<float>(startMs.value_or(step.atMs))
            + (p.shape == "holdfacing" || p.shape == "controls" ? p.size : p.ms);
        // `dream` (Wailing Caverns G1-A): the portal's window, the longest dream after it, and the closing poll.
        if (p.shape == "dream")
            if (std::optional<Drill::DreamStep> const d = Drill::ParseDream(Drill::StripPlanKeys(step.line)))
                end = static_cast<float>(startMs.value_or(step.atMs) + Drill::DreamSpanMs(*d) + Drill::kDreamTickMs);
        if (p.shape == "holdstill")
            end += p.size * 1000.f;
        // repeat= / every= (WP-G2: the runner honors them): the last repeat starts that much later.
        end += static_cast<float>(Drill::StepRepeatOffsets(step.line).back());
        end += Key(step.line, "persist", 0.f);
        end += Drill::FrontRollMs(step.line);     // WP-RF: a rolling front rolls on after its warning
        if (p.shape == "mound")                   // Ragefire Chasm WP-G1: the eruption follows the chase
            end += Key(step.line, "boom", static_cast<float>(Drill::kEruptMs));
        return end;
    }

    // Resolve passes of a persistent mechanic (StepPersistent: at resolveAt, then every tick while before `until`).
    int Passes(float persistMs, float tickMs)
    {
        int n = 0;
        for (float t = 0.f; n == 0 || t < persistMs; t += tickMs)
            ++n;
        return n;
    }

    std::vector<Drill::Step> StepsAt(Drill::Def const& d, std::uint32_t atMs)
    {
        std::vector<Drill::Step> out;
        for (Drill::Step const& s : d.steps)
            if (s.atMs == atMs)
                out.push_back(s);
        return out;
    }

    // ---- geometry --------------------------------------------------------------------------------------------------
    void TestCentroidAndShift()
    {
        Vec3 const c = Drill::Centroid({ { 0.f, 0.f, 10.f }, { 4.f, 0.f, 12.f }, { 2.f, 6.f, 14.f } });
        CHECK_NEAR(c.x, 2.f, kEps);
        CHECK_NEAR(c.y, 2.f, kEps);
        CHECK_NEAR(c.z, 12.f, kEps);
        Vec3 const none = Drill::Centroid({});
        CHECK_NEAR(none.x, 0.f, kEps);

        // Facing +y: ahead is +y, left is -x.
        Vec3 const s = Drill::Shifted({ 10.f, 20.f, 5.f }, Geo::kPi / 2.f, 6.f, 10.f);
        CHECK_NEAR(s.x, 0.f, kEps);
        CHECK_NEAR(s.y, 26.f, kEps);
        CHECK_NEAR(s.z, 5.f, kEps);
        // Facing +x: left is +y.
        Vec3 const t = Drill::Shifted({ 0.f, 0.f, 0.f }, 0.f, -3.f, 4.f);
        CHECK_NEAR(t.x, -3.f, kEps);
        CHECK_NEAR(t.y, 4.f, kEps);
    }

    void TestRingSpots()
    {
        Vec3 const center{ -1830.f, 5200.f, 91.5f };
        for (std::uint32_t n = 1; n <= 6; ++n)
        {
            for (float rot : { 0.f, 1.3f, 5.9f })
            {
                std::vector<Vec3> const spots = Drill::RingSpots(center, 12.f, n, rot);
                CHECK(spots.size() == n);
                float minGap = 1e9f;
                for (std::size_t i = 0; i < spots.size(); ++i)
                {
                    CHECK_NEAR(Geo::Dist2d(spots[i].x, spots[i].y, center.x, center.y), 12.f, kEps);
                    CHECK_NEAR(spots[i].z, center.z, kEps);
                    for (std::size_t j = i + 1; j < spots.size(); ++j)
                        minGap = std::min(minGap, Geo::Dist2d(spots[i].x, spots[i].y, spots[j].x, spots[j].y));
                }
                if (n >= 2)
                    CHECK_NEAR(minGap, Drill::RingSpacing(12.f, n), 1e-2);
                // The first spot sits at the rotation bearing.
                CHECK_NEAR(spots[0].x, center.x + 12.f * std::cos(rot), kEps);
                CHECK_NEAR(spots[0].y, center.y + 12.f * std::sin(rot), kEps);
            }
        }
        // AB7: desks at least 8 yd apart for a 5-man group plus the GM (n <= 6), on the default ring and the drill's.
        CHECK(Drill::RingSpacing(10.f, 6) >= 8.f);
        CHECK(Drill::RingSpacing(12.f, 6) >= 8.f);
        CHECK(Drill::RingSpacing(10.f, 1) == 0.f);
    }

    void TestLaneSource()
    {
        Vec3 const center{ 100.f, 50.f, 3.f };
        for (float facing : { 0.f, 0.7f, 3.1f, 4.4f })
        {
            Vec3 const src = Drill::LaneSource(center, facing, 40.f);
            // The far end mirrors the source through the center: the lane is centered on the anchor point.
            Vec3 const far{ src.x + 40.f * std::cos(facing), src.y + 40.f * std::sin(facing), src.z };
            CHECK_NEAR((src.x + far.x) / 2.f, center.x, kEps);
            CHECK_NEAR((src.y + far.y) / 2.f, center.y, kEps);
            Shape const lane = Shape::Line(40.f, 4.f);
            Geo::Pose const pose{ src.x, src.y, src.z, facing };
            CHECK(Geo::Contains(lane, pose, center));
            CHECK(!Geo::Contains(lane, pose, Drill::Shifted(center, facing, 0.f, 2.5f)));
            CHECK(!Geo::Contains(lane, pose, Drill::Shifted(center, facing, 20.5f, 0.f)));
        }
    }

    // ---- every drill -----------------------------------------------------------------------------------------------
    void TestEveryDrillIsWellFormed()
    {
        std::set<std::string_view> names;
        for (Drill::Def const& d : Drill::All())
        {
            CHECK(names.insert(d.name).second);
            CHECK(Drill::Find(d.name) == &d);
            CHECK(d.cycleMs > 0);
            CHECK(!d.steps.empty());
            // In start order in every cycle (the after= steps follow their previous step), all below the cycle.
            for (std::uint32_t cycle = 0; cycle < 6; ++cycle)     // even/odd and cycle=<k>/3 (WP-G2)
            {
                std::vector<std::optional<std::uint32_t>> const at = Drill::StepOffsets(d, cycle);
                std::uint32_t last = 0;
                for (std::size_t i = 0; i < d.steps.size(); ++i)
                {
                    if (!at[i])
                        continue;
                    CHECK(*at[i] >= last);
                    last = *at[i];
                    CHECK(*at[i] < d.cycleMs);
                    // Over before the next cycle starts, so cycles never stack.
                    CHECK(EndMs(d.steps[i], at[i]) <= static_cast<float>(d.cycleMs));
                }
            }
            for (Drill::Step const& step : d.steps)
            {
                CHECK(Drill::PlanKeysOk(step.line));
                Parsed const p = Parse(step.line);
                if (p.shape == "marker")
                {
                    CHECK(p.size >= 0.f && p.size <= static_cast<float>(Ids::MARKED_DRILL_MAX_STACKS));
                    continue;
                }
                if (p.shape == "walk" || p.shape == "leash" || p.shape == "chase" || p.shape == "holdfacing"
                    || p.shape == "blink" || p.shape == "cast" || p.shape == "afflict" || p.shape == "partner"
                    || p.shape == "stalk" || p.shape == "floes" || p.shape == "lights" || p.shape == "movecost"
                    || p.shape == "saturated" || p.shape == "controls" || p.shape == "dream" || p.shape == "clone"
                    || p.shape == "knock" || p.shape == "flight")
                {
                    // The drill-only steps of Blackrock Depths WP-G1 (and Scarlet Monastery WP-G1's chase, WP-G2's
                    // holdfacing, Ragefire Chasm WP-G1's blink and cast, Zul'Farrak WP-G1's afflict, partner, stalk
                    // and floes, Gnomeregan WP-G1's lights, movecost and saturated, Dire Maul G1-N's controls,
                    // Razorfen Kraul G1's clone, Sunken Temple BM-ST1's knock, Molten Core BM-MC1's flight): readable
                    // by the runner, never a damage step.
                    std::string const line = Drill::StripPlanKeys(step.line);
                    CHECK(p.shape == "walk" ? Drill::ParseWalk(line).has_value()
                        : p.shape == "leash" ? Drill::ParseLeash(line).has_value()
                        : p.shape == "chase" ? Drill::ParseChase(line).has_value()
                        : p.shape == "blink" ? Drill::ParseBlink(line).has_value()
                        : p.shape == "cast" ? Drill::ParseCast(line).has_value()
                        : p.shape == "afflict" ? Drill::ParseAfflict(line).has_value()
                        : p.shape == "partner" ? Drill::ParsePartner(line).has_value()
                        : p.shape == "stalk" ? Drill::ParseStalk(line).has_value()
                        : p.shape == "floes" ? Drill::ParseFloes(line).has_value()
                        : p.shape == "lights" ? Drill::ParseLights(line).has_value()
                        : p.shape == "movecost" ? Drill::ParseMoveCost(line).has_value()
                        : p.shape == "saturated" ? Drill::ParseSaturated(line).has_value()
                        : p.shape == "controls" ? Drill::ParseControls(line).has_value()
                        : p.shape == "dream" ? Drill::ParseDream(line).has_value()
                        : p.shape == "clone" ? Drill::ParseClone(line).has_value()
                        : p.shape == "knock" ? Drill::ParseKnock(line).has_value()
                        : p.shape == "flight" ? Drill::ParseFlight(line).has_value()
                        : Drill::ParseHoldFacing(line).has_value());
                    CHECK(!Drill::DamageStep(step.line) && !Drill::Value(step.line, "dmg"));
                    continue;
                }
                // Drill setup never hands out Weakened (STAGE-M4-R-REPORT M-2): no step names it as a selector.
                CHECK(std::string_view(step.line).find("205000") == std::string_view::npos);
                CHECK(p.shape != "weaken");
                // The selectors read Marked (drill), never the fenrus rider's Baited: its stacks would leak into the
                // eligibility within one program slice.
                // Wailing Caverns G1-A: a dream-only shape's aura= is the phase aura its `dream` step applies
                // (Drill::kWcDreamingAura), with its phasemask=.
                for (char const* key : { "aura", "self", "order" })
                    if (std::optional<std::string_view> v = Drill::Value(step.line, key))
                        if (p.shape != "bait")
                            CHECK(v->substr(0, 6) == "205009" || (std::string_view(key) == "aura"
                                && v->substr(0, 7) == "219440:" && Drill::Value(step.line, "phasemask")));
                CHECK(kTestShapes.count(p.shape) == 1);
                // Zul'Gurub G1: `quiet 0 <ms>` is the Shriek's 0 s window (the parser takes 0 for quiet only).
                CHECK(p.size > 0.f || (p.shape == "quiet" && p.size == 0.f));
                CHECK(p.ms >= 0.f);
                // Ledger tags name the mechanic.
                CHECK(Drill::Value(step.line, "tag").has_value());
                // dmg= comes from the drill; get-in kinds take none.
                CHECK(!Drill::Value(step.line, "dmg"));
                if (!Drill::DamageStep(step.line))
                    CHECK(!Drill::Value(step.line, "weak"));
            }
        }
        for (char const* name : { "smite", "cookie", "fenrus", "alexei", "soaks", "ras", "deadmines-followups",
            "sfk-hunt", "scholomance-shapes", "stratholme-followups", "stratholme-drops", "stratholme-jump",
            "blackrock-spire-followups", "rolling-fronts", "blackrock-depths-shapes", "blackrock-depths-shapes-2",
            "scarlet-monastery-shapes", "scarlet-monastery-shapes-2", "ragefire-chasm-shapes", "zul-farrak-shapes",
            "gnomeregan-shapes", "uldaman-shapes" })
            CHECK(Drill::Find(name) != nullptr);
        CHECK(Drill::Find("nope") == nullptr);
        CHECK(Drill::DamageShape("frontal") && Drill::DamageShape("bait") && !Drill::DamageShape("spot"));
    }

    // Deadmines SM2 (Sweeping Slash: Frontal cone 90 deg, 8 yd, 2 s cast), SM3 (Backswing: rear cone, 1.5 s after
    // SM2), SM12 (Harpoon Volley: Spread on every non-tank, 6 yd, 2.5 s cast).
    void TestSmite()
    {
        Drill::Def const& d = *Drill::Find("smite");
        CHECK(d.steps.size() == 3);
        Parsed const front = Parse(d.steps[0].line);
        Parsed const rear = Parse(d.steps[1].line);
        Parsed const volley = Parse(d.steps[2].line);
        CHECK(front.shape == "frontal" && front.size == 8.f && front.ms == 2000.f);
        CHECK(Key(front.line, "angle", 0.f) == 90.f && !Is(front.line, "rear", "1"));
        CHECK(rear.shape == "frontal" && rear.size == 8.f && Key(rear.line, "angle", 0.f) == 90.f);
        CHECK(Is(rear.line, "rear", "1"));
        // The backswing resolves 1.5 s after the slash.
        CHECK_NEAR(d.steps[1].atMs + rear.ms - (d.steps[0].atMs + front.ms), 1500.f, kEps);
        CHECK(volley.shape == "spread" && volley.size == 6.f && volley.ms == 2500.f);
        CHECK(Is(volley.line, "role", "nontank") && !Drill::Value(volley.line, "count"));
        // The volley never overlaps the cones: each is judged on its own.
        CHECK(d.steps[2].atMs + volley.ms > EndMs(d.steps[1]) + 1000.f);
    }

    // Deadmines CK4 (Chowder: cone 60 deg / 8 yd on the eater, 3 breaths 2 s apart, first 2 s after the feed), CK6
    // (Gut Bomb: RunOut 8 yd, 5 s after the feed), CK5 (Fish Stew: 3 puddles of 4 yd under the eater, 2 s apart, first
    // 2 s after the feed; here a RunOut 4 at each drop and the puddle where the eater stands then).
    void TestCookie()
    {
        Drill::Def const& d = *Drill::Find("cookie");
        Parsed const chowder = Parse(d.steps[0].line);
        CHECK(chowder.shape == "cone" && chowder.size == 8.f && Key(chowder.line, "angle", 0.f) == 60.f);
        CHECK(chowder.ms == 2000.f);
        CHECK(Is(chowder.line, "anchor", "member") && Is(chowder.line, "follow", "1"));
        CHECK(Is(chowder.line, "pick", "nontank"));
        float const tick = Key(chowder.line, "tick", 0.f);
        CHECK(tick == 2000.f);
        CHECK(Passes(Key(chowder.line, "persist", 0.f), tick) == 3);
        // Look-away cones stay at 180 degrees or less (§3.12).
        CHECK(Key(chowder.line, "angle", 0.f) <= 180.f);

        int bombs = 0;
        std::vector<float> drops;
        std::vector<float> puddles;
        for (Drill::Step const& s : d.steps)
        {
            Parsed const p = Parse(s.line);
            if (p.shape == "runout" && p.size == 8.f)
            {
                ++bombs;
                CHECK(p.ms == 5000.f && Is(p.line, "at", "member"));
            }
            if (p.shape == "runout" && p.size == 4.f)
            {
                drops.push_back(s.atMs + p.ms);
                CHECK(p.ms == 2000.f);
            }
            if (p.shape == "circle")
            {
                puddles.push_back(static_cast<float>(s.atMs));
                CHECK(p.size == 4.f && Is(p.line, "pick", "same") && Is(p.line, "at", "member"));
                CHECK(Key(p.line, "persist", 0.f) > 0.f);
            }
        }
        CHECK(bombs == 1);
        CHECK(drops.size() == 3 && puddles.size() == 3);
        for (std::size_t i = 0; i < drops.size() && i < puddles.size(); ++i)
        {
            // Each puddle lands where the eater stands as its RunOut resolves; drops 2 s apart.
            CHECK_NEAR(puddles[i], drops[i], kEps);
            if (i)
                CHECK_NEAR(drops[i] - drops[i - 1], 2000.f, kEps);
        }
        // The stew's first runout picks the eater; the rest follow it.
        for (Drill::Step const& s : d.steps)
            if (Parse(s.line).shape == "runout" && Parse(s.line).size == 4.f && s.atMs != 15000)
                CHECK(Is(s.line, "pick", "same"));
    }

    // Shadowfang FN6 (Shadow Leap: Bait, fewest rotation-debuff stacks, circle 6 yd on the landing, 2 s emote);
    // othersRange 10. The rotation reads Baited 205008, which the rider lands on everyone hit (baiter included), so
    // the pick rotates; weak=1 only reaches the others caught in the circle (the baiter's hit is the job).
    // Never Weakened as the rule's aura: the baiter never gains it, so the pick would never move.
    void TestFenrus()
    {
        Drill::Def const& d = *Drill::Find("fenrus");
        CHECK(d.ownerAtCreature);
        CHECK(d.steps.size() == 1);
        Parsed const p = Parse(d.steps[0].line);
        CHECK(p.shape == "bait" && p.size == 10.f && p.ms == 2000.f);
        CHECK(Is(p.line, "rule", "fewest") && Is(p.line, "aura", "205008"));
        CHECK(Key(p.line, "r", 0.f) == 6.f && Is(p.line, "weak", "1"));
        CHECK(Is(p.line, "rider", "205008"));
        CHECK(Key(p.line, "aura", 0.f) == static_cast<float>(Ids::SPELL_BAITED_DRILL));
        CHECK(Key(p.line, "rider", 0.f) == static_cast<float>(Ids::SPELL_BAITED_DRILL));
        CHECK(Key(p.line, "aura", 0.f) != static_cast<float>(Ids::SPELL_WEAKENED));
        CHECK(Ids::InSpellBlock(Ids::SPELL_BAITED_DRILL));
        CHECK(Ids::InSpellBlock(205000) && Ids::InSpellBlock(205099));
        CHECK(!Ids::InSpellBlock(204999) && !Ids::InSpellBlock(205100) && !Ids::InSpellBlock(0));
        // STAGE-M4-R-REPORT nit 2: rider= refuses Weakened and the resolve spells; M5 WP-K: and every other spell but
        // the two harmless drill auras (the M5 stand-ins deal damage, stun or buff enemies).
        CHECK(Ids::RiderAllowed(Ids::SPELL_BAITED_DRILL) && Ids::RiderAllowed(Ids::SPELL_MARKED_DRILL));
        for (std::uint32_t id = 204990; id <= 205110; ++id)
            CHECK(Ids::RiderAllowed(id) == (id == 205008 || id == 205009));
        for (std::uint32_t id = Ids::SPELL_M5_FIRST; id <= Ids::SPELL_M5_LAST; ++id)
            CHECK(Ids::InSpellBlock(id) && !Ids::RiderAllowed(id));
        CHECK(Ids::SPELL_M5_FIRST == 205010 && Ids::SPELL_M5_LAST == 205023);
        CHECK(Ids::NPC_DESCRIPTOR_DUMMY == 300403 && Ids::NPC_DRILL_PRISON == 300407);
        CHECK(Ids::IsTrainingDummy(300402) && Ids::IsTrainingDummy(300403) && !Ids::IsTrainingDummy(300404));
        CHECK(Ids::InCreatureBlock(300407) && !Ids::InCreatureBlock(300420) && !Ids::InCreatureBlock(300399));
        CHECK(Ids::SPELL_MARKED_DRILL != Ids::SPELL_BAITED_DRILL && Ids::InSpellBlock(Ids::SPELL_MARKED_DRILL));
    }

    // Scholomance AB2-AB8: each rule alone, then each heroic pair; never Assembly with Keep your distance or desks;
    // No running only with Out of bounds.
    void TestAlexei()
    {
        Drill::Def const& d = *Drill::Find("alexei");
        auto rule = [](std::string_view line) -> std::string
        {
            Parsed const p = Parse(line);
            if (p.shape == "holdstill")
                return "still";
            if (p.shape == "stack" && Drill::Value(line, "cluster"))
                return "assembly";
            if (p.shape == "stack" && Is(line, "shape", "line"))
                return "lineup";
            if (p.shape == "spread")
                return "distance";
            if (p.shape == "circle" && Drill::Value(line, "persist"))
                return "bounds";
            if (p.shape == "spot")
                return "desks";
            return "?";
        };
        std::set<std::string> singles;
        std::set<std::pair<std::string, std::string>> pairs;
        CHECK(d.cycleMs == 13 * Drill::kAlexeiSlotMs);
        for (std::uint32_t slot = 0; slot < 13; ++slot)
        {
            std::uint32_t const at = slot * Drill::kAlexeiSlotMs;
            std::vector<Drill::Step> const steps = StepsAt(d, at);
            CHECK(steps.size() == 1 || steps.size() == 2);
            // AB1: 3 s warning (normal, singles), 4 s (heroic pairs), then a 6 s window; at-close rules resolve at the
            // close; everything is over before the next slot.
            float const warn = steps.size() == 1 ? 3000.f : 4000.f;
            for (Drill::Step const& s : steps)
            {
                Parsed const p = Parse(s.line);
                std::string const r = rule(s.line);
                CHECK(r != "?");
                if (r == "still")
                {
                    CHECK(p.ms == warn && p.size == 6.f && Key(s.line, "tol", 0.f) == 1.f);      // AB2: 1 yd
                }
                else if (r == "bounds")
                {
                    CHECK(p.ms == warn && Key(s.line, "persist", 0.f) == 6000.f && Is(s.line, "at", "group"));
                }
                else
                {
                    CHECK(p.ms == warn + 6000.f);
                }
                CHECK(EndMs(s) <= static_cast<float>(at + Drill::kAlexeiSlotMs));
            }
            if (steps.size() == 1)
                CHECK(singles.insert(rule(steps[0].line)).second);
            else
            {
                std::string a = rule(steps[0].line);
                std::string b = rule(steps[1].line);
                if (b < a)
                    std::swap(a, b);
                CHECK(pairs.insert({ a, b }).second);
            }
        }
        CHECK(singles == (std::set<std::string>{ "still", "assembly", "distance", "bounds", "lineup", "desks" }));
        std::set<std::pair<std::string, std::string>> const allowed = { { "bounds", "still" },
            { "assembly", "bounds" }, { "bounds", "distance" }, { "bounds", "lineup" }, { "bounds", "desks" },
            { "assembly", "lineup" }, { "distance", "lineup" } };
        CHECK(pairs == allowed);
        CHECK(!pairs.count({ "assembly", "distance" }) && !pairs.count({ "assembly", "desks" }));

        // Sizes: Assembly 6 yd with two others (AB3), Keep your distance 8 (AB4), lane 4 yd (AB6), desks 3 yd (AB7).
        float boundsR = 0.f;
        float laneW = 0.f;
        float laneLen = 0.f;
        float deskR = 0.f;
        float deskRing = 0.f;
        float spread = 0.f;
        float laneShift = 0.f;
        for (Drill::Step const& s : d.steps)
        {
            Parsed const p = Parse(s.line);
            std::string const r = rule(s.line);
            if (r == "assembly")
                CHECK(p.size == 6.f && Key(s.line, "cluster", 0.f) == 2.f);
            if (r == "distance")
                spread = p.size;
            if (r == "bounds")
                boundsR = p.size;
            if (r == "lineup")
            {
                laneW = Key(s.line, "width", p.size);
                laneLen = Key(s.line, "length", 30.f);
                if (Drill::Value(s.line, "shift"))
                {
                    std::string_view const v = *Drill::Value(s.line, "shift");
                    laneShift = Drill::Number(v.substr(v.find(':') + 1)).value_or(0.f);
                    // Shifted only when paired with Out of bounds.
                    CHECK(StepsAt(d, s.atMs).size() == 2);
                }
            }
            if (r == "desks")
            {
                deskR = p.size;
                deskRing = Key(s.line, "ring", 10.f);
            }
        }
        CHECK(spread == 8.f && laneW == 4.f && deskR == 3.f);
        // §3.12: a get-in region never overlaps a damage Zone hot at the same time. Desks and the shifted lane stay a
        // margin clear of the Out of bounds circle (all centered on the group).
        CHECK(deskRing - deskR >= boundsR + 2.f * kMarginYd);
        CHECK(laneShift - laneW / 2.f >= boundsR + 2.f * kMarginYd);
        // Line up + Keep your distance: 5 bots in a row need 4 gaps of the spread plus margins.
        CHECK(laneLen - 2.f * kMarginYd >= 4.f * (spread + 2.f * kMarginYd));
        // Desks: one per member of a GM + 5 group, at least 8 yd apart (AB7).
        CHECK(Drill::RingSpacing(deskRing, 6) >= 8.f);
    }

    // Payday (Deadmines MJ1: 1 body, non-tank, circle 2 yd, 2.5 s flight); an ordered soak with a cap; the Barov
    // fortune (AB10: nobody takes it, 8-12 yd from the group); a lasting soak on the GM (Rattlegore RG2: 3 yd, 5 s).
    void TestSoaks()
    {
        Drill::Def const& d = *Drill::Find("soaks");
        std::vector<Drill::Step> soaks;
        std::vector<Drill::Step> markers;
        for (Drill::Step const& s : d.steps)
            (Parse(s.line).shape == "marker" ? markers : soaks).push_back(s);
        CHECK(soaks.size() == 4);
        Parsed const payday = Parse(soaks[0].line);
        CHECK(payday.shape == "soak" && payday.size == 2.f && payday.ms == 2500.f);
        CHECK(Key(payday.line, "need", 0.f) == 1.f && Is(payday.line, "role", "nontank"));
        // STAGE-M3-R-REPORT m-13: it lands near a non-tank (the eligible ones), never next to the tank alone.
        CHECK(Is(payday.line, "at", "member") && Is(payday.line, "pick", "nontank"));
        // §3.12: a 1-body soak lands within (warning - 0.5 s) x 7 yd of an eligible player.
        CHECK(Key(payday.line, "scatter", 0.f) <= (payday.ms / 1000.f - 0.5f) * 7.f);
        Parsed const ordered = Parse(soaks[1].line);
        CHECK(ordered.shape == "soak" && Key(ordered.line, "need", 0.f) == 1.f);
        CHECK(Is(ordered.line, "order", "205009:asc:cap=2"));
        // STAGE-M3-R-REPORT n-7: before it, two non-tanks get 2 and 1 stacks (the rule and the cap decide, not only
        // the guid), after Payday resolved; everyone is back to 0 once it resolved, before the next soak.
        CHECK(markers.size() == 3);
        CHECK(Parse(markers[0].line).size == 2.f && Is(markers[0].line, "pick", "nontank"));
        CHECK(Parse(markers[1].line).size == 1.f && Is(markers[1].line, "pick", "nontank"));
        CHECK(markers[0].atMs >= soaks[0].atMs + 2500 && markers[1].atMs <= soaks[1].atMs);
        CHECK(Parse(markers[2].line).size == 0.f);
        CHECK(markers[2].atMs >= soaks[1].atMs + 4000 && markers[2].atMs <= soaks[2].atMs);
        Parsed const fortune = Parse(soaks[2].line);
        CHECK(fortune.shape == "soak" && Key(fortune.line, "need", -1.f) == 0.f);
        std::string_view const shift = *Drill::Value(fortune.line, "shift");
        float const off = Drill::Number(shift.substr(shift.find(':') + 1)).value_or(0.f);
        CHECK(off >= 8.f && off <= 12.f);
        Parsed const lasting = Parse(soaks[3].line);
        CHECK(lasting.shape == "soak" && lasting.size == 3.f && Is(lasting.line, "anchor", "me"));
        CHECK(Key(lasting.line, "persist", 0.f) == 5000.f && Key(lasting.line, "need", 0.f) == 1.f);
    }

    // STAGE-M3-R-REPORT n-11: alexei runs one cycle by default (2.6 minutes), deadmines-followups two (its alternating
    // follow-up once each), stratholme-drops four (30 s cycles, 120 s), stratholme-jump six (20 s cycles, 120 s),
    // the others three (blackrock-spire-followups: 40 s cycles, 120 s, one wave 2 row a cycle); blackrock-depths-shapes
    // and blackrock-depths-shapes-2 two (60 s cycles: the walk or the beam, then the other rows),
    // and scarlet-monastery-shapes, scarlet-monastery-shapes-2 and ragefire-chasm-shapes three (60 s cycles, 180 s);
    // zul-farrak-shapes five (60 s cycles, 300 s: thirteen rows, one boss or two a cycle); gnomeregan-shapes six (60 s
    // cycles, 360 s: ten rows, one boss a cycle); uldaman-shapes nine (60 s cycles, 540 s: eleven rows, one boss a
    // cycle); world-bosses-shapes four (60 s cycles, 240 s, at 20 bots) and world-bosses-shapes-10 two (120 s);
    // stockade-shapes seven (60 s cycles, 420 s: rows 1-7, one boss a cycle); dire-maul-north-shapes eight (60 s
    // cycles, 480 s: rows 10-16, Da Court two); razorfen-kraul-shapes ten (60 s cycles, 600 s: rows 1-11, rows 10
    // and 11 share cycle 9); blackfathom-deeps-shapes ten (60 s cycles, 600 s: rows 2-11, one row a cycle);
    // razorfen-downs-shapes eight (60 s cycles, 480 s: rows 1-8, one row a cycle).
    void TestDefaultCycles()
    {
        for (Drill::Def const& d : Drill::All())
        {
            std::string_view const name = d.name;
            CHECK(d.defaultCycles == (name == "alexei" ? 1u
                : name == "deadmines-followups" || name == "sfk-hunt" || name == "blackrock-depths-shapes"
                    || name == "blackrock-depths-shapes-2" || name == "world-bosses-shapes-10" ? 2u
                : name == "stratholme-drops" || name == "world-bosses-shapes" || name == "zul-gurub-shapes"
                    || name == "zul-gurub-shapes-10" ? 4u : name == "stratholme-jump" ? 6u
                : name == "zul-farrak-shapes" ? 5u : name == "gnomeregan-shapes" ? 6u
                : name == "uldaman-shapes" || name == "maraudon-shapes" ? 9u
                : name == "stockade-shapes" || name == "sunken-temple-shapes" ? 7u
                : name == "dire-maul-east-shapes" || name == "dire-maul-west-shapes" ? 5u
                : name == "dire-maul-north-shapes" || name == "razorfen-downs-shapes" ? 8u
                : name == "wailing-caverns-shapes" || name == "razorfen-kraul-shapes"
                    || name == "blackfathom-deeps-shapes" ? 10u : 3u));
            CHECK(d.defaultCycles * d.cycleMs <= (name == "zul-farrak-shapes" ? 300000u
                : name == "world-bosses-shapes" || name == "zul-gurub-shapes" || name == "zul-gurub-shapes-10"
                    ? 240000u
                : name == "gnomeregan-shapes" ? 360000u
                : name == "uldaman-shapes" || name == "maraudon-shapes" ? 540000u
                : name == "stockade-shapes" || name == "sunken-temple-shapes" ? 420000u
                : name == "dire-maul-east-shapes" || name == "dire-maul-west-shapes" ? 300000u
                : name == "dire-maul-north-shapes" || name == "razorfen-downs-shapes" ? 480000u
                : name == "wailing-caverns-shapes" || name == "razorfen-kraul-shapes"
                    || name == "blackfathom-deeps-shapes" ? 600000u
                : 180000u));
        }
    }

    // Scholomance RF1/RF2/RF5: the runners (Marked (drill) >= 3, self-keyed RunOut 8) and the stackers (0-2 stacks,
    // Stack 8 on Ras) split every player; a second runner appears during the warning; everyone thaws after the resolve.
    void TestRas()
    {
        Drill::Def const& d = *Drill::Find("ras");
        float resolve = 0.f;
        float stackMax = -1.f;
        float runMin = -1.f;
        std::vector<std::uint32_t> chills;
        std::uint32_t thaw = 0;
        for (Drill::Step const& s : d.steps)
        {
            Parsed const p = Parse(s.line);
            if (p.shape == "stack")
            {
                CHECK(p.size == 8.f && Is(s.line, "anchor", "target"));
                std::string_view const band = *Drill::Value(s.line, "aura");
                CHECK(band.substr(0, 7) == "205009:");
                stackMax = Drill::Number(band.substr(band.rfind(':') + 1)).value_or(-1.f);
                resolve = s.atMs + p.ms;
            }
            if (p.shape == "runout")
            {
                CHECK(p.size == 8.f);
                std::string_view const self = *Drill::Value(s.line, "self");
                CHECK(self.substr(0, 7) == "205009:");
                runMin = Drill::Number(self.substr(7)).value_or(-1.f);
                CHECK_NEAR(s.atMs + p.ms, resolve, kEps);
            }
            if (p.shape == "marker" && p.size > 0.f)
            {
                chills.push_back(s.atMs);
                CHECK(p.size == runMin || runMin < 0.f);
                CHECK(Is(s.line, "pick", "nontank"));
            }
            if (p.shape == "marker" && p.size == 0.f)
                thaw = s.atMs;
        }
        CHECK(stackMax + 1.f == runMin);        // every player is a stacker or a runner, never both
        CHECK(chills.size() == 2);
        CHECK(chills.size() == 2 && chills[0] == 0 && chills[1] > 0 && chills[1] < resolve);
        CHECK(thaw > resolve && thaw < d.cycleMs);
    }

    // ---- Deadmines Pilot gap 8 (deadmines-pilot.HANDOFF §3.9) ------------------------------------------------------

    // A signed decimal (offset=-30); Drill::Number reads no sign.
    float Signed(std::string_view v)
    {
        bool const neg = !v.empty() && v.front() == '-';
        float const n = Drill::Number(neg ? v.substr(1) : v).value_or(-999.f);
        return neg ? -n : n;
    }

    // after=resolve / after=with / cycle=: the step starts measured from the previous step of its cycle.
    void TestStepOffsetsGrammar()
    {
        Drill::Def const d = { "t", "", 30000, false, {
            { 1000, "circle 5 2000 tag=1" },                                // 1000
            { 0, "circle 5 1500 after=resolve tag=2" },                     // 1000 + 2000 = 3000
            { 500, "circle 5 1500 after=resolve tag=3" },                   // 3000 + 1500 + 500 = 5000
            { 0, "circle 5 1500 after=with tag=4" },                        // 5000 (with the previous)
            { 250, "circle 5 1500 after=with tag=5" },                      // 5250
            { 10000, "circle 5 2000 tag=6" },                               // 10000
            { 0, "circle 5 1500 after=resolve cycle=even tag=7" },          // 12000, even cycles
            { 0, "circle 5 1500 after=resolve cycle=odd tag=8" },           // 12000, odd cycles: step 6 is previous
            { 0, "circle 5 1500 after=resolve tag=9" },                     // 13500 either way
            { 20000, "marker 2 pick=nontank" },                             // 20000
            { 300, "circle 5 1500 after=resolve tag=10" },                  // a marker resolves at once: 20300
        } };
        for (std::uint32_t cycle = 0; cycle < 4; ++cycle)
        {
            std::vector<std::optional<std::uint32_t>> const at = Drill::StepOffsets(d, cycle);
            CHECK(at.size() == d.steps.size());
            if (at.size() != d.steps.size())
                return;
            CHECK(at[0] == 1000u && at[1] == 3000u && at[2] == 5000u && at[3] == 5000u && at[4] == 5250u);
            CHECK(at[5] == 10000u);
            bool const even = cycle % 2 == 0;
            CHECK(at[6].has_value() == even && at[7].has_value() == !even);
            CHECK((even ? at[6] : at[7]) == 12000u);
            CHECK(at[8] == 13500u);
            CHECK(at[9] == 20000u && at[10] == 20300u);
        }
        // An after= step with nothing before it in the cycle counts from the cycle start.
        Drill::Def const lone = { "u", "", 10000, false, {
            { 0, "circle 5 2000 cycle=odd tag=1" },
            { 700, "circle 5 1500 after=resolve tag=2" },
        } };
        CHECK(Drill::StepOffsets(lone, 0)[1] == 700u);
        CHECK(Drill::StepOffsets(lone, 1)[1] == 2700u);
        CHECK(!Drill::StepOffsets(lone, 0)[0].has_value() && Drill::StepOffsets(lone, 1)[0] == 0u);

        // The keys: readable values only; stripped before the `.mech test` parser, nothing else touched.
        CHECK(Drill::PlanKeysOk("circle 5 1500 after=resolve cycle=odd"));
        CHECK(Drill::PlanKeysOk("circle 5 1500 after=with cycle=even"));
        CHECK(Drill::PlanKeysOk("circle 5 1500"));
        CHECK(!Drill::PlanKeysOk("circle 5 1500 after=start"));
        CHECK(!Drill::PlanKeysOk("circle 5 1500 cycle=2"));
        CHECK(Drill::StripPlanKeys("circle 5 1500 after=resolve at=each cycle=odd weak=1 tag=12")
            == "circle 5 1500 at=each weak=1 tag=12");
        CHECK(Drill::StripPlanKeys("line 8 1500  at=last  pick=other") == "line 8 1500 at=last pick=other");
        CHECK(Drill::WarnMs("circle 5 1500 tag=1") == 1500u && Drill::WarnMs("marker 3") == 0u);
        CHECK(Drill::WarnMs("circle 5") == 0u);
        CHECK(Drill::RunsInCycle("circle 5 1 cycle=even", 2) && !Drill::RunsInCycle("circle 5 1 cycle=even", 3));
        CHECK(Drill::RunsInCycle("circle 5 1", 3) && Drill::RunsInCycle("circle 5 1 cycle=odd", 1));
        // cycle=<k>/<m> (WP-G2): cycles k, k + m, ...; m from 2 to kMaxCycleEvery, k below m, 1-2 digits each.
        for (char const* good : { "cycle=0/3", "cycle=2/3", "cycle=1/2", "cycle=11/12", "cycle=05/12" })
            CHECK(Drill::PlanKeysOk(std::string("circle 5 1500 ") + good));
        for (char const* bad : { "cycle=3/3", "cycle=0/1", "cycle=0/0", "cycle=0/13", "cycle=/3", "cycle=1/",
            "cycle=-1/3", "cycle=1.5/3", "cycle=1/3/4", "cycle=a/3", "cycle=100/200", "cycle=0/3x" })
            CHECK(!Drill::PlanKeysOk(std::string("circle 5 1500 ") + bad));
        for (std::uint32_t c = 0; c < 9; ++c)
        {
            CHECK(Drill::RunsInCycle("circle 5 1 cycle=0/3", c) == (c % 3 == 0));
            CHECK(Drill::RunsInCycle("circle 5 1 cycle=2/3", c) == (c % 3 == 2));
            CHECK(Drill::RunsInCycle("circle 5 1 cycle=1/2", c) == Drill::RunsInCycle("circle 5 1 cycle=odd", c));
            CHECK(Drill::RunsInCycle("circle 5 1 cycle=0/2", c) == Drill::RunsInCycle("circle 5 1 cycle=even", c));
        }
        CHECK(Drill::StripPlanKeys("circle 5 1500 cycle=2/3 tag=1") == "circle 5 1500 tag=1");
    }

    // pick=other, pick=nontank, pick=any and min= (Drill::PickPool).
    void TestPickPool()
    {
        using C = Drill::PickCandidate;
        // 0 the tank (victim), 1 picked first, 2 picked second (the last), 3 and 4 fresh; distances from the source.
        std::vector<C> const c = { { true, false, false, 20.f }, { false, true, false, 12.f },
            { false, true, true, 3.f }, { false, false, false, 5.f }, { false, false, false, 9.f } };
        CHECK(Drill::PickPool(c, Drill::PickRule::Any, 0.f) == (std::vector<std::size_t>{ 0, 1, 2, 3, 4 }));
        CHECK(Drill::PickPool(c, Drill::PickRule::NonTank, 0.f) == (std::vector<std::size_t>{ 1, 2, 3, 4 }));
        CHECK(Drill::PickPool(c, Drill::PickRule::Other, 0.f) == (std::vector<std::size_t>{ 3, 4 }));
        // min=: the fresh ones at least 8 yd away; none that far: the farthest fresh one.
        CHECK(Drill::PickPool(c, Drill::PickRule::Other, 8.f) == (std::vector<std::size_t>{ 4 }));
        CHECK(Drill::PickPool(c, Drill::PickRule::Other, 15.f) == (std::vector<std::size_t>{ 4 }));
        CHECK(Drill::PickPool(c, Drill::PickRule::NonTank, 8.f) == (std::vector<std::size_t>{ 1, 4 }));
        // Every non-tank in the chain: any non-tank but the previous pick; only the previous pick left: it.
        std::vector<C> const used = { { true, false, false, 1.f }, { false, true, false, 1.f },
            { false, true, true, 1.f } };
        CHECK(Drill::PickPool(used, Drill::PickRule::Other, 0.f) == (std::vector<std::size_t>{ 1 }));
        std::vector<C> const one = { { true, false, false, 1.f }, { false, true, true, 1.f } };
        CHECK(Drill::PickPool(one, Drill::PickRule::Other, 0.f) == (std::vector<std::size_t>{ 1 }));
        // Only the tank: nobody for a non-tank pick (the runner reports no member).
        std::vector<C> const tankOnly = { { true, false, false, 9.f } };
        CHECK(Drill::PickPool(tankOnly, Drill::PickRule::Other, 0.f).empty());
        CHECK(Drill::PickPool(tankOnly, Drill::PickRule::NonTank, 8.f).empty());
        CHECK(Drill::PickPool({}, Drill::PickRule::Any, 0.f).empty());
    }

    // fix=1 / reach=1 and at=last: a frozen line toward a spot, and its far end.
    void TestFixedLines()
    {
        Vec3 const src{ 10.f, 10.f, 2.f };
        Drill::FixedLine const reach = Drill::FixLine(src, { 10.f, 22.f, 2.f }, 8.f, true, 0.f);
        CHECK_NEAR(reach.facing, Geo::kPi / 2.f, kEps);
        CHECK_NEAR(reach.length, 12.f, kEps);
        Vec3 const end = Drill::LineEnd(reach.source, reach.facing, reach.length);
        CHECK_NEAR(end.x, 10.f, kEps);
        CHECK_NEAR(end.y, 22.f, kEps);
        // A target closer than `size`: the line still runs `size` (through it).
        CHECK_NEAR(Drill::FixLine(src, { 13.f, 10.f, 2.f }, 8.f, true, 0.f).length, 8.f, kEps);
        // fix=1 without reach: `size` long, aimed through the spot (SN3: 30 yd through a non-tank).
        Drill::FixedLine const through = Drill::FixLine(src, { 0.f, 10.f, 2.f }, 30.f, false, 0.f);
        CHECK_NEAR(std::fabs(through.facing), Geo::kPi, kEps);
        CHECK_NEAR(through.length, 30.f, kEps);
        // A target on the source keeps the given facing.
        CHECK_NEAR(Drill::FixLine(src, src, 8.f, true, 1.25f).facing, 1.25f, kEps);
        // The target stands inside the 3 yd line at its end, the excluded 4 yd at the source stay clear.
        Shape line = Shape::Line(reach.length, 3.f);
        line.excludeStart = 4.f;
        Geo::Pose const pose{ src.x, src.y, src.z, reach.facing };
        CHECK(Geo::Contains(line, pose, { 10.f, 21.5f, 2.f }));
        CHECK(!Geo::Contains(line, pose, { 10.f, 12.f, 2.f }));
    }

    // The dash chain on a 5-member group as the runner draws it: three dashes, each from the last one's end, to three
    // different non-tanks at least 8 yd from the dash's start (when someone is that far).
    void TestDashChain()
    {
        Drill::Def const& d = *Drill::Find("deadmines-followups");
        std::vector<Vec3> const members = { { 0.f, 3.f, 0.f }, { 15.f, 0.f, 0.f }, { -12.f, 4.f, 0.f },
            { 3.f, -14.f, 0.f }, { 6.f, 6.f, 0.f } };
        std::size_t const tank = 0;
        for (std::uint32_t seed = 1; seed <= 40; ++seed)
        {
            std::uint32_t rng = seed;
            auto draw = [&rng](std::size_t n)
            {
                rng = rng * 1103515245u + 12345u;
                return static_cast<std::size_t>((rng >> 16) % n);
            };
            std::vector<std::size_t> chain;
            std::optional<std::size_t> last;
            Vec3 source{ 0.f, 0.f, 0.f };   // the creature
            for (std::size_t k = 0; k < 3; ++k)
            {
                std::string_view const line = d.steps[k].line;
                Drill::PickRule const rule = Is(line, "pick", "other") ? Drill::PickRule::Other
                    : Drill::PickRule::NonTank;
                float const min = Key(line, "min", 0.f);
                std::vector<Drill::PickCandidate> c;
                for (std::size_t m = 0; m < members.size(); ++m)
                    c.push_back({ m == tank, std::find(chain.begin(), chain.end(), m) != chain.end(), last == m,
                        Geo::Dist2d(members[m].x, members[m].y, source.x, source.y) });
                std::vector<std::size_t> const pool = Drill::PickPool(c, rule, min);
                CHECK(!pool.empty());
                if (pool.empty())
                    return;
                std::size_t const pick = pool[draw(pool.size())];
                CHECK(pick != tank);
                CHECK(std::find(chain.begin(), chain.end(), pick) == chain.end());
                // Someone is 8 yd away from every start in this layout, so the pick is.
                CHECK(c[pick].dist >= 8.f);
                if (rule != Drill::PickRule::Other)
                    chain.clear();
                chain.push_back(pick);
                last = pick;
                Drill::FixedLine const dash = Drill::FixLine(source, members[pick], Parse(line).size,
                    Is(line, "reach", "1"), 0.f);
                Vec3 const end = Drill::LineEnd(dash.source, dash.facing, dash.length);
                CHECK_NEAR(end.x, members[pick].x, 1e-2);
                CHECK_NEAR(end.y, members[pick].y, 1e-2);
                source = end;               // at=last: the next dash starts here
            }
            CHECK(chain.size() == 3);
        }
    }

    // The drill table of §3.9: rows, shapes, timings (first shapes 2 s, follow-ups 1.5 s after the first resolves),
    // anchors, tags and the alternating SN2 / SN3 follow-up.
    void TestDeadminesFollowups()
    {
        Drill::Def const* found = Drill::Find("deadmines-followups");
        CHECK(found != nullptr);
        if (!found)
            return;
        Drill::Def const& d = *found;
        CHECK(d.cycleMs == 30000 && d.defaultCycles == 2 && !d.ownerAtCreature);
        CHECK(d.steps.size() == 13);
        if (d.steps.size() != 13)
            return;
        // Every damage step carries Weakened; the drill adds dmg= (flat 1 by default).
        for (Drill::Step const& s : d.steps)
            CHECK(Is(s.line, "weak", "1") && Drill::DamageShape(Parse(s.line).shape));

        struct Row
        {
            std::uint32_t at;
            std::vector<std::size_t> first;
            std::vector<std::size_t> followups;
        };
        std::vector<Row> const rows = { { 0, { 0 }, { 1, 2 } }, { 8000, { 3 }, { 4, 5 } }, { 14000, { 6 }, { 7 } },
            { 20000, { 8 }, { 9, 10 } }, { 25000, { 11 }, { 12 } } };
        std::set<std::uint32_t> firstTags;
        std::set<std::uint32_t> followTags;
        for (std::uint32_t cycle = 0; cycle < 2; ++cycle)
        {
            std::vector<std::optional<std::uint32_t>> const at = Drill::StepOffsets(d, cycle);
            for (std::size_t r = 0; r < rows.size(); ++r)
            {
                Row const& row = rows[r];
                std::size_t const f = row.first[0];
                CHECK(at[f] == row.at);
                CHECK(Parse(d.steps[f].line).ms == 2000.f);
                CHECK(!Drill::Value(d.steps[f].line, "after"));
                firstTags.insert(static_cast<std::uint32_t>(Key(d.steps[f].line, "tag", 0.f)));
                float rowEnd = static_cast<float>(*at[f]) + 2000.f;
                for (std::size_t i : row.followups)
                {
                    Parsed const p = Parse(d.steps[i].line);
                    CHECK(p.ms == 1500.f);
                    CHECK(Drill::Value(d.steps[i].line, "after").has_value());
                    std::uint32_t const tag = static_cast<std::uint32_t>(Key(d.steps[i].line, "tag", 0.f));
                    CHECK(Drill::FollowupTag(tag));
                    followTags.insert(tag);
                    if (at[i])
                        rowEnd = std::max(rowEnd, static_cast<float>(*at[i]) + p.ms);
                }
                // The next row starts after this one's last resolve, at least 1 s later.
                std::uint32_t const next = r + 1 < rows.size() ? rows[r + 1].at : d.cycleMs;
                CHECK(rowEnd + 1000.f <= static_cast<float>(next));
            }
            // Each follow-up resolves 1.5 s after the shape before it (the first, or the previous dash).
            auto resolve = [&](std::size_t i) { return static_cast<float>(*at[i]) + Parse(d.steps[i].line).ms; };
            CHECK_NEAR(resolve(1) - resolve(0), 1500.f, kEps);
            CHECK_NEAR(resolve(2) - resolve(1), 1500.f, kEps);
            CHECK_NEAR(resolve(4) - resolve(3), 1500.f, kEps);
            CHECK_NEAR(resolve(5) - resolve(3), 1500.f, kEps);       // both aftershocks together
            CHECK_NEAR(resolve(7) - resolve(6), 1500.f, kEps);
            std::size_t const sn = cycle % 2 == 0 ? 9 : 10;
            CHECK(at[9].has_value() == (cycle % 2 == 0) && at[10].has_value() == (cycle % 2 == 1));
            CHECK_NEAR(resolve(sn) - resolve(8), 1500.f, kEps);
            CHECK_NEAR(resolve(12) - resolve(11), 1500.f, kEps);
            // The second Cave In wave registers as the first lands: positions are taken then.
            CHECK(at[12] == 27000u);
        }
        // First-shape and follow-up tags never share a value (the sweep tells them apart).
        CHECK(firstTags == (std::set<std::uint32_t>{ 1, 4, 6, 8, 11 }));
        CHECK(followTags == (std::set<std::uint32_t>{ 2, 3, 5, 7, 9, 10, 12 }));
        for (std::uint32_t t : firstTags)
            CHECK(!Drill::FollowupTag(t));

        // SM4: 3 yd lines, 4 yd excluded at the start; first from the creature to a non-tank >= 8 yd, the follow-ups
        // from the last end to a non-tank the chain has not hit, ending at the target.
        for (std::size_t i = 0; i < 3; ++i)
        {
            std::string_view const l = d.steps[i].line;
            CHECK(Parse(l).shape == "line" && Key(l, "width", 0.f) == 3.f && Key(l, "exclude", 0.f) == 4.f);
            CHECK(Is(l, "to", "member") && Is(l, "reach", "1") && Key(l, "min", 0.f) == 8.f);
            CHECK(Is(l, "pick", i == 0 ? "nontank" : "other"));
            CHECK(i == 0 ? Is(l, "anchor", "target") : Is(l, "at", "last") && Is(l, "after", "resolve"));
        }
        // SM7 + SM8: a 4 x 25 frontal line, then two at +-30 degrees, both from the first's resolve.
        for (std::size_t i = 3; i < 6; ++i)
        {
            std::string_view const l = d.steps[i].line;
            CHECK(Parse(l).shape == "frontal" && Parse(l).size == 25.f && Is(l, "line", "1"));
            CHECK(Key(l, "width", 0.f) == 4.f);
        }
        CHECK(!Drill::Value(d.steps[3].line, "offset"));
        CHECK(Signed(*Drill::Value(d.steps[4].line, "offset")) == 30.f && Is(d.steps[4].line, "after", "resolve"));
        CHECK(Signed(*Drill::Value(d.steps[5].line, "offset")) == -30.f && Is(d.steps[5].line, "after", "with"));
        // SM10 + SM11: donut 5 / 14 on the creature, then circle 6 on it.
        CHECK(Parse(d.steps[6].line).shape == "donut" && Parse(d.steps[6].line).size == 14.f);
        CHECK(Key(d.steps[6].line, "inner", 0.f) == 5.f && Is(d.steps[6].line, "anchor", "target"));
        CHECK(Parse(d.steps[7].line).shape == "circle" && Parse(d.steps[7].line).size == 6.f);
        CHECK(Is(d.steps[7].line, "anchor", "target"));
        // The Haft Slam circle covers the donut's safe hole: in (within 5), then out (beyond 6).
        CHECK(Parse(d.steps[7].line).size > Key(d.steps[6].line, "inner", 0.f));
        // SN1, then SN2 (even cycles) or SN3 (odd cycles).
        CHECK(Parse(d.steps[8].line).shape == "circle" && Parse(d.steps[8].line).size == 8.f);
        CHECK(Is(d.steps[8].line, "anchor", "target"));
        CHECK(Parse(d.steps[9].line).shape == "frontal" && Parse(d.steps[9].line).size == 10.f);
        CHECK(Key(d.steps[9].line, "angle", 0.f) == 90.f && Is(d.steps[9].line, "cycle", "even"));
        std::string_view const runaway = d.steps[10].line;
        CHECK(Parse(runaway).shape == "line" && Parse(runaway).size == 30.f && Key(runaway, "width", 0.f) == 4.f);
        CHECK(Is(runaway, "to", "member") && Is(runaway, "pick", "nontank") && Is(runaway, "fix", "1"));
        CHECK(Is(runaway, "anchor", "target") && Key(runaway, "exclude", 0.f) == 4.f && Is(runaway, "cycle", "odd"));
        CHECK(!Drill::Value(runaway, "reach"));
        // RZ1 + RZ10: circle 5 under every member, twice.
        for (std::size_t i : { std::size_t(11), std::size_t(12) })
            CHECK(Parse(d.steps[i].line).shape == "circle" && Parse(d.steps[i].line).size == 5.f
                && Is(d.steps[i].line, "at", "each"));
        // The `.mech test` line the runner parses keeps every key but after= and cycle=.
        CHECK(Drill::StripPlanKeys(d.steps[10].line).find("cycle=") == std::string::npos);
        CHECK(Drill::StripPlanKeys(d.steps[10].line).find("fix=1") != std::string::npos);
    }

    void TestNumberParsing()
    {
        CHECK(Drill::Number("12").value_or(-1.f) == 12.f);
        CHECK_NEAR(Drill::Number("0.3").value_or(-1.f), 0.3f, 1e-6);
        CHECK(!Drill::Number("-1"));
        CHECK(!Drill::Number("1a"));
        CHECK(!Drill::Number(""));
        CHECK(Drill::Tokens("  a  b c ").size() == 3);
        CHECK(Drill::Value("soak 2 2500 need=1", "need").value_or("") == "1");
        CHECK(!Drill::Value("soak 2 2500 need=1", "ne"));
    }
}

namespace
{
    // M5: a program entry's first token picks a descriptor entry before a drill name, so no drill (and not the lane
    // set) may be named like one.
    void TestNoDrillShadowsADescriptorEntry()
    {
        for (Drill::Def const& d : Drill::All())
            CHECK(!Drill::DescriptorEntryKind(d.name));
        CHECK(!Drill::DescriptorEntryKind(Drill::Lanes().name));
        for (std::string_view name : { "barrage", "minefield", "uminefield", "none", "all" })
            CHECK(!Drill::DescriptorEntryKind(name));
        for (std::string_view name : { "wait", "cast", "add", "debuff", "buff", "swap", "hold", "describe" })
            CHECK(Drill::DescriptorEntryKind(name) && !Drill::Find(name));
    }

    // ---- Molten Core (build WP G0) ---------------------------------------------------------------------------------

    namespace Mc = Drill::MoltenCore;
    namespace CB = BossMechanics::ClearBehind;

    struct McRng
    {
        std::uint64_t state = 0x409ull;

        float Range(float lo, float hi)
        {
            state = state * 6364136223846793005ull + 1442695040888963407ull;
            return lo + (hi - lo) * static_cast<float>(state >> 40) / 16777216.f;
        }
    };

    struct OpenFloor : Solver::PathOracle
    {
        bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
        {
            out = { from, to };
            return true;
        }
    };

    struct McFlight
    {
        std::uint32_t cycle = 0;
        std::vector<CB::Circle> pools;
        Drill::FlightStep step;
    };

    // The six flights of one of the three drills, each with the pools that stand under it (the boss at the origin,
    // facing along +x: the runner's zoneset places them so).
    std::vector<McFlight> McFlights(Drill::Def const& d)
    {
        std::vector<McFlight> out;
        for (std::uint32_t cycle = 0; cycle < d.defaultCycles; ++cycle)
        {
            std::vector<std::optional<std::uint32_t>> const at = Drill::StepOffsets(d, cycle);
            struct Set
            {
                float from;
                float until;
                std::vector<CB::Circle> pools;
            };
            std::vector<Set> sets;
            for (std::size_t i = 0; i < d.steps.size(); ++i)
            {
                if (!at[i])
                    continue;
                Parsed const p = Parse(d.steps[i].line);
                std::string const line = Drill::StripPlanKeys(d.steps[i].line);
                float const start = static_cast<float>(*at[i]);
                if (p.shape == "zoneset")
                {
                    std::string_view const shift = *Drill::Value(line, "shift");
                    std::size_t const colon = shift.find(':');
                    float const x = Signed(shift.substr(0, colon));
                    float const y = Signed(shift.substr(colon + 1));
                    float const ring = Key(line, "ring", 0.f);
                    int const n = static_cast<int>(Key(line, "count", 0.f));
                    Set set{ start + p.ms, start + p.ms + Key(line, "life", 0.f), {} };
                    for (int k = 0; k < n; ++k)
                    {
                        float const a = Geo::kTwoPi * static_cast<float>(k) / static_cast<float>(n);
                        set.pools.push_back({ { x + std::cos(a) * ring, y + std::sin(a) * ring, 0.f }, p.size });
                    }
                    sets.push_back(set);
                    continue;
                }
                CHECK(p.shape == "flight");
                std::optional<Drill::FlightStep> const f = Drill::ParseFlight(line);
                CHECK(f.has_value());
                if (!f)
                    continue;
                McFlight one{ cycle, {}, *f };
                float const flies = start + static_cast<float>(f->ms);
                for (Set const& s : sets)
                {
                    // Down before the bots are told, up until the last of them has landed; or over long before.
                    bool const stands = s.from <= start && s.until >= flies + static_cast<float>(f->flyMs);
                    CHECK(stands || s.until <= start);
                    if (stands)
                        one.pools.insert(one.pools.end(), s.pools.begin(), s.pools.end());
                }
                out.push_back(one);
            }
        }
        return out;
    }

    // How many of `raids` raids of 20 (2 tanks and 6 melee, 12 at range) meet a pool in this flight, prepared by its
    // plan= on open floor: the rule as the brain solves it, one after another; the spots as Mechanic::ClearBehindSpots
    // hands them out.
    // `bursts`: the pools that burst in all (chain= included).
    std::uint32_t McMet(McFlight const& f, int raids, McRng& rng, std::uint32_t& bursts)
    {
        std::uint32_t met = 0;
        CB::Spec const spec = Drill::FlightSpec(f.step);
        CB::Spec exact = spec;
        exact.padYd = 0.f;
        exact.slackYd = 0.f;
        auto standing = [&f](Vec3 const& p, float pad)
        {
            return std::any_of(f.pools.begin(), f.pools.end(), [&](CB::Circle const& c)
            {
                return Geo::Dist2d(c.c.x, c.c.y, p.x, p.y) < c.r + pad;
            });
        };
        for (int k = 0; k < raids; ++k)
        {
            std::vector<Vec3> bots;
            while (bots.size() < 20)
            {
                float const a = rng.Range(0.f, Geo::kTwoPi);
                float const r = bots.size() < 8 ? rng.Range(4.f, 8.f) : rng.Range(18.f, 28.f);
                Vec3 const p{ std::cos(a) * r, std::sin(a) * r, 0.f };
                if (!standing(p, 0.75f))
                    bots.push_back(p);
            }
            std::vector<Vec3> taken;
            float const reach = std::min(20.f, 7.f * (static_cast<float>(f.step.ms) - 500.f) / 1000.f);
            for (std::size_t i = 0; i < bots.size(); ++i)
            {
                if (f.step.plan == Drill::FlightPlan::Rule)
                {
                    Solver::Input in;
                    in.bot = bots[i];
                    in.now = std::chrono::milliseconds(100000);
                    in.roleSolve = true;
                    for (std::size_t c = 0; c < f.pools.size(); ++c)
                    {
                        Solver::Hazard h;
                        h.id = static_cast<std::uint32_t>(c + 1);
                        h.shape = Shape::Circle(f.pools[c].r);
                        h.poses.push_back({ f.pools[c].c.x, f.pools[c].c.y, 0.f, 0.f });
                        h.marginYd = 0.75f;
                        h.timing = Solver::MakeInterval(in.now - std::chrono::milliseconds(1000), Solver::kForever);
                        in.hazards.push_back(h);
                    }
                    Solver::Throw t;
                    t.id = 900;
                    t.source = { 0.f, 0.f, 0.f };
                    t.landAt = in.now + std::chrono::milliseconds(f.step.ms);
                    t.spec = spec;
                    t.circles = f.pools;
                    in.throws.push_back(t);
                    in.role.present = true;
                    in.role.anchor = {};
                    in.role.minYd = i < 8 ? 0.f : 15.f;
                    in.role.maxYd = i < 8 ? 8.f : 30.f;
                    for (std::size_t j = 0; j < bots.size(); ++j)
                        if (j != i)
                            in.standing.push_back(bots[j]);
                    in.crowd = in.standing;
                    OpenFloor floor;
                    bots[i] = Solver::Solve(in, floor).target;
                }
                else if (f.step.plan == Drill::FlightPlan::Spots)
                {
                    std::optional<CB::Picked> const best = CB::Pick(spec, {}, bots[i], f.pools, {}, taken,
                        [&](Vec3 const& p)
                        {
                            CB::Probe probe;
                            probe.yards = spec.yards;
                            probe.ground = standing(p, 0.f) ? CB::Ground::None : CB::Ground::Floor;
                            return probe;
                        });
                    CHECK(best.has_value());
                    if (!best)
                        continue;
                    taken.push_back(best->spot);
                    // It gets as far as the warning lets it.
                    float const walk = Geo::Dist2d(best->spot.x, best->spot.y, bots[i].x, bots[i].y);
                    float const share = walk > reach ? reach / walk : 1.f;
                    bots[i] = { bots[i].x + (best->spot.x - bots[i].x) * share,
                        bots[i].y + (best->spot.y - bots[i].y) * share, 0.f };
                }
            }
            std::vector<std::size_t> crossed;
            for (Vec3 const& p : bots)
            {
                float yards = f.step.yd;
                if (f.step.breaks)
                    if (std::optional<float> const first = Drill::FirstMeetYd(f.pools, {}, p, yards))
                        yards = std::min(yards, *first + 0.1f);
                CB::Track const track = CB::TrackOf(exact, {}, p, yards);
                bool mine = false;
                for (std::size_t c = 0; c < f.pools.size(); ++c)
                    if (CB::SegmentDistance(track.a, track.b, f.pools[c].c) <= f.pools[c].r)
                    {
                        mine = true;
                        crossed.push_back(c);
                    }
                met += mine ? 1 : 0;
            }
            bursts += Drill::ChainBursts(f.pools, crossed, f.step.chainYd);
        }
        return met;
    }

    void TestMoltenCoreFlights()
    {
        constexpr int kRaids = 25;
        std::uint32_t const want[] = { 12, 24, 40, 24, 40, 12 };
        std::map<std::string, std::vector<float>> share;
        std::map<std::string, std::vector<float>> burst;       // pools a flight sets off
        std::vector<std::string> floors;
        for (char const* name : { "molten-core-flight-rule", "molten-core-flight-spots", "molten-core-flight-none" })
        {
            Drill::Def const* d = Drill::Find(name);
            CHECK(d != nullptr);
            if (!d)
                continue;
            std::vector<McFlight> const flights = McFlights(*d);
            CHECK(flights.size() == 6);
            McRng rng;
            std::string floor;
            for (std::size_t i = 0; i < flights.size() && i < 6; ++i)
            {
                McFlight const& f = flights[i];
                CHECK(f.pools.size() == want[i]);
                CHECK(f.step.yd == (i == 5 ? 20.f : i < 3 ? 21.f : 28.f));
                CHECK(f.step.breaks == (i < 3) && f.step.chainYd == (i == 3 || i == 4 ? 8.f : 0.f));
                bool const thrown = f.step.mode == CB::Flight::Throw;
                CHECK(thrown == (i == 5));
                std::uint32_t const base = f.step.plan == Drill::FlightPlan::Rule ? 0u
                    : f.step.plan == Drill::FlightPlan::Spots ? 1u : 2u;
                CHECK(f.step.tag == (thrown ? Mc::TAG_FLIGHT_THROW_RULE : Mc::TAG_FLIGHT_RUN_RULE) + base);
                for (CB::Circle const& c : f.pools)
                {
                    CHECK(Geo::Dist2d(c.c.x, c.c.y, 0.f, 0.f) > c.r + 4.f);     // his melee ring is free floor
                    floor += std::to_string(c.c.x) + " " + std::to_string(c.c.y) + ";";
                }
                std::uint32_t bursts = 0;
                share[name].push_back(static_cast<float>(McMet(f, kRaids, rng, bursts)) / (20.f * kRaids));
                burst[name].push_back(static_cast<float>(bursts) / kRaids);
            }
            floors.push_back(floor);
            std::printf("%s:", name);
            for (float const v : share[name])
                std::printf(" %.3f", v);
            std::printf(" of 20 met a pool; bursts");
            for (float const v : burst[name])
                std::printf(" %.1f", v);
            std::printf("\n");
        }
        CHECK(floors.size() == 3 && floors[0] == floors[1] && floors[1] == floors[2]);
        // What G0-RUN-PLAN's bars are read from: both plans are clean over 12 and 24 pools and in the throws, neither
        // is over 40; unprepared, a third of the raid or more meets a pool in every run.
        for (std::size_t i = 0; i < 6; ++i)
        {
            bool const forty = i == 2 || i == 4;
            CHECK(share["molten-core-flight-rule"].at(i) <= (forty ? 0.15f : 0.01f));
            CHECK(share["molten-core-flight-spots"].at(i) <= (forty ? 0.22f : 0.01f));
            CHECK(share["molten-core-flight-none"].at(i) >= (i == 5 ? 0.10f : 0.33f));
        }
    }

    // The tags stay in their slices (rows 2, 11 and 12 have no Def that names them) and the arrays name them all.
    void TestMoltenCoreTags()
    {
        std::set<std::uint32_t> tags;
        auto add = [&tags](auto const& array)
        {
            for (std::uint32_t const t : array)
                CHECK(tags.insert(t).second);
        };
        add(Drill::kMcoreRuleBarTags);
        add(Drill::kMcoreSpotsBarTags);
        add(Drill::kMcoreNoneReportedTags);         // the pools' own ticks with it, as the other two report them
        add(Drill::kMcoreKiteAGroupTags);
        add(Drill::kMcoreKiteBGroupTags);
        add(Drill::kMcoreKiteReportedTags);
        add(Drill::kMcorePackBarTags);
        add(Drill::kMcorePackGroupTags);
        add(Drill::kMcorePullsGroupTags);
        add(Drill::kMcoreBrandBarTags);
        add(Drill::kMcoreBrandGroupTags);
        add(Drill::kMcoreBrandReportedTags);
        add(Drill::kMcoreShazBarTags);
        add(Drill::kMcoreShazReportedTags);
        add(Drill::kMcoreShazGroupTags);
        add(Drill::kMcoreGedBarTags);
        add(Drill::kMcoreGedReportedTags);
        add(Drill::kMcoreGedGroupTags);
        add(Drill::kMcoreRagBarTags);
        add(Drill::kMcoreRagReportedTags);
        add(Drill::kMcoreRagGroupTags);
        add(Drill::kMcoreGolBarTags);
        add(Drill::kMcoreGolReportedTags);
        add(Drill::kMcoreGolGroupTags);
        add(Drill::kMcoreMajReportedTags);
        add(Drill::kMcoreMajGroupTags);
        add(Drill::kMcoreGehBarTags);
        add(Drill::kMcoreGehReportedTags);
        add(Drill::kMcoreGehGroupTags);
        std::set<std::uint32_t> want{ Mc::TAG_FLIGHT_POOL, Mc::TAG_FLIGHT_RUN_RULE, Mc::TAG_FLIGHT_RUN_SPOTS,
            Mc::TAG_FLIGHT_RUN_NONE, Mc::TAG_FLIGHT_THROW_RULE, Mc::TAG_FLIGHT_THROW_SPOTS,
            Mc::TAG_FLIGHT_THROW_NONE };
        for (std::uint32_t t = 1600; t <= Mc::TAG_PULL_RESET; ++t)      // the kit's eleven, rows 11 and 12, the pulls
            want.insert(t);
        for (std::uint32_t t = Mc::TAG_KITE_FLEE; t <= Mc::TAG_KITE_B_WINDOW; ++t)
            want.insert(t);
        // Rows 3 to 10: the bosses' own tags the drivers post, and the drills' verdicts.
        for (std::uint32_t const t : { 1650, 1651, 1652, 1680, 1681, 1682, 1683, 1695, 1696, 1697, 1698, 1704, 1726,
            1728, 1729, 1730, 1740, 1747, 1748, 1749, 1757, 1759, 1762, 1764 })
            want.insert(t);
        for (std::uint32_t const t : { Mc::TAG_GEH_BURNED, Mc::TAG_GEH_UNCURED, Mc::TAG_GEH_BLIND, Mc::TAG_SHAZ_LEFT,
            Mc::TAG_SHAZ_TANKS, Mc::TAG_SHAZ_BLIND, Mc::TAG_GED_BLAST_TWO, Mc::TAG_GED_BLAST_FOUR,
            Mc::TAG_GED_WRONG_JUMP, Mc::TAG_GED_BLIND, Mc::TAG_GOL_CROSSED, Mc::TAG_GOL_BITTEN, Mc::TAG_GOL_ADRIFT,
            Mc::TAG_GOL_BLIND, Mc::TAG_MAJ_RETURNED, Mc::TAG_MAJ_ADRIFT, Mc::TAG_MAJ_CARRIED_LATE, Mc::TAG_MAJ_BLIND,
            Mc::TAG_RAG_THROWN_BAD, Mc::TAG_RAG_SON_ARRIVED, Mc::TAG_RAG_AIM_MISSED, Mc::TAG_RAG_BLIND })
            CHECK(want.insert(t).second);
        CHECK(tags == want);
        for (std::uint32_t const t : tags)
            CHECK((t >= 1600 && t <= 1619) || (t >= 1635 && t <= 1649) || (t >= 1650 && t <= 1662)
                || (t >= 1665 && t <= 1692) || (t >= 1695 && t <= 1708) || (t >= 1725 && t <= 1734)
                || (t >= 1740 && t <= 1753) || (t >= 1755 && t <= 1769) || (t >= 1776 && t <= 1779));
    }

    void TestMoltenCorePrograms()
    {
        struct Row
        {
            char const* name;
            std::uint32_t driver;
            std::uint32_t seconds;
            bool mode;
        };
        for (Row const& r : { Row{ "molten-core-kite-a", Mc::NPC_DRIVER_KITE, Mc::kKiteSeconds, false },
            Row{ "molten-core-kite-b", Mc::NPC_DRIVER_KITE, Mc::kKiteSeconds, true },
            Row{ "molten-core-pack", Mc::NPC_DRIVER_PACK, Mc::kPackSeconds, false },
            Row{ "molten-core-pulls", Mc::NPC_DRIVER_PULLS, Mc::kPullSeconds, false },
            Row{ "molten-core-brands", Mc::NPC_DRIVER_BRANDS, Mc::kBrandSeconds, false },
            Row{ "molten-core-brands-uncured", Mc::NPC_DRIVER_BRANDS, Mc::kBrandSeconds, true },
            Row{ "molten-core-shazzrah", Mc::NPC_DRIVER_SHAZZRAH, Mc::kShazSeconds, false },
            Row{ "molten-core-geddon", Mc::NPC_DRIVER_GEDDON, Mc::kGedSeconds, false },
            Row{ "molten-core-ragnaros", Mc::NPC_DRIVER_RAGNAROS, Mc::kRagSeconds, false },
            Row{ "molten-core-golemagg", Mc::NPC_DRIVER_GOLEMAGG, Mc::kGolSeconds, false },
            Row{ "molten-core-majordomo", Mc::NPC_DRIVER_MAJORDOMO, Mc::kMajSeconds, false },
            Row{ "molten-core-gehennas", Mc::NPC_DRIVER_GEHENNAS, Mc::kGehSeconds, false } })
        {
            Drill::ProgramDef const* def = Drill::FindProgramDrill(r.name);
            CHECK(def && !def->listed);
            std::string err;
            std::optional<Drill::Program> const p = Drill::ParseProgram(r.name, err);
            CHECK(p.has_value());
            if (!p)
            {
                std::printf("  %s: %s\n", r.name, err.c_str());
                continue;
            }
            CHECK(p->loopMs == r.seconds * 1000 + Drill::kProgramGapMs);
            CHECK(!p->entries.empty());
            Drill::ProgramEntry const& add = p->entries.front();
            CHECK(add.kind == Drill::EntryKind::Add && add.unitEntry == r.driver && add.count == 1);
            CHECK(add.auraId == (r.mode ? Mc::kDriverModeAura : 0));
            CHECK(Drill::EntryTtlMs(*p, add) == r.seconds * 1000);
        }
        // Everything a driver starts is over before its program is.
        CHECK(Mc::kKiteFirstMs + (Mc::kKiteCalls - 1) * Mc::kKitePeriodMs + Mc::kKiteKillMs + 5000
            < Mc::kKiteSeconds * 1000);
        CHECK(Mc::kKiteKillMs + 5000 < Mc::kKitePeriodMs);
        CHECK(Mc::kPackDeathsMs[1] + 2 * Mc::kPackWarnedEveryMs < Mc::kPackEndMs
            && Mc::kPackEndMs < Mc::kPackSeconds * 1000);
        for (std::uint32_t tag = 1600; tag <= 1610; ++tag)
        {
            std::uint32_t const brand = Mc::BrandOfTag(tag);
            CHECK(brand < Mc::kBrands && brand != 1 && Mc::BrandLimitMs(tag) > 0);
            std::uint32_t const fired = Mc::kBrandFirstMs + brand * Mc::kBrandPeriodMs;
            CHECK(!Mc::BrandOutlived(tag, fired, fired + Mc::BrandLimitMs(tag)));
            CHECK(Mc::BrandOutlived(tag, fired, fired + Mc::BrandLimitMs(tag) + Mc::kBrandGraceMs + 1));
            CHECK(fired + Mc::BrandLimitMs(tag) + Mc::kBrandGraceMs < Mc::kBrandSeconds * 1000);
        }
        CHECK(Mc::BrandOfTag(1611) == Mc::kBrands && Mc::BrandLimitMs(1611) == 0);
        // The judge speaks once a call, and a touch leaves the window unsaid.
        Mc::KiteJudge j;
        CHECK(!j.Fence(40.f) && j.Fence(40.1f) && !j.Fence(50.f));
        CHECK(!j.Touched(5.1f, false) && !j.Touched(4.f, true) && j.Touched(5.f, false) && !j.Touched(4.f, false));
        CHECK(!j.Window(30.f));
        Mc::KiteJudge k;
        CHECK(!k.Window(5.f) && !k.Window(15.f) && k.Window(15.1f) && !k.Window(16.f));
    }

    // Rows 3 to 10: the picks, the room, the counts and the clocks that the drivers go by.
    void TestMoltenCoreRolls()
    {
        std::vector<int> all;
        for (int i = 0; i < 20; ++i)
            all.push_back(i);
        std::set<std::vector<int>> picks;
        for (std::uint32_t run = 0; run < 9; ++run)
        {
            Mc::Rolls a(run);
            Mc::Rolls again(run);
            std::vector<int> const one = a.Take(all, 6);
            CHECK(one == again.Take(all, 6));                       // a run can be run again
            CHECK(one.size() == 6 && std::set<int>(one.begin(), one.end()).size() == 6);
            picks.insert(one);
            for (std::uint32_t other = 0; other < run; ++other)
            {
                float const apart = std::fabs(std::remainder(Mc::TurnOf(run) - Mc::TurnOf(other), 6.2831853f));
                CHECK(apart > 0.05f);
            }
        }
        CHECK(picks.size() == 9);                                   // and no two iterations are alike
        Mc::Rolls r(3);
        CHECK(r.Take(all, 40).size() == 20 && r.Take(std::vector<int>(), 2).empty() && r.Below(0) == 0);
        std::array<int, 4> seen{};
        for (int i = 0; i < 4000; ++i)
        {
            ++seen[r.Below(4)];
            float const u = r.Between(2.f, 5.f);
            CHECK(u >= 2.f && u < 5.f);
        }
        for (int const n : seen)
            CHECK(n > 850 && n < 1150);
    }

    void TestMoltenCoreRoom()
    {
        auto open = [](Flee::Vec2) { return true; };
        Mc::RoomGround const here = Mc::FindRoomGround({ 3.f, 4.f }, 38.f, open);
        CHECK(here.gaps == 0 && here.cells > 4400 && here.center.x == 3.f && here.center.y == 4.f);
        CHECK(Mc::RoomCounts(here));
        // The sim's hill: 10 yd east and up. The room goes to the other side of it.
        auto hill = [](Flee::Vec2 p) { return p.x < 25.f; };
        CHECK(!Mc::RoomCounts(Mc::CountRoomGaps({ 0.f, 0.f }, 38.f, hill)));
        Mc::RoomGround const moved = Mc::FindRoomGround({ 0.f, 0.f }, 38.f, hill);
        CHECK(moved.gaps == 0 && moved.center.x == -15.f && moved.center.y == 0.f);
        // Nowhere: it says so.
        CHECK(!Mc::RoomCounts(Mc::FindRoomGround({ 0.f, 0.f }, 38.f, [](Flee::Vec2) { return false; })));
        CHECK(!Mc::RoomCounts(Mc::RoomGround()));
    }

    void TestMoltenCoreTanks()
    {
        using View = std::vector<Mc::TankView>;
        // The sim's raid: the group's own order has the last one added first, so the main tank is the paladin (2), not
        // the warrior the stand-in hits (1).
        View const sim{ { 5 }, { 2, false, true }, { 4 }, { 1, false, true } };
        CHECK(Mc::MainTankOf(sim) == 2 && Mc::OtherTankOf(sim) == 1);
        // A flag wins, as in playerbots whatever the flagged one is.
        View const flagged{ { 5 }, { 2, false, true }, { 1, true, true } };
        CHECK(Mc::MainTankOf(flagged) == 1 && Mc::OtherTankOf(flagged) == 2);
        View const dead{ { 2, false, true, false }, { 1, false, true }, { 3, false, true } };
        CHECK(Mc::MainTankOf(dead) == 1 && Mc::OtherTankOf(dead) == 3);
        View const one{ { 5 }, { 2, false, true } };
        CHECK(Mc::MainTankOf(one) == 2 && !Mc::OtherTankOf(one));
        CHECK(!Mc::MainTankOf({}) && !Mc::OtherTankOf({}));
    }

    void TestMoltenCoreRagnaros()
    {
        // A throw is bad in the lava, on a trap or in a band of its Wrath.
        CHECK(!Mc::RagThrowBad(true, false, false) && Mc::RagThrowBad(false, false, false));
        CHECK(Mc::RagThrowBad(true, true, false) && Mc::RagThrowBad(true, false, true));
        // Whom the two bands caught was not caught by his throw; a single band's burn counts, the control's too.
        CHECK(Mc::RagBurnCounts(Mc::RagBand::Near, true) && Mc::RagBurnCounts(Mc::RagBand::Middle, true));
        CHECK(!Mc::RagBurnCounts(Mc::RagBand::Both, true) && !Mc::RagBurnCounts(Mc::RagBand::Near, false));
        for (std::uint32_t n = 0; n < Mc::kRagWraths; ++n)
            CHECK(!Mc::RagUnprepared(n) || Mc::RagBurnCounts(Mc::RagBandOf(n), true));
        // Every way first, then little of his floor on a gap; the closer the better.
        CHECK(Mc::RagTurnScore(8, 78, 7800) == 9008 && Mc::RagTurnScore(8, 79, 7800) == 9007);
        CHECK(Mc::RagTurnScore(8, 5000, 7800) > Mc::RagTurnScore(7, 0, 7800));
        CHECK(!Mc::RagSceneWrong(6, 24) && Mc::RagSceneWrong(7, 24));
        // The four carriers of the one middle band alone never make the scene wrong.
        CHECK(!Mc::RagSceneWrong(4, 24));
        CHECK(Mc::RagAimFails(0, 6) && !Mc::RagAimFails(3, 7) && Mc::RagAimFails(4, 7) && Mc::RagAimFails(7, 7));
        CHECK(!Mc::LastRun(0, 3) && !Mc::LastRun(1, 3) && Mc::LastRun(2, 3) && Mc::LastRun(0, 0));
        // The first full turn from where it starts, round the end; else the best.
        CHECK(Mc::BestTurn(8, 6, 4, [](std::uint32_t t) { return t == 1 || t == 5 ? 4u : 0u; }) == 1);
        CHECK(Mc::BestTurn(8, 6, 4, [](std::uint32_t t) { return t == 3 ? 3u : 1u; }) == 3);
        CHECK(Mc::BestTurn(8, 11, 4, [](std::uint32_t) { return 0u; }) == 3);
        CHECK(Mc::RagWayHolds(111.f, 100.f) && !Mc::RagWayHolds(112.f, 100.f));
        // Aimed at the earliest 6 s after a Wrath and five times at most, a plain one after 11 s.
        CHECK(Mc::RagTryNow(5900, 0) == Mc::RagTry::Wait && Mc::RagTryNow(6000, 0) == Mc::RagTry::Aimed);
        CHECK(Mc::RagTryNow(10900, 5) == Mc::RagTry::Wait && Mc::RagTryNow(11000, 5) == Mc::RagTry::Plain);
        CHECK(Mc::RagTryNow(11000, 0) == Mc::RagTry::Plain);
    }

    void TestMoltenCoreCounts()
    {
        auto tally = [](std::uint32_t failed, std::uint32_t events)
        {
            Mc::Tally t;
            for (std::uint32_t i = 0; i < events; ++i)
                t.Count(i < failed);
            return t;
        };
        CHECK(tally(1, 4).Share() == 0.25f && Mc::Tally().Share() == 0.f);
        CHECK(Mc::Blind(tally(0, 6), Mc::Tally()));                 // no control ran
        CHECK(Mc::Blind(tally(0, 6), tally(0, 2)));                 // the control never fails: the rule sees nothing
        CHECK(!Mc::Blind(tally(0, 6), tally(1, 2)));
        CHECK(!Mc::Blind(tally(1, 10), tally(4, 10)));
        CHECK(Mc::Blind(tally(3, 10), tally(4, 10)));
        CHECK(!Mc::Blind(tally(9, 10), tally(9, 10)));              // both fail: a finding, not a blind drill
        CHECK(!Mc::TooMuchWrong(10, 100) && Mc::TooMuchWrong(11, 100) && !Mc::TooMuchWrong(0, 0));
    }

    void TestMoltenCoreSchedules()
    {
        // Everything is over 3 s before its program is, when the driver writes its end line.
        auto end = [](std::uint32_t seconds) { return (seconds - 3) * 1000; };
        for (std::uint32_t const s : { Mc::kShazSeconds, Mc::kGedSeconds, Mc::kGolSeconds, Mc::kMajSeconds,
            Mc::kGehSeconds })
            CHECK(s <= 265);
        CHECK(Mc::kShazFirstMs + Mc::kShazCasts * 30000 <= end(Mc::kShazSeconds) + 3000);
        CHECK(Mc::kGolFirstMs + (Mc::kGolHunts - 1) * Mc::kGolEveryMs + Mc::kGolMoltenMs < end(Mc::kGolSeconds));
        // A round in its order: the hunt's 10.5 s, the draw, the Crusted from 3 s before the ring's 2 s, the next one.
        CHECK(Mc::kGolDrawMs > 10500 && Mc::kGolDrawMs + Mc::kGolDrawLastsMs < Mc::kGolRoundOverMs);
        CHECK(Mc::kGolRoundOverMs < Mc::kGolCrustedMs && Mc::kGolCrustedMs + 3000 == Mc::kGolQuakeMs);
        CHECK(Mc::kGolMoltenMs > Mc::kGolQuakeMs + 2000 && Mc::kGolMoltenMs < Mc::kGolEveryMs);
        // The drawn dog comes from the hold (25 yd, 3 to either side) at 6.3 yd a second, aimed anew each 250 ms:
        // its chain is taut, warned for 2 s, then burns for a second at least and sweeps the floor all the while.
        CHECK(Mc::kGolDrawYd > 30.f && Mc::kGolDrawYd + 2.f < Mc::kGolRoomYd);
        for (float const start : { 22.f, 25.f, 28.f })
        {
            float x = start, y = 0.f, dx = 1.f, dy = 0.f, tautAt = -1.f, tautBearing = 0.f, litBearing = 0.f;
            float farthest = 0.f, least = 100.f;
            for (std::uint32_t ms = 0; ms < Mc::kGolDrawLastsMs; ms += 50)
            {
                float const yd = std::hypot(x, y);
                if (ms % 250 == 0)
                {
                    Mc::GolGoal const g = Mc::GolDrawGoal(yd);
                    float const b = std::atan2(y, x) + g.aside;
                    float const gx = std::cos(b) * g.yards - x, gy = std::sin(b) * g.yards - y;
                    dx = gx / std::hypot(gx, gy);
                    dy = gy / std::hypot(gx, gy);
                }
                if (tautAt < 0.f && yd > 30.f)
                {
                    tautAt = static_cast<float>(ms);
                    tautBearing = std::atan2(y, x);
                }
                if (tautAt >= 0.f)
                    least = std::min(least, yd);
                if (tautAt >= 0.f && static_cast<float>(ms) <= tautAt + 2000.f)
                    litBearing = std::atan2(y, x);
                farthest = std::max(farthest, yd);
                x += dx * 6.3f * 0.05f;
                y += dy * 6.3f * 0.05f;
            }
            CHECK(tautAt >= 0.f && tautAt + 2000.f + 1000.f <= static_cast<float>(Mc::kGolDrawLastsMs));
            CHECK(least > 27.f && farthest < Mc::kGolRoomYd);
            // 7 yd and more at its end while the bots are warned, and 5 more while it burns.
            CHECK((litBearing - tautBearing) * 30.f > 7.f && (std::atan2(y, x) - litBearing) * 30.f > 5.f);
        }
        CHECK(Mc::kMajFirstTradeMs + Mc::kMajTrades * 30000 <= end(Mc::kMajSeconds));
        CHECK(Mc::kMajThrowMs + 15000 <= 30000 && Mc::kMajGraceMs < Mc::kMajThrowMs);
        CHECK(Mc::kMajFirstTradeMs + (Mc::kMajTrades - 1) * 30000 + Mc::kMajThrowMs + Mc::kMajCoalMostMs
            < end(Mc::kMajSeconds));
        CHECK(Mc::kGehFirstMs + Mc::kGehFires * Mc::kGehEveryMs < end(Mc::kGehSeconds));
        std::uint32_t last = 0;
        for (Mc::GedPhase const& p : Mc::kGedPhases)
        {
            CHECK(p.fromMs > last && p.toMs > p.fromMs + 16000);
            last = p.toMs;
        }
        CHECK(last < end(Mc::kGedSeconds));
        CHECK(Mc::kGedPhases[0].planned && Mc::kGedPhases[1].planned && Mc::kGedPhases[1].bombs == 4);
        CHECK(!Mc::kGedPhases[std::size(Mc::kGedPhases) - 1].planned);
        CHECK(Mc::kRagWrathFirstMs + Mc::kRagWraths * Mc::kRagWrathEveryMs < Mc::kRagWaves[0].atMs);
        for (std::size_t i = 0; i + 1 < std::size(Mc::kRagWaves); ++i)
            CHECK(Mc::kRagWaves[i].atMs + Mc::kRagWaves[i].lastsMs < Mc::kRagWaves[i + 1].atMs);
        // The last wave is the heroic one: the fight's way, as long as the told ones.
        static_assert(std::size(Mc::kRagWaves) == 4);
        CHECK(Mc::kRagWaves[3].atMs + Mc::kRagWaves[3].lastsMs < Mc::kRagMeteorsMs);
        CHECK(Mc::kRagWaves[3].heroic && !Mc::kRagWaves[0].heroic && !Mc::kRagWaves[1].heroic
            && !Mc::kRagWaves[2].heroic && Mc::kRagWaves[3].lastsMs == Mc::kRagWaves[0].lastsMs);
        // Every run holds both ways to share the Sons out, with the same time, and the order changes.
        CHECK(Mc::kRagWaves[0].lastsMs == Mc::kRagWaves[2].lastsMs);
        // The longest way (110 yd): untold at 4 yd a second, told slowed by half, both with time left.
        CHECK(Mc::kRagWaves[1].lastsMs > 27500 && Mc::kRagWaves[0].lastsMs > 55000 + 10000);
        CHECK(Mc::kRagShippedPlan == Mc::SonPlan::Groups && Mc::SonPlanOf(0, 0) == Mc::SonPlan::Groups);
        for (std::uint32_t run = 0; run < 6; ++run)
        {
            CHECK(Mc::SonPlanOf(run, 1) == Mc::SonPlan::Untold);
            CHECK(Mc::SonPlanOf(run, 0) != Mc::SonPlan::Untold && Mc::SonPlanOf(run, 2) != Mc::SonPlan::Untold);
            CHECK(Mc::SonPlanOf(run, 0) != Mc::SonPlanOf(run, 2));
            CHECK(Mc::SonPlanOf(run, 0) != Mc::SonPlanOf(run + 1, 0));
            CHECK(Mc::SonPlanOf(run, 3) == Mc::kRagShippedPlan);
        }
        CHECK(Mc::kRagAimedFirstMs > Mc::kRagMeteorsMs && Mc::kRagMeteorsEndMs < end(Mc::kRagSeconds));

        // The pulls: one after another, and the split one is over before the Firelord's third beat.
        std::uint32_t over = 0;
        for (Mc::Pull const& p : Mc::kPulls)
        {
            CHECK(p.atMs >= over + 5000);
            over = p.atMs + p.lastsMs;
            if (p.kind == Mc::PullCase::Split)
                CHECK(p.lastsMs > 20000 + 5000 && p.lastsMs < 35000 && Mc::kPullOneSpawnMs < 20000);
        }
        CHECK(std::size(Mc::kPulls) == 5 && over < Mc::kPullSeconds * 1000 - 5000);

        // Each row holds its control and enough of the real thing.
        std::array<std::uint32_t, 3> hunts{};
        for (std::uint32_t n = 0; n < Mc::kGolHunts; ++n)
            ++hunts[static_cast<std::size_t>(Mc::HuntOf(n))];
        CHECK(hunts[0] == 4 && hunts[1] == 4 && hunts[2] == 2);
        // The dog (6.3 yd/s, 4 yd of reach, 10 s) needs under half its time for the still prey, a way round included,
        // and the boss's rule still finds one 10 yd and more from it. The preys it missed stood 30.3 and 38.7 yd off.
        CHECK((Mc::kGolStillPreyYd - 4.f) / 6.3f < 5.f && Mc::kGolStillPreyYd > 10.f);
        CHECK(Mc::GolStillReached(10.f) && Mc::GolStillReached(25.f) && !Mc::GolStillReached(30.3f));
        std::array<std::uint32_t, 3> fires{};
        for (std::uint32_t n = 0; n < Mc::kGehFires; ++n)
            ++fires[static_cast<std::size_t>(Mc::FireOf(n))];
        CHECK(fires[0] == 10 && fires[1] == 3 && fires[2] == 3);
        std::uint32_t late = 0;
        for (std::uint32_t n = 0; n < Mc::kShazCasts; ++n)
            late += Mc::ShazLate(n);
        CHECK(late == 2);
        std::uint32_t untold = 0;
        for (std::uint32_t n = 0; n < Mc::kMajTrades; ++n)
            untold += Mc::MajUntold(n);
        CHECK(untold == 2);
        std::uint32_t unprepared = 0;
        std::array<std::uint32_t, 3> bands{};
        for (std::uint32_t n = 0; n < Mc::kRagWraths; ++n)
        {
            unprepared += Mc::RagUnprepared(n);
            if (!Mc::RagUnprepared(n))
                ++bands[static_cast<std::size_t>(Mc::RagBandOf(n))];
        }
        // Six told Wraths a run, half of them with two bands, and the verdict of one is in before the next.
        CHECK(unprepared == 2 && bands[0] == 2 && bands[1] == 1 && bands[2] == 3);
        // Two bands' 7 s, the circles' 2 s after them.
        CHECK(7000 + 2000 + Mc::kRagVerdictMs < Mc::kRagWrathEveryMs);
        CHECK(Mc::kRagWrathFirstMs + (Mc::kRagWraths - 1) * Mc::kRagWrathEveryMs + 7000 + 2000 + Mc::kRagVerdictMs + 250
            < Mc::kRagFloorGoneMs && Mc::kRagFloorGoneMs + 1000 <= Mc::kRagWaves[0].atMs - 1000);
    }

    // Row 2 on open floor: the boss follows his tank as the driver moves him, the tank answers plan A's Flee or plan
    // B's Parks after a bot's delay, a marcher comes from the pack each call.
    enum class KitePlan { Flee, Park, Stand, Straight };

    struct KiteResult
    {
        std::uint32_t fence = 0;
        std::uint32_t touched = 0;
        std::uint32_t window = 0;
        float farthest = 0.f;
        float packNearest = 1e9f;   // his own nearest to the pack
        float nearest = 1e9f;       // the marcher's nearest before a kill
        float standing = 0.f;       // the share of the time he stands
        float atKill[Mc::kKiteCalls] = {};
    };

    KiteResult RunKite(KitePlan plan, float delayS, float bearing)
    {
        using BossMechanics::Flee::Dist;
        using BossMechanics::Flee::Vec2;
        constexpr float kTick = 0.25f;
        constexpr float kSpeed = 7.f;
        constexpr float kTrail = 4.f;           // he swings from this far
        KiteResult out;
        Vec2 const pack{ std::cos(bearing) * Mc::kKitePackYd, std::sin(bearing) * Mc::kKitePackYd };
        Vec2 boss;
        Vec2 tank{ -std::cos(bearing) * kTrail, -std::sin(bearing) * kTrail };
        auto step = [](Vec2& from, Vec2 to, float yards)
        {
            float const d = Dist(from, to);
            if (d <= yards || d < 1e-3f)
            {
                from = to;
                return d;
            }
            from.x += (to.x - from.x) / d * yards;
            from.y += (to.y - from.y) / d * yards;
            return yards;
        };
        std::uint32_t ticks = 0;
        std::uint32_t still = 0;
        for (std::uint32_t call = 0; call < Mc::kKiteCalls; ++call)
        {
            Mc::KiteJudge judge;
            Vec2 marcher = pack;
            bool walking = false;
            float told = 1e9f;                  // when the bot's order reached it
            float nextPark = 0.f;
            std::optional<Vec2> goal;
            std::optional<Vec2> ordered;
            bool dead = false;
            for (float t = 0.f; t < Mc::kKitePeriodMs / 1000.f; t += kTick)
            {
                if (!dead)
                    step(marcher, boss, Mc::KiteSpeed(call) * kTick);
                float const gap = Dist(marcher, boss);
                if (!dead && t >= Mc::kKiteKillMs / 1000.f)
                {
                    out.window += judge.Window(gap) ? 1 : 0;
                    out.atKill[call] = gap;
                    dead = true;
                    walking = false;
                    goal.reset();
                    ordered.reset();
                }
                if (!dead)
                {
                    out.touched += judge.Touched(gap, false) ? 1 : 0;
                    out.nearest = std::min(out.nearest, gap);
                    bool const was = walking;
                    walking = plan != KitePlan::Stand && Mc::KiteWalks(walking, gap, Mc::KiteSpeed(call),
                        Mc::KiteLeftS(call, static_cast<std::uint32_t>(t * 1000.f)));
                    if (walking && !was)
                    {
                        told = t + delayS;
                        nextPark = t;
                    }
                    if (!walking)
                        ordered.reset();
                    if (walking && plan == KitePlan::Park && t >= nextPark)
                    {
                        nextPark = t + Mc::kKiteParkMs / 1000.f;
                        ordered = Mc::ParkSpot(boss, tank, pack, marcher);
                        CHECK(ordered.has_value());
                        told = t + delayS;
                    }
                    if (walking && t >= told)
                    {
                        if (plan == KitePlan::Park && ordered)
                        {
                            // The tank stands past the spot so that he comes to it.
                            float const d = std::max(0.1f, Dist(boss, *ordered));
                            goal = Vec2{ ordered->x + (ordered->x - boss.x) / d * kTrail,
                                ordered->y + (ordered->y - boss.y) / d * kTrail };
                            ordered.reset();
                        }
                        else if (plan == KitePlan::Straight)
                        {
                            float const d = std::max(0.1f, Dist(marcher, tank));
                            goal = Vec2{ tank.x + (tank.x - marcher.x) / d * 10.f,
                                tank.y + (tank.y - marcher.y) / d * 10.f };
                        }
                        else if (plan == KitePlan::Flee)
                        {
                            BossMechanics::Flee::Spec const spec = Mc::KiteFlee();
                            BossMechanics::Flee::Facts facts;
                            facts.runner = tank;
                            facts.chasers.push_back({ marcher, Mc::KiteSpeed(call), false });
                            facts.toward.push_back(pack);
                            facts.current = goal;
                            goal = BossMechanics::Flee::Pick(spec, facts, [&pack](Vec2 p)
                            {
                                return Dist(p, pack) <= Mc::kKiteHoldYd;
                            }, nullptr).point;
                        }
                    }
                    if (!walking && plan != KitePlan::Park)
                        goal.reset();
                }
                if (goal && step(tank, *goal, kSpeed * kTick) < 0.01f)
                    goal.reset();
                float moved = 0.f;
                float const lead = Dist(boss, tank);
                if (lead > kTrail)
                    moved = step(boss, tank, std::min(lead - kTrail, kSpeed * kTick));
                ++ticks;
                still += moved < 0.01f ? 1 : 0;
                float const from = Dist(boss, pack);
                out.farthest = std::max(out.farthest, from);
                out.packNearest = std::min(out.packNearest, from);
                out.fence += judge.Fence(from) ? 1 : 0;
            }
        }
        out.standing = static_cast<float>(still) / static_cast<float>(ticks);
        return out;
    }

    void TestMoltenCoreKite()
    {
        auto print = [](char const* name, float delay, KiteResult const& r)
        {
            std::printf("kite %s, %.2f s late: fence %u, touched %u, window %u; %.1f to %.1f yd from the pack, "
                "nearest %.1f, standing %.0f%%, at the kills", name, delay, r.fence, r.touched, r.window, r.packNearest,
                r.farthest, r.nearest, r.standing * 100.f);
            for (float const g : r.atKill)
                std::printf(" %.1f", g);
            std::printf("\n");
        };
        std::uint32_t missed = 0;
        // The bots of the first drill were 1.5 to 1.8 s late.
        for (float const delay : { 0.25f, 0.5f, 0.75f, 1.f, 1.5f, 2.f, 2.5f, 3.f })
            for (float const bearing : { 0.f, 0.4f, 1.9f, 3.f })
            {
                KiteResult const a = RunKite(KitePlan::Flee, delay, bearing);
                KiteResult const b = RunKite(KitePlan::Park, delay, bearing);
                if (bearing == 0.f)
                {
                    print("A", delay, a);
                    print("B", delay, b);
                }
                // A is clean up to two seconds late (three with the 3.5 s lead, which ended too far from the pack: the
                // user's ruling of 2026-12-23 is 2.5 s, checked on the real Garr). B is no fallback: in steps of 2 s it
                // overshoots the window, and a bot 2 s late never gets to act on a spot before the next one.
                CHECK(a.fence + a.window == 0);
                if (delay <= 2.f)
                    CHECK(a.touched == 0);
                CHECK(a.packNearest >= Mc::kKiteFleeNearYd);
                if (delay >= 2.f)
                    CHECK(b.touched == Mc::kKiteCalls);
                missed += b.touched + b.window;
            }
        std::printf("kite B: %u of 192 calls missed\n", missed);
        CHECK(missed > 96);
        // Neither standing nor running straight off does it: the drill can fail.
        KiteResult const stand = RunKite(KitePlan::Stand, 0.f, 0.f);
        print("standing", 0.f, stand);
        CHECK(stand.touched == Mc::kKiteCalls);
        KiteResult const straight = RunKite(KitePlan::Straight, 0.5f, 0.f);
        print("straight", 0.5f, straight);
        CHECK(straight.fence > 0);
    }

    // The same six calls with a bot in the tank's place: the real Flee picker, solver and brain cycle, on a floor that
    // can have a hill on it (kite run 2, 2026-12-23: 19 of 36 calls touched). The glue (MechanicBotFlee.cpp) asks a
    // leg's end for hazards and line of sight, never for floor: `asksFloor` is the picker that does.
    struct HillFloor : Solver::PathOracle
    {
        float edge = 1e9f;                      // the hill begins this far east of (0, 0)

        bool On(float x) const { return x <= edge; }
        bool Find(Vec3 const& from, Vec3 const& to, std::vector<Vec3>& out) override
        {
            out = { from, to };                 // the floor is a half plane: every way on it is straight
            return On(to.x);
        }
        // NavOracle::Walkable: the nearest floor within a yard.
        bool Walkable(Vec3& p) override
        {
            if (p.x > edge + 1.f)
                return false;

            p.x = std::min(p.x, edge);
            return true;
        }
    };

    struct KiteBotResult
    {
        std::uint32_t touched = 0;
        std::uint32_t fence = 0;
        std::uint32_t fallbacks = 0;
        std::uint32_t frozen = 0;               // touched calls the tank stood still in for their last two seconds
    };

    KiteBotResult RunKiteBot(HillFloor& floor, BossMechanics::Flee::Vec2 packAt, float bossSide, bool asksFloor)
    {
        using Ms = std::chrono::milliseconds;
        KiteBotResult out;
        auto dist = [](Vec3 const& a, Vec3 const& b) { return std::hypot(a.x - b.x, a.y - b.y); };
        Vec3 const pack{ packAt.x, packAt.y, 0.f };
        Vec3 boss{ pack.x + std::cos(bossSide) * Mc::kKitePackYd, pack.y + std::sin(bossSide) * Mc::kKitePackYd, 0.f };
        Vec3 marcher = pack;
        float speed = 0.f;
        bool walking = false;
        Ms toldAt{ 0 };
        Ms legAt{ -1000 };
        Vec3 leg;

        BrainModel::World w;
        w.oracle = &floor;
        w.cfg.Live();
        w.cfg.chaseLanding = true;
        w.bots.resize(1);
        BrainModel::Bot& tank = w.bots[0];
        tank.pos = { boss.x + std::cos(bossSide) * 3.9f, boss.y + std::sin(bossSide) * 3.9f, 0.f };
        w.follow = [&](std::size_t, Vec3& to)
        {
            to = boss;
            return dist(tank.pos, boss) > 4.6f;
        };
        w.kinds = [&](std::size_t, Solver::Input& in, Ms now, std::vector<BrainModel::Task>& tasks)
        {
            in.role.present = true;
            in.role.anchor = boss;
            in.role.maxYd = 4.5f;
            if (!walking)
                return;

            Solver::Bounds bounds;
            bounds.areas.emplace_back();
            bounds.areas.back().center = pack;
            bounds.areas.back().radius = Mc::kKiteHoldYd;
            in.bounds.push_back(bounds);
            if (now - legAt >= Ms(250))
            {
                using BossMechanics::Flee::Vec2;
                BossMechanics::Flee::Facts facts;
                facts.runner = { in.bot.x, in.bot.y };
                facts.chasers.push_back({ { marcher.x, marcher.y }, speed, false });
                facts.toward.push_back(packAt);
                if (tank.mode == BrainModel::Mode::Escape && tank.moving)
                    facts.current = Vec2{ tank.plan.target.x, tank.plan.target.y };
                auto carries = [&floor](Vec2 p)
                {
                    Vec3 spot{ p.x, p.y, 0.f };
                    return floor.Walkable(spot);
                };
                auto inside = [&](Vec2 p)
                {
                    return DropSpot::InBounds(in.bounds, Vec3{ p.x, p.y, 0.f }) && (!asksFloor || carries(p));
                };
                auto ok = [&](Vec2 p)
                {
                    Ms const arrive = now + Ms(static_cast<std::int64_t>(
                        1000.f * BossMechanics::Flee::Dist(facts.runner, p) / 7.f));
                    return Solver::PointSafe(in, Vec3{ p.x, p.y, 0.f }, arrive, arrive + Ms(1000))
                        && (!asksFloor || carries(p));
                };
                BossMechanics::Flee::Spec const spec = Mc::KiteFlee();
                Vec2 const p = BossMechanics::Flee::Pick(spec, facts, inside, ok).point;
                leg = { p.x, p.y, 0.f };
                legAt = now;
            }
            Solver::Region region;
            region.id = 1;
            region.shape = Shape::Circle(Mc::KiteFlee().regionYd);
            region.poses.push_back({ leg.x, leg.y, 0.f, 0.f });
            region.marginYd = ViewRules::RegionMarginYd(region.shape, 0.75f);
            region.from = now;
            region.to = toldAt + Ms(Mc::kKitePeriodMs);
            in.regions.push_back(region);
            tasks.push_back({ 1, region.to, true });
        };

        std::uint32_t burstId = 10;
        for (std::uint32_t call = 0; call < Mc::kKiteCalls; ++call)
        {
            Ms const start(1000 + call * Mc::kKitePeriodMs);
            marcher = pack;
            speed = Mc::KiteSpeed(call);
            Mc::KiteJudge judge;
            bool over = false;
            std::uint32_t stillMs = 0;
            Vec3 stoodAt = tank.pos;
            for (std::uint32_t at = 0; at < Mc::kKitePeriodMs; at += 100)
            {
                Ms const now = start + Ms(at);
                if (float const d = dist(marcher, boss); !over && d > 0.f)
                {
                    float const step = std::min(d, speed * 0.1f) / d;
                    marcher.x += (boss.x - marcher.x) * step;
                    marcher.y += (boss.y - marcher.y) * step;
                }
                stillMs = dist(stoodAt, tank.pos) < 0.05f ? stillMs + 100 : 0;
                stoodAt = tank.pos;
                if (at % 300 == 0)
                {
                    // The driver: he follows his victim, then the order.
                    float const lead = dist(boss, tank.pos);
                    if (lead > 4.f)
                    {
                        float const step = std::min(lead - 4.f, 7.f * 0.3f) / lead;
                        boss.x += (tank.pos.x - boss.x) * step;
                        boss.y += (tank.pos.y - boss.y) * step;
                    }
                    if (!over)
                    {
                        float const gap = dist(marcher, boss);
                        bool const was = walking;
                        out.fence += judge.Fence(dist(boss, pack)) ? 1 : 0;
                        bool const touched = judge.Touched(gap, false);
                        out.touched += touched ? 1 : 0;
                        out.frozen += touched && stillMs >= 2000 ? 1 : 0;
                        over = touched || at >= Mc::kKiteKillMs;
                        walking = !over && Mc::KiteWalks(walking, gap, speed, Mc::KiteLeftS(call, at));
                        if (walking != was)
                        {
                            toldAt = now;
                            legAt = Ms(-1000);
                            ++w.revision;
                        }
                        if (over)
                        {
                            Solver::Hazard burst;
                            burst.id = ++burstId;
                            burst.shape = Shape::Circle(Mc::kKiteBurstYd);
                            burst.poses.push_back({ marcher.x, marcher.y, 0.f, 0.f });
                            burst.marginYd = 0.75f;
                            burst.timing.from = burst.timing.to = now + Ms(touched ? 5000 : 3000);
                            w.AddHazard(burst);
                        }
                    }
                }
                w.chaseTarget = boss;
                w.Step(now);
            }
        }
        out.fallbacks = w.Total().Fallbacks();
        return out;
    }

    void TestMoltenCoreKiteGround()
    {
        using BossMechanics::Flee::Vec2;
        constexpr int kSides = 12;
        auto sweep = [](char const* name, HillFloor& floor, Vec2 pack, bool asksFloor)
        {
            KiteBotResult sum;
            std::uint32_t runs = 0;
            for (int i = 0; i < kSides; ++i)
            {
                float const side = 2.f * BossMechanics::Flee::kPi * static_cast<float>(i) / kSides;
                // He starts on floor.
                if (!floor.On(pack.x + std::cos(side) * (Mc::kKitePackYd + 4.f)))
                    continue;

                KiteBotResult const r = RunKiteBot(floor, pack, side, asksFloor);
                sum.touched += r.touched;
                sum.fence += r.fence;
                sum.fallbacks += r.fallbacks;
                sum.frozen += r.frozen;
                ++runs;
            }
            std::printf("kite bot, %s: %u of %u calls touched, %u of them standing still, fence %u, fallbacks %u\n",
                name, sum.touched, runs * Mc::kKiteCalls, sum.frozen, sum.fence, sum.fallbacks);
            return std::pair{ sum, runs * Mc::kKiteCalls };
        };

        HillFloor open;
        auto const [free, freeCalls] = sweep("open floor", open, { 0.f, 0.f }, false);
        CHECK(freeCalls == kSides * Mc::kKiteCalls);
        CHECK(free.touched + free.fence + free.fallbacks == 0);

        // The drill's first pack: the hill 12 yd east of it cuts the ring. The tank is given legs into it, the solver
        // answers with the spot he stands on, and he waits there for the marcher.
        HillFloor hill;
        hill.edge = 12.f;
        auto const [cut, cutCalls] = sweep("the hill 12 yd from the pack", hill, { 0.f, 0.f }, false);
        CHECK(cut.touched * 3 > cutCalls);
        CHECK(cut.fallbacks > 100);
        CHECK(cut.frozen * 2 > cut.touched);
        // A picker that asks the floor (the shared proposal) turns before the hill.
        auto const [asks, asksCalls] = sweep("the same, the picker asks the floor", hill, { 0.f, 0.f }, true);
        CHECK(asks.fallbacks == 0);
        CHECK(asks.frozen == 0);
        CHECK(asks.touched < cut.touched && asksCalls == cutCalls);

        // What the driver does: the pack goes where the ring has no gap.
        auto onFloor = [&hill](Vec2 p) { return hill.On(p.x); };
        Mc::KiteGround const old = Mc::CountKiteGaps({ 0.f, 0.f }, onFloor);
        Mc::KiteGround const found = Mc::FindKiteGround({ 0.f, 0.f }, onFloor);
        std::printf("kite ground: %u gaps of %u cells before, %u at (%.0f, %.0f)\n", old.gaps, old.cells, found.gaps,
            found.pack.x, found.pack.y);
        CHECK(old.gaps > 400 && old.cells > 2500);
        CHECK(found.gaps > 0 && found.pack.x == -20.f && found.pack.y == 0.f);  // 20 yd is not enough: it says so
        Mc::KiteGround const reached = Mc::FindKiteGround({ -8.f, 0.f }, onFloor);
        CHECK(reached.gaps == 0 && reached.pack.x == -23.f && reached.pack.y == 0.f);
        auto const [moved, movedCalls] = sweep("the pack moved off the hill", hill, reached.pack, false);
        CHECK(movedCalls == kSides * Mc::kKiteCalls);
        CHECK(moved.touched + moved.fence + moved.fallbacks == 0);
        // Good ground: it stays where it is.
        CHECK(Mc::FindKiteGround({ 3.f, 4.f }, [](Vec2) { return true; }).pack.x == 3.f);
    }
}

int main()
{
    TestCentroidAndShift();
    TestRingSpots();
    TestLaneSource();
    TestEveryDrillIsWellFormed();
    TestSmite();
    TestCookie();
    TestFenrus();
    TestAlexei();
    TestSoaks();
    TestDefaultCycles();
    TestRas();
    TestNumberParsing();
    TestNoDrillShadowsADescriptorEntry();
    TestStepOffsetsGrammar();
    TestPickPool();
    TestFixedLines();
    TestDashChain();
    TestDeadminesFollowups();
    TestMoltenCoreFlights();
    TestMoltenCoreKite();
    TestMoltenCoreKiteGround();
    TestMoltenCoreTags();
    TestMoltenCorePrograms();
    TestMoltenCoreRolls();
    TestMoltenCoreRoom();
    TestMoltenCoreTanks();
    TestMoltenCoreRagnaros();
    TestMoltenCoreCounts();
    TestMoltenCoreSchedules();
    return Report("drill_test");
}
