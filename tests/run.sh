#!/usr/bin/env bash
# Builds and runs the standalone mod-boss-mechanics tests with the host compiler.
# Pure headers only (src/MechanicGeometry.h, src/MechanicMath.h, src/MechanicSolver.h, src/MechanicFallibility.h,
# src/BossMechanicsIds.h, src/MechanicAssign.h, src/MechanicRoute.h, src/MechanicViewRules.h, src/MechanicDrill.h,
# src/MechanicDrillPlan.h, src/MechanicLockRules.h, src/MechanicLeaks.h, src/MechanicCost.h, src/MechanicLanding.h,
# src/MechanicDescriptor.h, src/MechanicDescriptorPresets.h, src/MechanicRoleRules.h, src/MechanicDispelRules.h,
# src/MechanicKickRules.h, src/MechanicTargetRules.h, src/MechanicRefHealth.h, src/MechanicJump.h,
# src/MechanicTauntSwap.h, src/MechanicPass.h, src/MechanicFront.h, src/MechanicHide.h, src/MechanicGaze.h,
# src/MechanicQuiet.h, src/MechanicZoneSet.h, src/MechanicTogether.h, src/ZulGurubDrillTags.h (zg_bmz1_test, BM-Z1),
# src/MechanicSearch.h, src/MechanicScreen.h, src/MechanicAimOff.h (zg_bmz2_test, BM-Z2), src/MechanicPools.h
# (zg_bmz3_test, BM-Z3), the Zul'Gurub drills (zg_drill_test, G1),
# src/MechanicHealReadCache.h (sm_lib_fix_test: the SM heroic Library fixes 3-5; fallout_fix_test: the drag-out
# wide pass and clip, DragOutCapped, crossing routes; gnomer_must_meet_test: the HEROIC-12 MustMeet Fallback;
# gnomer_bmg_test: the BM-G rules in MechanicDescriptor.h, MechanicLockRules.h,
# MechanicAssign.h, MechanicSolver.h); stockade_bms_test: the Stormwind Stockade BM-S additions,
# src/MechanicSpreadRange.h (a Spread radius per player, F33) and the frontal protect list in MechanicViewRules.h and
# MechanicDescriptor.h (F51); stockade_drill_test: the Stormwind Stockade drills (G1: `stockade-shapes`,
# `stockade-lights`, the program drills `stockade-risen` and `stockade-duels`);
# clear_line_test: the Dire Maul BM-D3 clear line and farthest pick (src/MechanicClearLine.h), Hide::FirstOnLane;
# dm_bmd1_test: the Dire Maul BM-D1 conditions, Who::Weapon / Who::Spell, the middle claim tier and Park + drag-out;
# hp_trace_test: the boss health trace (src/MechanicHpTrace.h, `.mech hptrace`);
# dire_maul_drill_test: the Dire Maul East drills (G1-E: `dire-maul-east-shapes`, the program drill `dire-maul-pimgib`);
#   and the West drills (G1-W: `dire-maul-west-shapes`, `dire-maul-die-together`, `dire-maul-kalendris`);
# wc_bmw1_test: the Wailing Caverns BM-W1 marker phase (MechanicJudge.h), frontal aims (MechanicViewRules.h) and the
#   longest ray drop spot (MechanicDropSpot.h);
# wc_drill_test: the Wailing Caverns drills (G1-A: `wailing-caverns-shapes` row 1, the drill-only step `dream`, the
#   portal's bot order, the cast watch's verdicts; G1-B: rows 2-10, one heroic fight a cycle);
# tests/brain_model.h models the brain's step cycle on them): no server build needed. drill_parse_test runs every
# drill program's steps through the `.mech test` parser itself, extracted from src/MechanicCommand.cpp by
# tests/extract_parse.awk into parse_extract.inc and compiled against the test's stand-ins for the server types.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(dirname "$here")"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT

CXX="${CXX:-g++}"
status=0
awk -f "$here/extract_parse.awk" "$root/src/MechanicCommand.cpp" > "$out/parse_extract.inc"
for test in geometry_test math_test barrage_test solver_test solver_m3_test assign_test judge_test drill_test \
    drill_plan_test route_test view_rules_test lock_rules_test bot_stats_test leak_fire_test crowd_test \
    fight_test descriptor_test role_rules_test dispel_rules_test kick_rules_test drop_spot_test \
    target_rules_test ref_health_test hunt_test decoy_test scholo_shapes_test strat_followups_test \
    lethal_test jump_test brs_followups_test taunt_swap_test pass_test front_test brs_upper_followups_test \
    brd_shapes_test descriptor_ds_test hide_test sm_shapes_test sm_drill_test sm2_drill_test rfc_drill_test \
    nopath_test zf_bm1_test zf_drill_test zf_heal_read_cache_test gnomer_bmg_test gnomer_drill_test \
    uldaman_drill_test world_bosses_drill_test zg_bmz1_test zg_bmz2_test zg_bmz3_test zg_drill_test \
    fallout_fix_test sm_lib_fix_test gnomer_must_meet_test stockade_bms_test stockade_drill_test \
    clear_line_test dm_bmd1_test dm_bmd2_test dire_maul_drill_test hp_trace_test wc_bmw1_test wc_drill_test \
    drill_parse_test; do
  "$CXX" -std=c++20 -Wall -Wextra -Werror -O1 -I "$root/src" -I "$here" -I "$out" "$here/$test.cpp" -o "$out/$test"
  if ! "$out/$test"; then
    status=1
  fi
done
# A cast's unit target pointer goes stale while a missile flies (Uldaman DIAG-2 segfault): outside the cast's own hooks
# (the dispel and interrupt hooks run inside the cast), read it through LiveCastTarget (src/MechanicBotCastTarget.h).
stale="$(grep -n "m_targets.GetUnitTarget()" "$root"/src/*.cpp "$root"/src/*.h \
    | grep -v -e "^$root/src/MechanicBotDispel.cpp:" -e "^$root/src/MechanicBotInterrupt.cpp:" || true)"
if [ -n "$stale" ]; then
  echo "FAIL: raw m_targets.GetUnitTarget() outside the cast hooks; use LiveCastTarget:"
  echo "$stale"
  status=1
fi
exit $status
