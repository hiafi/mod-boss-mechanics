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
# razorfen_kraul_drill_test: the Razorfen Kraul drills (G1: `razorfen-kraul-shapes` rows 1-11, the drill-only step
#   `clone`, `cast by=twin|flip=1`, cone drop/judge=clear; the program drill `razorfen-kraul-banner`);
# razorfen_kraul_bmr1_test: the Razorfen Kraul BM-R1 additions (the Pass rank by stacks in MechanicPass.h, the Soak
#   health key in MechanicAssign.h, the strict HoldStill rules in MechanicQuiet.h);
# blackfathom_deeps_bmb1_test, _bmb2_test, _drill_test: the Blackfathom Deeps BM-B1 links and bot conditions
#   (src/MechanicLinks.h, src/MechanicBotCondition.h), the BM-B2 pool depth (src/MechanicDepth.h), the G1 drills
#   (`blackfathom-deeps-shapes`, `-rocks`, `-static`);
# mara_bmma1_test: the Maraudon BM-MA1 additions (LaneBuilder::Pattern's PatternLanes in MechanicMath.h, the claim
#   window in MechanicViewRules.h and MechanicSolver.h, a drop on a moving preferred spot);
# mara_drill_test: the Maraudon G1 drills (`maraudon-shapes` rows 1-9, the GM drill `maraudon-mother`, the 256-cap
#   measure; the grammar's open=, crossopen=, window=, lift=near and ally=1 lines);
# pool_crossing_test: bot pool crossing A + B (ViewRules::CrossableByDefault in MechanicViewRules.h; the health
#   gate: CrossDamage, CrossAffordable, CrossRestHealthOk in MechanicSolver.h, CrossSpareHealth, BackPath and the
#   Route gate in MechanicRoute.h);
# sunk_knock_test: the Sunken Temple BM-ST1 drill step `knock` (Drill::ParseKnock and the pure halves of ScheduleKnock:
#   Gale's gusts, Turn Back's throw by cluster count, the judges);
# sunk_drill_test: the Sunken Temple G1 drills (`sunken-temple-shapes` rows 1-7, the GM drill `sunken-temple-wardens`,
#   the two worlds' side combinations, the 256-cap measure);
# sunk_bm_fix_test: the Sunken Temple F-1b shared-rule fixes (Judge::AddBackFactionSwapped in MechanicJudge.h, a
#   faction-swapped player kept in the resolve, on dungeon and raid maps only; ViewRules::BlockingMembers in
#   MechanicViewRules.h, an aimed member never blocks the tank's re-facing; CLEAR1 Detail::ParkUnmet, an unmet Park
#   in the Fallback and RegionRoute; R-ST2 B Desc::KeepsControl, the controls bots never break);
# mcore_clear_behind_test: the Molten Core BM-MC1 clean ground behind a player (src/MechanicClearBehind.h, the solver's
#   flights in MechanicSolver.h: a run over pools, a throw, lava, walls, the caps and their cost; the drill step
#   `flight`);
# mcore_heal_weight_test: the BM-MC1 heal rank by stacks (src/MechanicHealWeight.h);
# tests/brain_model.h models the brain's step cycle on them): no server build needed. drill_parse_test runs every
# drill program's steps through the `.mech test` parser itself, extracted from src/MechanicCommand.cpp by
# tests/extract_parse.awk into parse_extract.inc and compiled against the test's stand-ins for the server types.
#
# usage: run.sh [-j N] [filter]
#   filter  a dungeon alias (`run.sh wailing_caverns`; `run.sh --aliases` lists them) or an extended regex matched
#           (unanchored) against each test name, e.g. `run.sh '^wc_'`; no filter runs every test. A filter matching no
#           test is a usage error (exit 2). The stale-target and bot swim-flag greps below always run (they compile
#           nothing).
#   -j N    parallel compiles (or JOBS=N); the test programs then run one at a time, so timing checks run alone.
#           Default sized from MemAvailable: (MemAvailable - RESERVE_MB) / JOB_MB, capped at nproc; any value, -j
#           included, is capped at JOBS_CAP (8, 2 under `lock.sh light`), at least 1. A compile starts only while
#           MemAvailable stays above RESERVE_MB + JOB_MB (else it waits for a running one to end), so the runner never
#           eats the headroom the host lock's light jobs and the system need (the 2026-12-02 RAM hangs,
#           mem:host-memory-crashes-1202).
#   CXX=... the compiler (default g++). ccache is used for the compiles when on PATH (NO_CCACHE=1: off).
# Output: each test's "== <cxx> <test>" block in list order whatever order the compiles finish in, then one summary
# line.
# Exit: 0 every test compiled and passed, 1 any compile or test failure, 2 usage error.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(dirname "$here")"

# Per-dungeon filter aliases, the same names as mod-dungeon-bosses' tests/run.sh: `run.sh <dungeon>` runs that dungeon's
# BM tests (shapes, drills, follow-ups) plus drill_parse_test, which parses every drill program. Any other filter is a
# regex. `run.sh --aliases` prints the map. A dungeon with no BM tests of its own (deadmines, shadowfang_keep) runs
# drill_parse_test only.
declare -A aliases=(
  [deadmines]='^drill_parse_test$'
  [shadowfang_keep]='^drill_parse_test$'
  [scholomance]='^scholo_|^drill_parse_test$'
  [stratholme]='^strat_|^drill_parse_test$'
  [blackrock_spire]='^brs_|^drill_parse_test$'
  [blackrock_depths]='^brd_|^drill_parse_test$'
  [scarlet_monastery]='^sm2?_|^drill_parse_test$'
  [ragefire_chasm]='^rfc_|^drill_parse_test$'
  [zul_farrak]='^zf_|^drill_parse_test$'
  [gnomeregan]='^gnomer_|^fallout_fix_test$|^drill_parse_test$'
  [uldaman]='^uldaman_|^drill_parse_test$'
  [world_bosses]='^world_bosses_|^drill_parse_test$'
  [zul_gurub]='^zg_|^drill_parse_test$'
  [stockade]='^stockade_|^drill_parse_test$'
  [dire_maul]='^(dm|dire_maul)_|^(clear_line|hp_trace)_test$|^drill_parse_test$'
  [wailing_caverns]='^wc_|^drill_parse_test$'
  [razorfen_kraul]='^razorfen_kraul_|^drill_parse_test$'
  [blackfathom_deeps]='^(blackfathom_deeps|bfd)_|^drill_parse_test$'
  [razorfen_downs]='^(razorfen_downs|rfd)_|^drill_parse_test$'
  [mara]='^mara_|^drill_parse_test$'
  [sunk]='^sunk_|^drill_parse_test$'
  [mcore]='^mcore_|^drill_parse_test$'
)

jobs="${JOBS:-}"
filter=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    -j) jobs="${2:?-j needs a number}"; shift 2 ;;
    -j*) jobs="${1#-j}"; shift ;;
    -h|--help) sed -n '2,/^set -euo/p' "${BASH_SOURCE[0]}" | sed '$d'; exit 0 ;;
    --aliases) for k in $(printf '%s\n' "${!aliases[@]}" | sort); do echo "$k ${aliases[$k]}"; done; exit 0 ;;
    *) [[ -z "$filter" ]] || { echo "usage: run.sh [-j N] [filter]" >&2; exit 2; }; filter="$1"; shift ;;
  esac
done
if [[ -n "$filter" && -n "${aliases[$filter]:-}" ]]; then
  echo "run.sh: filter '$filter' = '${aliases[$filter]}'"
  filter="${aliases[$filter]}"
fi

out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT

CXX="${CXX:-g++}"
JOB_MB="${JOB_MB:-1024}"
RESERVE_MB="${RESERVE_MB:-6144}"
JOBS_CAP="${JOBS_CAP:-8}"
ccache=""
if [[ -z "${NO_CCACHE:-}" ]] && command -v ccache > /dev/null; then
  ccache="ccache"
fi
awk -f "$here/extract_parse.awk" "$root/src/MechanicCommand.cpp" > "$out/parse_extract.inc"
all_tests=(geometry_test math_test barrage_test solver_test solver_m3_test assign_test judge_test drill_test \
    drill_plan_test route_test view_rules_test lock_rules_test bot_stats_test leak_fire_test crowd_test \
    fight_test descriptor_test role_rules_test dispel_rules_test kick_rules_test drop_spot_test \
    target_rules_test ref_health_test hunt_test decoy_test scholo_shapes_test strat_followups_test \
    lethal_test jump_test brs_followups_test taunt_swap_test pass_test front_test brs_upper_followups_test \
    brd_shapes_test descriptor_ds_test hide_test sm_shapes_test sm_drill_test sm2_drill_test rfc_drill_test \
    nopath_test zf_bm1_test zf_drill_test zf_heal_read_cache_test gnomer_bmg_test gnomer_drill_test \
    uldaman_drill_test world_bosses_drill_test zg_bmz1_test zg_bmz2_test zg_bmz3_test zg_drill_test \
    fallout_fix_test sm_lib_fix_test gnomer_must_meet_test stockade_bms_test stockade_drill_test \
    clear_line_test dm_bmd1_test dm_bmd2_test dire_maul_drill_test hp_trace_test wc_bmw1_test wc_drill_test \
    wc_seed_must_meet_test wc_verdan_exit_test wc_fallback_flip_test razorfen_kraul_bmr1_test \
    razorfen_kraul_drill_test blackfathom_deeps_bmb1_test blackfathom_deeps_bmb2_test \
    blackfathom_deeps_drill_test razorfen_downs_drill_test mara_bmma1_test mara_drill_test sunk_knock_test \
    pool_crossing_test sunk_drill_test sunk_bm_fix_test mcore_clear_behind_test mcore_heal_weight_test \
    drill_parse_test)
tests=()
for test in "${all_tests[@]}"; do
  if [[ -z "$filter" || "$test" =~ $filter ]]; then
    tests+=("$test")
  fi
done
if [[ -n "$filter" && ${#tests[@]} -eq 0 ]]; then
  echo "run.sh: filter '$filter' matches no test" >&2
  exit 2
fi

# ---- runner: a few compiles at a time under a memory budget, then the runs in list order ----
avail_mb() { awk '/MemAvailable/ {print int($2 / 1024)}' /proc/meminfo; }
if [[ -z "$jobs" ]]; then
  jobs=$(( ($(avail_mb) - RESERVE_MB) / JOB_MB ))
  cores=$(nproc 2> /dev/null || echo 1)
  (( jobs > cores )) && jobs=$cores
fi
[[ "$jobs" =~ ^[0-9]+$ ]] || { echo "run.sh: -j needs a number" >&2; exit 2; }
(( jobs > JOBS_CAP )) && jobs=$JOBS_CAP   # caps an explicit -j / JOBS too (`lock.sh light` sets JOBS_CAP=2)
(( jobs < 1 )) && jobs=1

# Two phases: the compiles run a few at a time, then the test programs run one at a time in list order, alone on the
# runner (BM's solver and route tests check timing limits that parallel compiles would break).
# run_job <index>: compile one test; the log first, then the exit code file (renamed in, so it appears whole).
run_job() {
  local i="$1" test="${tests[$1]}" rc=0
  local exe="$out/$test"
  {
    echo "== $CXX $test"
    # parse_extract.inc is included as -I . from the scratch dir, so the command line (ccache's hash) stays the same
    # from run to run (run_job runs in its own background subshell: the cd stays there).
    cd "$out"
    if [[ -n "$ccache" ]]; then
      $ccache "$CXX" -std=c++20 -Wall -Wextra -Werror -O1 -I "$root/src" -I "$here" -I . "$here/$test.cpp" \
        -c -o "$exe.o" && "$CXX" "$exe.o" -o "$exe" || rc=3
    else
      "$CXX" -std=c++20 -Wall -Wextra -Werror -O1 -I "$root/src" -I "$here" -I . "$here/$test.cpp" -o "$exe" \
        || rc=3
    fi
  } > "$out/log.$i" 2>&1
  echo "$rc" > "$out/rc.$i.tmp"
  mv "$out/rc.$i.tmp" "$out/rc.$i"
}

next=0
passed=0
failed=()
flush() {
  while [[ $next -lt ${#tests[@]} && -f "$out/rc.$next" ]]; do
    cat "$out/log.$next"
    rc="$(cat "$out/rc.$next")"
    if [[ "$rc" == 0 ]]; then
      "$out/${exe_name[$next]}" || rc=1
    fi
    case "$rc" in
      0) passed=$((passed + 1)) ;;
      3) failed+=("$CXX ${tests[$next]} (compile)") ;;
      *) failed+=("$CXX ${tests[$next]}") ;;
    esac
    next=$((next + 1))
  done
}

running=0
for i in "${!tests[@]}"; do
  # Wait for a free slot, and while memory is short wait for a running job to end (never below one running job).
  while (( running >= jobs )) || { (( running > 0 )) && (( $(avail_mb) < RESERVE_MB + JOB_MB )); }; do
    wait -n || true
    running=$((running - 1))
  done
  run_job "$i" &
  running=$((running + 1))
done
wait
exe_name=("${tests[@]}")
flush
# A compile job that died before writing its result would stop the flush early: never report that as a pass.
if [[ $next -lt ${#tests[@]} ]]; then
  echo "run.sh: ${tests[$next]} left no result (and $(( ${#tests[@]} - next - 1 )) after it); failing" >&2
  exit 1
fi

status=0
[[ ${#failed[@]} -eq 0 ]] || status=1
# A cast's unit target pointer goes stale while a missile flies (Uldaman DIAG-2 segfault): outside the cast's own hooks
# (the dispel and interrupt hooks run inside the cast), read it through LiveCastTarget (src/MechanicBotCastTarget.h).
stale="$(grep -n "m_targets.GetUnitTarget()" "$root"/src/*.cpp "$root"/src/*.h \
    | grep -v -e "^$root/src/MechanicBotDispel.cpp:" -e "^$root/src/MechanicBotInterrupt.cpp:" || true)"
if [ -n "$stale" ]; then
  echo "FAIL: raw m_targets.GetUnitTarget() outside the cast hooks; use LiveCastTarget:"
  echo "$stale"
  status=1
fi
# Player::IsInWater is the client's swim flag (a movement packet's MOVEMENTFLAG_SWIMMING): no playerbot ever sets it, so
# on a bot it is always false (Blackfathom Deeps R-1-FW MJ-1: the depth rules never ran). Read a bot's water through
# BotSwims (src/MechanicBotView.h, the engine's liquid read). The one line kept on purpose carries "client flag (X3)".
inwater="$(grep -nE '\bbot->IsInWater\(\)' "$root"/src/*.cpp "$root"/src/*.h | grep -v 'client flag (X3)' || true)"
if [ -n "$inwater" ]; then
  echo "FAIL: bot->IsInWater() reads the client swim flag, never set for a bot; use BotSwims:"
  echo "$inwater"
  status=1
fi
total=$(( passed + ${#failed[@]} ))
echo "run.sh: $passed of $total passed, ${#failed[@]} failed (jobs=$jobs${filter:+, filter '$filter'})"
for f in "${failed[@]}"; do
  echo "FAILED: $f"
done
exit $status
