// Standalone tests for the boss health trace (src/MechanicHpTrace.h, `.mech hptrace`): the line format, the one
// decimal percent, the interval clamp and the tick grid. Build: tests/run.sh.

#include "check.h"
#include "MechanicHpTrace.h"
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace BossMechanics;

namespace
{
    void TestPct()
    {
        CHECK(HpTrace::FormatPct(63.4f) == "63.4");
        CHECK(HpTrace::FormatPct(63.44f) == "63.4");
        CHECK(HpTrace::FormatPct(63.46f) == "63.5");
        CHECK(HpTrace::FormatPct(100.f) == "100.0");
        CHECK(HpTrace::FormatPct(0.f) == "0.0");
        CHECK(HpTrace::FormatPct(-3.f) == "0.0");
        CHECK(HpTrace::FormatPct(150.f) == "100.0");
        CHECK(HpTrace::FormatPct(std::nanf("")) == "0.0");
        CHECK(HpTrace::FormatSeconds(35000) == "35.0");
        CHECK(HpTrace::FormatSeconds(1250) == "1.2" || HpTrace::FormatSeconds(1250) == "1.3");
        CHECK(HpTrace::FormatSeconds(-5) == "0.0");
    }

    void TestClamp()
    {
        CHECK(HpTrace::ClampIntervalS(0) == 1);
        CHECK(HpTrace::ClampIntervalS(1) == 1);
        CHECK(HpTrace::ClampIntervalS(5) == 5);
        CHECK(HpTrace::ClampIntervalS(60) == 60);
        CHECK(HpTrace::ClampIntervalS(61) == 60);
        CHECK(HpTrace::ClampIntervalS(4000000000u) == 60);
        CHECK(HpTrace::kDefaultIntervalS == 5);
    }

    void TestLine()
    {
        HpTrace::Sample s;
        s.mapId = 429;
        s.instanceId = 3;
        s.entry = 11492;
        s.name = "Alzzin the Wildshaper";
        s.sinceBeginMs = 35000;
        s.hpPct = 63.4f;
        s.adds = { { 11491, 80.f }, { 13022, 12.5f } };
        CHECK(HpTrace::FormatLine(s) == "hp-trace map=429 inst=3 boss=11492 \"Alzzin the Wildshaper\" t=35.0 hp=63.4 "
            "adds=2 addhp=11491:80.0,13022:12.5 event=tick");

        s.adds.clear();
        s.hpPct = 0.f;
        s.event = HpTrace::Event::Kill;
        CHECK(HpTrace::FormatLine(s) == "hp-trace map=429 inst=3 boss=11492 \"Alzzin the Wildshaper\" t=35.0 hp=0.0 "
            "adds=0 addhp=- event=kill");

        s.hpPct.reset();
        s.name = "?";
        s.sinceBeginMs = 0;
        s.event = HpTrace::Event::End;
        CHECK(HpTrace::FormatLine(s) == "hp-trace map=429 inst=3 boss=11492 \"?\" t=0.0 hp=na adds=0 addhp=- "
            "event=end");

        CHECK(std::string(HpTrace::EventName(HpTrace::Event::Begin)) == "begin");
        CHECK(std::string(HpTrace::EventName(HpTrace::Event::Wipe)) == "wipe");

        // Six adds are listed; a seventh switches to the sum (dead or bad values count 0, over 100 counts 100).
        std::vector<std::pair<std::uint32_t, float>> adds(6, { 7, 50.f });
        CHECK(HpTrace::FormatAdds(adds) == "7:50.0,7:50.0,7:50.0,7:50.0,7:50.0,7:50.0");
        adds.push_back({ 8, 25.5f });
        CHECK(HpTrace::FormatAdds(adds) == "sum:325.5");
        adds.push_back({ 9, -4.f });
        adds.push_back({ 9, 140.f });
        CHECK(HpTrace::FormatAdds(adds) == "sum:425.5");
    }

    void TestDue()
    {
        std::uint32_t const iv = 5000;
        std::int64_t const begin = 100000;
        std::int64_t next = HpTrace::FirstDue(begin, iv);
        CHECK(next == 105000);

        // Not due before the step; due at it, once.
        CHECK(!HpTrace::Due(next, 104999, iv));
        CHECK(next == 105000);
        CHECK(HpTrace::Due(next, 105000, iv));
        CHECK(next == 110000);
        CHECK(!HpTrace::Due(next, 105000, iv));

        // A late update (map ticks of 50-150 ms) keeps the grid: no drift.
        CHECK(HpTrace::Due(next, 110120, iv));
        CHECK(next == 115000);
        CHECK(!HpTrace::Due(next, 114990, iv));
        CHECK(HpTrace::Due(next, 115001, iv));
        CHECK(next == 120000);

        // A stall over several steps logs once, then the next grid step after now.
        CHECK(HpTrace::Due(next, 133000, iv));
        CHECK(next == 135000);
        CHECK(!HpTrace::Due(next, 134999, iv));

        // Every map tick of 100 ms over a minute: exactly one line per 5 s and none twice.
        next = HpTrace::FirstDue(0, iv);
        int lines = 0;
        for (std::int64_t now = 0; now <= 60000; now += 100)
            if (HpTrace::Due(next, now, iv))
                ++lines;
        CHECK(lines == 12);

        // A shorter interval pulls a far step in; a longer one keeps the old step, then steps by the new interval.
        next = 200000;
        CHECK(!HpTrace::Due(next, 150000, 1000));
        CHECK(next == 151000);
        CHECK(HpTrace::Due(next, 151000, 1000));
        CHECK(next == 152000);
        CHECK(HpTrace::Due(next, 152000, 60000));
        CHECK(next == 212000);

        // Trace turned on mid encounter: the old step is in the past, one line now.
        next = HpTrace::FirstDue(0, iv);
        CHECK(HpTrace::Due(next, 47300, iv));
        CHECK(next == 50000);

        // A zero interval never spins.
        next = 10;
        CHECK(HpTrace::Due(next, 10, 0));
        CHECK(next == 11);
    }
}

int main()
{
    TestPct();
    TestClamp();
    TestLine();
    TestDue();
    return Report("hp_trace_test");
}
