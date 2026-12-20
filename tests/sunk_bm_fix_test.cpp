// Standalone tests for the Sunken Temple F-1b fixes to shared BM rules:
// - R-1 ruling #9 B, src/MechanicJudge.h AddBackFactionSwapped: a player the Avatar's Cause Insanity (a
//   SPELL_AURA_MOD_FACTION aura) made friendly to the resolve caster is added back to the enemy area search's list,
//   so the swap is no immunity to the registry's hits; never a pet, a dead player, another phase or a duplicate;
// - D5 F75, src/MechanicViewRules.h BlockingMembers: a member the descriptor aims a remembered frontal at (the
//   Avatar's carriers, FrontalAimEntry::ForUnit) never blocks the tank's re-facing, so the aim can turn the cone onto
//   the carriers; every other member still blocks, and with no aimed members the member list is unchanged.
// Build: tests/run.sh (alias `sunk`).

#include "check.h"
#include "MechanicGeometry.h"
#include "MechanicJudge.h"
#include "MechanicSolver.h"
#include "MechanicViewRules.h"
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace BossMechanics;
using Geo::Vec3;
namespace VR = BossMechanics::ViewRules;

namespace
{
    constexpr float kMargin = 0.75f;
    constexpr float kSlackDeg = 15.f;

    // ---- ruling #9 B: the faction-swapped player ----

    void TestAddBack()
    {
        // The insane player: a player, alive, wearing the faction aura, friendly to the caster, in its phase, not
        // listed by the enemy search: added back.
        CHECK(Judge::AddBackFactionSwapped(true, true, true, true, true, false));
        // Already listed (the aura left him hostile, as faction 14 would): never twice.
        CHECK(!Judge::AddBackFactionSwapped(true, true, true, true, true, true));
        // A plain friendly player (no faction aura): the search's own rule stands.
        CHECK(!Judge::AddBackFactionSwapped(true, true, false, true, true, false));
        // Hostile but not listed (out of reach, unseen): not the faction's doing, left out.
        CHECK(!Judge::AddBackFactionSwapped(true, true, true, false, true, false));
        // Dead, another phase (the dream), or not a player.
        CHECK(!Judge::AddBackFactionSwapped(true, false, true, true, true, false));
        CHECK(!Judge::AddBackFactionSwapped(true, true, true, true, false, false));
        CHECK(!Judge::AddBackFactionSwapped(false, true, true, true, true, false));

        // Once added, the filter judges him like anyone else (Judge::KeepResolveTarget): inside an eligible shape he
        // is hit; outside, or the tank exempted, he is not.
        Judge::Candidate c;
        c.alive = true;
        c.playerControlled = true;      // GetCharmerOrOwnerPlayerOrPlayerItself: a player, insane or not
        c.player = true;
        c.inside = true;
        c.eligible = true;
        CHECK(Judge::KeepResolveTarget(Kind::Zone, c));
        CHECK(Judge::KeepResolveTarget(Kind::RunOut, c));      // RegistryHit's carrier pass (Nova, the drink)
        CHECK(Judge::KeepResolveTarget(Kind::Frontal, c));
        c.inside = false;
        CHECK(!Judge::KeepResolveTarget(Kind::Zone, c));
        c.inside = true;
        c.tankExempted = true;
        CHECK(!Judge::KeepResolveTarget(Kind::Frontal, c));
    }

    // ---- D5 F75: an aimed member never blocks ----

    // The Avatar at the origin; Drain Blood a 90 degree cone of 20 yd on his facing (D5's kConeDeg, kConeLengthYd).
    std::vector<Shape> Drain()
    {
        return { Shape::Cone(90.f, 20.f) };
    }

    Vec3 At(float bearingDeg, float yd)
    {
        float const b = Geo::DegToRad(bearingDeg);
        return { yd * std::cos(b), yd * std::sin(b), 0.f };
    }

    void TestBlockingMembers()
    {
        std::uint64_t const carrier = 0x10;
        std::uint64_t const healer = 0x20;
        std::uint64_t const dps = 0x30;
        std::vector<VR::MemberSpot> const members{ { carrier, At(0.f, 8.f) }, { healer, At(180.f, 15.f) },
            { dps, At(200.f, 4.f) } };

        // No aimed members: every spot, in order (the M3 and BM-S behavior unchanged).
        std::vector<Vec3> const all = VR::BlockingMembers(members, {});
        CHECK(all.size() == 3u);
        for (std::size_t i = 0; i < all.size() && i < members.size(); ++i)
            CHECK(all[i].x == members[i].p.x && all[i].y == members[i].p.y);
        // The carrier aimed: he no longer blocks; the others do. An aimed guid not in the group changes nothing.
        std::vector<Vec3> const blocking = VR::BlockingMembers(members, { carrier, 0x99 });
        CHECK(blocking.size() == 2u);
        for (Vec3 const& p : blocking)
            CHECK(!(p.x == members[0].p.x && p.y == members[0].p.y));

        // The tank stands east of him (he faces east): the cone holds the carrier.
        Vec3 const boss{ 0.f, 0.f, 0.f };
        Vec3 const tankEast = At(0.f, 3.f);
        std::vector<VR::ProtectedUnit> const aims{ { members[0].p, 1.f } };
        // Before F75 (every member blocks): the carrier in the cone is a member hit, and the east point is refused.
        VR::FrontalScore const before = VR::ScoreFrontal(Drain(), boss, tankEast, all, {}, kMargin, kSlackDeg, aims);
        CHECK(before.members && before.aim == 1.f);
        // After: no member hit, the aim counted, nothing more to want.
        VR::FrontalScore const after = VR::ScoreFrontal(Drain(), boss, tankEast, blocking, {}, kMargin, kSlackDeg,
            aims);
        CHECK(!after.members && after.aim == 1.f);
        CHECK(!VR::RefaceWanted(after, 1.f));
        // Facing north the carrier is outside: the tank wants to turn, and the east point ranks as a gain.
        Vec3 const tankNorth = At(90.f, 3.f);
        VR::FrontalScore const north = VR::ScoreFrontal(Drain(), boss, tankNorth, blocking, {}, kMargin, kSlackDeg,
            aims);
        CHECK(!north.members && north.aim == 0.f && VR::RefaceWanted(north, 1.f));
        std::vector<VR::FrontalScore> const candidates{ after, before };
        std::vector<std::size_t> const order = VR::RefaceOrder(candidates, north);
        CHECK(!order.empty() && order.front() == 0u);
        for (std::size_t i : order)
            CHECK(i != 1u);     // a point whose cone holds a non-aimed member is never taken
        // A non-aimed member in the cone still blocks: the healer east of him.
        std::vector<VR::MemberSpot> const crowded{ { carrier, At(0.f, 8.f) }, { healer, At(5.f, 12.f) } };
        VR::FrontalScore const held = VR::ScoreFrontal(Drain(), boss, tankEast,
            VR::BlockingMembers(crowded, { carrier }), {}, kMargin, kSlackDeg, aims);
        CHECK(held.members);
    }

    // RF-1B n2: the add-back walks the map's players only on a dungeon or raid map (an open-world map's list is the
    // continent's), and the aura test comes before the list search.
    void TestAddBackScope()
    {
        std::ifstream in(std::filesystem::path(__FILE__).parent_path().parent_path() / "src" / "MechanicResolve.cpp");
        std::stringstream text;
        text << in.rdbuf();
        std::string const src = text.str();
        std::size_t const fn = src.find("void AddFactionSwapped(std::list<WorldObject*>& targets)");
        CHECK(fn != std::string::npos);
        std::size_t const gate = src.find("|| !caster->GetMap()->IsDungeon())", fn);
        std::size_t const walk = src.find("caster->GetMap()->GetPlayers()", fn);
        std::size_t const aura = src.find("!player->HasAuraType(SPELL_AURA_MOD_FACTION)", fn);
        std::size_t const listed = src.find("std::find(targets.begin(), targets.end(), player)", fn);
        CHECK(gate != std::string::npos && walk != std::string::npos && gate < walk);
        CHECK(aura != std::string::npos && listed != std::string::npos && aura < listed);
    }
}

int main()
{
    TestAddBack();
    TestBlockingMembers();
    TestAddBackScope();
    return Report("sunk_bm_fix_test");
}
