// Standalone tests for src/MechanicRefHealth.h (dungeon difficulties STAGE-E0-E3-HANDOFF §3.7, decision §7 #5,
// WP-3P): parsing the keyed reference health rows (the level-only stub format included), lookup and fallback per
// tier, the canonical text, map level pins, the default content key and Mechanic::RefFlat's pure part
// (RefFlatFor, deadmines-pilot WP-X). Build: tests/run.sh.

#include "check.h"
#include "MechanicRefHealth.h"
#include <string>
#include <utility>
#include <vector>

using namespace BossMechanics;
using namespace BossMechanics::RefHealth;

namespace
{
    ContentKey Key(std::uint8_t level, bool heroic = false, std::uint8_t empowered = 0)
    {
        ContentKey k;
        k.level = level;
        k.heroic = heroic;
        k.empoweredLevel = empowered;
        return k;
    }

    bool Parses(std::string const& text)
    {
        Table t;
        std::string err;
        return ParseTable(text, t, err);
    }

    void TestStubFormat()
    {
        // The M1 stub string is a table of normal rows, and looks up exactly as InterpolateReferenceHealth did.
        Table t;
        std::string err;
        CHECK(ParseTable("20:1000:1500 60:5000:8000", t, err));
        CHECK(err.empty());
        CHECK(t.normal.size() == 2);
        CHECK(t.heroic.empty());
        CHECK(t.empowered.empty());
        std::vector<ReferenceHealthRow> old;
        CHECK(ParseReferenceHealthRows("20:1000:1500 60:5000:8000", old));
        for (std::uint8_t level : { 1, 10, 20, 21, 40, 59, 60, 70, 80, 255 })
        {
            ReferenceHealth const a = Lookup(t, Key(level)).health;
            ReferenceHealth const b = InterpolateReferenceHealth(old, level);
            CHECK(a.nonTank == b.nonTank);
            CHECK(a.tank == b.tank);
        }
        // Heroic and empowered keys fall back to the normal rows when the config has only those.
        Resolved const r = Lookup(t, Key(60, true, 2));
        CHECK(r.tier == Tier::Normal);
        CHECK(r.health.nonTank == 5000);
        CHECK(r.health.tank == 8000);
    }

    void TestKeyedParse()
    {
        Table t;
        std::string err;
        CHECK(ParseTable("60e2:9000:14000, 60h:6000:9600;20:1000:1500\t60:5000:8000 60E1:7000:11000 70H:6500:10000",
            t, err));
        CHECK(t.normal.size() == 2);
        CHECK(t.heroic.size() == 2);
        CHECK(t.empowered.size() == 2);
        CHECK(t.empowered.count(1) == 1 && t.empowered.count(2) == 1);
        CHECK(t.normal.front().level == 20);       // sorted by level
        CHECK(t.heroic.front().level == 60);
        CHECK(t.heroic.front().health.nonTank == 6000);
        CHECK(t.empowered[1].front().health.tank == 11000);
        // Canonical text: normal, heroic, empowered by level; it parses back to the same table.
        std::string const text = Format(t);
        CHECK(text == "20:1000:1500 60:5000:8000 60h:6000:9600 70h:6500:10000 60e1:7000:11000 60e2:9000:14000");
        Table back;
        CHECK(ParseTable(text, back, err));
        CHECK(Format(back) == text);
        // Blank text, separators only, and the placeholder default.
        CHECK(!Parses(""));
        CHECK(!Parses(" ,; "));
        CHECK(Parses("20:1000:1500 60:5000:8000 60h:6000:9600"));

        // The string mod-dpssim tools/refhealth.py prints (its fixture run, STAGE-E3-3G-REPORT) parses as is.
        std::string const printed = "20:1050:1540 60:3055:3550 60h:4055:4550 60e1:5055:5550 60e2:6055:6550 "
            "60e3:7055:7550";
        CHECK(ParseTable(printed, t, err));
        CHECK(Format(t) == printed);
        CHECK(Lookup(t, Key(60, true, 3)).health.nonTank == 7055);
        CHECK(Lookup(t, Key(60, true)).health.tank == 4550);
        CHECK(Lookup(t, Key(20)).health.nonTank == 1050);
    }

    void TestBadEntries()
    {
        Table t;
        std::string err;
        CHECK(!ParseTable("20:1000:1500 60x:5000:8000", t, err));
        CHECK(err.find("60x:5000:8000") != std::string::npos);
        CHECK(t.normal.empty());                    // left empty on failure
        CHECK(!Parses("60h:6000:9600"));            // no normal row
        CHECK(!Parses("60e1:7000:11000"));
        CHECK(!Parses("20:1000"));                  // missing tank
        CHECK(!Parses("20:1000:1500:7"));           // extra field
        CHECK(!Parses("20::1500"));
        CHECK(!Parses(":1000:1500"));
        CHECK(!Parses("h:1000:1500"));              // no level
        CHECK(!Parses("20:-1000:1500"));            // no signs
        CHECK(!Parses("20:+1000:1500"));
        CHECK(!Parses("20:0:1500"));                // health > 0
        CHECK(!Parses("20:1000:0"));
        CHECK(!Parses("20:1000:3000000000"));       // above int32
        CHECK(!Parses("256:1000:1500"));            // a content level is a byte
        CHECK(!Parses("60e0:1000:1500"));           // empowered 1-255
        CHECK(!Parses("60e256:1000:1500"));
        CHECK(!Parses("60e:1000:1500"));
        CHECK(!Parses("60he1:1000:1500"));
        CHECK(!Parses("20:1000:1500 20:1100:1600"));    // duplicate within a tier
        CHECK(!ParseTable("20:1000:1500 60h:1:1 60H:2:2", t, err));
        CHECK(err.find("duplicate") != std::string::npos);
        CHECK(Parses("60:1000:1500 60h:1100:1600 60e1:1200:1700"));     // one level in three tiers is fine
        CHECK(Parses("0:1:1"));
    }

    void TestLookup()
    {
        Table t;
        std::string err;
        CHECK(ParseTable("20:1000:1500 60:5000:8000 60h:6000:9600 60e1:7000:11000 60e3:12000:18000", t, err));

        // Normal: interpolated by level, clamped.
        Resolved r = Lookup(t, Key(20));
        CHECK(r.tier == Tier::Normal && r.health.nonTank == 1000 && r.health.tank == 1500);
        r = Lookup(t, Key(40));
        CHECK(r.health.nonTank == 3000 && r.health.tank == 4750);
        r = Lookup(t, Key(60));
        CHECK(r.health.nonTank == 5000 && r.health.tank == 8000);
        r = Lookup(t, Key(80));
        CHECK(r.health.nonTank == 5000);

        // Heroic: the heroic rows only, clamped (a heroic at any level reads 60h until more heroic rows exist).
        r = Lookup(t, Key(60, true));
        CHECK(r.tier == Tier::Heroic && r.health.nonTank == 6000 && r.health.tank == 9600);
        r = Lookup(t, Key(20, true));             // E1: heroic Deadmines still on its normal (level 20) templates
        CHECK(r.tier == Tier::Heroic && r.health.nonTank == 6000);

        // Empowered: its own rows; a missing level uses the heroic rows; heroic is implied.
        r = Lookup(t, Key(60, true, 1));
        CHECK(r.tier == Tier::Empowered && r.empoweredLevel == 1 && r.health.nonTank == 7000);
        r = Lookup(t, Key(60, false, 3));
        CHECK(r.tier == Tier::Empowered && r.empoweredLevel == 3 && r.health.tank == 18000);
        r = Lookup(t, Key(60, true, 2));
        CHECK(r.tier == Tier::Heroic && r.empoweredLevel == 0 && r.health.nonTank == 6000);
        r = Lookup(t, Key(60, false, 2));
        CHECK(r.tier == Tier::Heroic);

        // Without heroic rows an empowered level with no rows goes to normal.
        Table n;
        CHECK(ParseTable("20:1000:1500 60:5000:8000 60e1:7000:11000", n, err));
        r = Lookup(n, Key(60, true, 2));
        CHECK(r.tier == Tier::Normal && r.health.nonTank == 5000);
        r = Lookup(n, Key(60, true, 1));
        CHECK(r.tier == Tier::Empowered && r.health.nonTank == 7000);

        // Several heroic rows interpolate among themselves only.
        Table h;
        CHECK(ParseTable("20:1000:1500 60:5000:8000 60h:6000:9600 70h:8000:12000", h, err));
        r = Lookup(h, Key(65, true));
        CHECK(r.health.nonTank == 7000 && r.health.tank == 10800);
        r = Lookup(h, Key(65));
        CHECK(r.health.nonTank == 5000);

        // The flat damage of a 20% non-tank mechanic per row (the E3 acceptance check's arithmetic).
        DamageSpec d;
        d.pctNonTank = 20.f;
        CHECK(FlatDamageFor(d, Lookup(t, Key(20)).health, false) == 200);
        CHECK(FlatDamageFor(d, Lookup(t, Key(60, true)).health, false) == 1200);
        CHECK(FlatDamageFor(d, Lookup(t, Key(60)).health, false) == 1000);
    }

    void TestDescribe()
    {
        CHECK(Describe(Key(20)) == "level 20 normal");
        CHECK(Describe(Key(60, true)) == "level 60 heroic");
        CHECK(Describe(Key(60, true, 2)) == "level 60 empowered 2");
        CHECK(std::string(TierName(Tier::Normal)) == "normal");
        CHECK(std::string(TierName(Tier::Heroic)) == "heroic");
        CHECK(std::string(TierName(Tier::Empowered)) == "empowered");
    }

    void TestMapLevels()
    {
        MapLevels pins;
        std::string err;
        CHECK(ParseMapLevels("", pins, err));
        CHECK(pins.empty());
        CHECK(ParseMapLevels("36:20 36h:60, 289:60", pins, err));
        CHECK(pins.size() == 3);
        CHECK(pins.at({ 36, false }) == 20);
        CHECK(pins.at({ 36, true }) == 60);
        CHECK(pins.at({ 289, false }) == 60);
        CHECK(ParseMapLevels("36H:60", pins, err));
        CHECK(pins.at({ 36, true }) == 60);

        CHECK(!ParseMapLevels("36:20 36:21", pins, err));
        CHECK(err.find("duplicate") != std::string::npos);
        CHECK(pins.empty());
        CHECK(!ParseMapLevels("36", pins, err));
        CHECK(!ParseMapLevels("36:0", pins, err));
        CHECK(!ParseMapLevels("36:256", pins, err));
        CHECK(!ParseMapLevels("h:20", pins, err));
        CHECK(!ParseMapLevels("36x:20", pins, err));
        CHECK(!ParseMapLevels("36:20:1", pins, err));
        CHECK(!ParseMapLevels("-36:20", pins, err));
    }

    void TestContentKey()
    {
        MapLevels pins;
        std::string err;
        CHECK(ParseMapLevels("36:20", pins, err));

        // Normal Deadmines: pinned to 20 whatever the owner (a level 60 GM's test owner, a level 21 boss).
        ContentInputs in;
        in.hasMap = true;
        in.mapId = 36;
        in.ownerLevel = 60;
        ContentKey k = ResolveContentKey(in, pins);
        CHECK(k.level == 20 && !k.heroic && k.empoweredLevel == 0);
        in.ownerLevel = 21;
        CHECK(ResolveContentKey(in, pins).level == 20);

        // Heroic Deadmines: not pinned (no "36h"), so the owner's level (60 on the heroic templates).
        in.heroic = true;
        in.ownerLevel = 60;
        k = ResolveContentKey(in, pins);
        CHECK(k.level == 60 && k.heroic);

        // A level 60 normal map without a pin (Scholomance): the owner's level.
        in.mapId = 289;
        in.heroic = false;
        k = ResolveContentKey(in, pins);
        CHECK(k.level == 60 && !k.heroic);

        // No owner: level 0 (the lowest row). Empowered passes through.
        in.ownerLevel = 0;
        in.empoweredLevel = 2;
        k = ResolveContentKey(in, pins);
        CHECK(k.level == 0 && k.empoweredLevel == 2);

        // No map: never heroic, never pinned.
        ContentInputs none;
        none.heroic = true;
        none.mapId = 36;
        none.ownerLevel = 45;
        k = ResolveContentKey(none, pins);
        CHECK(!k.heroic && k.level == 45);

        // The acceptance chain end to end with the placeholder rows.
        Table t;
        CHECK(ParseTable("20:1000:1500 60:5000:8000 60h:6000:9600", t, err));
        ContentInputs dm;
        dm.hasMap = true;
        dm.mapId = 36;
        dm.ownerLevel = 60;
        CHECK(Lookup(t, ResolveContentKey(dm, pins)).health.nonTank == 1000);
        dm.heroic = true;
        CHECK(Lookup(t, ResolveContentKey(dm, pins)).health.nonTank == 6000);
        dm.mapId = 289;
        dm.heroic = false;
        CHECK(Lookup(t, ResolveContentKey(dm, pins)).health.nonTank == 5000);
    }
    // T1 world bosses BM-W (HANDOFF §3.11, §7 #3): BossMechanics.ReferenceHealth.EntryKeys. Azuregos (6109, map 1)
    // and Lord Kazzak (12397, map 0) are level 63 on normal continent maps; without a key they read normal row 60
    // (3,670), with it the 60h row (4,120 / 4,110). Their summons (an add, a stalker, an infernal) fall back to the
    // summoner's key.
    void TestEntryKeys()
    {
        EntryKeys keys;
        std::string err;
        CHECK(ParseEntryKeys("", keys, err) && keys.empty());
        CHECK(ParseEntryKeys(" ,; ", keys, err) && keys.empty());
        CHECK(ParseEntryKeys("6109:60h 12397:60h", keys, err));             // the shipped default
        CHECK(err.empty() && keys.size() == 2);
        CHECK(keys[6109].level == 60 && keys[6109].heroic && keys[6109].empoweredLevel == 0);
        CHECK(keys[12397].level == 60 && keys[12397].heroic);
        CHECK(FormatEntryKeys(keys) == "6109:60h 12397:60h");
        CHECK(ParseEntryKeys("12397:60H,6109:55;100:60e2", keys, err));
        CHECK(!keys[6109].heroic && keys[6109].level == 55);
        CHECK(keys[100].heroic && keys[100].empoweredLevel == 2);
        CHECK(FormatEntryKeys(keys) == "100:60e2 6109:55 12397:60h");
        EntryKeys back;
        CHECK(ParseEntryKeys(FormatEntryKeys(keys), back, err) && FormatEntryKeys(back) == FormatEntryKeys(keys));
        // Malformed: left empty, err names the entry.
        CHECK(!ParseEntryKeys("6109:60h 12397:6x", keys, err));
        CHECK(keys.empty() && err.find("12397:6x") != std::string::npos);
        for (char const* bad : { "6109", "6109:", ":60h", "0:60h", "6109:0", "6109:0h", "6109:256", "6109:60h:1",
                 "-6109:60", "6109:60e0", "6109:60x", "6109:60h 6109:60" })
        {
            CHECK(!ParseEntryKeys(bad, keys, err));
            CHECK(keys.empty() && !err.empty());
        }
        CHECK(!ParseEntryKeys("6109:60h 6109:60h", keys, err) && err.find("duplicate") != std::string::npos);

        // The world bosses end to end on the shipped rows: maps 0 and 1 are normal and unpinned.
        Table t;
        CHECK(ParseTable("16:1100:1080 20:1300:1290 35:2038:2072 40:2278:2307 52:3032:3126 53:3182:3266 "
            "55:3362:3629 56:3456:3727 60:3670:3710 60h:4120:4110", t, err));
        MapLevels pins;
        CHECK(ParseMapLevels("36:20 36h:60 33:20 33h:60 289:60 289h:60 329:60 329h:60 229:60 229h:60 230h:60 "
            "189h:60 389h:60 209:46 209h:60 90:28 90h:60 70h:60", pins, err));
        CHECK(ParseEntryKeys("6109:60h 12397:60h", keys, err));
        auto world = [](std::uint32_t mapId, std::vector<std::uint32_t> chain)
        {
            ContentInputs in;
            in.hasMap = true;
            in.mapId = mapId;
            in.ownerLevel = 63;
            in.ownerEntries = std::move(chain);
            return in;
        };
        // Without a key: normal row 60 (the level 63 owner clamps to the top normal row): 11% light.
        ReferenceHealth r = Lookup(t, ResolveContentKey(world(1, { 6109 }), pins)).health;
        CHECK(r.nonTank == 3670 && r.tank == 3710);
        r = Lookup(t, ResolveContentKey(world(1, { 6109 }), pins, EntryKeys())).health;
        CHECK(r.nonTank == 3670);
        // With the key: the 60h row on Azuregos and on Kazzak.
        ContentKey k = ResolveContentKey(world(1, { 6109 }), pins, keys);
        CHECK(k.level == 60 && k.heroic && k.empoweredLevel == 0);
        r = Lookup(t, k).health;
        CHECK(r.nonTank == 4120 && r.tank == 4110);
        CHECK(Lookup(t, ResolveContentKey(world(0, { 12397 }), pins, keys)).health.nonTank == 4120);
        CHECK(Describe(ResolveContentKey(world(0, { 12397 }), pins, keys)) == "level 60 heroic");
        // Summons fall back to the summoner: Kazzak's infernal (301317), summoned by a rift stalker (301318) the
        // boss summoned, reads Kazzak's key two links up; a level 60 add of Azuregos reads his.
        CHECK(Lookup(t, ResolveContentKey(world(0, { 301317, 301318, 12397 }), pins, keys)).health.nonTank == 4120);
        ContentInputs add = world(1, { 301305, 6109 });
        add.ownerLevel = 60;
        CHECK(Lookup(t, ResolveContentKey(add, pins, keys)).health.tank == 4110);
        // The first keyed link wins: an add with its own key keeps it.
        EntryKeys ownKey;
        CHECK(ParseEntryKeys("6109:60h 301305:40", ownKey, err));
        k = ResolveContentKey(add, pins, ownKey);
        CHECK(k.level == 40 && !k.heroic);
        // No keyed link (a player summoner is 0, an unkeyed creature): the map rules as before.
        CHECK(!FindEntryKey({ 0, 301399 }, keys));
        CHECK(Lookup(t, ResolveContentKey(world(1, { 301399, 0 }), pins, keys)).health.nonTank == 3670);
        CHECK(Lookup(t, ResolveContentKey(world(1, {}), pins, keys)).health.nonTank == 3670);
        // A key wins over the map's difficulty and pin (the entry is the more specific rule), and an unkeyed owner on
        // a pinned map keeps the pin: normal Deadmines stays on row 20.
        ContentInputs dm = world(36, { 6109 });
        CHECK(ResolveContentKey(dm, pins, keys).level == 60 && ResolveContentKey(dm, pins, keys).heroic);
        dm.ownerEntries = { 639 };
        CHECK(ResolveContentKey(dm, pins, keys).level == 20 && !ResolveContentKey(dm, pins, keys).heroic);
        // An empowered state passes through a keyed owner unless the key names its own empowered level.
        ContentInputs e = world(1, { 6109 });
        e.empoweredLevel = 3;
        CHECK(ResolveContentKey(e, pins, keys).empoweredLevel == 3);
        CHECK(ParseEntryKeys("6109:60e1", ownKey, err));
        CHECK(ResolveContentKey(e, pins, ownKey).empoweredLevel == 1);
        // Every entry of the default but the two bosses reads exactly what it read before the key (nothing else moves).
        for (std::uint32_t mapId : { 0u, 1u, 36u, 189u, 229u, 289u })
            for (std::uint8_t level = 1; level <= 63; ++level)
                for (bool heroic : { false, true })
                {
                    ContentInputs in = world(mapId, { 1000u + level });
                    in.ownerLevel = level;
                    in.heroic = heroic;
                    ReferenceHealth const a = Lookup(t, ResolveContentKey(in, pins)).health;
                    ReferenceHealth const b = Lookup(t, ResolveContentKey(in, pins, keys)).health;
                    CHECK(a.nonTank == b.nonTank && a.tank == b.tank);
                }
    }

    // The MapLevels pin is per difficulty (WP-H, dungeon difficulties E2): "36:20" pins normal Deadmines only and
    // heroic reads the owner's level; the default "36:20 36h:60" pins heroic at 60 too.
    void TestMapLevelsPerDifficulty()
    {
        std::string err;
        Table t;
        CHECK(ParseTable("20:1300:1290 60:3670:3710 60h:4120:4110", t, err));   // kDefaultReferenceHealthRows
        MapLevels pins;
        CHECK(ParseMapLevels("36:20 36h:60", pins, err));                        // kDefaultReferenceHealthMapLevels
        CHECK(pins.size() == 2 && pins.at({ 36, false }) == 20 && pins.at({ 36, true }) == 60);

        ContentInputs dm;
        dm.hasMap = true;
        dm.mapId = 36;
        // Heroic: a stock level 20 boss (before the E2 templates), a level 60 heroic template, an 80 GM's test owner.
        dm.heroic = true;
        for (std::uint8_t owner : { std::uint8_t(20), std::uint8_t(60), std::uint8_t(80) })
        {
            dm.ownerLevel = owner;
            ContentKey const k = ResolveContentKey(dm, pins);
            CHECK(k.level == 60 && k.heroic);
            CHECK(Lookup(t, k).health.nonTank == 4120);
            CHECK(Describe(k) == "level 60 heroic");
        }
        // Normal: 20 whatever the owner.
        dm.heroic = false;
        for (std::uint8_t owner : { std::uint8_t(19), std::uint8_t(60), std::uint8_t(80) })
        {
            dm.ownerLevel = owner;
            ContentKey const k = ResolveContentKey(dm, pins);
            CHECK(k.level == 20 && !k.heroic);
            CHECK(Lookup(t, k).health.nonTank == 1300);
        }

        // The old default "36:20" never pinned heroic: heroic Deadmines reads the heroic rows at the owner's level,
        // which with the single 60h row clamps to 60h (4120), not the normal 20 row.
        MapLevels normalOnly;
        CHECK(ParseMapLevels("36:20", normalOnly, err));
        dm.heroic = true;
        dm.ownerLevel = 20;
        ContentKey k = ResolveContentKey(dm, normalOnly);
        CHECK(k.level == 20 && k.heroic);
        CHECK(Lookup(t, k).health.nonTank == 4120);
        // Where the explicit heroic pin matters: with a heroic row below 60 the unpinned owner level would pick it.
        Table more;
        CHECK(ParseTable("20:1300:1290 60:3670:3710 20h:1500:1500 60h:4120:4110", more, err));
        CHECK(Lookup(more, ResolveContentKey(dm, normalOnly)).health.nonTank == 1500);
        CHECK(Lookup(more, ResolveContentKey(dm, pins)).health.nonTank == 4120);
        dm.ownerLevel = 80;
        CHECK(Lookup(more, ResolveContentKey(dm, pins)).health.nonTank == 4120);
    }

    // Mechanic::RefFlat's pure part on the shipped conf rows and pins: the row the content key picks, then the same
    // DamageSpec, rounding and clamp as a registry mechanic's Damage(pct) / TankDamage(pct) (FlatDamageFor).
    void TestRefFlat()
    {
        Table t;
        MapLevels pins;
        std::string err;
        CHECK(ParseTable("20:1300:1290 60:3670:3710 60h:4120:4110", t, err));
        CHECK(ParseMapLevels("36:20 36h:60", pins, err));
        ContentInputs dm;
        dm.hasMap = true;
        dm.mapId = 36;
        dm.ownerLevel = 19;

        // Normal Deadmines: the 20 row.
        ReferenceHealth const normal = Lookup(t, ResolveContentKey(dm, pins)).health;
        CHECK(RefFlatFor(normal, 100.f, false) == 1300);
        CHECK(RefFlatFor(normal, 100.f, true) == 1290);
        CHECK(RefFlatFor(normal, 15.f, false) == 195);
        CHECK(RefFlatFor(normal, 30.f, true) == 387);

        // Heroic Deadmines: the 60h row (pinned), whatever the owner's level.
        dm.heroic = true;
        dm.ownerLevel = 20;
        ReferenceHealth const heroic = Lookup(t, ResolveContentKey(dm, pins)).health;
        CHECK(RefFlatFor(heroic, 100.f, false) == 4120);
        CHECK(RefFlatFor(heroic, 100.f, true) == 4110);
        CHECK(RefFlatFor(heroic, 15.f, false) == 618);
        CHECK(RefFlatFor(heroic, 40.f, true) == 1644);

        // Equal to the registry's path for the same percent: Damage(pct) for a non-tank, Damage(pct).TankDamage(pct)
        // for the tank; half-up rounding (12.5% of 1290 = 161.25 -> 161; 0.5% of 1300 = 6.5 -> 7).
        for (float pct : { 0.f, 0.5f, 1.f, 5.f, 12.5f, 15.f, 20.f, 33.3f, 100.f, 250.f })
        {
            for (ReferenceHealth const& ref : { normal, heroic })
            {
                DamageSpec nonTank;
                nonTank.pctNonTank = pct;
                DamageSpec tankSpec;
                tankSpec.pctNonTank = pct;
                tankSpec.pctTank = pct;
                CHECK(static_cast<std::int32_t>(RefFlatFor(ref, pct, false)) == FlatDamageFor(nonTank, ref, false));
                CHECK(static_cast<std::int32_t>(RefFlatFor(ref, pct, true)) == FlatDamageFor(tankSpec, ref, true));
            }
        }
        CHECK(RefFlatFor(normal, 0.5f, false) == 7);
        CHECK(RefFlatFor(normal, 12.5f, true) == 161);

        // A negative percent clamps to 0 like MechanicRef::Damage; a tank flag never reads the non-tank row.
        CHECK(RefFlatFor(normal, -10.f, false) == 0);
        CHECK(RefFlatFor(heroic, -10.f, true) == 0);
        CHECK(RefFlatSpec(-10.f, false).pctTank < 0.f);
        CHECK(RefFlatSpec(-10.f, true).pctTank == 0.f);
    }

    // The shipped conf rows with the Blackrock Depths normal rows (REF, 2026-11-17: 52, 53, 55, 56 measured on top of the
    // E3 anchors): each section level reads its own row, 54 and 51 interpolate, the anchors are untouched, and the
    // 230h:60 pin sends heroic to the 60h row whatever the boss's level (normal is unpinned: one number per section).
    void TestBrdNormalRows()
    {
        std::string err;
        Table t;
        CHECK(ParseTable("20:1300:1290 52:3032:3126 53:3182:3266 55:3362:3629 56:3456:3727 60:3670:3710 60h:4120:4110",
                         t, err));
        MapLevels pins;
        CHECK(ParseMapLevels("36:20 36h:60 229:60 229h:60 230h:60", pins, err));

        struct Row { std::uint8_t level; std::uint32_t nonTank; std::uint32_t tank; };
        for (Row const& row : { Row{ 52, 3032, 3126 }, Row{ 53, 3182, 3266 }, Row{ 55, 3362, 3629 },
                                Row{ 56, 3456, 3727 }, Row{ 20, 1300, 1290 }, Row{ 60, 3670, 3710 } })
        {
            ContentInputs brd;
            brd.hasMap = true;
            brd.mapId = 230;
            brd.ownerLevel = row.level;
            brd.heroic = false;
            ContentKey const k = ResolveContentKey(brd, pins);
            CHECK(k.level == row.level && !k.heroic);
            ReferenceHealth const h = Lookup(t, k).health;
            CHECK(h.nonTank == row.nonTank);
            CHECK(h.tank == row.tank);
        }
        // No row at 54 or 51: between the neighbors (54 is the midpoint of 53 and 55).
        ReferenceHealth const h54 = Lookup(t, Key(54)).health;
        CHECK(h54.nonTank >= 3271 && h54.nonTank <= 3273);
        CHECK(h54.tank >= 3447 && h54.tank <= 3448);
        ReferenceHealth const h51 = Lookup(t, Key(51)).health;
        CHECK(h51.nonTank > 1300 && h51.nonTank < 3032);
        // Heroic Blackrock Depths: the pin reads the 60h row at any owner level.
        for (std::uint8_t owner : { std::uint8_t(52), std::uint8_t(56), std::uint8_t(60) })
        {
            ContentInputs brd;
            brd.hasMap = true;
            brd.mapId = 230;
            brd.ownerLevel = owner;
            brd.heroic = true;
            ContentKey const k = ResolveContentKey(brd, pins);
            CHECK(k.level == 60 && k.heroic);
            CHECK(Lookup(t, k).health.nonTank == 4120);
            CHECK(Lookup(t, k).health.tank == 4110);
        }
    }

    // The shipped conf rows with the Scarlet Monastery normal rows (REF, 2026-11-20: 35 and 40 measured on top of the
    // BRD rows): the four wings' bosses (levels 32, 34, 35, 37, 40) read their own level, 32, 34 and 37 interpolate
    // between rows 20, 35 and 40, and the 189h:60 pin sends heroic to the 60h row (normal is unpinned).
    void TestScarletMonasteryNormalRows()
    {
        std::string err;
        Table t;
        CHECK(ParseTable("20:1300:1290 35:2038:2072 40:2278:2307 52:3032:3126 53:3182:3266 55:3362:3629 "
                         "56:3456:3727 60:3670:3710 60h:4120:4110", t, err));
        MapLevels pins;
        CHECK(ParseMapLevels("36:20 36h:60 229:60 229h:60 230h:60 189h:60", pins, err));

        struct Row { std::uint8_t level; std::uint32_t nonTank; std::uint32_t tank; };
        for (Row const& row : { Row{ 35, 2038, 2072 }, Row{ 40, 2278, 2307 }, Row{ 20, 1300, 1290 },
                                Row{ 52, 3032, 3126 } })
        {
            ContentInputs sm;
            sm.hasMap = true;
            sm.mapId = 189;
            sm.ownerLevel = row.level;
            sm.heroic = false;
            ContentKey const k = ResolveContentKey(sm, pins);
            CHECK(k.level == row.level && !k.heroic);
            ReferenceHealth const h = Lookup(t, k).health;
            CHECK(h.nonTank == row.nonTank);
            CHECK(h.tank == row.tank);
        }
        // Levels 32, 34 and 37 have no row: between the neighbors, rising with the level, and on the line between
        // rows 20 and 35 (32, 34) or 35 and 40 (37) to within a point.
        ReferenceHealth const h32 = Lookup(t, Key(32)).health;
        ReferenceHealth const h34 = Lookup(t, Key(34)).health;
        ReferenceHealth const h37 = Lookup(t, Key(37)).health;
        CHECK(h32.nonTank > 1300 && h32.nonTank < h34.nonTank && h34.nonTank < 2038 && h37.nonTank > 2038);
        CHECK(h37.nonTank < 2278);
        CHECK(h32.tank > 1290 && h32.tank < h34.tank && h34.tank < 2072 && h37.tank > 2072 && h37.tank < 2307);
        // 20 -> 35 is 738 over 15 levels (non-tank): 32 = 1300 + 12 * 49.2 = 1890.4, 34 = 1300 + 14 * 49.2 = 1988.8;
        // 35 -> 40 is 240 over 5: 37 = 2038 + 2 * 48 = 2134.
        CHECK(h32.nonTank >= 1890 && h32.nonTank <= 1891);
        CHECK(h34.nonTank >= 1988 && h34.nonTank <= 1989);
        CHECK(h37.nonTank >= 2133 && h37.nonTank <= 2135);
        // The BRD rows are untouched by the new ones: 52 and up read the same numbers as before.
        CHECK(Lookup(t, Key(56)).health.nonTank == 3456);
        // Heroic Scarlet Monastery: the pin reads the 60h row at any owner level.
        for (std::uint8_t owner : { std::uint8_t(32), std::uint8_t(40), std::uint8_t(60) })
        {
            ContentInputs sm;
            sm.hasMap = true;
            sm.mapId = 189;
            sm.ownerLevel = owner;
            sm.heroic = true;
            ContentKey const k = ResolveContentKey(sm, pins);
            CHECK(k.level == 60 && k.heroic);
            CHECK(Lookup(t, k).health.nonTank == 4120);
            CHECK(Lookup(t, k).health.tank == 4110);
        }
    }

    // Ragefire Chasm (the Ragefire Chasm build, WP-H, handoff 7 #3 A): the level 16 row, and the proof that it moves no
    // other map. The lookup clamps below the first row, so without it a level 16 boss read the level 20 row.
    void TestRagefireChasmNormalRows()
    {
        char const* const oldRows = "20:1300:1290 35:2038:2072 40:2278:2307 52:3032:3126 53:3182:3266 55:3362:3629 "
                                    "56:3456:3727 60:3670:3710 60h:4120:4110";
        char const* const newRows = "16:1100:1080 20:1300:1290 35:2038:2072 40:2278:2307 52:3032:3126 53:3182:3266 "
                                    "55:3362:3629 56:3456:3727 60:3670:3710 60h:4120:4110";
        char const* const pinText = "36:20 36h:60 33:20 33h:60 289:60 289h:60 329:60 329h:60 229:60 229h:60 230h:60 "
                                    "189h:60 389h:60";
        std::string err;
        Table before;
        Table after;
        MapLevels pins;
        CHECK(ParseTable(oldRows, before, err));
        CHECK(ParseTable(newRows, after, err));
        CHECK(ParseMapLevels(pinText, pins, err));
        CHECK(after.normal.size() == before.normal.size() + 1);
        CHECK(after.heroic.size() == 1 && after.heroic[0].health.nonTank == 4120);

        auto resolve = [&pins](std::uint32_t mapId, std::uint8_t owner, bool heroic)
        {
            ContentInputs in;
            in.hasMap = true;
            in.mapId = mapId;
            in.ownerLevel = owner;
            in.heroic = heroic;
            return ResolveContentKey(in, pins);
        };

        // Ragefire Chasm normal: the level 16 bosses read the new row; 17 to 19 rise to the level 20 row; the lower
        // adds (levels 13 to 15) clamp to the first row.
        ReferenceHealth const rfc = Lookup(after, resolve(389, 16, false)).health;
        CHECK(rfc.nonTank == 1100 && rfc.tank == 1080);
        CHECK(Lookup(before, resolve(389, 16, false)).health.nonTank == 1300);  // the clamp this row replaces
        ReferenceHealth const l17 = Lookup(after, Key(17)).health;
        ReferenceHealth const l19 = Lookup(after, Key(19)).health;
        CHECK(l17.nonTank > 1100 && l17.nonTank < l19.nonTank && l19.nonTank < 1300);
        CHECK(Lookup(after, Key(20)).health.nonTank == 1300 && Lookup(after, Key(20)).health.tank == 1290);
        CHECK(Lookup(after, Key(13)).health.nonTank == 1100 && Lookup(after, Key(1)).health.tank == 1080);
        // 16 -> 20 is 200 over 4 levels: 17 = 1150, 18 = 1200, 19 = 1250 (non-tank)
        CHECK(l17.nonTank == 1150 && Lookup(after, Key(18)).health.nonTank == 1200 && l19.nonTank == 1250);
        // Ragefire Chasm heroic: the pin reads the 60h row at any owner level (a level 16 add included)
        for (std::uint8_t owner : { std::uint8_t(16), std::uint8_t(60) })
        {
            ContentKey const k = resolve(389, owner, true);
            CHECK(k.level == 60 && k.heroic);
            CHECK(Lookup(after, k).health.nonTank == 4120 && Lookup(after, k).health.tank == 4110);
        }

        // No other map moves. Every dungeon that runs boss mechanics resolves to a level the new row cannot touch:
        // Deadmines (bosses and kit units at levels 17 to 21) and Shadowfang Keep (20 to 21) are pinned to row 20 on
        // normal and to row 60h on heroic; every other map's mechanics owners are level 20 or above. So the same
        // content key reads the same numbers before and after for each of them.
        for (std::uint32_t mapId : { 36u, 33u })
            for (std::uint8_t owner = 1; owner <= 25; ++owner)
                for (bool heroic : { false, true })
                {
                    ReferenceHealth const a = Lookup(before, resolve(mapId, owner, heroic)).health;
                    ReferenceHealth const b = Lookup(after, resolve(mapId, owner, heroic)).health;
                    CHECK(a.nonTank == b.nonTank && a.tank == b.tank);
                }
        for (std::uint32_t mapId : { 189u, 229u, 230u, 289u, 329u })
            for (std::uint8_t owner = 20; owner <= 62; ++owner)
                for (bool heroic : { false, true })
                {
                    ReferenceHealth const a = Lookup(before, resolve(mapId, owner, heroic)).health;
                    ReferenceHealth const b = Lookup(after, resolve(mapId, owner, heroic)).health;
                    CHECK(a.nonTank == b.nonTank && a.tank == b.tank);
                }
        // Heroic never reads a normal row below 60h (the h rows are untouched), whatever the owner's level.
        for (std::uint8_t owner = 1; owner <= 62; ++owner)
        {
            ReferenceHealth const a = Lookup(before, Key(owner, true)).health;
            ReferenceHealth const b = Lookup(after, Key(owner, true)).health;
            CHECK(a.nonTank == b.nonTank && a.tank == b.tank);
        }
        // The only owner levels that differ are 1 to 19 on a normal key with no pin (the open world, a `.mech test`
        // owner at a GM level of 1 to 19, a level 1 to 19 sim): 20 and up read the same numbers.
        for (std::uint8_t owner = 20; owner <= 62; ++owner)
        {
            ReferenceHealth const a = Lookup(before, Key(owner)).health;
            ReferenceHealth const b = Lookup(after, Key(owner)).health;
            CHECK(a.nonTank == b.nonTank && a.tank == b.tank);
        }
    }
}

namespace
{
    // Zul'Gurub BM-Z1 (HANDOFF §3.2.4, §7 #5 C): BossMechanics.ReferenceHealth.MapTiers. Normal Zul'Gurub (309) is
    // tuned on the level 60 raid reference (60h, 4,120 / 4,110), which a MapLevels pin cannot reach (it pins the level,
    // the tier follows the map: normal row 60, 3,670); heroic 309 reads 60h too. Ahead of MapLevels, behind EntryKeys.
    void TestMapTiers()
    {
        MapTiers tiers;
        std::string err;
        CHECK(ParseMapTiers("", tiers, err) && tiers.empty());
        CHECK(ParseMapTiers(" ,; ", tiers, err) && tiers.empty());
        CHECK(ParseMapTiers("309:60h 309h:60h", tiers, err));         // the shipped default
        CHECK(err.empty() && tiers.size() == 2);
        CHECK(tiers.at({ 309, false }).level == 60 && tiers.at({ 309, false }).heroic);
        CHECK(tiers.at({ 309, true }).level == 60 && tiers.at({ 309, true }).heroic);
        CHECK(tiers.at({ 309, false }).empoweredLevel == 0);
        CHECK(FormatMapTiers(tiers) == "309:60h 309h:60h");
        CHECK(ParseMapTiers("309H:60H,409:60;531:60e2", tiers, err));
        CHECK(tiers.at({ 309, true }).heroic && !tiers.at({ 409, false }).heroic);
        CHECK(tiers.at({ 531, false }).empoweredLevel == 2 && tiers.at({ 531, false }).heroic);
        CHECK(FormatMapTiers(tiers) == "309h:60h 409:60 531:60e2");
        MapTiers back;
        CHECK(ParseMapTiers(FormatMapTiers(tiers), back, err) && FormatMapTiers(back) == FormatMapTiers(tiers));
        // Malformed: left empty, err names the entry.
        CHECK(!ParseMapTiers("309:60h 309h:6x", tiers, err));
        CHECK(tiers.empty() && err.find("309h:6x") != std::string::npos);
        for (char const* bad : { "309", "309:", ":60h", "h:60h", "309:0", "309:0h", "309:256", "309:60h:1",
                 "-309:60", "309:60e0", "309:60x", "309x:60h", "309:60h 309:60", "309h:60 309H:60h" })
        {
            CHECK(!ParseMapTiers(bad, tiers, err));
            CHECK(tiers.empty() && !err.empty());
        }

        CHECK(ParseMapTiers("309:60h 309h:60h", tiers, err));
        MapLevels pins;
        CHECK(ParseMapLevels("36:20 36h:60 309:60", pins, err));
        EntryKeys keys;
        CHECK(ParseEntryKeys("6109:60h 12397:55", keys, err));
        Table t;
        CHECK(ParseTable("16:1100:1080 20:1300:1290 60:3670:3710 60h:4120:4110", t, err));

        // Normal Zul'Gurub: a level 63 boss, a level 60 GM's test owner and a level 1 stalker all read 60h.
        ContentInputs zg;
        zg.hasMap = true;
        zg.mapId = 309;
        for (std::uint8_t owner : { std::uint8_t(63), std::uint8_t(60), std::uint8_t(1), std::uint8_t(0) })
        {
            zg.ownerLevel = owner;
            ContentKey const k = ResolveContentKey(zg, pins, keys, tiers);
            CHECK(k.level == 60 && k.heroic && k.empoweredLevel == 0);
            ReferenceHealth const ref = Lookup(t, k).health;
            CHECK(ref.nonTank == 4120 && ref.tank == 4110);
            CHECK(Lookup(t, k).tier == Tier::Heroic);
        }
        // The MapLevels pin 309:60 alone (no tier pins) reads normal row 60: 11% under the raid reference.
        zg.ownerLevel = 63;
        CHECK(Lookup(t, ResolveContentKey(zg, pins, keys)).health.nonTank == 3670);
        // Heroic Zul'Gurub (raid difficulty 2: Map::IsHeroic): 60h too.
        zg.heroic = true;
        ContentKey k = ResolveContentKey(zg, pins, keys, tiers);
        CHECK(k.level == 60 && k.heroic);
        CHECK(Lookup(t, k).health.nonTank == 4120);
        // An empowered level passes through a tier pin that names none (as an entry key's).
        zg.empoweredLevel = 3;
        CHECK(ResolveContentKey(zg, pins, keys, tiers).empoweredLevel == 3);
        zg.empoweredLevel = 0;
        // An entry key still wins over a tier pin (a creature keyed by entry on map 309).
        zg.ownerEntries = { 12397 };
        k = ResolveContentKey(zg, pins, keys, tiers);
        CHECK(k.level == 55 && !k.heroic);
        zg.ownerEntries.clear();
        // Other maps are untouched: Deadmines' level pins, an unpinned map's owner level, the open world.
        ContentInputs dm;
        dm.hasMap = true;
        dm.mapId = 36;
        dm.ownerLevel = 21;
        k = ResolveContentKey(dm, pins, keys, tiers);
        CHECK(k.level == 20 && !k.heroic);
        dm.heroic = true;
        k = ResolveContentKey(dm, pins, keys, tiers);
        CHECK(k.level == 60 && k.heroic);
        ContentInputs world;
        world.hasMap = true;
        world.mapId = 0;
        world.ownerLevel = 58;
        k = ResolveContentKey(world, pins, keys, tiers);
        CHECK(k.level == 58 && !k.heroic);
        // No map: never pinned (map id 309 by accident included).
        ContentInputs none;
        none.mapId = 309;
        none.ownerLevel = 45;
        k = ResolveContentKey(none, pins, keys, tiers);
        CHECK(k.level == 45 && !k.heroic);
        // A tier pin for one difficulty only leaves the other on the old rules (309h only: normal reads its MapLevels
        // pin, row 60).
        MapTiers heroicOnly;
        CHECK(ParseMapTiers("309h:60h", heroicOnly, err));
        zg.heroic = false;
        CHECK(Lookup(t, ResolveContentKey(zg, pins, keys, heroicOnly)).health.nonTank == 3670);
        zg.heroic = true;
        CHECK(Lookup(t, ResolveContentKey(zg, pins, keys, heroicOnly)).health.nonTank == 4120);
        // The §3.6 reference percents at 60h: 5% = 206, 10% = 412, 40% tank = 1,644 (RefFlatFor rounding).
        ReferenceHealth const raid = Lookup(t, ResolveContentKey(zg, pins, keys, tiers)).health;
        CHECK(RefFlatFor(raid, 5.f, false) == 206);
        CHECK(RefFlatFor(raid, 10.f, false) == 412);
        CHECK(RefFlatFor(raid, 30.f, false) == 1236);
        CHECK(RefFlatFor(raid, 40.f, true) == 1644);
    }
}

int main()
{
    TestStubFormat();
    TestKeyedParse();
    TestBadEntries();
    TestLookup();
    TestDescribe();
    TestMapLevels();
    TestContentKey();
    TestEntryKeys();
    TestMapLevelsPerDifficulty();
    TestRefFlat();
    TestBrdNormalRows();
    TestScarletMonasteryNormalRows();
    TestRagefireChasmNormalRows();
    TestMapTiers();
    return Report("ref_health_test");
}
