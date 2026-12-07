// Standalone tests for the Zul'Gurub drills of src/MechanicDrill.h (Zul'Gurub build §3.9, WP-G1):
// `zul-gurub-shapes` at 20 bots (rows 1-4 and 12: the baseline, the Shriek and Gaze Quiet windows, the hunt's sweep
// and its three strikes on the Mark, the screen ring round a moving Mark, the egg ring with the nest's Spreads and a
// ZoneSet of 390 fire patches), `zul-gurub-shapes-10` (the same rows at the 10-player counts), the program drill
// `zul-gurub-together` (row 8, `describe ... together=`) and the tag table src/ZulGurubDrillTags.h that the drills
// share with the boss Logic headers. Zul'Gurub WP-G2 added the wave 2 drills `zul-gurub-shapes-2` and
// `zul-gurub-shapes-2-10` (rows 5, 11, 13, 14, 15: the timed pool Soak, the Lucid's visits, the cone floe, the ghost
// runner, the pledge), the program drills `zul-gurub-killspot` (row 6) and `zul-gurub-pass` (row 7), and the wave 2
// bosses' tags (D5H-D9) to the table. Every step's parse is drill_parse_test's (it runs every drill); the generic
// checks (start order, a step's resolve inside its cycle) are drill_test's: this test adds the windows and lives the
// generic EndMs does not read (quiet, search, screen, zoneset).
// Build: tests/run.sh (or the same g++ line by hand).

#include "check.h"
#include "MechanicDescriptorPresets.h"
#include "MechanicDrill.h"
#include "MechanicDrillPlan.h"
#include "ZulGurubDrillTags.h"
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

    float WarnMs(std::string_view line)
    {
        std::vector<std::string_view> const t = Drill::Tokens(line);
        return t.size() >= 3 ? Drill::Number(t[2]).value_or(-1.f) : -1.f;
    }

    std::uint32_t Tag(std::string_view line)
    {
        return static_cast<std::uint32_t>(Key(line, "tag", 0.f));
    }

    Drill::Def const& Zg()
    {
        static Drill::Def const* d = Drill::Find("zul-gurub-shapes");
        return *d;
    }

    Drill::Def const& Zg10()
    {
        static Drill::Def const* d = Drill::Find("zul-gurub-shapes-10");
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

    std::vector<At> Shaped(std::vector<At> const& steps, std::string_view shape)
    {
        std::vector<At> out;
        for (At const& a : steps)
            if (ShapeOf(a.line) == shape)
                out.push_back(a);
        return out;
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
            if (ShapeOf(s.line) != "marker")
                out.insert(Tag(s.line));
        return out;
    }

    bool Disjoint(std::set<std::uint32_t> const& a, std::set<std::uint32_t> const& b)
    {
        for (std::uint32_t t : a)
            if (b.count(t))
                return false;
        return true;
    }

    // When the step is over (from the cycle start), with the windows and lives the generic EndMs does not read.
    float EndMs(At const& a)
    {
        std::string_view const s = ShapeOf(a.line);
        float end = static_cast<float>(a.startMs) + std::max(WarnMs(a.line), 0.f);
        if (s == "quiet" || s == "search" || s == "screen")
            end += Size(a.line) * 1000.f;
        end += Key(a.line, "life", 0.f);
        end += Key(a.line, "persist", 0.f);
        return end;
    }

    // ---- the drills and the tag table ----

    void TestDefs()
    {
        CHECK(Drill::Find("zul-gurub-shapes") != nullptr);
        CHECK(Drill::Find("zul-gurub-shapes-10") != nullptr);
        for (Drill::Def const* d : { &Zg(), &Zg10() })
        {
            CHECK(d->cycleMs == Drill::kZgCycleMs);
            CHECK(!d->ownerAtCreature);
            CHECK(Drill::RunLengthMs(*d, d->defaultCycles) == 240000u);
            // Every step runs in exactly one of the four cycles and is over before that cycle ends.
            for (Drill::Step const& s : d->steps)
                CHECK(Drill::Value(s.line, "cycle").has_value());
            for (std::uint32_t c = 0; c < 4; ++c)
                for (At const& a : Cycle(*d, c))
                    CHECK(EndMs(a) <= static_cast<float>(Drill::kZgCycleMs));
        }
        CHECK(Zg().defaultCycles == Drill::kZgCycles);
        CHECK(Zg10().defaultCycles == Drill::kZg10Cycles);
        // A program entry name, not a descriptor entry's or a descriptor drill's.
        CHECK(!Drill::DescriptorEntryKind("zul-gurub-shapes"));
        CHECK(Drill::FindProgramDrill("zul-gurub-shapes") == nullptr);
    }

    void TestBarArrays()
    {
        struct Bars
        {
            Drill::Def const* d;
            std::set<std::uint32_t> bar, ref, group, reported;
        };
        Bars const all[] = {
            { &Zg(), Set(Drill::kZgBarTags), Set(Drill::kZgReferenceTags), Set(Drill::kZgGroupTags),
                Set(Drill::kZgReportedTags) },
            { &Zg10(), Set(Drill::kZg10BarTags), Set(Drill::kZg10ReferenceTags), Set(Drill::kZg10GroupTags),
                Set(Drill::kZg10ReportedTags) },
        };
        std::set<std::uint32_t> const table(Drill::kZgTags.begin(), Drill::kZgTags.end());
        for (Bars const& b : all)
        {
            std::set<std::uint32_t> posted = UsedTags(*b.d);
            std::set<std::uint32_t> judged = b.bar;
            judged.insert(b.group.begin(), b.group.end());
            // Every posted tag is gated or a group tag, and every gated or group tag is posted.
            CHECK(posted == judged);
            CHECK(b.ref == b.bar);
            CHECK(Disjoint(b.bar, b.group) && Disjoint(b.bar, b.reported) && Disjoint(b.group, b.reported));
            // Reported: live tags no step posts.
            for (std::uint32_t t : b.reported)
                CHECK(!posted.count(t) && t >= Drill::kZgFirstJeklikTag);
            // Every array tag is in the shared table.
            for (std::set<std::uint32_t> const* s : { &b.bar, &b.group, &b.reported })
                for (std::uint32_t t : *s)
                    CHECK(table.count(t) == 1);
        }
        // The 10-bot pass judges a subset of the 20-bot drill's tags (one key space).
        std::set<std::uint32_t> g20 = Set(Drill::kZgBarTags);
        for (std::uint32_t t : Drill::kZg10BarTags)
            CHECK(g20.count(t) == 1);
        CHECK(Set(Drill::kZg10GroupTags) == Set(Drill::kZgGroupTags));
        CHECK(Set(Drill::kZg10ReportedTags) == Set(Drill::kZgReportedTags));
        // Every tag of the table has a bar in the 20-bot drill, but the program drill's two (row 8) and row 10's
        // reserved vehicle tag (not a BM drill).
        std::set<std::uint32_t> known = Set(Drill::kZgBarTags);
        for (std::uint32_t t : Drill::kZgGroupTags)
            known.insert(t);
        for (std::uint32_t t : Drill::kZgReportedTags)
            known.insert(t);
        // ... and of the wave 2 drills (G2) and their program drills.
        for (std::set<std::uint32_t> const& s : { Set(Drill::kZg2BarTags), Set(Drill::kZgKillSpotGroupTags),
            Set(Drill::kZgPassBarTags) })
            known.insert(s.begin(), s.end());
        std::set<std::uint32_t> unbarred;
        for (std::uint32_t t : table)
            if (!known.count(t))
                unbarred.insert(t);
        CHECK((unbarred == std::set<std::uint32_t>{ Drill::kZgTagTogether, Drill::kZgTagVehicle,
            Drill::kZgTagTogetherSpread }));
    }

    void TestTagTable()
    {
        using namespace Drill;
        std::set<std::uint32_t> seen;
        for (std::uint32_t t : kZgTags)
        {
            CHECK(t >= kZgFirstTag && t <= kZgLastTag);
            CHECK(seen.insert(t).second);
        }
        // The boss WPs' requests (STAGE-D1..D4) at their numbers.
        CHECK(kZgTagDive == 212 && kZgTagScream == 219);
        CHECK(kZgTagHolyNova == 232 && kZgTagPoisonCloud == 233 && kZgTagHolyFire == 234 && kZgTagCausticFire == 237
            && kZgTagConsecrated == 238 && kZgTagAcidSplash == 241 && kZgTagBlessing == 242 && kZgTagBlessingOut == 245
            && kZgTagHolyNovaOut == 246 && kZgTagVenoxisTankSpot == 247
            && kZgTagCobraPen == 248);
        CHECK(kZgTagWebSpray == 253 && kZgTagPoisonShock == 255 && kZgTagEggCarrier == 258 && kZgTagBurster == 260
            && kZgTagMarliPark == 265 && kZgTagEggs == 267);
        CHECK(kZgTagBloodOath == 270 && kZgTagBladestorm == 273 && kZgTagShadowstrike == 275 && kZgTagPounce == 280
            && kZgTagForcePunch == 281 && kZgTagGuardianLeap == 284 && kZgTagScentOfBlood == 287
            && kZgTagBloodletting == 288 && kZgTagThekalPark == 289);
        // Each boss's tags inside its block.
        for (std::uint32_t t : { kZgTagShriek, kZgTagDive, kZgTagLiquidFire, kZgTagScream, kZgTagBurningWake,
            kZgTagLandGather })
            CHECK(t >= kZgFirstJeklikTag && t < kZgFirstVenoxisTag);
        for (std::uint32_t t : { kZgTagHolyNova, kZgTagPoisonCloud, kZgTagHolyFire, kZgTagCausticFire,
            kZgTagConsecrated, kZgTagAcidSplash, kZgTagBlessing, kZgTagBlessingOut, kZgTagHolyNovaOut,
            kZgTagVenoxisTankSpot, kZgTagCobraPen })
            CHECK(t >= kZgFirstVenoxisTag && t < kZgFirstMarliTag);
        for (std::uint32_t t : { kZgTagWebSpray, kZgTagPoisonShock, kZgTagEggCarrier, kZgTagBurster,
            kZgTagMarliPark, kZgTagEggs })
            CHECK(t >= kZgFirstMarliTag && t < kZgFirstThekalTag);
        for (std::uint32_t t : { kZgTagBloodOath, kZgTagBladestorm, kZgTagShadowstrike, kZgTagPounce,
            kZgTagForcePunch, kZgTagGuardianLeap, kZgTagScentOfBlood, kZgTagBloodletting, kZgTagThekalPark })
            CHECK(t >= kZgFirstThekalTag && t < kZgFirstArlokkTag);
        // D5 Arlokk's (STAGE-D5 report: tag = 290 + AR - 1); D5H's 302-309 are not claimed yet.
        CHECK(kZgTagHunt == 291 && kZgTagRavage == 292 && kZgTagScatter == 293 && kZgTagArlokkPounce == 294
            && kZgTagScreen == 295 && kZgTagShadowPounce == 299 && kZgTagLeap == 300 && kZgTagShadowBurst == 301);
        for (std::uint32_t t : { kZgTagHunt, kZgTagRavage, kZgTagScatter, kZgTagArlokkPounce, kZgTagScreen,
            kZgTagShadowPounce, kZgTagLeap, kZgTagShadowBurst })
            CHECK(t >= kZgFirstArlokkTag && t < kZgFirstMandokirTag);
        // D5H's (STAGE-D5H: 305, 308, 309; 302-304, 306, 307 unused).
        std::set<std::uint32_t> d5h;
        for (std::uint32_t t : kZgTags)
            if (t >= 302 && t < kZgFirstMandokirTag)
                d5h.insert(t);
        CHECK((d5h == std::set<std::uint32_t>{ 305, 308, 309 }));
        CHECK(kZgTagShroud == 305 && kZgTagShroudBait == 308 && kZgTagShroudCover == 309);
        // The wave 2 bosses' (STAGE-D6..D9: MK n = 309 + n, GZ n = 329 + n, JD n = 369 + n; the Edge's as D8 named).
        CHECK(kZgTagGaze == 314 && kZgTagWhirlwind == 315 && kZgTagCharge == 316 && kZgTagRaptorLeap == 321
            && kZgTagSpiritRun == 323 && kZgTagEvilSpirit == 324 && kZgTagLandingSpin == 325);
        CHECK(kZgTagTide == 330 && kZgTagGeyser == 333 && kZgTagPuddle == 334 && kZgTagFrostBreath == 336
            && kZgTagDeep == 338 && kZgTagFloeDecoy == 339 && kZgTagTideKept == 340 && kZgTagDryGround == 345
            && kZgTagBreathSpot == 346);
        CHECK(kZgTagAvatar == 351 && kZgTagTremor == 353 && kZgTagLucid == 355 && kZgTagBlades == 358
            && kZgTagAmbush == 359 && kZgTagLightningCloud == 361 && kZgTagForked == 362 && kZgTagPreyRun == 367
            && kZgTagEdgePark == 369);
        CHECK(kZgTagShadeSpot == 371 && kZgTagWardBurst == 372 && kZgTagReturn == 374 && kZgTagVanishSpot == 375
            && kZgTagWhammy == 376);
        for (std::uint32_t t : { kZgTagGaze, kZgTagWhirlwind, kZgTagCharge, kZgTagRaptorLeap, kZgTagSpiritRun,
            kZgTagEvilSpirit, kZgTagLandingSpin })
            CHECK(t >= kZgFirstMandokirTag && t < kZgFirstGahzrankaTag);
        for (std::uint32_t t : { kZgTagTide, kZgTagGeyser, kZgTagPuddle, kZgTagFrostBreath, kZgTagDeep,
            kZgTagFloeDecoy, kZgTagTideKept, kZgTagDryGround, kZgTagBreathSpot })
            CHECK(t >= kZgFirstGahzrankaTag && t < kZgFirstEdgeTag);
        for (std::uint32_t t : { kZgTagAvatar, kZgTagTremor, kZgTagLucid, kZgTagBlades, kZgTagAmbush,
            kZgTagLightningCloud, kZgTagForked, kZgTagPreyRun, kZgTagEdgePark })
            CHECK(t >= kZgFirstEdgeTag && t < kZgFirstJindoTag);
        for (std::uint32_t t : { kZgTagShadeSpot, kZgTagWardBurst, kZgTagReturn, kZgTagVanishSpot, kZgTagWhammy })
            CHECK(t >= kZgFirstJindoTag && t < kZgFirstHakkarTag);
        // Hakkar's (HakkarLogic.h as D10 builds it: tag = 390 + 2 x HK) and HK9's.
        CHECK(kZgTagHakkarKillSpot == 394 && kZgTagHakkarPools == 396 && kZgTagCorrupted == 398
            && kZgTagHireekShriek == 408);
        // D10H's (STAGE-D10H: HakkarHardModeLogic.h TAG_DIVE, TAG_WAKE, TAG_BURST), added by W2-SETUP.
        CHECK(kZgTagHakkarDive == 410 && kZgTagHakkarWake == 411 && kZgTagProwlerBurst == 424);
        for (std::uint32_t t : { kZgTagHakkarKillSpot, kZgTagHakkarPools, kZgTagCorrupted, kZgTagHireekShriek,
            kZgTagHakkarDive, kZgTagHakkarWake, kZgTagProwlerBurst })
            CHECK(t >= kZgFirstHakkarTag && t < kZgFirstExtraStandInTag);
        // G2's stand-ins, in the second range.
        for (std::uint32_t t : { kZgTagGhostCatch, kZgTagPledge, kZgTagFloe })
            CHECK(t > kZgTagTogetherSpread && t <= kZgLastTag);
        // The stand-ins: 200-209 and the second range from 430.
        for (std::uint32_t t : { kZgTagBaseSpread, kZgTagBaseCircle, kZgTagTogether, kZgTagVehicle,
            kZgTagSpreadOnEggs, kZgTagStrikeStack, kZgTagStrikeRunOut, kZgTagStrikeLine,
            kZgTagScreenCatch })
            CHECK(t >= kZgFirstTag && t < kZgFirstJeklikTag);
        CHECK(kZgTagTogetherSpread >= kZgFirstExtraStandInTag && kZgTagTogetherSpread <= kZgLastTag);
        CHECK(kZgFirstExtraStandInTag >= kZgFirstHakkarTag + 40);
        // The gates (§3.9 Gates).
        CHECK(std::string_view(ZgGateOf(kZgTagBaseSpread)) == "all");
        CHECK(std::string_view(ZgGateOf(kZgTagShriek)) == "D1");
        CHECK(std::string_view(ZgGateOf(kZgTagGaze)) == "D6");
        CHECK(std::string_view(ZgGateOf(kZgTagHireekShriek)) == "D10H");
        CHECK(std::string_view(ZgGateOf(kZgTagHunt)) == "D5");
        CHECK(std::string_view(ZgGateOf(kZgTagScreenCatch)) == "D5");
        CHECK(std::string_view(ZgGateOf(kZgTagEggs)) == "D3H");
        CHECK(std::string_view(ZgGateOf(kZgTagTogetherSpread)) == "D4+D10H");
        CHECK(std::string_view(ZgGateOf(kZgTagSpreadOnEggs)) == "D1H");
        CHECK(std::string_view(ZgGateOf(kZgTagShroud)) == "D5H");
        CHECK(std::string_view(ZgGateOf(kZgTagHakkarPools)) == "D10" && std::string_view(ZgGateOf(kZgTagPledge))
            == "D10");
        CHECK(std::string_view(ZgGateOf(kZgTagGhostCatch)) == "D6" && std::string_view(ZgGateOf(kZgTagSpiritRun))
            == "D6");
        CHECK(std::string_view(ZgGateOf(kZgTagFloe)) == "D7");
        CHECK(std::string_view(ZgGateOf(kZgTagLucid)) == "D8");
        CHECK(std::string_view(ZgGateOf(kZgTagShadeSpot)) == "D9" && std::string_view(ZgGateOf(kZgTagVanishSpot))
            == "D9");
        // F-b (R-FW n3): the hard modes' own tags.
        for (std::uint32_t t : { kZgTagHakkarDive, kZgTagHakkarWake, kZgTagProwlerBurst })
            CHECK(std::string_view(ZgGateOf(t)) == "D10H");
        CHECK(std::string_view(ZgGateOf(kZgTagMarliPark)) == "D3H");
        CHECK(std::string_view(ZgGateOf(kZgTagAcidSplash)) == "D2H" && std::string_view(ZgGateOf(kZgTagBlessingOut))
            == "D2H");
        CHECK(std::string_view(ZgGateOf(kZgTagBloodletting)) == "D4H");
        CHECK(std::string_view(ZgGateOf(kZgTagCorrupted)) == "D10");
        CHECK(std::string_view(ZgGateOf(kZgTagBurster)) == "D3");                  // heroic, not hard mode
    }

    // ---- row 2: the Quiet windows ----

    void TestQuiet()
    {
        for (Drill::Def const* d : { &Zg(), &Zg10() })
        {
            std::uint32_t const watched = d == &Zg() ? Drill::kZgPer10At20 : Drill::kZgPer10At10;
            std::vector<At> const q = Shaped(Cycle(*d, 0), "quiet");
            std::uint32_t shrieks = 0;
            std::uint32_t gazes = 0;
            std::uint32_t hireek = 0;
            for (At const& a : q)
            {
                std::uint32_t const t = Tag(a.line);
                if (t == Drill::kZgTagShriek || t == Drill::kZgTagHireekShriek)
                {
                    // The live Shriek: Quiet(me, {}, 0 ms, 2500 ms), the whole room.
                    CHECK(Size(a.line) == 0.f);
                    CHECK(WarnMs(a.line) == static_cast<float>(Drill::kZgShriekWarnMs));
                    CHECK(!Drill::Value(a.line, "count") && !Drill::Value(a.line, "noattack"));
                    ++(t == Drill::kZgTagShriek ? shrieks : hireek);
                }
                else
                {
                    CHECK(t == Drill::kZgTagGaze);
                    CHECK(Size(a.line) * 1000.f == static_cast<float>(Drill::kZgGazeWindowMs));
                    CHECK(WarnMs(a.line) == static_cast<float>(Drill::kZgGazeWarnMs));
                    CHECK(Key(a.line, "count", 0.f) == static_cast<float>(watched));
                    CHECK(Is(a.line, "noattack", "1") && Is(a.line, "allowmove", "1"));
                    ++gazes;
                }
            }
            CHECK(shrieks == 2 && gazes == 2 && hireek == 1);
            // Windows never overlap (each judged alone).
            for (std::size_t i = 1; i < q.size(); ++i)
                CHECK(EndMs(q[i - 1]) < static_cast<float>(q[i].startMs));
        }
    }

    // ---- row 3: the hunt and the three strikes ----

    void TestHunts()
    {
        for (Drill::Def const* d : { &Zg(), &Zg10() })
        {
            std::vector<At> const steps = Cycle(*d, 1);
            std::vector<At> const searches = Shaped(steps, "search");
            CHECK(searches.size() == 3);
            std::set<std::string_view> kinds;
            for (At const& s : searches)
            {
                CHECK(Size(s.line) * 1000.f == static_cast<float>(Drill::kZgHuntMs));
                CHECK(Is(s.line, "exclude", "205009"));     // the Mark does not search
                CHECK(Tag(s.line) == Drill::kZgTagHunt);     // D5's live tag
                CHECK(Key(s.line, "find", Drill::kZgFindYd) == Drill::kZgFindYd);
                CHECK(Key(s.line, "w", Drill::kZgRoomWidthYd) == Drill::kZgRoomWidthYd);
                CHECK(Key(s.line, "l", Drill::kZgRoomLengthYd) == Drill::kZgRoomLengthYd);
                // A fresh Mark (never the tank) just before it.
                bool cleared = false;
                bool marked = false;
                for (At const& a : steps)
                    if (ShapeOf(a.line) == "marker" && a.startMs + 500 == s.startMs)
                    {
                        cleared = cleared || Size(a.line) == 0.f;
                        marked = marked || (Size(a.line) == 1.f && Is(a.line, "pick", "nontank"));
                    }
                CHECK(cleared && marked);
                // The strike: shown 7 s into the hunt, landing at its end.
                std::vector<At> strike;
                for (At const& a : steps)
                    if (a.startMs == s.startMs + Drill::kZgStrikeShownMs && ShapeOf(a.line) != "marker")
                        strike.push_back(a);
                CHECK(strike.size() == 1);
                if (strike.size() != 1)
                    continue;
                At const& k = strike[0];
                CHECK(static_cast<float>(k.startMs) + WarnMs(k.line)
                    == static_cast<float>(s.startMs + Drill::kZgHuntMs));
                std::string_view const shape = ShapeOf(k.line);
                kinds.insert(shape);
                if (shape == "stack")
                {
                    // Ravage as live D5 registers it: a Stack of 8 on the Mark.
                    CHECK(Size(k.line) == Drill::kZgRavageYd && Tag(k.line) == Drill::kZgTagStrikeStack);
                    CHECK(Is(k.line, "anchor", "member") && Is(k.line, "pick", "marked:1"));
                }
                else if (shape == "runout")
                {
                    CHECK(Size(k.line) == Drill::kZgScatterYd && Tag(k.line) == Drill::kZgTagStrikeRunOut);
                    CHECK(Is(k.line, "self", "205009:1") && Key(k.line, "pct", 0.f) == 60.f);
                }
                else
                {
                    CHECK(shape == "line" && Tag(k.line) == Drill::kZgTagStrikeLine);
                    CHECK(Key(k.line, "width", 0.f) == Drill::kZgPounceWidthYd);
                    CHECK(Key(k.line, "past", 0.f) == Drill::kZgPouncePastYd);
                    CHECK(Is(k.line, "to", "member") && Is(k.line, "pick", "marked:1"));
                    CHECK(Is(k.line, "exempt", "target") && Is(k.line, "reach", "1"));
                    CHECK(Key(k.line, "pct", 0.f) == 70.f);
                }
            }
            // One of each strike a cycle.
            CHECK((kinds == std::set<std::string_view>{ "stack", "runout", "line" }));
        }
    }

    // ---- row 4: the screen ----

    void TestScreen()
    {
        for (Drill::Def const* d : { &Zg(), &Zg10() })
        {
            bool const big = d == &Zg();
            std::vector<At> const steps = Cycle(*d, 2);
            std::vector<At> const screens = Shaped(steps, "screen");
            std::vector<At> const chasers = Shaped(steps, "hunt");
            CHECK(screens.size() == 2);
            for (std::size_t i = 0; i < screens.size(); ++i)
            {
                At const& s = screens[i];
                CHECK(Is(s.line, "anchor", "member") && Is(s.line, "pick", "marked:1"));
                CHECK(Key(s.line, "slots", 0.f) == static_cast<float>(big ? Drill::kZgPer4At20
                    : Drill::kZgPer4At10));
                CHECK(Key(s.line, "r", Drill::kZgScreenYd) == Drill::kZgScreenYd);
                CHECK(Size(s.line) * 1000.f == static_cast<float>(Drill::kZgScreenMs));
                // The prowlers of this half: inside the screen's window, one after another, the first wave 1 per 4
                // and one more on the second (AR6: one more each cycle).
                std::uint32_t inside = 0;
                for (At const& c : chasers)
                    if (c.startMs >= s.startMs && EndMs(c) <= EndMs(s) + 1500.f)
                    {
                        ++inside;
                        CHECK(Size(c.line) == Drill::kZgSeenYd && Key(c.line, "speed", 0.f) == Drill::kZgProwlerRate);
                        CHECK(Key(c.line, "persist", 0.f) == static_cast<float>(Drill::kZgProwlerMs));
                        CHECK(Is(c.line, "pick", "marked:1") && Tag(c.line) == Drill::kZgTagScreenCatch);
                    }
                std::uint32_t const wave = (big ? Drill::kZgPer4At20 : Drill::kZgPer4At10) + static_cast<uint32_t>(i);
                CHECK(inside == wave);
            }
            CHECK(chasers.size() == 2 * (big ? Drill::kZgPer4At20 : Drill::kZgPer4At10) + 1);
        }
    }

    // ---- row 12: the eggs and the 390-circle field ----

    void TestEggsAndField()
    {
        // The egg ring: an egg every 4 yd on the 20 yd ring, touching (a wall the raid stays inside).
        CHECK(Drill::kZgEggRingCount
            == static_cast<std::uint32_t>(std::lround(2.f * Geo::kPi * Drill::kZgEggRingYd / Drill::kZgEggApartYd)));
        CHECK(Drill::RingSpacing(Drill::kZgEggRingYd, Drill::kZgEggRingCount) <= 2.f * Drill::kZgEggYd);
        // The fire field's grid leaves a pocket at every cell's center at least 2 yd round (spacing / sqrt 2 - r).
        CHECK(Drill::kZgFireApartYd / std::sqrt(2.f) - Drill::kZgFireYd >= 2.f);
        CHECK(Drill::kZgFireApartYd > 2.f * Drill::kZgFireYd);
        for (Drill::Def const* d : { &Zg(), &Zg10() })
        {
            bool const big = d == &Zg();
            std::vector<At> const steps = Cycle(*d, 3);
            std::vector<At> const sets = Shaped(steps, "zoneset");
            CHECK(sets.size() == 3);
            std::uint32_t ring = 0;
            std::uint32_t loose = 0;
            std::uint32_t field = 0;
            for (At const& s : sets)
            {
                CHECK(Key(s.line, "life", 0.f) == static_cast<float>(Drill::kZgLastingMs));
                CHECK(Is(s.line, "at", "target"));
                if (Tag(s.line) == Drill::kZgTagEggs)
                {
                    CHECK(Size(s.line) == Drill::kZgEggYd);
                    if (Key(s.line, "ring", 0.f) == Drill::kZgEggRingYd)
                        ring = static_cast<std::uint32_t>(Key(s.line, "count", 0.f));
                    else
                    {
                        CHECK(Key(s.line, "ring", 0.f) == Drill::kZgLooseEggRingYd);
                        loose = static_cast<std::uint32_t>(Key(s.line, "count", 0.f));
                    }
                }
                else
                {
                    CHECK(Tag(s.line) == Drill::kZgTagLiquidFire);
                    CHECK(Size(s.line) == Drill::kZgFireYd && Key(s.line, "spacing", 0.f) == Drill::kZgFireApartYd);
                    CHECK(Key(s.line, "pct", 0.f) == 20.f);
                    field = static_cast<std::uint32_t>(Key(s.line, "count", 0.f));
                }
            }
            CHECK(ring == Drill::kZgEggRingCount);
            CHECK(loose == (big ? Drill::kZgPer2At20 : Drill::kZgPer2At10));
            CHECK(field == (big ? Drill::kZgFieldCircles : Drill::kZg10FieldCircles));
            CHECK(field <= 400u);   // `.mech test zoneset count=` takes 1-400
            // The loose eggs stay inside the egg ring with a lane between (at least 2 yd), and leave the stand-in a
            // free disc for its tank and melee; at 20 they keep gaps between them.
            CHECK(Drill::kZgEggRingYd - Drill::kZgLooseEggRingYd - 2.f * Drill::kZgEggYd >= 2.f);
            CHECK(Drill::kZgLooseEggRingYd - Drill::kZgEggYd >= 8.f);
            CHECK(Drill::RingSpacing(Drill::kZgLooseEggRingYd, loose) > 2.f * Drill::kZgEggYd);
            // The Spreads: the nest's Poison Shock among the eggs, stand-ins among the fire; 1 per 5.
            std::uint32_t const spreads = big ? Drill::kZgPer5At20 : Drill::kZgPer5At10;
            std::uint32_t nest = 0;
            std::uint32_t fire = 0;
            for (At const& s : Shaped(steps, "spread"))
            {
                CHECK(Key(s.line, "count", 0.f) == static_cast<float>(spreads));
                if (Tag(s.line) == Drill::kZgTagPoisonShock)
                {
                    CHECK(Size(s.line) == Drill::kZgNestSpreadYd && s.startMs < Drill::kZgLastingMs);
                    ++nest;
                }
                else
                {
                    CHECK(Tag(s.line) == Drill::kZgTagSpreadOnEggs && s.startMs >= Drill::kZgCycleMs / 2);
                    ++fire;
                }
            }
            CHECK(nest == 3 && fire == 3);
        }
    }

    // ---- row 1: the baseline at 20 only ----

    void TestBaseline()
    {
        std::vector<At> const c0 = Cycle(Zg(), 0);
        CHECK(Shaped(c0, "spread").size() == 1 && Shaped(c0, "circle").size() == 1);
        CHECK(Shaped(Cycle(Zg10(), 0), "spread").empty());
        CHECK(Drill::kZgGroup == 20 && Drill::kZg10Group == 10);
    }

    // ---- row 8: the program drill `zul-gurub-together` ----

    void TestTogetherProgram()
    {
        Drill::ProgramDef const* def = Drill::FindProgramDrill("zul-gurub-together");
        CHECK(def != nullptr);
        if (!def)
            return;
        CHECK(!def->listed);
        std::string err;
        std::optional<Drill::Program> const p = Drill::ParseProgram("zul-gurub-together", err);
        CHECK(p.has_value());
        if (!p)
        {
            std::printf("  zul-gurub-together: %s\n", err.c_str());
            return;
        }
        Drill::ProgramEntry const* add = nullptr;
        Drill::ProgramEntry const* describe = nullptr;
        for (Drill::ProgramEntry const& e : p->entries)
        {
            if (e.kind == Drill::EntryKind::Add)
                add = &e;
            if (e.kind == Drill::EntryKind::Describe)
                describe = &e;
        }
        CHECK(add && describe);
        if (!add || !describe)
            return;
        // Three adds, then the group over them (the describe runs after the adds: same start, later in the list).
        CHECK(add->count == 3 && add->unitEntry == Ids::NPC_DRILL_ADD);
        CHECK(describe->togetherEntry == Ids::NPC_DRILL_ADD);
        CHECK(describe->togetherFloorPct == 3 && describe->togetherLevelPct == Drill::kTogetherDefaultLevelPct);
        CHECK(add->startMs == describe->startMs && add < describe);
        // The adds live the drill's 40 s, the watcher's window.
        CHECK(add->ttlMs == 40000 && Drill::EntryWindowMs(*p, *describe) == 40000);

        // The grammar: floor= and level= only with together=, in range.
        auto parse = [](std::string_view item, Drill::ProgramEntry& e, std::string& why)
        {
            return Drill::ParseDescriptorEntry(item, Drill::EntryKind::Describe, e, why);
        };
        Drill::ProgramEntry e;
        CHECK(parse("describe none together=300405 floor=3 level=15", e, err));
        CHECK(e.togetherEntry == 300405 && e.togetherFloorPct == 3 && e.togetherLevelPct == 15);
        Drill::ProgramEntry f;
        CHECK(!parse("describe none floor=3", f, err));
        Drill::ProgramEntry g;
        CHECK(!parse("describe none together=300405 floor=0", g, err));
        Drill::ProgramEntry h;
        CHECK(!parse("describe none together=300405 floor=100", h, err));
        Drill::ProgramEntry k;
        CHECK(!parse("describe none together=0", k, err));
        Drill::ProgramEntry m;
        CHECK(parse("describe none together=300405", m, err) && m.togetherFloorPct == 0);
    }

    // ---- wave 2 (WP-G2): `zul-gurub-shapes-2`, `zul-gurub-shapes-2-10` ----

    Drill::Def const& Zg2()
    {
        static Drill::Def const* d = Drill::Find("zul-gurub-shapes-2");
        return *d;
    }

    Drill::Def const& Zg2g10()
    {
        static Drill::Def const* d = Drill::Find("zul-gurub-shapes-2-10");
        return *d;
    }

    // When a wave 2 step is over (from the cycle start): a ledger's life=, a pledge's watch (the owner's stacks to
    // n + 2, then 2 s late and 1 s), a floe's flood, a hunt's chase, else its warning.
    float EndMs2(At const& a)
    {
        std::string_view const s = ShapeOf(a.line);
        float const start = static_cast<float>(a.startMs);
        if (s == "pools")
            return start + Key(a.line, "life", 0.f);
        if (s == "pledge")
            return start + WarnMs(a.line) + Key(a.line, "step", 2000.f) * (Size(a.line) + 2.f) + 3000.f;
        if (s == "floes" || s == "marker")
            return start + std::max(WarnMs(a.line), 0.f);
        return start + WarnMs(a.line) + Key(a.line, "persist", 0.f);
    }

    std::uint32_t Markers(std::vector<At> const& steps, std::uint32_t stacks)
    {
        std::uint32_t n = 0;
        for (At const& a : Shaped(steps, "marker"))
            if (Size(a.line) == static_cast<float>(stacks))
                ++n;
        return n;
    }

    void TestWave2Defs()
    {
        CHECK(Drill::Find("zul-gurub-shapes-2") != nullptr && Drill::Find("zul-gurub-shapes-2-10") != nullptr);
        for (Drill::Def const* d : { &Zg2(), &Zg2g10() })
        {
            CHECK(d->cycleMs == Drill::kZg2CycleMs && !d->ownerAtCreature);
            CHECK(d->defaultCycles == (d == &Zg2() ? Drill::kZg2Cycles : Drill::kZg2g10Cycles));
            CHECK(Drill::RunLengthMs(*d, d->defaultCycles) == 180000u);
            for (Drill::Step const& s : d->steps)
                CHECK(Drill::Value(s.line, "cycle").has_value());
            for (std::uint32_t c = 0; c < d->defaultCycles; ++c)
                for (At const& a : Cycle(*d, c))
                    CHECK(EndMs2(a) <= static_cast<float>(Drill::kZg2CycleMs));
            // Bars: every posted tag gated, on the references too; the 10-bot pass the same key space.
            CHECK(UsedTags(*d) == (d == &Zg2() ? Set(Drill::kZg2BarTags) : Set(Drill::kZg2g10BarTags)));
        }
        CHECK(Set(Drill::kZg2BarTags) == Set(Drill::kZg2ReferenceTags));
        CHECK(Set(Drill::kZg2g10BarTags) == Set(Drill::kZg2g10ReferenceTags));
        CHECK(Set(Drill::kZg2g10BarTags) == Set(Drill::kZg2BarTags));
        std::set<std::uint32_t> const table(Drill::kZgTags.begin(), Drill::kZgTags.end());
        for (std::set<std::uint32_t> const& s : { Set(Drill::kZg2BarTags), Set(Drill::kZgKillSpotGroupTags),
            Set(Drill::kZgPassBarTags) })
            for (std::uint32_t t : s)
                CHECK(table.count(t) == 1);
        // The live tags the wave 2 rows post: the boss WPs' own shapes, judged the same way.
        CHECK(Set(Drill::kZg2BarTags).count(Drill::kZgTagSpiritRun)
            && Set(Drill::kZg2BarTags).count(Drill::kZgTagLucid));
        CHECK((Set(Drill::kZgPassBarTags) == std::set<std::uint32_t>{ Drill::kZgTagShadeSpot,
            Drill::kZgTagVanishSpot }));
        CHECK((Set(Drill::kZgKillSpotGroupTags) == std::set<std::uint32_t>{ Drill::kZgTagHakkarPools }));
        // Names: program entries, not descriptor entries or descriptor drills.
        CHECK(!Drill::DescriptorEntryKind("zul-gurub-shapes-2") && !Drill::FindProgramDrill("zul-gurub-shapes-2"));
    }

    // Row 5 (HK1, HK3, HK18): the Marks first, then one ledger with three drinks inside the cycle.
    void TestPools()
    {
        for (Drill::Def const* d : { &Zg2(), &Zg2g10() })
        {
            bool const g20 = d == &Zg2();
            std::vector<At> const c0 = Cycle(*d, 0);
            CHECK(Markers(c0, 1) == (g20 ? Drill::kZgPoolMarks : Drill::kZg10PoolMarks));
            std::vector<At> const pools = Shaped(c0, "pools");
            CHECK(pools.size() == 1);
            if (pools.size() != 1)
                continue;
            std::string_view const l = pools[0].line;
            CHECK(Tag(l) == Drill::kZgTagHakkarPools && Size(l) == Drill::kZgPoolYd);
            CHECK(Key(l, "count", 0.f) == static_cast<float>(g20 ? Drill::kZgPools : Drill::kZg10Pools));
            CHECK(Key(l, "spacing", 0.f) == Drill::kZgPoolApartYd && Is(l, "holder", "205009") && Is(l, "stay", "1"));
            CHECK(WarnMs(l) == static_cast<float>(Drill::kZgFirstDrinkMs));
            CHECK(Key(l, "drinks", 0.f) == static_cast<float>(Drill::kZgDrinks));
            CHECK(Key(l, "apart", 0.f) == static_cast<float>(Drill::kZgDrinkApartMs));
            CHECK(Key(l, "life", 0.f) == static_cast<float>(Drill::kZgPoolLifeMs));
            // The parser's rule: the drinks do not overlap (apart >= lead 8 s + drink 8 s).
            CHECK(Drill::kZgDrinkApartMs >= 16000u);
            // The first window opens after the Marks are out; the last drink ends before the ledger does.
            float const first = static_cast<float>(pools[0].startMs) + WarnMs(l);
            CHECK(first - 8000.f > 0.f);
            float const lastEnd = first + static_cast<float>(Drill::kZgDrinkApartMs * (Drill::kZgDrinks - 1)) + 8000.f;
            CHECK(lastEnd <= static_cast<float>(pools[0].startMs) + Key(l, "life", 0.f));
            // Capacity (BM-Z3: 10 sq yd a player in an 8 yd pool, 13 a pool): the soakers fit.
            std::uint32_t const soakers = (g20 ? 20u : 10u) - (g20 ? Drill::kZgPoolMarks : Drill::kZg10PoolMarks);
            CHECK(static_cast<std::uint32_t>(Key(l, "count", 0.f)) * 13u >= soakers);
        }
    }

    // Row 15 (HK5) and row 11 (EM6).
    void TestPledgeAndLucid()
    {
        for (Drill::Def const* d : { &Zg2(), &Zg2g10() })
        {
            bool const g20 = d == &Zg2();
            std::vector<At> const c1 = Cycle(*d, 1);
            std::vector<At> const pledge = Shaped(c1, "pledge");
            CHECK(pledge.size() == 1 && Tag(pledge[0].line) == Drill::kZgTagPledge
                && Size(pledge[0].line) == static_cast<float>(Drill::kZgPledgeStacks));
            std::uint32_t const lucid = g20 ? Drill::kZgLucid : Drill::kZg10Lucid;
            std::uint32_t const sleepers = g20 ? Drill::kZgSleepers : Drill::kZg10Sleepers;
            CHECK(Markers(c1, 1) == lucid);
            std::vector<At> const stacks = Shaped(c1, "stack");
            CHECK(stacks.size() == sleepers);
            for (std::size_t i = 0; i < stacks.size(); ++i)
            {
                std::string_view const l = stacks[i].line;
                // Each sleeper is its own Marked count (2, 3, 4), marked once; only the Lucid (1 stack) are eligible.
                CHECK(Markers(c1, static_cast<std::uint32_t>(i) + 2) == 1);
                CHECK(Is(l, "pick", "marked:" + std::to_string(i + 2)) && Is(l, "anchor", "member"));
                CHECK(Is(l, "aura", "205009:1:1") && Size(l) == Drill::kZgLucidYd && Tag(l) == Drill::kZgTagLucid);
                if (i)
                    CHECK(stacks[i].startMs - stacks[i - 1].startMs == Drill::kZgVisitMs);
                // After the pledge's watch.
                CHECK(static_cast<float>(stacks[i].startMs) >= EndMs2(pledge[0]));
            }
        }
    }

    // Row 13 (GZ10): the cone floe, its parse and geometry.
    void TestFloe()
    {
        for (Drill::Def const* d : { &Zg2(), &Zg2g10() })
        {
            std::vector<At> const floes = Shaped(Cycle(*d, 2), "floes");
            CHECK(floes.size() == 2);
            for (At const& a : floes)
            {
                std::optional<Drill::FloesStep> const f = Drill::ParseFloes(Drill::StripPlanKeys(a.line));
                CHECK(f.has_value());
                if (!f)
                    continue;
                CHECK(f->coneDeg == Drill::kZgFloeDeg && f->r == Drill::kZgFloeYd && f->ms == Drill::kZgFloodMs);
                CHECK(f->ledgerTag == Drill::kZgTagFloe && f->n == 0);
            }
        }
        // Room: the cone holds every player of 20 at about 8 sq yd each.
        float const area = 0.5f * Drill::kZgFloeYd * Drill::kZgFloeYd * Geo::DegToRad(Drill::kZgFloeDeg);
        CHECK(area / 20.f >= 8.f);
        // The grammar: cone= replaces n= and ring=; its angle in range.
        CHECK(Drill::ParseFloes("floes 20 10000 cone=48 tag=433").has_value());
        CHECK(!Drill::ParseFloes("floes 20 10000 cone=48 n=3 tag=433"));
        CHECK(!Drill::ParseFloes("floes 20 10000 cone=48 ring=10 tag=433"));
        CHECK(!Drill::ParseFloes("floes 20 10000 cone=48 center=1 tag=433"));
        CHECK(!Drill::ParseFloes("floes 20 10000 cone=5 tag=433"));
        CHECK(!Drill::ParseFloes("floes 20 10000 cone=190 tag=433"));
        CHECK(!Drill::ParseFloes("floes 20 10000 tag=433"));
        CHECK(Drill::ParseFloes("floes 8 7000 n=4 ring=18 center=1 inset=1 tag=37").has_value());
        // The judge: inside the cone (the apex counts), not behind it, not past r, not outside the half-angle.
        Geo::Vec3 const apex{ 10.f, 20.f, 5.f };
        float const facing = 0.5f;
        auto at = [&apex, facing](float yd, float offDeg)
        {
            float const a = facing + Geo::DegToRad(offDeg);
            return Geo::Vec3{ apex.x + yd * std::cos(a), apex.y + yd * std::sin(a), apex.z };
        };
        CHECK(Drill::OnConeFloe(apex, facing, 20.f, 48.f, apex));
        CHECK(Drill::OnConeFloe(apex, facing, 20.f, 48.f, at(10.f, 0.f)));
        CHECK(Drill::OnConeFloe(apex, facing, 20.f, 48.f, at(19.9f, 23.f)));
        CHECK(Drill::OnConeFloe(apex, facing, 20.f, 48.f, at(15.f, -23.f)));
        CHECK(!Drill::OnConeFloe(apex, facing, 20.f, 48.f, at(15.f, 25.f)));
        CHECK(!Drill::OnConeFloe(apex, facing, 20.f, 48.f, at(20.5f, 0.f)));
        CHECK(!Drill::OnConeFloe(apex, facing, 20.f, 48.f, at(5.f, 180.f)));
        // Across the wrap of the facing (pi).
        CHECK(Drill::OnConeFloe(apex, 3.1f, 20.f, 48.f, Geo::Vec3{ apex.x - 10.f, apex.y - 0.5f, apex.z }));
        // The bots' outline: the apex, then the arc at most 6 degrees a step, every point on the cone.
        std::vector<Geo::Vec3> const outline = Drill::ConeFloeOutline(apex, facing, 19.f, 48.f);
        CHECK(outline.size() == 2 + 8);
        CHECK(outline.front().x == apex.x && outline.front().y == apex.y);
        for (Geo::Vec3 const& v : outline)
            CHECK(Drill::OnConeFloe(apex, facing, 19.01f, 48.01f, v));
    }

    // Row 14 (MK14): the runner, its spot behind the stand-in, the chasers on it only.
    void TestGhostRunner()
    {
        for (Drill::Def const* d : { &Zg2(), &Zg2g10() })
        {
            std::vector<At> const c2 = Cycle(*d, 2);
            CHECK(Markers(c2, 5) == 1);
            for (At const& a : Shaped(c2, "marker"))
                if (Size(a.line) == 5.f)
                    CHECK(Is(a.line, "pick", "nontank"));
            std::vector<At> const spot = Shaped(c2, "spot");
            CHECK(spot.size() == 1);
            if (spot.size() == 1)
            {
                CHECK(Tag(spot[0].line) == Drill::kZgTagSpiritRun && Is(spot[0].line, "aura", "205009:5:5"));
                CHECK(Is(spot[0].line, "ring", "0") && Is(spot[0].line, "shift", "-30:0"));
                CHECK(Drill::kZgGhostRunYd == 30.f);
            }
            std::vector<At> const chasers = Shaped(c2, "hunt");
            CHECK(chasers.size() == 4);
            for (At const& a : chasers)
            {
                CHECK(Tag(a.line) == Drill::kZgTagGhostCatch && Size(a.line) == Drill::kZgEvilSpiritYd);
                CHECK(Is(a.line, "pick", "marked:5") && Is(a.line, "aura", "205009:5:5"));
                // Every chaser is out while the runner still has its spot to reach.
                CHECK(spot.size() == 1 && a.startMs > spot[0].startMs && EndMs2(a) <= EndMs2(spot[0]) + 1500.f);
            }
        }
    }

    // Rows 6 and 7: the program drills and their steps.
    void TestWave2Programs()
    {
        std::string err;
        // Row 6.
        Drill::ProgramDef const* ks = Drill::FindProgramDrill("zul-gurub-killspot");
        CHECK(ks && !ks->listed);
        std::optional<Drill::Program> const k = Drill::ParseProgram("zul-gurub-killspot", err);
        CHECK(k.has_value());
        if (k)
        {
            Drill::ProgramEntry const* add = nullptr;
            Drill::ProgramEntry const* steps = nullptr;
            for (Drill::ProgramEntry const& e : k->entries)
            {
                if (e.kind == Drill::EntryKind::Add)
                    add = &e;
                if (e.kind == Drill::EntryKind::Drill)
                    steps = &e;
            }
            CHECK(add && steps);
            if (add && steps)
            {
                CHECK(add->count == 2 && add->unitEntry == Ids::NPC_DRILL_ADD && add->ttlMs == 36000);
                CHECK(steps->drill && std::string_view(steps->drill->name) == "zul-gurub-killspot-steps");
                CHECK(steps->cycles == 1 && steps->lengthMs == 36000 && add->startMs == steps->startMs);
                std::string_view const l = steps->drill->steps.at(0).line;
                CHECK(ShapeOf(l) == "killspot" && Is(l, "add", "300405") && Is(l, "auto", "1"));
                CHECK(Tag(l) == Drill::kZgTagHakkarPools && Key(l, "floor", 0.f) == 40.f);
                // The spot holds until the adds' ttl.
                CHECK(static_cast<float>(steps->drill->steps.at(0).atMs) + Key(l, "life", 0.f) <= 36000.f);
            }
        }
        CHECK(Desc::FindPreset("zul-gurub-killspot") != nullptr);
        // Row 7.
        Drill::ProgramDef const* pd = Drill::FindProgramDrill("zul-gurub-pass");
        CHECK(pd && !pd->listed);
        std::optional<Drill::Program> const p = Drill::ParseProgram("zul-gurub-pass", err);
        CHECK(p.has_value());
        if (p)
        {
            bool marked = false;
            bool hex = false;
            Drill::ProgramEntry const* spots = nullptr;
            for (Drill::ProgramEntry const& e : p->entries)
            {
                marked = marked || (e.kind == Drill::EntryKind::Debuff && e.spellId == Ids::SPELL_MARKED_DRILL
                    && e.count == 1);
                hex = hex || (e.kind == Drill::EntryKind::Cast && e.spellId == Ids::SPELL_DRILL_TAUNT_SWAP
                    && e.everyMs == 20000);
                if (e.kind == Drill::EntryKind::Drill)
                    spots = &e;
            }
            CHECK(marked && hex && spots);
            if (spots)
            {
                CHECK(std::string_view(spots->drill->name) == "zul-gurub-pass-spots" && spots->cycles == 1);
                std::set<std::uint32_t> tags;
                for (Drill::Step const& s : spots->drill->steps)
                {
                    CHECK(ShapeOf(s.line) == "spot" && Is(s.line, "aura", "205009:1:1") && Is(s.line, "ring", "0"));
                    CHECK(s.atMs + static_cast<std::uint32_t>(WarnMs(s.line)) <= spots->drill->cycleMs);
                    tags.insert(Tag(s.line));
                }
                CHECK(tags == Set(Drill::kZgPassBarTags));
            }
        }
        Desc::Preset const* pass = Desc::FindPreset("zul-gurub-pass");
        CHECK(pass != nullptr);
        if (pass)
        {
            Descriptor const d = pass->build();
            CHECK(d.passes.size() == 1);
            if (!d.passes.empty())
            {
                PassEntry const& e = d.passes[0];
                CHECK(e.holderAura == Ids::SPELL_MARKED_DRILL && e.how == PassEntry::Throw::MoveAura);
                CHECK(e.preferSet && e.prefer.kind == CondKind::HasAura && e.prefer.id == Ids::SPELL_DRILL_TAUNT_SWAP);
                CHECK(e.triggers.size() == 2 && e.readyCatchers == 1);
            }
        }
    }
}

int main()
{
    TestDefs();
    TestBarArrays();
    TestTagTable();
    TestQuiet();
    TestHunts();
    TestScreen();
    TestEggsAndField();
    TestBaseline();
    TestTogetherProgram();
    TestWave2Defs();
    TestPools();
    TestPledgeAndLucid();
    TestFloe();
    TestGhostRunner();
    TestWave2Programs();
    return Report("zg_drill_test");
}
