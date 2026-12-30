# mod-boss-mechanics

Boss mechanic registry for AzerothCore (WotLK 3.3.5a): boss scripts register telegraphed mechanics (zones, frontals,
spreads, stacks, soaks, baits, mines, travelling projectiles, room-frame lanes); the module draws the telegraph,
resolves the damage from the same shape the telegraph shows, applies the shared Weakened penalty and keeps a
per-player failure ledger per encounter. Bots read the same registry.

Status: stage M1 (registry, telegraphs, resolve, Weakened, `.mech`). Not yet built or playtested; see "Spike checks".
Design: `.agents/plans/dungeon-mechanics/` in the core repository (PLAN, STAGE-M1-HANDOFF and the WP reports).

No core edits: everything is data (dbc-tools), spell/creature scripts and existing ScriptMgr hooks.

## Layout

| File | What |
| --- | --- |
| `src/BossMechanics.h` | Public API: `Mechanic::` free functions, `MechanicRef` options, `LaneBuilder` |
| `src/MechanicRegistry.h/.cpp` | Data model, per-map registry (`Map::CustomData`), scheduler, ledger |
| `src/MechanicGeometry.h` | Pure shape geometry (`Contains`, `Bounds`), shared by the resolve filter and bots |
| `src/MechanicMath.h` | Pure timing and numbers: projectile, mine, lanes, threat, damage, visual pick, `Rules::` |
| `src/MechanicGround.h` | Pure ground snap: footprint sampling, height band, terrain line split |
| `src/MechanicProviders.h/.cpp` | Reference health, content key and role providers (stubs) |
| `src/EngineBridge.h` | The seam between the registry and the engine glue |
| `src/MechanicTelegraph.h/.cpp` | Marker creatures: outline + fill layers, spawn, size, fill timer, follow, despawn |
| `src/MechanicResolve.cpp` | `spell_boss_mechanics_resolve` and the `EngineBridge` implementation (resolve cast) |
| `src/MechanicWeakened.h/.cpp` | Weakened stacks and threat compensator, `spell_boss_mechanics_weakened` |
| `src/MechanicMarkerAI.h/.cpp` | `npc_boss_mechanic_marker`: passive marker / test owner AI |
| `src/MechanicHooks.cpp` | Config load, map tick, encounter end, Weakened on map leave |
| `src/MechanicCommand.cpp` | `.mech` |
| `src/MechanicBarrage.h` | Pure shot geometry and seeded dice of `.mech barrage` (host-tested) |
| `src/MechanicBotReportHook.h` | `SetBotReport(fn)`: how `.mech bots` reaches the playerbots glue |
| `src/MechanicSolver.h` | Pure bot solver: hazards, hot windows, signed distance, candidates, path check, `Solve` |
| `src/MechanicRoute.h` | Pure route search around hazards (grid A*, string-pulled legs): `Route`, `RouteHandoff` |
| `src/MechanicFallibility.h` | Pure seeded bot mistakes: reaction delay, late and wrong-side picks |
| `src/MechanicJump.h` | Pure Jump kind rules (Stratholme X3): the hop's timing and speeds, who counts as in the air |
| `src/MechanicHide.h` | Pure Hide kind rules (Blackrock Depths WP-HK): spots behind blockers, the spread, the shadow |
| `src/MechanicGaze.h` | Pure Gaze kind rules (Scarlet Monastery SM-BM): who faces the source, the look-away facing |
| `src/MechanicFront.h` | Pure rolling fronts (Blackrock Spire WP-RF): specs, gaps, wall segments, placement, markers |
| `src/MechanicQuiet.h` | Pure Quiet kind rules (Zul'Gurub BM-Z1): windows, the cast and action verdicts, the judge |
| `src/MechanicZoneSet.h` | Pure ZoneSet (Zul'Gurub BM-Z1): circles, windows, the bot query, the ring budget |
| `src/MechanicTogether.h` | Pure three-way kill together floor (Zul'Gurub BM-Z1) |
| `src/MechanicRaid.cpp` | Zul'Gurub BM-Z1 API (Quiet, ZoneSet, TauntSwapNow, AddKillTogether), registry steps |
| `src/MechanicBotRaid.h/.cpp` | Zul'Gurub BM-Z1 bots: the `boss quiet` multiplier, the Quiet cast break, the pledge |
| `src/MechanicSearch.h` | Pure search sweep (Zul'Gurub BM-Z2): cover grid, routes, sweep, finds, the bots' goal |
| `src/MechanicScreen.h` | Pure screen ring (Zul'Gurub BM-Z2): capacity, the holders' slots, coverage |
| `src/MechanicAimOff.h` | Pure lane aims (Zul'Gurub BM-Z2): the drop rule's AimOff cost and candidates |
| `src/MechanicHunt.cpp` | Zul'Gurub BM-Z2 API (Search, Screen, LockAim) and their registry steps |
| `src/MechanicPools.h` | Pure pool ledger (Zul'Gurub BM-Z3): pools, drinks, judge, bots, kill spots, lanes |
| `src/MechanicPools.cpp` | Zul'Gurub BM-Z3 API (PoolLedger, PoolAdd, PoolsDrink, PoolKillSpot ...) and StepPools |
| `src/ZulGurubDrillTags.h` | The Zul'Gurub drills' and live fights' shared ledger tags |
| `src/MechanicBotView.h/.cpp` | Registry -> solver input and tasks for one bot; reservations; navmesh, sight oracle |
| `src/MechanicViewRules.h` | Pure player-kind rules of the view: planned spots, margins, separation (host-tested) |
| `src/MechanicBotGuard.h` | `BOSS_MECHANICS_WITH_BOTS`: 1 only with mod-playerbots enabled |
| `src/MechanicBotState.h` | Per-bot state and its playerbots value (`boss mechanic state`) |
| `src/MechanicBotBrain.h/.cpp` | Per-bot update: view, mode machine, solve, leaveBy, reservations, tasks, routes |
| `src/MechanicBotRole.h/.cpp` | Role band v2 (healer sight and reach), tank facing ring, tank parking input |
| `src/MechanicBotFacing.h/.cpp` | Look-away facing: the owed facing, the lock's and the waker's facing checks |
| `src/MechanicBotStrategy.h/.cpp` | `boss mechanics` strategy, its three triggers and three actions |
| `src/MechanicBotLock.h/.cpp` | Lock multiplier: what may run while a bot escapes, holds or freezes (one block list) |
| `src/MechanicBotContexts.h` | The four playerbots named-object contexts |
| `src/MechanicBotGate.h/.cpp` | Context registration, strategy gate, `AddSC_boss_mechanics_bots` |
| `src/MechanicBotWaker.cpp` | After-tick waker and cast break; mode clocks and lock leak detectors (M4) |
| `src/MechanicLeaks.h` | Pure lock leak detectors: what counts as a leaked move, cast or turn, and our own tokens |
| `src/MechanicCost.h` | Pure cost counters: microsecond histograms, per-mechanic path calls (`CostStats`) |
| `src/MechanicBotReport.cpp` | `.mech bots` body |
| `src/BossMechanicsConfig.h/.cpp` | Cached config |
| `src/BossMechanicsIds.h` | Pinned spell, creature and display ids |
| `tests/` | Standalone tests for the pure headers: `tests/run.sh` (host g++, no server build) |

File names are prefixed (`Mechanic*`, `BossMechanics*`) because module include directories come before the core's on
the `modules` target: a module `Config.h` or `Geometry.h` would shadow the core header for every module.

## Using it from a boss script

A boss script that calls the API must be compiled in the `modules` target (this module or another module): the
`scripts` target cannot see module headers.

```cpp
#include "BossMechanics.h"
using namespace BossMechanics;

// in the boss AI (me = the boss, the encounter owner); BeginEncounter goes in JustEngagedWith, never in Reset
Mechanic::BeginEncounter(me, { Color::Red, Color::Blue, BOSS_RHAHKZOR });      // optional: palette, boss state
MechanicHandle cleave = Mechanic::Cone(me, me, 60.f, 20.f, 2500ms, TankExempt::Yes).Damage(35.f).Weakened();
Mechanic::Line(me, me, target, 3.f, 2000ms).Projectile(20.f).OutAndBack().ExcludeSourceEnd(5.f).Damage(30.f);
Mechanic::Mine(me, pos, 4.f, 3000ms, 500ms).Cap(1, 3).Damage(40.f).Weakened();
Mechanic::RoomFrame(me, frame).Lanes(Axis::X, { 3, 6.f, 6.f }, 2000ms)
    .Lanes(Axis::Y, { 2, 6.f, 6.f }, 2000ms).BurnCrossings(6000ms, 1000ms, 5.f)
    .Each([](MechanicRef& lane) { lane.Damage(25.f); });
```

Call `BeginEncounter` in `JustEngagedWith` (or later), **never in `Reset()`**: the core runs `Reset()` and then the
evade hook, which ends the encounter, so a palette and boss state id set in `Reset()` are lost after every wipe and the
next pull runs as a bare implicit encounter.

Each registration returns a `MechanicRef`, a builder valid in the registering statement; it commits (timing, random
targets, mine cap, markers) at the end of the statement. Store the `MechanicHandle` it converts to, never the ref.
Misuse never asserts: an option that does not fit the kind, a size <= 0 or an option after the commit logs
`module.bossmechanics` at WARN and is ignored. The hitbox is always exact; only the drawn marker rounds to a ladder.

### Free functions (`namespace Mechanic`)

| Function | What |
| --- | --- |
| `BeginEncounter(owner, opt)` / `EndEncounter(owner)` | Palette (out, in, cross lanes, cells), boss state id |
| `Zone(owner, Shapes::Circle/Donut/Cone/Line/LineFacing(...), warn)` | Any shape on a point or unit anchor |
| `Circle`, `Donut`, `Cone(owner, source, angle, len, warn, exempt)`, `Line` | Zone shortcuts |
| `Mine(owner, pos, r, arm, grace)` | Ring + fill while arming, dashed ring once armed; `grace` inside detonates it |
| `RoomFrame(owner, frame)` -> `LaneBuilder` | `.Lanes`, `.ExceptOne`, `.DecoyFree`, `.BurnCrossings`, `.Each` |
| `LaneBuilder::Pattern` (Maraudon BM-MA1) | k of n tiled lanes from a pattern list |
| `Spread(owner, r, warn)`, `RunOut(owner, target, r, warn)` | Circle on each carrier; hits the other players inside |
| `Stack(owner, at, r, warn)`, `Soak(owner, at, r, count, warn)` | Get-in circles; results to `onResolve` |
| `Stack(owner, spec, warn)`, `Soak(owner, spec, count, warn)` | Any shape (`ZoneSpec`; a lane: `Shapes::LineFacing`) |
| `Bait(owner, rule, othersRange, warn)` | The hit lands on the farthest player; that player taking it is the job |
| `HoldStill(owner, players, window, warn)`, `Spot(owner, spots, warn, r)` | Movement / position checks |
| `Jump(owner, spec, warn)`, `Jump(owner, at, r, warn)` | A sweep that hits who is on the ground (Stratholme X3) |
| `Hide(owner, spec, warn)` | Hits who the source sees; bots hide behind blockers (Blackrock Depths WP-HK) |
| `Gaze(owner, spec, warn)` | Hits who faces the source; bots turn away ([Gaze](#gaze-scarlet-monastery-sm-bm)) |
| `HoldTankFacing(owner, source, ms)`, `ReleaseTankFacing` | No tank re-facing of `source` meanwhile (SM-BM) |
| `ConeFront`, `LineFront`, `FrontSafe` | Rolling fronts + tank slot ([below](#rolling-fronts-blackrock-spire-wp-rf)) |
| `Cancel`, `Detonate`, `Contains`, `ContainsPoint`, `Failures`, `OnFailure` | Handles, ledger, failure callback |
| `Read(map)` | Bots: the map's registry (`nullptr` when none) |
| `RefFlat(owner, pct, tank)` | Script spells: `pct`% of the owner's reference row ([below](#reference-health)) |
| `Quiet(owner, players, window, warn)` | No casting in a window ([below](#zulgurub-additions-bm-z1)) |
| `ZoneSet(owner, spec)`, `ZoneSetAdd`, `ZoneSetRemove`, `ZoneSetRead` | Many lasting circles in one mechanic |
| `TauntSwapNow(owner, boss, within)`, `AddKillTogether(d, spec)` | Event taunt swap; three-way kill together |
| `Search(owner, spec, window, warn)`, `SearchRead` | Search sweep ([below](#zulgurub-additions-bm-z2)) |
| `Screen(owner, mark, spec, window, warn)`, `ScreenRead` | Bots ring a moving unit |
| `LockAim(owner, lane)` | A lane aimed at a unit stops following it |
| `PoolLedger(owner, spec)`, `PoolAdd`, `PoolsDrink` ... | Hakkar's pools ([below](#zulgurub-additions-bm-z3)) |

### Options (`MechanicRef`)

`Damage(pct)`, `TankDamage(pct)`, `FlatDamage(n)`, `School(s)`, `Spell(id)`, `Rider(spellId)`, `HitOncePerTick()`,
`Weakened()`, `WeakenedOncePerPlayer()`, `Persistent(duration, tick)`, `Projectile(speed)`, `ProjectileUnit(unit)`,
`OutAndBack(pause)`, `Lifetime(ms)` (mines), `Cap(group, n)`, `ExcludeSourceEnd(yd)`, `FacingOffset(deg)`, `Rear()`,
`AnchorOn(unit)`, `FollowFacing()`, `ZTolerance(yd)`, `Eligible(...)`, `Order(...)`, `OneClaimPerBot()`,
`MissedSoak(mode)`, `Count(n)`, `EndBacksOff(yd)`, `TankNearSource(yd)`, `HoldTankFacing(unit)`,
`Targets(set)`, `SelfTrigger(spell, stacks)`, `From(MeasuredFrom)`, `TankExempt()`, `Color(c)`, `Tag(n)`,
`NoTelegraph()`, `NoFillTimer()`, `WarningOnly()`, `Decoy()`, `Lethal()`, `SparesPets()`, `Crossable()`, `NoCross()`, `ExactFacing()`,
`OnHit(fn)`,
`OnResolve(fn)`;
Zul'Farrak: `SeenOnlyWith(type)`, `HealerWithinTankReach()` ([below](#zulfarrak-additions-bm-1)); Zul'Gurub:
`NoAttack()`, `AllowMove()` and `Count(n)` on a Quiet ([below](#zulgurub-additions-bm-z1)); Wailing Caverns:
`PhaseMask(mask)` ([below](#wailing-caverns-additions-bm-w1)); Razorfen Kraul: `Strict()` on a HoldStill
([below](#razorfen-kraul-additions-bm-r1)); Sunken Temple: `Contagion()`.

`Contagion()` (Sunken Temple CLEAR2; a Spread or RunOut after `SelfTrigger`): a plague the aura carries, re-registered
while anyone carries, that only jumps to clean players (the Avatar of Hakkar's Corrupted Blood). A bot carrier's task
does not hold its spot (`BotTask::holds`, skipped by `TaskHoldUntil`), so it chases, strands and keeps its role band
while Watch still keeps its circle off clean allies; carriers are neither each other's allies nor hazards
(`ViewRules::CarrierTaskHolds`, `SeesOtherCarrier`, `CarriedAllies`), so they can share a soak. Without it a carrier
holds to its window's end and every other carrier is an ally and a hazard. Host test: `tests/sunk_bm_fix_test.cpp`.

M3 options:

| Option | Fits | What |
| --- | --- | --- |
| `Persistent(duration, tick)` | + Stack, Soak, Spread, RunOut | judged at every tick (tick 0: once, then it lingers) |
| `Cluster(n)` | circle Stack | no anchor: each eligible player needs `n` others within the radius (Assembly) |
| `Radius(yd)` | Bait | the landing circle (Fenrus 6 yd); default: only the picked player |
| `Tolerance(yd)` | HoldStill | movement allowed in the window (default 0.3 yd; Alexei 1 yd) |
| `Strict()` | HoldStill, before its window | acting fails it too: casts (instants too), swings, pets (BM-R1) |
| `Park(unit)` | shape kinds | the tank holds `unit` (default the owner) inside this shape; bots only |
| `ParkTogether(unit)` | shape kinds, no front | as Park, the tank inside the shape too (a front's safe slice, WP-RF) |
| `DropSpot(rule)` | shape kinds on a player | where its carrier bot takes it before it lands; bots only |
| `Within(bounds)` | any kind but a decoy | hard bounds on the fighting bots' planned spots (Spot bounds); bots only |
| `Lethal()` | Zone/Frontal, no mine or decoy | bots never plan a way across it ([below](#lethal-stratholme-x4)) |
| `SparesPets()` | after `Lethal()` | its owner's strike spares pets: a pet owner's view adds no pet margin; bots only |
| `Crossable()` | persistent point shape, no mine/decoy/lethal | crossed if 0 damage, Weakened, rider ([bots](#bots)) |
| `NoCross()` | shape kind | bots never cross it, even when damage only; wins over `Crossable()` ([below](#bots)) |
| `ExactFacing()` | shape kind, no decoy | a turning Line/Cone keeps one pose, no +-FacingSlackDeg fan; bots only |
| `MustMeet()` | Stack, no decoy | nothing clean: Fallback goes in unless a mine would go off (not claimers, carriers) |
| `EndBacksOff(yd)` | Line Stack/Soak, unit `to` | its `to` bot walks back to `yd` from the source (SM-BM) |
| `TankNearSource(yd)` | Line Stack/Soak | a tank claimer soaks the first `yd` of the line; bots only (SM-BM) |
| `HoldTankFacing(unit)` | any but a decoy | no tank re-facing of `unit` (the owner) while it lives; bots only |
| `MissedSoak(mode)` | Soak | when a short pass posts `MissedSoak`: `EveryPass` (default), `OnChange`, `Never` |

`Cluster(n)` must be set in the statement that registers the Stack; once the Stack has committed it is refused.
`Ordering::roleLast` (Soak, SM-BM): players of that role claim only what the others leave
([Scarlet Monastery additions](#scarlet-monastery-additions-sm-bm)). `Ordering::minStacks` (Soak, Gnomeregan BM-G):
players below that many stacks never claim ([Gnomeregan additions](#gnomeregan-additions-bm-g)). A Spread or RunOut
with `Persistent` judges every carrier's circle at every tick and keeps the rings on their carriers (each tick one
`onResolve`).

**Decoys** (Scholomance build WP-X: Jandice's heroic fake sigil and fake lane). `Decoy()` fits a Zone or Frontal that
is not a mine (`Judge::DecoyFits`) and must be set in the registering statement. The marker is drawn exactly like a
real one (same shape, color, fill timer), but the resolve keeps nobody (`Judge::KeepResolveTarget`): no damage, no
ledger failure, no Weakened, no rider, no `onHit`. `onResolve` still fires, with no hits, so the script plays its
"pops harmlessly" visual there. Bots never see a decoy (the view and the tank's drag-out skip it), so its ground reads
as safe floor and the solver sends them into it when everything else is covered. `.mech list` flags it `decoy`.

```cpp
// Heroic Blood Sigil: 7 real circles and the empty-handed reflection's decoy.
Mechanic::Circle(me, Anchor(reflection), 8.f, 6s).Damage(60.f).School(SPELL_SCHOOL_SHADOW).Tag(1);
Mechanic::Circle(me, Anchor(decoyReflection), 8.f, 6s).Decoy().Tag(1)
    .OnResolve([this](BossMechanics::ResolveResult const&) { /* Vanish Visual on the decoy */ });
// Heroic Bloodlines: every lane marked, the free one harmless.
Mechanic::RoomFrame(me, aisle).ExceptOne(6.f, 5s, axis).DecoyFree().Each([](MechanicRef& l) { l.Damage(70.f); });
```

`LaneBuilder::DecoyFree()` follows an `ExceptOne` and marks its free lane as a decoy with that call's warning and lane
color. It draws only the part of the free lane no real lane covers (`DecoyLaneStrip`, `MechanicMath.h`): the clamped
last lane overlaps the one before it, so a decoy beside it is narrower, and the decoy tiles with the real lanes the way
they tile with each other. The lane set still lists the whole free lane in `freeLanes` (the bots' safe lane). The
decoy is in `Handles()` and `Each()`; options there are harmless on it.

Damage is a percent of the reference health (`ReferenceHealthProvider`; keyed rows from the config, see
[Reference health](#reference-health)), one flat number per target set by the resolve spell, so boss buffs and the creature damage rate never change it
(`SPELL_ATTR3_IGNORE_CASTER_MODIFIERS`). Physical mechanics are reduced by armor; no crit, miss, reflect or partial
resist. A hit fires the victim's "when hit" procs (`SPELL_ATTR3_NOT_A_PROC` lets the triggered cast proc: Reckoning,
Blood Craze, Vengeance-style talents), like a boss ability would.

### Reference health

`BossMechanics.ReferenceHealth.Rows` holds one row per content key: `<level>[tier]:<nonTank>:<tank>`, the tier
suffix none (normal), `h` (heroic) or `e<N>` (empowered level N). The shipped default
`20:1300:1290 60:3670:3710 60h:4120:4110` is the E3 sim measurement (2026-11-05); mod-dpssim `tools/refhealth.py`
prints a fresh string to paste after a gear or stat change. The pure rules are
`src/MechanicRefHealth.h` (tests: `tests/ref_health_test.cpp`).

- **Content key** (`ContentKeyProvider`, default `DefaultContentKey`): heroic = `Map::IsHeroic()` (the open world and
  the sim are normal); level = the map's `BossMechanics.ReferenceHealth.MapLevels` pin for that difficulty
  (`36:20`, `36h:60`: one pin per difficulty, so `36:20` alone leaves heroic on the owner's level), else the owner's
  level; empowered level 0. The empowered work (E4) installs its own provider that calls `DefaultContentKey` and sets
  the empowered level. Ahead of all that, `BossMechanics.ReferenceHealth.EntryKeys` (`6109:60h 12397:60h`; T1 world
  bosses BM-W) keys an owner's whole content key (level and tier) by its creature entry; an owner with no key falls
  back to its summoner's, up the summoner chain (at most 4 links), so a world boss's adds read the boss's key.
  Between the two, `BossMechanics.ReferenceHealth.MapTiers` (`309:60h 309h:60h`; Zul'Gurub BM-Z1) keys a map's whole
  content key per difficulty: normal Zul'Gurub reads the 60h row (the level 60 raid reference), which a MapLevels pin
  cannot reach (it pins the level and the tier follows the map). Order: EntryKeys, MapTiers, MapLevels, the owner.
- **Lookup**: within the key's tier, interpolated by level and clamped at both ends. Empowered N with no `e<N>` rows
  reads the heroic rows, heroic with no `h` rows the normal rows. At least one normal row is required; a repeated key
  in one tier, a zero or signed number, or a level above 255 is malformed (a warning, then the default).
- The level-only stub format (`20:1000:1500 60:5000:8000`) is a valid table of normal rows: a heroic map then reads
  the normal rows by level, as before.
- `.mech test` prints the key and row it resolved (`Reference health (level 20 normal): non-tank 1000, tank 1500.`).
- **A script's own spells** (a SpellScript's hit damage, a custom DoT or chain): `Mechanic::RefFlat(owner, pct, tank)`
  returns `pct`% of the row the registry would pick for `owner` (same content key provider, same reference health
  provider), non-tank health or, with `tank`, tank health. The rounding and clamp are the registry's
  (`RefFlatFor` -> `FlatDamageFor`, `MechanicMath.h`), so `RefFlat(me, 15.f)` equals what `.Damage(15)` deals a non-tank
  and `RefFlat(me, 15.f, true)` what `.Damage(15).TankDamage(15)` deals the tank: Deadmines 195 / 194 normal, 618 /
  617 heroic. Call it while the owner is on its map (at cast or hit time); a null owner or one not in the world
  returns 0 (DEBUG log). It is not scaled by DD's heroic spell hook (custom ids are never scaled): the heroic row is
  the heroic number.

### Kinds

| Kind | Server resolve (M1) | Marker | Failure |
| --- | --- | --- | --- |
| Zone | resolve spell on everyone eligible inside | the shape's pieces; a mine: ring, then dashed ring | Hit |
| Frontal | as Zone, the source's victim is skipped (**) | cone | Hit |
| Spread | a circle on each carrier hits every other player inside | ring on each carrier | Hit |
| RunOut | as Spread on one target; `From(Owner)`: hit within r of the owner | ring on the target (*) | Hit |
| Stack | none (split damage via `onResolve`) | disc on the anchor (***) | MissedStack |
| Soak | none; `onResolve` gets the count | disc on the anchor (***) | MissedSoak (group) |
| Bait | hit on the farthest eligible player (`Radius`: everyone within it) | none | MissedBait |
| HoldStill | none | none | Moved (> 0.3 yd, or `Tolerance`) |
| Spot | none | disc on each spot | OffSpot |
| Jump | as Zone on the players inside who are on the ground (players only) | the shape's pieces | Hit |
| Hide | as Zone on the players in range the source sees at its resolve (players only, line of sight) | none | Hit |
| Gaze | as Zone on the players in range who face the source at its resolve (players only, their facing) | none | Hit |
| Quiet | none: listed players casting (NoAttack: or swinging) in the window; `onResolve` at its end | none | Acted |
| Search | none: a find when a player comes within findYd of a hidden thing; `onResolve` at its end | none | NotFound |
| Screen | none (bots only); `onResolve` at its end, `count` = the coverage percent | none | none |
| Pools | none: who stands in a pool each check; `onResolve` at each window's close | ring per pool | Hit, MissedStack |

(*) `From(Owner)`: the ring of r sits on the owner (the hitbox) and a small ring
(`Rules::kRunOutTargetMarkerRadiusYd`, 1.5 yd, same color) follows the target, so the target knows it must run.

(**) The victim of the cone's source when the source is a creature (the boss, an add, the `.mech test` mob), else the
owner's victim (M3 B7).

(***) A Stack or Soak of any other shape draws its pieces like a Zone, in the get-in color; a `Cluster` Stack draws a
get-in ring of its radius on each eligible player, like Spread rings.

Rules added in M3 (the pure rules live in `src/MechanicJudge.h`, tested by `tests/judge_test.cpp`):

- **A shape anchored on a player never hits that player** (decision 7): Zones and Frontals anchored on a player
  (Cookie's chowder cone, a circle under a player) skip that player in every pass (one-shot, persistent, projectile),
  and `Contains`/`ContainsPoint` with that player answer false. A player given as a line's `to` end is still hit.
- **Spread, RunOut and Bait circles hit players only** (decision 8): pets and guardians are skipped. Zones and
  Frontals still hit pets (damage only, never ledgered).
- **Soak needs at least `count` bodies**: fewer posts one `MissedSoak`; extra bodies never fail. Bots claim exactly
  `count` and everyone else keeps out of it. `count` 0 never fails.
- **`OneClaimPerBot()`** (Soak): each Soak normally ranks its claimers alone, so with several small pickups live at
  once (Malicia's souls) the same best-ranked bot claims every one and the rest fade unclaimed. Soaks of one tag that
  all set it form a group: a player claims at most one of them (`Assign::ExclusiveSoakClaimers`, earliest resolve
  first, then the lowest id; a bot's live claim stays on its soak unless it stands inside an earlier one). Soaks
  without it keep the old behavior.
- **Lasting Stack/Soak** (`Persistent`): `MissedStack` at most once per player per mechanic; `MissedSoak` once per
  short pass by default; `onResolve` once per pass. Its bot window is `[resolve, until]`.
- **`MissedSoak(mode)`** (Soak, Stratholme F-2b; `Judge::PostMissedSoak`): `MissedSoakMode::EveryPass` (default) posts
  on every short pass; `OnChange` posts on the first short pass and again only after a pass that was full (a lasting
  telegraph-only Soak: UF4's firelight rings, one line per ring instead of one a second); `Never` posts none (the
  cost is elsewhere: TC4's thaw Soaks, whose failure is the Shatter). Settable after the commit.
- **Reservations** (bots, M3 handoff §3.6): `Reserve(id, {bot, point, until, since, facing, slot, claim})` replaces the
  bot's entry; `since` is when its current claim (claim, and a claim's slot) began, kept while that is unchanged;
  `Unreserve(id, bot)`; `ReservationRevision()` changes on a new entry, a changed point (> 0.1 yd), facing, slot or
  claim, an unreserve, an expiry or a mechanic with reservations removed, never on a re-reserve that only moves `until`,
  and never touches `Revision()`.

Every unit hit posts `Hit`. Pets take damage but never reach the ledger or Weakened. Only alive player-controlled units
can be hit (GMs never). `ResolveResult.hits` lists the units the filter kept, so an immune target (Divine Shield,
Ice Block) is listed although it took nothing. Get-out kinds draw in the encounter's get-out color (red by
default), get-in kinds in its get-in color (blue by default); `Color(c)` overrides one mechanic. Every shape exists
in all nine colors:

| Color | RGB | Reads poorly on |
| --- | --- | --- |
| red | 230, 40, 30 | — |
| yellow | 245, 200, 40 | sand |
| blue | 30, 140, 255 | — (brightened from 40, 120, 240) |
| purple | 185, 90, 250 | — |
| orange | 255, 130, 20 | sand |
| green | 80, 225, 60 | grass |
| teal | 20, 215, 200 | snow |
| white | 245, 245, 245 | snow |
| black | 0, 0, 0 | dark floors (it darkens the floor) |

The textures are white; each marker model's M2 color multiplies them (M1-FIX-COLORS-REPORT.md).

### Weakened (205000)

-10% damage done per stack, 7 stacks max, 30 s, refreshed by every stack, cannot be dispelled, lands through
immunities. A threat aura compensates exactly (+11, 25, 43, 67, 100, 150, 233%) so a Weakened tank keeps its threat
per second. Always self-applied. Removed on leaving the map, on death, and on encounter end from the players that
encounter stacked, unless another encounter still on the map also stacked them (an add or a test owner ending mid
fight does not reset the boss's penalty). `.mech weakened n` stacks belong to no encounter: reset them with
`.mech weakened 0`.

- Only hits the resolve spell lands apply Weakened (`Rules::kWeakenedOnNonHitFailures = false`, harness ruling
  2026-11-02). `MissedStack`, `MissedBait`, `Moved` and `OffSpot` go to the failure ledger only. Flip the constant
  in `src/MechanicMath.h` to make those failures apply a stack too on a `.Weakened()` mechanic.
- Doing the mechanic is never a failure (user ruling 2026-11-04): the Bait landing on the player it chose is the job,
  so that player gets no ledger `Hit` and no Weakened, though the damage and any `Rider(spellId)` still land
  (`Judge::HitIsJob`). Anyone else inside the landing circle failed: a `Hit`, plus Weakened on a `.Weakened()` Bait.
  A bait rotation therefore counts its own debuff, never Weakened (the drill's stand-in: Baited 205008).
- `HitOncePerTick()` (Spread, RunOut): a player inside several carriers' circles is hit once a tick. Without it each
  circle hits on its own, so a stacked group of five takes four hits each.
- `WeakenedOncePerPlayer()`: one stack per player per mechanic (a persistent zone ticking several times).
- `Weakened()` fits only the kinds that cast the resolve spell (Zone, Frontal, Spread, RunOut, Bait, Jump); on Stack,
  Soak, HoldStill or Spot it logs "does not fit" and is ignored.
- Known side effect: the threat aura also raises a Weakened healer's healing threat.

### Encounter lifetime

An encounter ends (markers despawned, mechanics dropped, its Weakened removed as above, ledger cleared) on
`EndEncounter(owner)`, owner death (after `JustDied`, so `JustDied` can still read the ledger), owner evade (after
`Reset`), owner removed from the world (at the next map tick), and a boss state change to `NOT_STARTED`, `DONE` or
`FAIL` for an encounter registered with that boss state id. The boss state end lands at the next map tick (the hook
fires inside `BossAI::_JustDied` and `InstanceScript::OnUnitDeath`, before the script's own `JustDied` body), so
`JustDied` can read the ledger with or without a boss state id; a change the instance refuses (DONE while a minion
lives) keeps the encounter.

Outside instances only players within `BossMechanics.OpenWorld.CandidateRadius` (100 yd) of the owner take part in
player-picking kinds (Spread, random RunOut targets, Bait, Stack/Soak, HoldStill, mine triggers); dungeons, raids and
battlegrounds use the whole map.

## Telegraph markers

One Mechanic Marker (300400) per marker piece, summoned with no summoner (so no `JustSummoned` and no zone combat),
passive, never evading, faction/level/phase copied from the owner, gravity off, `Telegraph.Lift` above the ground under
it (see "Ground snap" below).
Display and size come from the ladder pick (scale = radius / length / width; the marker shapes are 1 yd at scale 1)
and are set **before** the creature enters the map: `SummonMarker` builds the TempSummon itself instead of calling
`Map::SummonCreature`, whose `AddToMap` sends the create packet with the template display at scale 1. The client
blends every scale change in, so a marker resized after the create visibly grew from 1 yd (the first build's bug).

Every telegraph draws two layers:

| Layer | Look | Size |
| --- | --- | --- |
| Outline | rim (0.9) + faint interior (0.2) | the full hitbox from the first frame; never resized by the timer |
| Fill | rim (0.9) + solid interior (0.35) | the timer: grows into the outline over the warning, full at the resolve |

The fill is stepped from the registration to the resolve, computed `Telegraph.FillLeadMs` (150 ms) ahead so the
client's scale blend lands it on the outline at the resolve, not after; it is never bigger than the outline. The step
is paced by distance (`FillStepInterval`, round 4b): often enough that the fill's leading edge (a line's far end, a
disc's rim, a cone's arc, the donut timer ring) moves at most `Telegraph.FillStepYd` (0.4 yd) per step, never more
often than every 50 ms and never less often than `Telegraph.FillStepMs` (150 ms). The client's scale blend is shorter
than a long step, so a big fill stepped slowly moved in visible jumps ("comes in segments"); a 30 x 4 line over 4 s
now steps every 50 ms (0.4 yd), a 5 yd circle over 4 s every 150 ms. Keep `FillLeadMs` at least `FillStepMs`: then the
last step before the resolve already asks for the full fill. `FillStepYd = 0` steps every `FillStepMs`. Per shape:

- Circle, Stack/Soak/Spot discs, Spread/RunOut rings: a disc grows from the centre.
- Cone: grows from the apex (uniform scale keeps the angle).
- Donut: a rim-only timer ring shrinks from the outer rim to the drawn hole, its band always on the danger
  side; once live (a persistent donut), the filled donut.
- Line: a copy of the whole drawn line scaled by the timer fraction about its source end (after `ExcludeSourceEnd`, or
  a lane's drawn strip start), on its axis, the way a cone grows from its apex: a sliver at the source that grows
  longer and wider together until it is the outline. Scale only, in the full fill's own display, so the client blends
  it smoothly; nothing swaps a display while the timer runs (M1-FIX-LINE-FILL: the old per-step display swaps
  re-instanced the model and flickered). A multi-piece line (aspect above 64) scales each piece and moves piece k to
  f x its start from the source every step (a spline over one step).
- Travelling projectile lines: no fill (the projectile is the timer).
- Mines: the fill grows while the mine arms. Once armed the fill goes and the outline swaps to a dashed ring (one
  display swap), so an armed mine (waiting for a player) reads differently from an incoming hit (a solid fill).
- Persistent zones: full fill from the resolve to the end (no regrowth per tick), except landed fields below.
- Landed fields (user ruling 2026-12-18): a persistent Zone or Frontal lasting more than 2 s after its resolve
  (`Rules::kPersistentFieldMinMs`) whose shape draws as a ring (a circle) fills like any hit until it lands, then the
  fill goes and the outline swaps to the solid rim-only ring (the timer ring display; one display swap). The dashed
  ring stays the armed mine's. Donuts, cones and lines keep the full fill.
- `NoFillTimer()` (lane crossing cells): outline only until the danger is live, then the full fill.
- `WarningOnly()` (Zone / Frontal, not a mine; Archaedas's marching statues): the markers go when the danger goes live
  (a projectile sets off), and the hitbox goes on. For a danger its own body shows from then on. One invisible marker
  stays as the resolve caster. Bots are unchanged.
- RunOut `From(Owner)`: the owner's ring gets the fill; the small pointer rings on the targets do not.

`Telegraph.Fill = 0` drops the timer: the outline is drawn alone until the danger is live (a persistent zone after its
resolve), which still shows the full fill. An armed mine draws its dashed ring either way.

Cost: two creatures per drawn piece (outline + fill), so a circle, cone, donut or one-piece line is 2 markers, a
Spread on 5 players 10, an n-piece line 2n; projectile lines and the RunOut pointer rings stay single.
`MaxActivePerMap` (256) caps mechanics, not markers: 256 one-piece mechanics are about 512 marker creatures. Fill
resizes send one value update per fill marker per step (~7 per second), like a moving creature.

- Cone angles round up to the ladder (30, 45, 60, 90, 120, 150, 180, 270, and since WP-RF the wide cones 300, 315,
  330 at +34..+39 of each color block); a cone wider than 330 degrees draws a full
  disc of its length (the hitbox stays the cone; a WARN names it).
- Donut ratios round **down** to the ladder (0.25, 0.33, 0.40, 0.50, 0.60, 0.67, 0.75, and since BM-W the 0.20 step
  below it): the drawn safe hole is never bigger than the real one (`Rules::kDonutRatioRoundUp = false`, harness
  ruling 2026-11-02). A ratio below 0.20 draws two donuts end to end, so the hole is the real size (safe 8 of 49:
  the 0.75 step at 49 yd, then the 0.20 step at 40); 4 markers in place of 2. Only a ratio below 0.04 draws a full
  disc (no hole shown, a WARN names it).
- Lines use aspect steps 2^((i-8)/4) from 1/4 to 0.84 and 2^((i-8)/8) from 1 to 64 (`LineAspect`, 57 steps, the same
  for both layers). Most lines are one piece; a longer one is laid end to end: pieces of exactly 64 widths, then one
  last piece rounded up to the ladder (`Rules::kLineNeverShorter`), so pieces never overlap and the only overshoot is
  the far end of the last piece (at most 9%, 19% below 1 width, and up to a quarter width for a line shorter than
  that).
- Line models are one quad, symmetric about the marker (the client draws a model centred on its bounds): x in
  [-k, k] with the source quad's UVs, v growing with +X, on a texture that is transparent on rows v < 1/2. So a line
  runs x in [0, k] from the marker forward, and every aspect shares one texture. Its far end is the quad's edge; its
  start is the texture edge at v = 1/2, soft by half a texel of the active mip (round 4b reverted the two-quad model
  of M1-FIX-LINE-FILL, which drew only part of the line in game).
  `PieceWorldPose` / `MarkerModelToWorld` are the placement the host test pins against `Geo::Contains`.
- Lanes: `ExceptOne`'s last lane is clamped inside the frame and overlaps the one before it; its marker draws only
  the strip the others leave uncovered (`CoverLaneDrawnStrip`, `ApplyDrawStrip`), its hitbox stays the whole lane.
  `DecoyFree()` draws the free lane's uncovered strip the same way (`DecoyLaneStrip`).
  Lanes laid along the second axis of a set draw in the encounter's `crossLanes` color (yellow) and crossing cells in
  `cells` (purple), outline only until they burn, so a crossing does not stack six layers of one color.
- Both layers use the same rounding, so the full fill is exactly the outline.
- The textures keep a transparent margin (1/16 of the side) at every mip level, so no edge texel is stretched along
  the quad edge (the first build's "lines at the cardinals").
- The resolve caster is the mechanic's first outline marker (the carrier's ring for Spread/RunOut, the owner's ring
  for RunOut `From(Owner)`); a mechanic with no marker (`NoTelegraph`, Bait) casts from a hidden marker summoned for
  that cast only.

### Ground snap (`BossMechanics.Telegraph.GroundSnap`)

Off by default (playtest 2026-11-03). The marker skins carry the projected-texture batch flag, so the client paints
each marker onto the ground around it and a marker at the anchor's height already drapes over rolling terrain; the
notched lanes and chevrons first blamed on terrain were the projected smear of the old line textures' edge row. Indoors
the snap took the highest sample (furniture) and lifted the marker 1.6 yd, where the small growing fill no longer
reached the floor. With `GroundSnap = 1` each marker piece samples the floor under its footprint
(`src/MechanicGround.h`) and stands `Lift` above the highest sample:

- a line piece: a grid along its length and across its width about every `GroundSampleYd` (2 yd), ends and edges
  included; a disc, ring or dashed ring: the centre plus rings out to the radius; a donut: rings from its drawn hole
  out; a cone: the apex plus arcs. At most 160 points per piece (the step grows for big markers).
- Heights come from `Map::GetHeight(phase, x, y, z, vmap, maxDown)` (terrain, WMOs, gameobjects). The first search
  starts 2 yd above the anchor, so a bridge deck or a ceiling overhead is never seen; only when it finds no floor in
  the band (the ground rises: a hill) does a second search start from the band's top. A floor counts only within the
  shape's `zTolerance` (6 yd) of the anchor z, the hitbox's own band; nothing accepted: the anchor z.
- A static line (point anchors, no shrinking projectile) whose ground spans more than `MaxPieceSpreadYd` (0.75 yd)
  under one piece is cut into shorter end-to-end ladder pieces (`SplitLine`), each as long as the limit allows, none
  but the last shorter than one width (at least 2 yd), each at its own height. The pieces abut exactly like the
  default layout (only the last one overshoots, at the far end); flat ground gives the default layout. The fill keeps
  one piece per outline piece, scaled from the source; a fill piece stands at the highest outline piece its own extent
  overlaps (its own piece's height once full). Discs, rings, cones, donuts and dashed mine rings are never cut.
- Moving markers (unit anchors, `Line(from, to)` with a unit end, Spread/RunOut carriers, Stack/Soak on a unit)
  sample a cheap set on every follow step: a line piece's centreline at its ends, quarters and middle plus its two
  edges, a disc's centre and six rim points, a cone's apex, middle and three arc points (up to twice that many queries
  on rising ground).
  Shrinking projectile lines are not cut; each piece samples its whole footprint once (cached per piece).
- Cost: a 40 x 6.67 lane is about 110-120 height queries; `.mech test lanes 6 4000 count=3 cross=1` (6 lanes and 9
  cells) about 900-1000 at the spawn, a 20 yd circle about 120. `GroundSampleYd = 3` roughly halves them. With
  `Debug = 1` every mechanic logs its query count and spawn time once.

### Follow modes (`BossMechanics.Telegraph.FollowMode`)

Markers (both layers) on a unit anchor, on a `Line(from, to)` with a unit end, and on Spread/RunOut carriers are moved
every `FollowIntervalMs` when the target moved more than 0.25 yd or turned more than 2 degrees. The hitbox always reads
the live anchor; the marker trails by up to one interval.

| Mode | How | Notes |
| --- | --- | --- |
| 0 (default) | one flying spline per interval, move + face together, speed = distance / interval | turns cones |
| 1 | `MotionMaster::MoveFollow(unit, 0, 0)` once | circles/rings on a unit only; cones and lines still use mode 0 |
| 2 | `NearTeleportTo` every interval | jumpy, always correct |

`ShrinkProjectileLines = 1` (the default since round 4b) shortens a single-pass projectile line's marker behind the
projectile's tail (cosmetic; pieces are re-picked and respawned when their count changes). The drawn start moves in
steps of the line width, at least 1 yd (`ShrunkExcludeStart`): each step swaps the outline's model, which the client
redraws with a brief flicker, so fewer, bigger steps flicker less. A swapped piece jumps to its new start in the same
tick (`NearTeleportTo`) instead of gliding there while its far end overshoots.

## `.mech` (GM, in game)

```
.mech test <shape> <size> <ms> [key=value ...]
.mech clear [all] | .mech list | .mech ledger [name] | .mech weakened <0-7> | .mech markers [range]
.mech palette <out color> <in color> [cross-lane color] [cell color]
.mech barrage [secs=30] [every=900] [warn=2000] [shapes=circle,donut,cone,line,projectile] [dmg=1] [self=0] [seed=]
.mech minefield [count=10] [radius=3] [spread=15] [arm=3000] [grace=500] [dmg=1] [seed=]
.mech minefield layout=u [gap=8] [depth=12] [radius=3] [arm=3000] [grace=500] [dmg=1]
.mech drill <smite|cookie|fenrus|alexei|soaks|ras|deadmines-followups|sfk-hunt|scholomance-shapes
            |stratholme-followups|stratholme-drops|stratholme-jump|blackrock-spire-followups
            |blackrock-depths-shapes|blackrock-depths-shapes-2|scarlet-monastery-shapes|scarlet-monastery-shapes-2
            |ragefire-chasm-shapes|zul-farrak-shapes|gnomeregan-shapes|uldaman-shapes|world-bosses-shapes
            |world-bosses-shapes-10|zul-gurub-shapes|zul-gurub-shapes-10|zul-gurub-shapes-2
            |zul-gurub-shapes-2-10|stockade-shapes|stockade-lights|dire-maul-east-shapes|dire-maul-west-shapes
            |dire-maul-north-shapes|wailing-caverns-shapes|razorfen-kraul-shapes
            |blackfathom-deeps-shapes|blackfathom-deeps-rocks|razorfen-downs-shapes|maraudon-shapes
            |maraudon-mother|sunken-temple-shapes|sunken-temple-wardens>
            [cycles=3 (alexei 1, uldaman-shapes 9, world-bosses-shapes 4, world-bosses-shapes-10 2,
            zul-gurub-shapes 4, zul-gurub-shapes-10 4, stockade-shapes 7, dire-maul-east-shapes 5,
            dire-maul-west-shapes 5, dire-maul-north-shapes 8, wailing-caverns-shapes 10, razorfen-kraul-shapes 10,
            blackfathom-deeps-shapes 10, razorfen-downs-shapes 8, maraudon-shapes 9, sunken-temple-shapes 7)]
            [seed=] [dmg=1] [self=0]
.mech bots [all]
```

GMs are never valid targets: use `.gm off` (the command reminds you). The test encounter's owner is a hostile Mechanic
Test Owner (300401, faction 14, the GM's level) summoned at the GM; one per map, reused; it despawns after 5 minutes
without a live mechanic or on `.mech clear`, which ends its encounter (markers, the Weakened it stacked).

Test mechanics only target, count and hit the GMs who ran `.mech test` and their group (raid) members, and in the open
world only within `BossMechanics.OpenWorld.CandidateRadius` of the test owner: bots and players outside the GM's group
are never touched. Invite the bots you test with.

| shape | size means | keys (defaults) |
| --- | --- | --- |
| circle | radius | — |
| donut | outer radius | `inner=` (size/2) |
| cone | length | `angle=` (90), `offset=` (0) |
| rearcone | length | `angle=` (90); offset 180 |
| line | length | `width=` (4), `exclude=` (0) |
| projectile | length | `width=` (3), `speed=` (10), `back=0/1`, `pause=` (0), `exclude=` (0) |
| mine | radius | `grace=` (500), `cap=` (0 = none), `group=` (0), `life=` (0 = until set off or cleared) |
| lanes | lane width | `count=` (3), `gap=` (6), `axis=x/y`, `frame=` (40x40), `safe=1`, `cross=1`, `burn=` (6000) |
| | | Maraudon G1: `open=<i>[+<j>..]`, `crossopen=<i>[+<j>..]` (uses `count=` lanes), `crosswidth=` (lane width) |
| spread | radius | `count=` (0 = everyone), `self=<spell>:<min>`, `persist=` (lasting, SM-BM), |
| | | `perstack=<spell>:<yd>[:<max>]` (a radius per player, Stockade BM-S) |
| runout | radius | target = selected unit; `from=owner` measures from the test owner; `count=`, `self=`, `persist=` |
| stack | radius | anchored on the selected unit (else the point); `cluster=`, `shape=line`, `persist=` |
| soak | radius | `need=` (2; 0 = nobody takes it), `order=`, `shape=line`, `persist=`; SM-BM: `backoff=`, |
| | | `tanknear=`, `last=`, `exempt=target`; BM-R1: `health=<band %>` (1-100: the most health first) |
| frontal | length | on the selected creature, its victim exempt; `angle=` (90), `rear=1`, `line=1` `width=` (4) |
| bait | others' range | `rule=fewest\|farthest` (fewest), `aura=` (205000), `r=` (6, the landing circle), `order=` |
| | | the baiter gets no Weakened, so `rule=fewest` needs `aura=` + `rider=` of a rotation debuff (205008) |
| holdstill | window (s) | `tol=` (0.3 yd), `strict=1` (BM-R1: acting fails it too); every eligible player |
| spot | radius | `ring=` (10): one spot per group member on a ring around the anchor point |
| hunt | catch radius | `speed=` (0.8, x player run speed), `persist=` (the chase, required), `tick=`, `pick=` |
| jump | radius | a `Jump` circle on the anchor: hits who is on the ground at the end; damage keys as a circle |
| hide | range | `blockers=` (3, 0-8) game objects `apart=` (8) yd round the selected creature (the source), |
| | | `r=` (2.5) footprint, `display=` (3711; fallback 5736), `go=` (148503), `behind=` (3), `share=` (2), |
| | | `eye=` (its collision height), `linger=` (3000 ms after the resolve); damage keys as a circle |
| gaze | range | from the selected creature (else the test owner): `arc=` (180, 1-360), `lead=` (0 = the whole |
| | | warning); damage keys as a circle; hits who faces it at the end |

A mine arms after `<ms>`. `cap=n` keeps at most n live mines per `group=` (`Cap(group, n)`): the oldest one of that
group fizzles, so mine sets with different groups cap independently. `safe=1` fires every lane but one; `cross=1`
adds lanes on the other axis and a burning cell at every crossing (for `burn=` ms, ticking every `tick=`, `pct=` per
tick). The frame is centred on the anchor point, X along the GM's facing. With `cross=1` the second axis draws
yellow and the cells purple (outline only until they burn) unless `color=` sets one color for everything.

Common keys: `dmg=` flat (0 = telegraph only), `pct=` (20, percent of reference health), `tankpct=`,
`school=physical|holy|fire|nature|frost|shadow|arcane` (physical), `weak=0/1` (0), `once=1`, `rider=<spell>` (cast on
every player hit, a Bait's job hit included; only the module's own spells 205008-205099, so a GM cannot cast arbitrary
spells through it, nor Weakened or a resolve spell; a spell of the block with no `spell_dbc` row is refused with its own
message), `persist=<ms>`, `tick=<ms>` (1000), `anchor=point|me|target|member` (point: the selected unit's
position, else the GM's; facing = the GM's), `color=red|yellow|blue|purple|orange|green|teal|white|black`, `repeat=` (1,
max 50), `every=` (1000 ms; repeats are registered from the test owner's scheduler), `scatter=` (0 yd: random offset per
repeat, point anchors), `tele=0` (no marker), `at=member` and `seed=<n>` (see below). Damage keys do not apply to stack,
soak, holdstill and spot, nor do `weak=`/`once=`/`rider=` (Weakened and riders land only from resolve hits). Keys that
do not fit the shape are listed back as ignored, except the placement keys `anchor=`, `at=`, `shift=`, `scatter=` and
`pick=`: they are read for every shape and simply have no effect where the shape does not use them (spread, runout, bait
and holdstill take their players from the group, frontal is always on the selected creature).

M3 keys (STAGE-M3-HANDOFF §3.11):

- `role=tank|healer|dps|nontank|any` and `aura=<spell>:<min>[:<max>]` (a stack band) set the eligibility, on any kind.
  On `bait`, `aura=<spell>` without a colon is the rule's aura instead.
- `self=<spell>:<min>` (spread, runout): the carriers are whoever holds that many stacks when it resolves (a stack
  change mid-warning counts). `self=0/1` (no colon) still means "the GM may be landed on".
- `order=<spell>[:asc|desc][:cap=<n>][:min=<n>]` (soak, bait): claimers by stacks, players at `cap` or more never
  claim, players below `min` never claim (soak; Gnomeregan BM-G).
- `count=` on runout: that many random eligible targets instead of the selected unit.
- `persist=`/`tick=` on stack and soak: a lasting get-in shape judged at every tick.
- `shape=line` `length=` (30) `width=` (the size) on stack and soak: a lane centered on the anchor point along the
  GM's facing (on a unit anchor it starts at the unit). `cluster=<n>` on stack: no anchor, each eligible player needs
  n others within the radius (Assembly).
- `park=1` (circle, donut, cone, rearcone, line): the tank should hold the selected unit inside the zone; with
  `at=gm` the zone lands on you.
- `at=gm` (a point at you, the selection kept for `park=` and frontal sources) and `at=group` (the group's centroid,
  snapped to the floor). `shift=<ahead>:<left>` moves a point anchor that many yd along and left of your facing.
- `anchor=member`: a unit anchor on a random group member, picked as each repeat registers; `follow=1` makes a line turn
  with its unit anchor (a cone on a unit anchor always turns with it, `follow=` or not). `to=member|target|me` (line,
  projectile): aimed at that unit live, the length stays `size`. `pick=any|nontank|same` (with `at=member`,
  `anchor=member`, `to=member`): `nontank` skips the selected unit's victim, `same` reuses the member the previous pick
  of this command (or drill) landed on (when it is gone: a member other than the victim). Note the two meanings of
  "tank" in tests: `pick=nontank` (and the drills' `marker pick=nontank`) skip whoever the selected creature attacks,
  while `role=nontank` (and the Bait rule) go by the role provider, which in tests has no boss and falls back to the
  tank spec. Let a tank-spec bot hold the creature, so the two agree.
- `tag=<n>` (1): the ledger tag; repeats count up from it.
- Deadmines Pilot gap 8 keys: `at=last` lands on the far end of the last fixed line this command (or drill run)
  registered (none yet: the selected unit); `at=each` puts one shape under every member, where each stands now;
  `pick=other` (with `at=member`, `anchor=member`, `to=member`) picks a non-tank the chain has not picked since the
  last pick that was not `other` (none left: a non-tank other than the previous pick, then any non-tank), so a chain
  of three hits three members; on line and projectile, `min=<yd>` makes a `to=member` pick prefer members at least
  that far from the line's source (none: the farthest), `fix=1` freezes a `to=` line at registration (from where its
  source is now toward where the unit stands now, `size` long; a projectile flies along it), and `reach=1` also
  ends it there (at least `size` long). `offset=<deg>` turns a frontal (not with `rear=1`). Drill steps also take
  `after=resolve` (start `atMs` after the previous step of the cycle resolves), `after=with` (`atMs` after it starts)
  and `cycle=even|odd` (only in those cycles); the runner strips them before the `.mech test` parser
  (`src/MechanicDrill.h`, `StepOffsets`).
- Shadowfang Keep build §3.9 (the chase, drill `sfk-hunt`): `hunt <r> <ms> speed=<rate> persist=<ms>` summons a
  chaser (a Mechanic Marker: invisible, not selectable or attackable) at the selected unit and fixates a member
  (`pick=`); a circle of r on the chaser, eligible for that member only, stands through the `<ms>` warning, then the
  chaser walks at the member for `persist` ms at `rate` x a player's 7 yd/s (its run speed is set to the rate, so the
  bots read the drift), re-aimed at every pass (`tick=`). The first pass that holds the member is a catch (its hit is
  the ledger entry) and ends the hunt; so does the member dying. `soak <r> <ms> bell=<n> [apart=15] [land=6]
  [jump=2000]` is an alarm bell: the soak lands on one of n points `apart` yd from their neighbors on a ring around
  the selected unit (the first at your facing), and the member of the command's (or drill run's) live hunt is not
  eligible. Filled at its resolve, it ends that hunt, the chaser bounds to the bell, and `jump` ms later a circle of
  `land` lands there with the soak line's damage keys: tag + 1 for everyone but the ringers, tag + 2 (no marker of its
  own) for the ringers. A hunt caught before the bell resolves leaves no landing; a bell with no hunt still lands.
- Scholomance build (WP-X, and WP-G §3.9, drill `scholomance-shapes`):
  - `decoy=1` (circle, donut, cone, rearcone, frontal, line, projectile): the shape is a `Decoy()` (drawn, hits
    nobody, not in the bot view). On `lanes` it needs `safe=1` and marks the safe lane as a decoy (`DecoyFree`).
  - `grid=<n> [apart=<yd>] [decoys=<k>]` (circle): n x n circles (n 2-5) `apart` yd apart (default 1.375 x the
    radius; at most radius x 1.41, so the circles leave no gap), centred on the landing and squared to your facing;
    `k` of them, picked by the dice, are decoys. Not with `anchor=`, `at=each` or `decoy=1`.
  - `away=<yd>`: a point landing moves exactly that far at a random bearing (after `at=`, before a line's source is
    read: `at=group away=20 to=member fix=1` is a lane from a point 20 yd off the group through a member). Not with
    `anchor=`.
  - `at=prev`: the centre of the last point-anchored circle this command (or drill run) registered (a grid: its
    centre); none yet, the selected unit. With `away=`: a chain hopping from ring to ring.
  - `at=predict [lead=1500]`: where a member (`pick=`) will stand `lead` ms from now at its heading and speed, read
    from its movement keys (forward, back, strafe; walk and back speeds) and snapped to the floor; on it while it
    stands. A bot's spline move sets forward and faces along its path.
- Stratholme build (WP-G §3.9, drill `stratholme-followups`):
  - `cone ... to=member|target|me`: the cone turns to aim at that unit live from its anchor (Balnazzar's BZ1, a cone
    from the boss that tracks a moving player; `ZoneSpec::to`). Not with `follow=1`.
  - `exempt=target` (cone, line, projectile with `to=`): the unit the shape aims at is spared; every other scope
    member (you included) is an eligible carrier, picked when the repeat registers. With nobody left, nobody is hit.
  - ST's "hidden flag" (Willey's WY9 Barrage) is the existing `tele=0` (`NoTelegraph()`): no marker, bots read it.
- Stratholme build X2 (the drop spot rule, drill `stratholme-drops`): `drop=<edge,away,behind,prefer,avoid>` on a
  circle `anchor=member` or a line `to=member` gives the member's bot a `DropSpotRule`, built at registration:
  `room=<yd>` (default 30; 0 = no room) is a circle room around the selected unit, `behind` takes your facing as the
  group's travel direction, `prefer` makes every live persistent circle of the test owner on a point an enterable
  preferred spot, `avoid` makes each one an avoid point, and `dwell=<ms>` (default 800) is how long before the
  landing such a spot opens.
- Blackrock Spire build (WP-G1 §3.9, drill `blackrock-spire-followups`): the command (or drill run) keeps the far
  ends of its last 8 fixed lines (`Drill::LineEnds`). `at=last:<n>` lands on the end of the line n before the last
  (`at=last` = `at=last:0`; a shape placed after a later line still reads an earlier one). `to=last[:<n>]` (line)
  aims a line from its source at that end, frozen at registration like `fix=1` (`reach=1` ends it there); such a line
  records no end of its own, so two hauls along two chains read `to=last:1` and `to=last`. An index past the recorded
  ends lands on the selected unit. Not with `exempt=` or `follow=1`.
- Blackrock Spire build (WP-G2 §3.9, `blackrock-spire-followups` rows 18-30): `next=<deg>` (conefront) is the
  clockwise turn to the next ring's slice (`ConeFrontSpec::nextTurnDeg`, the hint the kit sets and the bots' ring
  orbit reads); `edge=<yd>` (linefront) keeps the gap's whole width that far inside the wall's ends; `inside=<yd>`
  (any shape but a decoy) gives the bots hard bounds (`Within`) of a circle round the selected unit where it stands as
  the shape registers; `lethal=1` (circle, donut, cone, line; not a decoy) marks the shape `Lethal()`; `only=member`
  makes the shape eligible to one player only (players only), drawn with `pick=` (`pick=same`: the member of the last
  pick; not with `at=each`). A cone takes `fix=1` with `to=`: aimed once, at registration, not turning after the unit.
  Drill steps take the plan key `cycle=<k>/<m>` (runs in cycles k, k + m, ...; m 2-12) beside `cycle=even|odd`.
- Blackrock Depths build (WP-G1 §3.9, drill `blackrock-depths-shapes`): `offset=<deg>` (line, not with `to=` or
  `follow=1`) turns the line's fixed facing counterclockwise from the GM's (the run's) facing, and `shift=` reads along
  the turned facing: `offset=90` lays a lane across, `offset=180` points back. Two drill-only steps (in `.mech drill`
  lines, like `marker`): `walk <yd> <ms> [offset=<deg>]` moves the selected creature `yd` along the run's facing over
  `ms` (one relocation every 250 ms, its orientation kept; it moves a rooted unit too, so select a creature that does
  not walk by itself), and `leash <yd> <ms> [role=tank|any] [tick=1000] tag=<n>` posts an OffSpot failure `Zone/<n>` to
  every alive scope member (role=tank: the tanks) farther than `yd` from the selected unit at each tick. A leash
  registers nothing: the bots never see it, so it judges whether they keep up with a walking boss on their own.
- Blackrock Depths build (WP-G2 §3.9, drill `blackrock-depths-shapes-2`): `soak <width> <ms> shape=line
  to=target|member|me` is a beam Soak from the anchor to that unit (`Shapes::Line(from, to, width)`: it turns with the
  unit, its length is the distance at registration; not with `length=` or `to=last`), and `at=target` lands a point
  where the selected unit stands as the repeat registers (a drill parses its steps at its start, so a plain point stays
  where a walking boss started).
- Scarlet Monastery build (SM-BM; drill `scarlet-monastery-shapes` rows torment and glare build on these):
  - `gaze <range> <ms> [arc=180] [lead=<ms>]`: a `Mechanic::Gaze` from the selected creature (else the test owner):
    at the end of the warning every scope member within range who faces it is hit (damage keys as a circle, `rider=`
    too); bots turn away over the look window ([Gaze](#gaze-scarlet-monastery-sm-bm)).
  - On a beam `soak <width> <ms> shape=line to=member|target|me`: `backoff=<yd>` is `EndBacksOff` (the to= member's
    bot walks back along the beam to that far from the source; the beam is made at least that long), `tanknear=<yd>`
    is `TankNearSource` (a tank claimer soaks the first yd; also on a `shape=line` lane), and `exempt=target` leaves
    the to= unit out of the soak (every other scope member eligible). Torment:
    `soak 3 1500 shape=line to=member exempt=target need=4 persist=8000 tick=1000 backoff=10 tanknear=4`
    (select the boss stand-in; `pick=` picks the member, a tank pick shows the back-off).
  - `last=tank|healer|dps|nontank` (soak): `Ordering::roleLast`, that role claims only what the others leave; with or
    without `order=`. The Vigil Flame: `soak 6 2000 anchor=member need=1 last=tank`.
  - `holdfacing=1` (any shape): `HoldTankFacing` of the selected unit (else the test owner) on each shape made: its
    bot tank does not walk round it to re-face it while the shape lives. Thorne's Sow: a `frontal` on the boss
    stand-in first (the tank learns it), then `spot 3 5000 ring=5 holdfacing=1`.
  - `persist=<ms>` `tick=<ms>` on spread and runout: a lasting carrier circle judged at every tick (the Blade window:
    `spread 6 1000 persist=10000 tick=1000 dmg=0`).
- Scarlet Monastery build (WP-G1 §3.9, drill `scarlet-monastery-shapes`): `pick=tank` picks the selected unit's victim
  (none: anyone), so `soak ... to=member pick=tank backoff=10` shows the tank's back-off every time; `leash ... near=1`
  fails each judged member while it stands closer than `yd` (the targeted tank that stayed on him); the drill-only step
  `chase <yd> <ms> [home=1]` makes the selected creature step after its victim every 250 ms at 7 yd/s, from its melee
  range in to its combat reaches + 0.5, never more than `yd` from where it started, and `home=1` puts it back at the
  end (a rooted stand-in follows a tank's drag-out); and a drill's `marker <n>` remembers the member it marked as the
  last pick, so a later `pick=same` lands on it (the Mark carrier).
- Scarlet Monastery build (WP-G2 §3.9, drill `scarlet-monastery-shapes-2`): `along=target` turns a point's axes
  (`shift=`, and a line's facing with its `offset=`) to the selected unit's own facing as the repeat registers, not
  yours (Thorne's furrow: `spot 3 5000 ring=0 at=target along=target shift=5:0`); `past=<yd>` (line, with `reach=1`)
  runs the frozen line that far past its to= unit, so the next `at=last` starts there (Crell's dash); `shift=` on a
  fixed `to=` line (`fix=1` or `reach=1`) now moves its source before it is aimed, along your facing (a blade thrown at
  a player from a point on Herod's ledge; before, it moved the frozen source along the aim; no drill combined them);
  `leash ... anchor=self` judges each member against where it stood as the leash started (the tank that walked round
  Thorne while his facing was held); the drill-only step `holdfacing <ms>` is `Mechanic::HoldTankFacing(the test owner,
  the selected unit, ms)`; and a drill step's `repeat=` / `every=` now repeat it (the runner used to parse and drop
  them, so `pass-eggs` laid one egg a cycle instead of 40), each repeat keeping the step's `tag=` (unlike `.mech test`,
  whose repeats count up: a drill's tag names its mechanic).
- Ragefire Chasm build (WP-G1 §3.9, drill `ragefire-chasm-shapes`):
  - `mound <r> <arm ms> persist=<ms> [speed=5] [erupt=4] [boom=2000] [pick=]` (Oggleflint's Borer): a chaser at the
    selected unit runs at a member at `speed=` yd/s for the arm time plus `persist=`, re-aimed every 250 ms; a circle of
    `r` on it that only that member sees (no damage, no marker, one pass at the arm time); where it stops, a circle of
    `erupt=` with a `boom=` warning and the line's damage keys, for everyone, under `tag=` + 1.
  - `crawl <r> <life ms> yd=<yd> [bearing=0] [off=4] [speed=3] [need=1] [last=<role>] [pick=]` (Jergosh's wisp, as the
    kit's `CrawlPickups` registers it): a Soak on a unit that starts `off=` yd from a member and crawls to the point
    `yd=` from the selected unit at `bearing=` from your facing; a member within `r` takes it, reaching the point is a
    group failure (MissedSoak under `tag=`).
  - `pick=fresh` picks a member, the tank included, the chain has not picked (everyone picked: a new round that never
    starts with the last one); `inside=<yd>:<ahead>` fixes the bots' bounds on the selected unit's place at the parse,
    moved `ahead` yd along your facing (negative: toward you); `hide of=<n> scale=<s>` stands the blockers on random
    points of n on the ring and scales each game object (`.mech test hide ... go=<entry> display=0` uses a boss's own
    template); `marker 0 one=1` (drills) takes Marked off one random holder.
  - Two drill-only steps: `blink <yd> 0 [pick=]` (the selected creature appears that far behind a member, facing it;
    `blink 0 0 at=prev`: on the last point circle's centre; `blink 0 0 home=1`: back) and `cast <spell> <ms> [kick=1]
    [every=<ms>] tag=<n>` (it casts the spell at its victim; `kick=1`: listed for the bots' kicks and a group failure
    when nobody stopped it, else a must-play bar and a group failure when it does not run to its end).
- Zul'Farrak build (WP-G1 §3.9, drill `zul-farrak-shapes`):
  - `inbox=<w>x<l>[:<ahead>]` (any shape but a decoy): the bots' hard bounds (`Within`) of a box `w` wide and `l` long
    along your facing, centered `ahead` yd along it from the selected unit's place at the parse (Antu'sul's trench).
  - `crawl ... from=<yd>:<bearing>`: the crawling unit starts `yd` from the selected unit at `bearing` degrees from
    your facing (a soul rising at a grave), not `off=` from a member; `mark=<n>` (soak, crawl): whoever fills it gains
    n Marked (drill) stacks, up to 10 (a Gathered Soul; the Block's wound: `aura=205009:0:0` then keeps the soaker out
    of the next one).
  - `pick=marked|unmarked|healer`: a member holding Marked (the walker), one without it (the living), a healer by the
    role provider (`marker 1 pick=healer` too); nobody fits: anyone.
  - `circle ... around=<yd>:<n>`: n circles on a ring of `yd` round the landing, the first along your facing (not
    with `grid=`, `anchor=` or `at=each`); `circle ... drop=prefer judge=prefer`: the carrier not inside a live
    lasting point circle of the test owner as it resolves is an OffSpot failure under the tag + 1 (the Icicle's target
    off the puddles).
  - `cast ... twin=1`: a Drill Caster (300404) appears 4 yd to the selected unit's left at the owner's level and casts
    the same spell at the same time; each cast is judged alone (Twin Call: two group failures when neither is kicked;
    a twin killed in time counts as stopped).
  - Four drill-only steps (they register nothing in the plan's damage keys; their judges post to the ledger):
    `afflict <spell> <ms> [n=1] [pick=any|same] [lone=6] [burst=6] tag=<n>` (the spell on n members, cast by the
    owner, on the dispel list while nobody stands within `lone` of the carrier; a carrier that loses it before `ms`
    makes every other member within `burst` a Hit `Zone/<tag>`: Calcify's Shatter), `partner <entry> <ms>
    [every=15000] [grace=3000] [tick=1000] [apart=6] tag=<n>` (a twin of the entry beside the selected unit, its
    health matched; the kill order flips between the two every `every` ms, the disfavored one ignored by the DPS bots
    (`IgnoreEntry.For(Who::Dps)`); a DPS member on the disfavored one outside `grace` of a flip is an OffSpot each
    tick), `stalk <speed> <ms> [every=2000] [trail=<r>] [trailms=15000] [trailtag=<n>] [home=1]` (the selected unit
    walks at a member picked every `every` ms; a lasting no-damage circle of `r` each 2 yd walked) and `floes <r> <ms>
    n=<n> ring=<yd> [center=1] [inset=0] [grace=2000] [tick=1000] tag=<n>` (n circles on a ring round the selected
    unit, plus one on it, the strict bounds of every member for `ms` (each shrunk by `inset`, the live bots' bounds),
    drawn as teal decoys; a member on none of them after `grace` is an OffSpot each tick).
- Gnomeregan build (WP-G1 §3.9, drill `gnomeregan-shapes`):
  - `pick=marked:<n>`: the member holding exactly n Marked (drill) stacks, else anyone (two Rubber Band owners at 1
    and 2 stacks keep their own chains); `marker <n> pick=unmarked` (drills) marks a member without Marked.
  - `circle ... exempt=member`: every scope member but the member of the step's `pick=` (`pick=same`, `pick=marked:<n>`)
    is eligible (TB6's save point bursting on everyone else). Not with `only=member`, `at=each` or `decoy=1`.
  - `cast ... nokick=1` (drills): a do-not-kick entry (priority 0) for the spell, so the bots hold their kicks and the
    cast must run to its end (Patch with no bug alive; not with `kick=1`); `cast ... twin=1 kill=<n>`: the twin (Drill
    Caster) is a kill target of priority n (1-10) while it lives (a duplicating bug first).
  - Three drill-only steps (no damage; their judges post to the ledger): `lights <angle> <ms> [n=1] [len=30]
    [speed=12] [dir=1|-1] [start=<deg>|pick=any] [lit=0] [reverse=0] [stop=2000] [faster=0] [latch=3000] [ahead=3000]
    [step=500] tag=<n>` (KT-G's TurningLights as a drill: n cones of `angle` and `len` on the selected unit, 360 / n
    apart, light 0 at `start` degrees from your facing, at a random member with `pick=any`, else anywhere; dark and
    still for `lit` ms, then turning `speed` degrees a second, the other way every `reverse` ms after a `stop`; a member
    inside a light is Spotted once per `latch` (shared by the lights): a Hit `Zone/<tag>`, and `faster` percent more
    speed, 180 at most; every `step` ms each light's floor over the next `ahead` ms registers as a lasting no-damage
    cone on the unit's spot, hot until the next one is, its contacts reported under the tag + 1), `movecost <above>
    <ms> [band=11:12|0]` (BM-G's move cost, more than `above` Marked stacks, and the ranged band round the owner, on
    the descriptor for `ms`, then taken off: Static scoped to one row) and `saturated <tick> <ms> tag=<n>` (every
    `tick` ms the selected unit inside an armed lasting point circle of the test owner is an OffSpot `Zone/<tag>` on
    its victim: Viscous Fallout's Saturated, the tank's drag-out).
- Uldaman build (WP-G1 §3.9, drill `uldaman-shapes`):
  - `partner ... who=tank` (drills): the flip is the tank's (the Lost Dwarves' active unit): the favored unit is a tank
    TargetEntry of priority 2, the other 1, no DPS ignore (one pool, no kill order), and each tick outside the grace a
    tank whose victim is the disfavored unit is an OffSpot. `who=dps` (the default) is Zul'Farrak's kill-order flip.
  - `lights ... turn=<every>:<ms> [src=<ahead>:<left>]` (drills): step turns (KT-U's TurningLights::TurnTo, Olaf's
    Guard): from `lit`, every `every` ms the light turns the short way in `ms` (1000 at least, below `every`) toward
    the bearing that puts the most living members inside its angle (`MostPlayersBearing`: by bearing alone, tried on
    each member's bearing, ties to the smaller turn) and holds there; the swept floor covers the rest of the turn only.
    `src=` stands the apex that far along and left of the run's facing from the selected unit (30 yd at most). Not with
    `reverse=` or `faster=`; `speed=` is not read.
  - `marker <n> pick=tank` (drills): the selected unit's victim when it is a member below n stacks, else anyone.
- Uldaman build (WP-G2 §3.9, `uldaman-shapes` rows 5-11):
  - `anchor=twin[:<k>]` (circle, donut, cone, line, projectile; drills): a unit anchor on the k-th newest live twin of
    the run's `partner` steps (k 0-3; `twin` is `twin:0`; the dead are skipped, `Drill::TwinPick`), resolved as each
    repeat registers; none that far down registers nothing (a killed shard mirrors nothing). Not with `at=`, `shift=`
    or `follow=1`. The Obsidian Mirrors: `line 40 2500 width=5 anchor=twin to=member pick=tank`, a line from a shard
    walking on its tank.
  - `offset=<deg>` on a projectile: turns its fixed facing as a line's (`shift=` reads along the turned facing; not with
    `to=` or `follow=1`): Archaedas's marchers on chords of the ring.
- T1 world bosses build (WP-G1 §3.9, drills `world-bosses-shapes` at `--group 20` and `world-bosses-shapes-10` at
  `--group 10`): no new grammar; tags in `src/WorldBossesDrillTags.h`, shared with the boss Logic headers.
- Zul'Gurub build (WP-G1 and WP-G2 §3.9; tags in `src/ZulGurubDrillTags.h`, shared with the boss Logic headers):
  - drills `zul-gurub-shapes` (`--group 20`, 4 cycles) and `zul-gurub-shapes-10` (`--group 10`) for the wave 1 rows,
    `zul-gurub-shapes-2` and `zul-gurub-shapes-2-10` (3 cycles) for the wave 2 rows; the program drills (descriptor
    drills, not listed) `zul-gurub-together` (row 8), `zul-gurub-killspot` (row 6) and `zul-gurub-pass` (row 7).
  - `quiet 0 <ms>`: a 0 s window at the warning's end (the Shriek, as live).
  - the program entry `describe <preset> together=<entry> [floor=<pct>] [level=<pct>]`: Mechanic::AddKillTogether over
    the live adds of that entry, leveled within level= (10) percent and held at floor=, with the drill's watcher.
  - `pools ... life=<ms>`: the ledger ends that long after it registers (a drill row leaves no pools behind).
  - `killspot ... add=<entry>`: every live add of that entry on the owner's encounter (a program's `add`) instead of
    the selected creature, each on its own clean spot with `auto=1`; a ledger the command makes ends 2 s after life=.
  - the drill-only step `floes <r> <ms> cone=<deg> [inset=] [grace=] [tick=] tag=<n>`: in place of n= and ring=, the
    one floe is a cone of r (up to 20) and deg (10-180) from the selected unit along its facing then (Gahz'ranka's
    floe, GZ10): its outline the bots' strict bounds, a decoy cone the look, an OffSpot off it at each tick.
- Stormwind Stockade build (WP-G1 §3.9; tags `kStkTag*` 450-479 in `src/MechanicDrill.h`; host test
  `tests/stockade_drill_test.cpp`): no new grammar. The drill `stockade-shapes` (seven 60 s cycles, one boss a cycle,
  `--programs stockade-shapes:7 --duration 420`) runs rows 1-7: Targorr's Chop lanes and the Execution as a
  do-not-kick cast then a kicked one (`cast nokick=1`, `cast kick=1`), Bruegal's carried Cuffed Stacks and the
  re-registered five-link chain on Marked 1-5, Dextren's Risen as crawls to the guards' corner and Grave Dust, Kam's
  trails as persistent 2 yd lanes with sparks crawling them and bomb-lit sparks, Hamhock's gold catches and bodies
  under a persistent and a per-player Spread (`perstack=`), and Bazil's never-fading smoke with `chase`, `saturated`,
  `blink at=prev`, marks and the Flurry, all inside Hamhock's hall. The program drills (descriptor drills, not
  listed) `stockade-risen` (row 4: Drill Adds above the dummy in waves) and `stockade-duels` (row 8: a stream of
  Drill Adds, then `describe frontal-protect` over four Drill Copies and the drill `stockade-lights`, one lantern
  Stack a player and the Flurry, no damage on the dummy).
- Dire Maul build, East (WP G1-E §3.9 rows 1-4; tags `kDmeTag*` 480-509 in `src/MechanicDrill.h`, West and North from
  510; host test `tests/dire_maul_drill_test.cpp`): no new grammar beyond BM-D1's `parkclear=1`. The drill
  `dire-maul-east-shapes` (five 60 s cycles, `--programs dire-maul-east-shapes:5 --duration 300`) runs Zevrim's
  growing pools (`at=prev` re-registration) under a `chase` stand-in that goes home to the altar at each Sacrifice,
  his root lanes from the altar with the tank's lane parked (`park=1 parkclear=1`) and the heroic walls, judged fed
  by `saturated`; Hydrospawn's 2-seat spouts and the heroic one-seat wave sets (`mark=1` riders, a wave on the
  unmarked, a `holdstill` flight); Lethtendris parked in a donut 15-40 yd off the Web that nobody is eligible for,
  `saturated` on the Web's 15 yd circle and the ranged Spread; and Alzzin's hard mode (reported): eight tendrils,
  Run the Vine along them (`to=last:<k>`), the Dream and the Meteor by Marked stacks, Thorn Blades from a held pair
  (`at=last` off a hidden decoy line) and Bonds. The program drill (not listed) `dire-maul-pimgib` holds a Drill
  Add out of the kill order until `describe dire-maul-pimgib phase=2`.
- Dire Maul build, West (WP G1-W §3.9 rows 5-9; tags `kDmwTag*` 510-549 in `src/MechanicDrill.h`, North from 550;
  host test `tests/dire_maul_drill_test.cpp`): no new grammar. The drill `dire-maul-west-shapes` (five 60 s cycles,
  `--programs dire-maul-west-shapes:5 --duration 300`) runs Tendris's beds as Park circles nobody is eligible for
  that end as his next Trample starts casting, with eight one-seat 2 s seeds (`soak ... role=nontank oneclaim=1
  persist=2000`) round him; Illyanna's thrown traps (`mine ... away=6`), Sic 'Em and Ferra's charges from the
  chasing stand-in (`at=target ... reach=1`) and Volley; Kalendris's Pain as Marked: the ranged Spread, a jump to
  whoever stands within 12 yd of a carrier (`runout ... self=205009:1 rider=205009`) and the carriers' walk to him
  (`stack ... anchor=target aura=205009:1`); the Prince's one-seat beam streams nobody Overcharged takes (`soak
  shape=line to=target aura=205009:0:0 mark=1 persist=5000`), Counterspell's `quiet 0`, Flame Sweep, Frost Lance and
  Arcane Step; and Immol'thar's hard mode (reported): forge soaks at named pylons for a DPS without the gaze, a Portal
  on a held pylon, the widening Trample and Chain Snap. The program drills (not listed) `dire-maul-die-together`
  (a Drill Add and a Drill Caster killed together, evened, from phase 2) and `dire-maul-kalendris` (the Pain's
  dispel hold by NearPlayerLacking, phase and NearUnit; weapon users on a Drill Add, spell users on the owner).
- Dire Maul build, North (WP G1-N §3.9 rows 10-16; tags `kDmnTag*` 550-639 in `src/MechanicDrill.h`; host test
  `tests/dire_maul_drill_test.cpp`). New grammar: `flee=1` on a circle on a unit (`anchor=target|me|member`, not
  `decoy=1` or `lethal=1`) is MechanicRef::Flee (the eligible bot runs from the unit toward the ranged); `judge=clear`
  on a `line ... to=member drop=clear` posts an OffSpot on its carrier under `DropJudgeTag(tag)` when, at the
  resolve, the straight line from its source to the carrier crosses a lasting hazard of the run (a `persist=` shape
  or a mine); `stalk ... mark=1` chases the holder of Marked (drill) and `honor=1` lets players' stuns and roots hold
  it, their slows cut its step and a taunt turn it; and the drill step `controls <ms> [kinds=slow,root,stun,
  knockback,taunt] [protect=8] [gap=1500] [tick=250]` lists BM-D2's controls by kind on the selected unit for `ms`
  (due within `protect` yd of the Marked holder), each landed player control spending its kinds a step (worth 2, 1,
  then 0). The drill `dire-maul-north-shapes` (eight 60 s cycles, `--programs dire-maul-north-shapes:8 --duration
  480`) runs Mol'dar's Door and his charges into a pillar's shadow (`hide ... geo=1`) with the Battering Ram chains,
  Kreeg's ordered mugs (`later=tank last=healer mark=1`), Rum and Firewater, Fengus's four chases under `controls`,
  Slip'kik's wired traps (fixed lines turned by `offset=`) and the Yank along a clear line (`min=100 drop=clear,far
  judge=clear`), Kromcrush's squads and the little one's chaser, Gordok's tag team beats, and Da Court (reported):
  the burning donut, Fengus, Mol'dar and the King in round 1, the web, mugs, Whirlwind paths and Yanks in round 2,
  the orders and Royal Whirl. The program drill (not listed) `dire-maul-kromcrush` puts squad Drill Adds above a
  Drill Caster (Kromcrush) and, in phase 2 (his 12%), holds the caster while a squad member stands within 60 yd.
- Wailing Caverns build, the phased bot (WP G1-A §3.9 row 1; tags `kWcTag*` and `kDreamTag*` 640-649 in
  `src/MechanicDrill.h`; host test `tests/wc_drill_test.cpp`). The drill-only step `dream <places> <ms> aura=<spell>
  tag=<n> [at=<ahead>:<left>] [r=3] [humans=3000] [limit=20000] [job=<yd> jobtag=<n> [jobat=0] [jobr=2.5]
  [dwell=1000]] [wound=<pct>] [mark=1]` opens a portal of `r` yd at `at=` from the selected unit (the run frame) for
  `<ms>`, drawn as a Soak: humans take a place by standing in it, and after `humans=` the bots it names (the kit's
  portal order, copied as `Drill::PortalBotOrder`: ranged DPS, melee DPS, a healer only while another awake healer
  stays; never the tank, the stand-in's victim or a dreamer) walk in. A taker gets `<spell>` (a `SPELL_AURA_PHASE`
  aura; its duration set to `limit=` plus 2 s as a backstop), Marked (drill) 1 (the dream
  shapes' `pick=marked`) and, with `wound=`, that percent of its health. With `job=` its dream object opens `jobat=`
  ms after its entry, `job=` yd from the portal: a one-seat Soak in the dream only it may take, held `dwell=` ms within
  `jobr=` yd, wakes it; its timer (`limit=`) wakes it as a failure under `jobtag=`. `dream all 0 ...` puts every alive
  scope member in at once, the tank too. Judges, once per player a step: a named bot not through before the portal
  closed (`tag=`), a bot the rule forbids that took a place (649), a dreamer in combat with the stand-in at its entry
  that no longer is (647 on a dungeon map; 648 elsewhere, where the core's 15 s combat range check ends it), and the
  cast watch (an `AllSpellScript` OnSpellCheckCast hook in `MechanicDrillSpells.cpp`, one relaxed load while no
  `dream` step runs): a scope bot's cast check at a unit in another phase, helpful at a member (646, a healer picking
  a dreamer) or harmful (645, a dreamer at the stand-in it cannot see). The drill `wailing-caverns-shapes` (ten 60 s
  cycles, `--programs wailing-caverns-shapes:10 --duration 600`; it needs the Wailing Caverns spell 219440), row 1 in
  cycles 0 and 1: two places, then one, with dream-only circles and a one-seat dream Soak on the dreamers
  (`aura=219440:1 phasemask=2 pick=marked`) and awake-only circles on the waking (`exclude=219440 phasemask=1
  pick=unmarked`); then four places that only three bots of a group of five may take, and everyone at once for 8 s.
  A step whose polls are dropped before its end (`.mech dummy stop`, a new program, the encounter's end, the owner's
  despawn) wakes its dreamers and ends its cast watch as the last poll goes (`Drill::DreamDropSweep`). The training
  dummy's leash is now measured without the phase, so a dreamer keeps its fight with the dummy; both object sizes
  still count, so the 60 yd leash reads as before for every drill.
- Wailing Caverns build, rows 2-10 (WP G1-B §3.9; tags `kWcTag*` 650-739 in `src/MechanicDrill.h`, the boss
  Logic headers' live numbers where the boss had reported: D1 650-657, D2 660-664, D5 690-699 (its `kDrillTags`
  names, diffed by DT `test_wailing_caverns_skum.py`), D8 710-716; rows 4, 5, 7, 9 and 10 provisional; D6's live
  736-738 named by no step; host test `tests/wc_drill_test.cpp`). No new grammar. One heroic fight a cycle of
  `wailing-caverns-shapes` (cycle k = `cycle=<k>/10`): 2 Anacondra's seeds (six one-seat dream Soaks a dreamer round
  patches 5 yd wider in the dream), 3 Kresh's Ricochet (the baiter's `drop=ray` line, legs chained with `at=last`, each
  lane's 5 s churn a copy read with `at=last:1`), 4 Cobrahn's open door (the crossing back as a dream object on a
  clock, Serpent Strike's dream lane and its waking shimmer on one lane via `to=last`), 5 Pythas's storm in both
  worlds (`phasemask=3`), Storm Leap, the Eye and the rod's overload, 6 Skum's Static (`movecost`, drain Stacks, the
  park circle, the Stampede walked with the tank held by `leash ... anchor=self`, the Live Floor's quarters), 7
  Serpentis's Kill Command on one name with the soothe as a 2 s dream object, 8 Verdan's Slam with the scripted Spot
  fallback (the vine Spots, the vines, the tank's aim Spot), 9 and 10 Mutanus: tank-only 20 yd keep-away circles
  judged by `saturated`, then everyone swallowed (`dream all`) inside a safe circle shrinking 30 to 8 yd (a burning
  donut and the bots' bounds re-registered each second). The sweep runs `wailing-caverns-shapes:10 --duration 600`.
- Razorfen Kraul build (G1 §3.9; tags 750-852 in `src/MechanicDrill.h`, provisional until the boss WPs pin them; host
  test `tests/razorfen_kraul_drill_test.cpp`). The drill `razorfen-kraul-shapes` (rows 1-11, ten 60 s cycles; rows 10
  and 11 share cycle 9) and the program drill `razorfen-kraul-banner` (row 5's Pass with its own preset,
  `PassEntry::RankByStacks`). New grammar: `clone <entry> <ms> [pick=any|fresh|nontank|tank|same] [look=<spell>]
  [apart=<yd>] [hp=<n>] [kill=<n>] [grace=<ms>] [tick=<ms>] [loose=<tag>] tag=<n>`: a unit beside a member. Body mode:
  the member casts `look` on it; a tank target, ignored by the DPS; a DPS on it is an OffSpot under tag=, and the unit
  hitting a non-tank is an OffSpot under loose=. Kill mode (kill=<n>, hp= required): passive and rooted, the DPS's kill
  target of priority n; alive at its end, a group MissedSoak. Either way it joins the run's twins and, at its end, sets
  `pick=same` and `at=prev`. `cast ... by=twin`: the run's newest live twin casts it. `cast ... flip=1` (with kick=1 or
  nokick=1): the spell's interrupt entry is set for this cast only and restored after its judge. `cone ... to=member
  drop=avoid,clear [judge=clear]`: the carrier is given Avoid circles; judge=clear posts OffSpot on DropJudgeTag(tag)
  when the cone lies over a live lasting hazard of the owner at its resolve. The sweeps run `razorfen-kraul-shapes:10
  --duration 600` and `razorfen-kraul-banner`.
- Blackfathom Deeps build (G1 §3.9; tags 900-1049 in `src/MechanicDrill.h`, one block a boss; host test
  `tests/blackfathom_deeps_drill_test.cpp`). The drill `blackfathom-deeps-shapes` (rows 2-11 on flat ground, ten 60 s
  cycles, one row a cycle; row 9 without its depth part, which D7's script and BM-B2's host test prove), the drill
  `blackfathom-deeps-rocks` (row 1 on Baron's rocks, map 48 only: the hop links are map 48's; stand on the ridge's
  center facing north, `.go xyz -341.8 36.7 -52.6 48 0`, with a creature the tank holds on the ridge selected; every
  shape lands at the GM shifted to a rock) and the program drill (not listed) `blackfathom-deeps-static` (row 7's hold
  at 2 Static: a drill line cannot carry a bot condition, so the preset does). New grammar: `lights 0 <ms>
  width=<yd>` is a line light (width up to 12; angle must be 0; no `turn=`): Ghamoo-ra's Spout, its swept floor
  registered as two lines and the sector between them; `lights ... lethal=1` makes the swept floor `Lethal()`;
  `lights ... orbit=<in>:<out>` gives it the orbit band; `linefront ... gaps=2 [solid=6]` puts a second gap at least
  `solid=` yd of wall from the first (Gelihast's March). BM-B1's keys (`orbit=`, `livelen=1`, `spare=`, `claimat=`,
  `rank=`, `noclaim=`) are [below](#blackfathom-deeps-additions-bm-b1). The sweep runs `blackfathom-deeps-shapes:10
  --duration 600`; the live-only tags (906, 907, 946, 984, 985, 1006, 1012, 1035, 1036, 1044, 1045) are
  listed beside the table.
- Razorfen Downs build (G1 §3.9 rows 1-8; tags `kRfdTag*` 1060-1173 in `src/MechanicDrill.h`, one block a boss,
  Ragglesnout's 1140-1149 left to his script; host test `tests/razorfen_downs_drill_test.cpp`). The drill
  `razorfen-downs-shapes` (rows 1-8, eight 60 s cycles, one row a cycle, on flat ground: the map's exits, chords and
  spiral are the boss WPs' host tests). New grammar, both opt-in (no other drill line changes):
  - `crossable=1` (circle or line; drills): a lasting zone on a point (`persist=` required; not with `anchor=`,
    `at=each`, `decoy=1`, `lethal=1` or `flee=1`; `to=` only with `fix=1`) is `MechanicRef::Crossable()`: a boxed-in
    bot crosses the nearest one when no clean way exists, priced by its time inside (Tuten'kash's strands).
  - `frontal ... anchor=twin[:<k>]` (drills): the frontal is sourced on the run's k-th newest live twin instead of the
    selected creature, resolved per repeat (an add's frontal, its victim exempt, the tank re-facing the add: the
    Chef's Cleaver).
  The sweep runs `razorfen-downs-shapes:8 --duration 480`.
- Maraudon build (G1 §3.9 rows 1-10; tags `kMaraTag*` 1200-1399 in `src/MechanicDrill.h`, 20 a boss, one tag per
  mechanic on both difficulties; host test `tests/mara_drill_test.cpp`, alias `mara` with BM-MA1's
  `tests/mara_bmma1_test.cpp`). The drill `maraudon-shapes` (rows 1-9, nine 60 s cycles, one boss a cycle, each
  row's heroic half from 30 s) and the GM drill `maraudon-mother` (row 10, the hard mode's five Khans in one 60 s
  cycle; bots never fight it, no sweep bar). New grammar, all opt-in (no other drill line changes), on BM-MA1's
  [pieces](#maraudon-additions-bm-ma1):
  - `lanes <w> <ms> count=<n> open=<i>[+<j>..]` lays n tiled lanes of `<w>` from the frame's edge as a
    `LaneBuilder::Pattern`, those 1-based lanes open (the bots' free lanes) and the rest real (Landslide's
    Avalanche, F66); `crossopen=<..>` a second Pattern on the other axis with burning cells where two real lanes
    cross (From Every Wall; not with `safe=`, `cross=` or `decoy=`), `crosswidth=<yd>` its own lane width
    (Landslide's 14.2 yd rows beside his 14.0 yd lanes, frame 71x70; default the lane width). The second axis has
    no count of its own: `crossopen=` uses `count=` lanes too (Landslide is 5 by 5); a pattern with unequal axes
    needs a new key.
  - `soak ... window=<lead ms>:<stay ms>` is `MechanicRef::ClaimWindow` (stay -1: the plain hold; Vyletongue 1500:100
    normal, 1200:100 heroic) and `lift=near` is `LiftForClaimer` on every lasting point circle of the owner centred
    inside the soak (his cloud and its keep-off ring, F39; needs `window=`).
  - `circle ... drop=prefer ally=1` adds `DropSpotRule::PreferUnit` (3 yd) on the member under the newest lasting
    circle of the owner on another member (Theradras's crusted ally, F87).
  The sweep runs `maraudon-shapes:9 --duration 540`.
- Sunken Temple build (BM-ST1, for G1's §3.9 row 1, Dreamscythe's Gale and Turn Back; host test
  `tests/sunk_knock_test.cpp`, alias `sunk`). New drill-only step, opt-in (no other drill line changes): `knock <yd>
  <ms> [n=1] [gap=1500] [at=<ahead>:<left>] [r=0] [bycount=<d1>:<d2>:..] [cluster=5] [speedz=7] [far=<yd>]
  [alone=1] [tag=<n>]` throws the alive scope members (the GM with `self=1`) straight away from a point, n times at
  0, gap, ... ms ((n-1) x gap within `<ms>`; n up to 10, gap at least 250): the selected unit's live position at
  each knock, shifted `at=` along the run's facing; `r=` only those within r yd (0: all). Each throw is `<yd>` (up
  to 40), or with `bycount=` (size 0) the entry for the member's cluster count (the members within `cluster=` yd of
  it, itself included, counted before anyone moves; past the list, the last entry). A plain `Unit::KnockbackFrom`
  with vertical speed `speedz=` (1-20): 3.3.5 has no movement force. Judges, both on `tag=` (Zone/<tag> OffSpot;
  a judge needs a tag and a tag a judge): `far=<yd>` at the step's end on every member farther than far yd from the
  point then, `alone=1` (with `bycount=`) at each knock on a thrown member with nobody in its cluster. It deals no
  damage, registers nothing and steers no bot: the row's own `stack` draws the circle and the shared hit. Gale is
  `knock 5 6000 n=4 gap=1500 far=10 tag=<t>`, Turn Back `knock 0 3000 bycount=15:11:7:4:2 cluster=5 alone=1
  tag=<t>`.
- Molten Core build (BM-MC1; host test `tests/mcore_clear_behind_test.cpp`). New drill-only step, opt-in: `flight <yd>
  <ms> [mode=run|throw] [plan=rule|spots|none] [fly=<ms>] [r=60] [break=1] [chain=<yd>] [tag=<n>]` sends the scope
  members within `r=` straight away from the selected unit `<ms>` after the step's start, over whatever pools the row
  laid. `plan=rule` (default) registers `MechanicRef::ClearBehind` for the bots at the step's start, `plan=spots` hands
  each member a spot (`Mechanic::ClearBehindSpots`), `plan=none` prepares nobody. `break=1` (run) ends a run on the
  first pool it meets, `chain=` counts the pools within that many yards of a met one as burst, `tag=` files Zone/<tag>
  OffSpot for a member whose path meets a pool or ends in lava. One log line per flight: `Drill flight (...)`.
  `behind=<run|throw>:<yd>` on a `circle` or a `spread` (not with `persist=`) is `MechanicRef::ClearBehind` alone: it
  moves nobody.
- `bait` moves the test owner to the selected unit (else you): the bait lands on whoever is farthest from it.
- Stack thresholds use the Weakened aura: `.mech weakened <0-7>` sets stacks on the selected player (recorded on the
  test encounter, so `.mech clear` takes them off).

`at=member` lands every repeat on a random alive member of the GM's group on the map, other than the GM (`self=1`
includes the GM). The member is picked when that repeat registers, so delayed repeats follow the bots; the zone is a
point anchor at the member's position then (facing = the GM's), and `scatter=` offsets it. It needs `anchor=point`
(the default) and fails when the group has nobody to land on. `runout` takes the member as its target. `seed=<n>`
seeds the command's own picks (scatter, member, barrage shapes) so a run can be repeated; without it a random seed is
used and printed. Lane placement keeps the registry's own RNG. In the open world the target scope still applies
(`BossMechanics.OpenWorld.CandidateRadius` around the test owner), so keep the bots near the GM.

`.mech barrage` and `.mech minefield` are the bot acceptance runs (the bots in the GM's group, `.gm off`):

- `.mech barrage [secs=30] [every=900] [warn=2000] [shapes=...] [dmg=1] [self=0] [seed=]`: for `secs` seconds, one
  single Zone every `every` ms (100-60000) on a random group member (`self=1` includes the GM), `warn` ms warning
  (0-60000). Each shot picks a kind from `shapes=` (comma separated, any of the five) and its geometry around that
  member: circle r 3-6 on the member; donut 3/8 centred 0-2 yd off the member (the member stands in the safe hole:
  stay in it); cone 60 or 90 degrees, length 15, apex 8 yd from the member facing it; line length 24, width 4, source
  12 yd out at a random bearing, through the member; projectile the same line, width 3, speed 12. `dmg=1` (flat)
  keeps hits visible in `.mech ledger` without killing; `dmg=0` is telegraph only. Ledger tags: 1 circle, 2 donut,
  3 cone, 4 line, 5 projectile. The first shot registers at once, the rest from the test owner's scheduler, so
  `.mech clear` stops the series. The reply prints the shot count and the seed.
- `.mech minefield [count=10] [radius=3] [spread=15] [arm=3000] [grace=500] [dmg=1] [seed=]`: `count` mines of
  `radius` at random points within `spread` yd of the selected unit (else the GM), snapped to the floor, arming after
  `arm` ms with `grace` ms of grace, all in one cap group with cap = count (they never fizzle each other; a second
  minefield gets its own group), `life` 120 s. Mines are tagged 1..count in the ledger. `.mech clear` removes them.
- `.mech minefield layout=u [gap=8] [depth=12] [radius=3] [arm=3000] [grace=500] [dmg=1]` (M4): a fixed U of
  overlapping mines (neighbors at most `radius` apart) opening toward the GM along their facing: two arms whose inner
  edges are `gap` yd apart, `depth` yd long, joined by a wall at the far end (`src/MechanicDrillPlan.h`, desk-checked
  by `tests/drill_plan_test.cpp`). No dice. Lead the bots into the pocket, then walk round the closed end: a bot must
  leave by the mouth (the M3 playtest's "bot left behind" repro). Same cap group, life and tags as above.
- `.mech drill <name> [cycles=3 (alexei 1)] [seed=] [dmg=1] [self=0]`: a boss doc's mechanics scripted on the **selected
  creature** (the boss stand-in; a bot should tank it for the frontals and the stack on it) and the group, one cycle
  after another. Each step is a `.mech test` line (`src/MechanicDrill.h`, desk-checked by `tests/drill_test.cpp`) run
  from the test owner's scheduler, so `.mech clear` stops it; damage steps get `dmg=` (flat, default 1), `self=1` lets
  member picks land on the GM, `cycles` 1-10. The drill-only step `marker <n> [pick=nontank]` sets exactly n stacks of
  Marked (drill) (205009, a harmless stand-in for a boss's eligibility or order aura) on one random member below n;
  `marker 0` takes it off every member. Drill setup never hands out Weakened, and never clears the Weakened members
  earned from real failures (M4 WP-F). The training dummy and the dpssim mechanics mode run the same drills
  through the runner (`src/MechanicDrillRunner.h`: `RunDrill`, `StartProgram`; the sim seam is
  `src/BossMechanicsSim.h`), with their scope player in place of the GM.
  - `smite` (Deadmines SM2, SM3, SM12; 10 s): frontal cone 90 / 8 yd (2 s), a rear cone registered 1.5 s later
    (resolves 1.5 s after the first), Spread 6 on every non-tank (2.5 s). Tags 1, 2, 3.
  - `cookie` (CK4-CK6; 31 s): chowder cone 60 / 8 yd on a random non-tank (follows its facing, 3 breaths 2 s apart
    from 2 s); Gut Bomb RunOut 8 on a non-tank (5 s); Fish Stew: RunOut 4 on a non-tank at three drops 2 s apart, a
    4 yd puddle (1.5 s warning, 8 s) where the eater stands at each drop. Tags 4, 6, 5, 7 (puddles).
  - `fenrus` (FN6; 10 s): Bait, fewest Baited (205008, the drill's rotation debuff) stacks, landing r 6, everyone
    else within 10 yd. `rider=205008` gives everyone the landing hits a Baited stack, the baiter included, so the next
    pick rotates; `weak=1` gives Weakened only to the others caught in the circle (the baiter doing the job gets
    none). The test owner (the Bait's reference) moves to the creature before each bait, so it follows the
    creature when the tank drags it. Tag 1.
  - `alexei` (AB2-AB8; 13 slots of 12 s): each rule alone with a 3 s warning and a 6 s window (No running: HoldStill
    6 s, 1 yd tolerance; Assembly: cluster 2, 6 yd; Keep your distance: Spread 8; Out of bounds: a 7 yd circle on
    the group for the window; Line up: a 4 x 40 yd lane through the group; desks: Spot 3 yd on a 12 yd ring), then
    each heroic pair with a 4 s warning (Out of bounds with each other rule, the lane then shifted 12 yd left;
    Assembly + Line up; Line up + Keep your distance). Tags: 2 still, 3 assembly, 4 distance, 5 bounds, 6 line up,
    7 desks. One cycle by default (2.6 minutes). The desks keep 8 yd apart for up to 9 members (ring 12).
  - `soaks` (26 s): Payday (1 body, non-tank, 2 yd, 2.5 s, near a random non-tank member); two non-tanks get 2
    and 1 Marked (drill) stacks, then an ordered soak (Marked ascending, `order=205009:asc:cap=2`) 6 yd ahead of the
    group (everyone back to 0 at 9 s); the fortune (need 0, 10 yd left of the group: nobody steps on it); a lasting
    3 yd soak on you for 5 s from 19 s into the cycle (walk). Tags 1-4.
  - `ras` (RF1, RF2, RF5; 12 s): a random non-tank gets 3 Marked (drill) stacks (standing in for Chill); a self-keyed
    RunOut 8 (`self=205009:3`) while a Stack 8 on the creature holds the players at 0-2 stacks; a second non-tank
    reaches 3 stacks 2 s in and joins the runners; everyone back to 0 at 9 s (the encounter records them, so its end
    and `.mech clear` also remove them). Tags 2 (stack), 5 (runout). Marked, not fenrus's Baited 205008: in one
    program slice the Baited stacks would decide who runs.
  - `deadmines-followups` (Deadmines Pilot gap 8; 30 s, two cycles by default, every damage step `weak=1`): each
    heroic 1.5 s follow-up after its 2 s first shape, timed from the first one's resolve. 0 s: a 3 yd dash line from
    the creature to a non-tank at least 8 yd away (4 yd excluded at its start), then two more 1.5 s lines, each from
    the last one's end to a non-tank the chain has not hit (SM4). 8 s: a 4 x 25 yd frontal line, then two at
    +-30 degrees (SM7, SM8). 14 s: donut 5 / 14 on the creature, then circle 6 on it (SM10, SM11). 20 s: circle 8 on
    the creature (the tank out too), then a frontal cone 90 / 10 yd (even cycles) or a 4 x 30 yd line through a
    non-tank's spot (odd cycles) (SN1, SN2, SN3). 25 s: circle 5 under every member, then circle 5 under every member
    where it stands as the first wave lands (RZ1, RZ10). Tags: first shapes 1, 4, 6, 8, 11; follow-ups 2 and 3 (second
    and third dash), 5 (aftershocks), 7 (Haft Slam), 9 (cone), 10 (line), 12 (Lookout).
  - `sfk-hunt` (Shadowfang Keep build §3.9: Odo's Hunt OD1, the bell OD3 and its landing OD4, the Echo of Odo BS5;
    30 s, two cycles by default): 0 s, a hunt on a random non-tank, 3 yd catch circle, 2 s howl, then 10 s at 80% run
    speed (5.6 yd/s), passes every 200 ms; 0.5 s, a bell, 1-body Soak 2 yd on one of three points 15 yd apart around
    the creature (not the hunted, `role=nontank`), resolving at 5.5 s: rung, the hunt ends and a 6 yd landing follows
    2 s later (`weak=1`); 15 s, the heroic hunt at 95% (6.65 yd/s) with no bell. `pct=35` (Maul, the landing) in the
    percent mode. Tags: Zone/1 catch at 80%, MissedSoak/2 bell not rung, Zone/3 others in the landing, Zone/4 the
    ringer in it, Zone/5 catch at 95%. The sweep runs `sfk-hunt:4` (120 s, a program runs once per sim iteration).
  - `scholomance-shapes` (Scholomance build §3.9: the short warnings before the heroic sign-off; 40 s, three cycles by
    default = 120 s, heroic numbers in `pct=`): 0 s, Polkelt PK2, a 6 yd fuse ring 3 yd off a non-tank (2 s), then
    two chained rings, each 4 yd off the last one's centre, 1 s each (`at=prev away=4`). 5 s, Malicia MA6, three
    waves 1 s apart of a 4 yd circle 2 yd off every member (1.5 s, `at=each away=2`). 10 s, Illucia IB1, a 4 yd marker
    on any member (1.5 s), then four more, each registered as the last lands where that member will be 1.5 s later
    (`at=predict pick=same`). 19 s, Rattlegore RG4, rings 0-6, 6-12, 12-18 yd on the creature (2 s, then 1.5 s
    apart), then back inward 12-18, 6-12, 0-6 (1 s apart). 28 s, Jandice JB1 heroic, a 3 x 3 grid of 8 yd sigils 11 yd
    apart on the group, one a decoy, and the room's edge as a donut 17-68 yd, 6 s: the decoy's circle is the only safe
    ground. 35 s, Gandling GD4 heroic, three 4 x 40 yd lanes from points 20 yd off the group, each through a different
    non-tank (2 s). Weakened on PK2, IB1 and GD4 (rulings 20, 21). Tags (`Zone/<tag>`): 1 first fuse, 2 chained
    fuses, 3 barrage, 4 first Foresight marker, 5 predicted markers, 6 first ring, 7 rings out, 8 rings in, 9 sigils and
    the edge, 10 portal lanes; 1 and 6 are 2 s lead-ins (reported), the rest are under the sweep's bar
    (`Drill::kScholoBarTags`). The sweep runs `scholomance-shapes:3`.
  - `stratholme-followups` (Stratholme build §3.9: the chained follow-ups and the hidden Barrage before the heroic
    sign-off; 40 s, three cycles by default = 120 s, heroic numbers in `pct=`): 0 s, The Unforgiven UF1, a 30 x 10 yd
    rank through the creature on a fixed frame (3 s, `lanes count=1 frame=30x10`), then the crossing rank on the other
    axis through the same center, 1.5 s after the first passes. 7 s, Malor MZ7 + MZ8, circle 8 on the creature, tank
    included (2 s), then a donut 8-14 (1.5 s). 13 s, the Baroness BA4 + BA5, circle 12 on her (3 s), then the echo,
    a donut 8-32 (2 s; ratio 0.25 so the drawn hole is the real one, the 30 yd leash inside it). 20 s, Balnazzar BZ1,
    a 60 degree / 30 yd cone from the creature aimed at a non-tank and tracking it (2.5 s, `to=member
    exempt=target`), and a second at another non-tank 1.5 s after the first starts. 25 s, Willey WY9, five 58 x 10 yd
    half-hall lines with no marker (`tele=0`), all registered at the call, resolving 3 s later and then 1.5 s apart,
    3 on one half and 2 on the other (even cycles L R L L R, odd R L R R L). Weakened on UF1, MZ7, MZ8 and WY9. Tags
    (`Zone/<tag>`): 1 rank, 2 crossing rank, 3 smash, 4 aftershock, 5 wail, 6 echo, 7 first cone, 8 second cone,
    9 Barrage; 1, 3, 5 and 7 are reported, 2, 4, 6, 8 and 9 are under the sweep's bar (`Drill::kStratBarTags`). The
    sweep runs `stratholme-followups:3`.
  - `stratholme-drops` (Stratholme build X2: the drop spot rule; 30 s, four cycles by default = 120 s, heroic numbers
    in `pct=`, the room a 25 yd circle round the creature): 0 s, two old webs (Nerub'enkan NE3), 5 yd persistent
    circles 10 yd off the group (1 s warning, 24 s). 2 s, NE1, a 5 yd glob on a non-tank (3 s) with `drop=prefer,edge,
    away`: onto an old web (it opens 0.8 s before the landing), else the edge away from the group. 10 s, the Baron
    BR3, a 6 yd Death and Decay on a non-tank (3 s) to the edge, away from the group. 16 s, the Ultimatum HM3, a 6 x
    30 yd lane from the creature to a non-tank (3 s, `exempt=target`, `drop=edge,away,avoid`: S15's rule, the old
    webs standing in for the bone piles). 22 s, Galford GF1, a 4 yd Holy
    Fire on a non-tank (6 s) behind the group (your facing) at the edge. Tags (`Zone/<tag>`): 1 the webs (reported:
    a carrier that steps in for its drop takes a tick), 2 glob, 3 rot, 4 lane, 5 Holy Fire, all four under the
    sweep's bar (`Drill::kDropBarTags`: what the carried shapes hit besides their carrier). The sweep runs
    `stratholme-drops:4`.
  - `stratholme-jump` (Stratholme build X3: the Jump kind; 20 s, six cycles by default = 120 s, heroic numbers in
    `pct=`): 0 s, Timmy's Jump Rope (TC8), three 2 s skips back to back over a 40 yd circle on the creature, each
    trip 25% plus Weakened. 3.5 s, heroic Freeze Tag beside it (TC2): a 6 yd RunOut on a non-tank (2 s) that resolves
    inside the third skip's hop. 10 s, the heroic fallback Double Dutch: five skips of 2, 2, 1.5, 1.5 and 1.5 s. Tags
    (`Jump/<tag>`, `RunOut/2`): 1 rope, 2 the RunOut, 3 Double Dutch's 2 s skips, 4 its 1.5 s skips. The bar: no
    `Jump` hit at all (each one is a bot that did not hop: `.mech bots` "x3 jumps" says why). The sweep runs
    `stratholme-jump:6`.
  - `blackrock-spire-followups` (Blackrock Spire build §3.9, WP-G1 wave 1 rows 0-12 and WP-G2 wave 2 rows 18-30; 40
    s, three cycles by default = 120 s, heroic numbers in `pct=`): 0 s, Omokk OM2's one-two, a 5 x 30 yd line from the
    creature toward a non-tank's spot (2.5 s, `fix=1`), then one toward where that player stands as it lands (1.5 s,
    `pick=same`). 6 s, Gizrul and Halycon HG2 + HG3, two 5 x 30 yd charges 1 s apart through the farthest non-tanks (3
    s, `min=15 reach=1`), and an 8 yd pounce at each line's far end, shown with its line as B7 builds HG3 and landing
    1.5 s after its charge (4.5 s, `at=last` right after its charge). 12 s, the axe chains (WT11 hard mode, Voone's
    VO11), a 2 yd chain from the creature to each of two non-tanks' spots, 8 s (a 10% crossing every 2 s); as they end
    a 1.5 s warning and a line along each (`to=last:1`, `to=last`): even cycles WT11's haul (3 yd, 35%), odd cycles
    Voone's War Cry recall (VO12 -> VO7: 4 yd, 5 yd at the creature excluded, 40%). Weakened on all but OM2. From 22 s
    one Upper Spire row per cycle (`cycle=<k>/3`), on the numbers B10, B12 and B15 build:
    - cycles 0, 3: Emberseer EM2 + EM3 heroic at 16 stacks: ring 1 (a 45 degree slice, random) shown 5 s ahead from the
      nova's edge (11.8 yd), the nova 2.5 s later (2.5 s, erupting as ring 1 launches), rings 2-4 each shown as the one
      before launches (1.5 s), from the apex, turned 60 degrees clockwise and carrying the next turn (`next=60`); 4 yd
      band at 8 yd/s to 45 yd, `park=1 until=23.8`, the hall as `inside=29`; 49.2% fire, Weakened;
    - cycles 1, 4: Rend RG6 heroic: two 68 yd walls (8 yd/s over 86 yd), 3 s and 6 s, both shown at once, each with an
      8 yd gap in the 40 yd middle strip (`edge=15`), the second on the other side within 20 yd of the first; the room's
      width as `inside=20`; 25% frost, Weakened;
    - cycles 2, 5: Drakkisath's Challenge (DR17 + DR18): the Call (everyone to a spot on a 7 yd ring round the
      creature, 4 s), then on a non-tank the lethal ring (a donut 11-13 yd, `lethal=1`, armed 1.5 s after the close for
      10.5 s, 50% for the kill) and six blows 2 s apart (1.5 s each: Thunderclap 8 yd, Ring of Flame 4-12 yd, Sweep 180
      degrees 10 yd, Fire Blast three 4 yd circles, Overhead Cleave 60 degrees 15 yd, Ring of Flame), the ring and the
      blows `only=member` (the challenger) and the blows `inside=10` (the kit's `RingInside`). B15 shuffles the blows;
      the drill's order leaves out the Sweep right after the Thunderclap, which no bot can dodge inside 10 yd bounds.

    Tags (`Zone/<tag>`, the Call `Spot/13`): 1 punch, 2 second punch, 3 charges, 4 pounces, 5 chains, 6 hauls, 7 recall
    lanes, 8 nova, 9 ring 1, 10 rings 2-4, 11 first wall, 12 second wall, 13 the Call, 14 the lethal ring, 15 Sweep, 16
    Overhead Cleave, 17 Fire Blast, 18 Ring of Flame, 19 Thunderclap. 1, 3, 5, 8, 9, 11 and 13 are reported; 2, 4, 6, 7,
    10, 12 and 14-19 are under the sweep's bar (`Drill::kBrsBarTags`: at most 1 hit per tag per spec run, no tag on more
    than 3 specs). It gates the heroic sign-off of B1 (2), B7 (4), B9 (6), B3 (7), B10 (10), B12 (12) and B15 (14-19).
    The sweep runs `blackrock-spire-followups:3`, one sweep for this drill alone (never `;`-joined with another):
    `mechanics_sweep.py run --programs blackrock-spire-followups:3 --duration 120 --iterations 5 --step 100 --jobs 6
    --sweep blackrock-spire-followups` (mod-dpssim `tools/`, after the build).
  - `blackrock-depths-shapes` (Blackrock Depths build §3.9, WP-G1 wave 1; 60 s, two cycles by default = 120 s, heroic
    numbers in `pct=`). Cycle 0, Lord Roccor RO1 + RO3 and Houndmaster Grebmar GR3 + GR4: a Rampage (a 20 x 8 lane
    from the creature, 2.5 s, 60%), then the creature walks 30 yd along your facing at 1.5 yd/s, a Rampage back along
    the route (`offset=180`), 30 yd back home (a 60 yd path); on each leg the tank's leash (8 yd) and everyone's (40
    yd). 47 s and 50 s, a Sic 'em leap: three 3 yd lines from points 10 yd round the creature to a member's spot
    (anyone, then a non-tank) and the 5 yd landing there (1.5 s; 25% and 45%). 52.5 s, Bael'Gar BG4 (WP-HK, `hide`):
    three Boulders 10 yd round the creature, a 5 s Molten Furnace, everyone it sees within 40 yd hit (95%, fire), the
    Boulders gone by 59.5 s ([Hide](#hide-blackrock-depths-wp-hk)). Cycle
    1: Gorosh GO2, the axe (3 yd, 2 s) on a member's spot, the return line from it to the creature shown 4 s (no
    damage) and then locked 2 s (4 yd, 35%); Ok'thor OK1, the Arcane Rupture donut from 8 yd (normal, 30%) and from 6
    yd (heroic, 45%) to 45 yd, 3 s; Loregrain LG1-LG3, three Fire Tides (a Stack on the ward and a donut from its edge
    to 45 yd, 4 s, 45%) at three ward spots hugging the creature, radius 5, 3 and 4; Incendius IN8 / IN13 / IN11 on a
    48 x 22 yd strip round the creature (long axis along your facing): lethal 4 yd bands on all four edges (5 s, then
    persistent), the next 2 yd of the long edges (5 s), and two 10 yd Arm Sweeps across it (4 s, 30%, lethal), the
    middle and then the group's side. Weakened on all but the Rampage, the shown return line, the Stack and the sweeps.

    Tags (`Zone/<tag>`, the ward `Stack/11`): 1 Rampage, 2 tank leash, 3 everyone's leash, 4 leap lines, 5 leap
    landing, 6 axe, 7 shown return, 8 locked return, 9 Rupture, 10 heroic Rupture, 11 the ward's Stack, 12 Fire Tide,
    13 edge bands, 14 crumble bands, 15 Arm Sweep, 16 Molten Furnace. 1, 6, 7 and 11 are reported; the others are
    under the sweep's bar (`Drill::kBrdBarTags`). It gates the heroic sign-off of D2 (2, 3), D3 (4, 5), D5 (8-10), D7
    (12), D11 / D12 (13-15) and D13 (16). The sweep runs `blackrock-depths-shapes:2`, one sweep for this drill alone:
    `mechanics_sweep.py run --programs blackrock-depths-shapes:2 --duration 120 --iterations 5 --step 100 --jobs 6
    --sweep blackrock-depths-shapes`.
  - `blackrock-depths-shapes-2` (Blackrock Depths build §3.9, WP-G2 wave 2; 60 s, two cycles = 120 s, heroic numbers
    in `pct=`): cycle 0 the Emperor's Nemesis (EM2): three 8 s line Soaks of one body, 2 yd, from Moira's spot 15 yd to
    the creature's left to the creature (3 s to step in, judged every second for 5 s), the creature walking 6 yd along
    your facing during the first and back during the second; cycle 1 the Seven's Seething Cold (TS4: anchorless Stack
    6, cluster 2, 3 s + 10 s), Argelmach's Livewire (AR8: a persistent 8 yd circle on a non-tank, 4% every 2 s, and a
    30% burst on it at 12 s), Magmus's Crossfire (MG3: a 10 yd lane across a 39 yd hall at the creature's spot, 45% +
    Weakened, burning 15% a second to 6 s, while the creature walks 12 yd out of it; a second one 12 s later walks it
    home) and Flame Wall (MG4: a 12 yd strip along the left wall, 8 s, 15% a second). Tags 21 (Soak, group bar 2), 22,
    25-27 gated, 23-24 reported (`kBrd2BarTags`, `kBrd2GroupTags`). The sweep runs `blackrock-depths-shapes-2:2`, one
    sweep for this drill alone: `mechanics_sweep.py run --programs blackrock-depths-shapes-2:2 --duration 120
    --iterations 5 --step 100 --jobs 6 --sweep blackrock-depths-shapes-2`.
  - `scarlet-monastery-shapes` (Scarlet Monastery build §3.9, WP-G1 wave 1, F-1b live timings; 60 s, three cycles = 180
    s, heroic numbers in `pct=`): cycle 0 Vishas's Torment (VI4: a 9.5 s beam Soak from the creature, 1.5 s to step in
    and eight judged seconds, need 4, first on the tank, who backs off 10 yd, then on a non-tank, the tank soaking at
    his end), Loksey's Mark twice (LK3: a non-tank carrier, Marked and the only one eligible for a 5 s Bait that sends
    it 22 yd off the creature; then nine 5 yd markers 0-2 yd round it every 0.5 s, each landing 1.5 s later at 45% +
    Weakened: one circle for the others, one at the same spot for the carrier); cycle 1 Ironspine (IR1: the rot under
    him growing 7, 8, 9, 10 yd every 10 s; IR5: two 7 yd pools under players with each rot, lasting to the rot's end at
    41.5 s (live 60 s and growing: no drill grammar grows a pool on a member's spot); IR6: a Glare every 6 s, 40 yd; the
    creature chases the tank), Doan (DN3: three non-tanks carry an 8 yd burst, 5 s, to the edge of a 19 yd room, away
    from the group; DN3a: a 3 yd fire pool 1 s after the last carrier's burst); cycle 2 Thalnos's crypt on a hard mode
    pull (RH1 Galvar's banner from 5 s: a 10 yd zone at the creature's feet that only the tank sees, no damage, 3 s + 27
    s, the creature chasing the tank; TH3 Flame Spike at 6 s and 21 s: a random carrier, tank included, walks a 4 yd
    marker for 2 s to the edge of a 14 yd room (the crypt's area), away from the group and off the live pools; the
    pillar 1.5 s after the landing, 45% + Weakened, the carrier included; then a 4 yd pool, 8% a second for 30 s). Tags
    1 (Soak, group bar 5), 2 and 6 (tank only), 4, 5 and 13 (a random carrier) gated and also barred on the reference
    members, 7-11 and 14 gated, 3 and 12 reported (`kSmBarTags`, `kSmGroupTags`, `kSmReferenceTags`). The live numbers
    are mirrored by hand from the bosses' Logic headers (`*Logic.h` in mod-dungeon-bosses `ScarletMonastery/`): change
    both together.
    The sweep runs `scarlet-monastery-shapes:3`, one sweep for this drill alone, 180 s: `mechanics_sweep.py run
    --programs scarlet-monastery-shapes:3 --duration 180 --iterations 5 --step 100 --jobs 6 --sweep
    scarlet-monastery-shapes`.
  - `scarlet-monastery-shapes-2` (Scarlet Monastery build §3.9, WP-G2 wave 2; 60 s, three cycles = 180 s, heroic
    numbers in `pct=`, NAVMESH sizes): cycle 0 Thorne (GD1a: a 120 deg / 8 yd Prune every 10 s; GD1: three carriers
    Marked, a 3 yd furrow Spot 5 yd ahead of the creature along its own facing, 5 s, `holdfacing 9000` from the Sow to
    the cutting Prune and the tank judged against its own spot (4 yd); GD2: Holy Water 12 yd, 2.5 s; GD2a: 8 yd under
    the creature that only the tank sees, 8 s, the creature chasing the tank; the second Sow's seeds bloom at once, 6
    yd, 2 s: the step-out ring inside the hold), Halden (MA4: the 5-11 yd band round the creature, 8 s, while it walks
    4 yd out and back); cycle 1 Whitemane (WM5: four flares 10 s apart, a 1-body 6 yd Soak on the next non-tank carrier,
    the unmarked eligible, `last=tank`, a 6 yd circle judging the Marked (Seared) near it; the fourth leaves the tank
    alone eligible, and the tank is leashed to the creature over the first three), Crell (AR7: the Blade's 6 yd
    spread, 15 s, and two chains of five 3 yd dashes, 2 s then 1 s each, from the creature through four non-tanks and
    the tank, 5 yd past each); cycle 2 Herod (HB1: the ledge band 13-40 yd round the pit's center 3 yd past the
    creature, the 10 yd lanes out and home, six 4 x 32 yd blades thrown at players from the 19.3 yd lap at 12 yd/s;
    HM3: two 4 x 10 yd beams from 3 yd off the pit's center, 30 deg every 1.5 s, 12 steps one way, the hard mode lap at
    the flip (14 yd/s, five pairs of blades, 60%), 12 back, the creature chasing the tank). Tags 21-27 and 30-40 gated
    (23, 25 and 31 tank only; 21, 26 and 30 a random carrier: also barred on the reference members), 29 (Soak, group
    bar 2), 32 reported (`kSm2BarTags`, `kSm2GroupTags`, `kSm2ReferenceTags`). The sweep runs
    `scarlet-monastery-shapes-2:3`, one sweep for this drill alone, 180 s: `mechanics_sweep.py run --programs
    scarlet-monastery-shapes-2:3 --duration 180 --iterations 5 --step 100 --jobs 6 --sweep scarlet-monastery-shapes-2`.
  - `ragefire-chasm-shapes` (Ragefire Chasm build §3.9, WP-G1; 60 s, three cycles = 180 s, heroic numbers in `pct=`):
    cycle 0 Oggleflint (OG1 + OG2: two, three, then four mounds on distinct members, tank included, 3 yd and 5 yd/s for
    4 s, then 4 yd eruptions, 12 s apart, the creature chasing a hunted tank, everything inside the den's 13 yd; OG4:
    three chained 3 yd blows on a member none of one, then two, mounds hunts, the creature landing on each; then
    five mounds, every member hunted, reported; a 2 s and a 3 s kickable cast in the gaps); cycle 1
    Jergosh and Bazzalan (JR2: a 6 yd Spread on 2, 3 and 5 Marked carriers, the second losing one in the middle of its
    2.5 s; JR5: two wisps crawling 50 yd at 3 yd/s across them; three 5 s kickable channels 15 s apart, each followed by
    a must-play bar of another school and then one of the kicked school; BZ5: an 8 yd fan, then BZ7: a 6 yd one after
    each of three Shadowsteps behind different members, 2.5 s apart); cycle 2 Taragaman (TG3 + TG5: the 10 yd ring, 2 s,
    five ticks, and ten 4 yd spots every 0.5 s, 0-4 yd off a shuffled rotation, 1.5 s each, three times; TG6: a Hide
    behind three spikes of size 2 on random points of four at 10 yd, then behind an opposite pair, 4 s; a 2 s and a 3 s
    kickable cast between them; TG9's 6 yd bursts, reported). Tags 2, 3, 5, 6, 8-13 gated (2, 3, 5, 9, 10, 11 on the
    reference members too), 7 the wisps eaten, 14, 20 and 21 the 5 s, 3 s and 2 s windows nobody kicked and 16 the other
    school's bars lost (group bars), 1, 4, 15 (the kicked school's bar: a creature's lockout ignores PreventionType, so
    it is lost by design), 17, 18 and 19 (the five mounds' circles and eruptions) reported (`kRfcBarTags`,
    `kRfcGroupTags`, `kRfcReferenceTags`). The live numbers are mirrored by hand from the bosses' Logic headers (`*Logic.h` in
    mod-dungeon-bosses `RagefireChasm/`): change both together. The sweep runs `ragefire-chasm-shapes:3`, one sweep for
    this drill alone, 180 s: `mechanics_sweep.py run --programs ragefire-chasm-shapes:3 --duration 180 --iterations 5
    --step 100 --jobs 6 --sweep ragefire-chasm-shapes`.
  - `zul-farrak-shapes` (Zul'Farrak build §3.9, WP-G1; 60 s, five cycles = 300 s, heroic numbers in `pct=`, §10
    rulings): cycle 0 Theka (TK1 + TK2: two 4 x 30 yd swarm projectiles at 5 yd/s from points 60 degrees either side of
    your facing, the creature walking 6 yd meanwhile, the turn after it at their end and the 6 yd circle on it as the
    body lands; normal's single line at 4 yd/s) and Antu'sul (AS6: 6 yd bolts on anyone in a 10 x 42 yd trench, 9 s
    apart; AS3 / AS7: a 3-stack, then a 5-stack Marked carrier on the dispel list while nobody is within 6 yd, a dispel
    near others a Hit; AS10: the 5-stack carrier's 6 yd Stack on the creature); cycle 1 Zum'rah (ZR4 / ZR6: a walker,
    eight souls every 2 s from 45 to 58 yd out crawling at 4 yd/s, each taken a Marked stack, the 3-stack delivery at
    the cauldron; ZR12-ZR14: walker-only wails and graves `seen=11` next to living-only echoes; §7 #30 A: a healer
    walker with `healreach=1` souls, leashed 36.5 yd to the tank) and the crew (BC8 Rain of Fire; BC9 the Seed's 10 yd
    RunOut, BC1 Gang Up on a fresh mark and BC4 the Ambush under it, landing together; an Ambush elsewhere); cycle 2 the
    Pyramid (PY1: six 1-body Block soaks 12, 10, 8, 6, 5 s apart, the soaker Marked and kept out until healed; PY4: two
    28 x 35 yd barrel lanes below the landing's 10 yd bounds; PY7: two Trampling lanes); cycle 3 Ukorz (UK1: a twin and
    the kill order flipping every 7.5 s, the heroic pace at bot DPS; UK3 + UK4: two 8 yd Bladestorms walking at players
    at 5 yd/s with sand trails; UK13: the donut 30, 25, 20, 15, 10 yd to 60 (the whole mesa), 6 s a step, with UK12's 8
    yd Lashes and UK5's pairs of pits); cycle 4 the pool (GZ2 / GZ3: eleven 14 yd puddles on a 30 yd ring and the 57 x
    15 yd pool, water reported, two 3 s Discharges; GZ6: two 2.5 s Icicles dropped into a puddle) and the hard mode,
    reported (GZ19's 15 yd gather on a walking anchor with a 6 yd lasting spread, three Twin Calls, two sets of five
    floes (bounds inset 1 yd) under Storm Strikes three a second, two Storm's Chosen Stacks). Tags 1-8, 12-19, 21-24,
    26, 28, 29, 32, 34 gated and barred on the reference members too, 9, 10, 20 group bars, 11, 25, 27, 30, 31, 33,
    35-40 reported (`kZfBarTags`, `kZfGroupTags`, `kZfReferenceTags`, `kZfReportedTags`). The live numbers are mirrored
    by hand from the bosses' Logic headers in mod-dungeon-bosses `ZulFarrak/`: change both together. The sweep runs
    `zul-farrak-shapes:5`, one sweep for this drill alone, 300 s: `mechanics_sweep.py run --programs zul-farrak-shapes:5
    --duration 300 --iterations 5 --step 100 --jobs 6 --sweep zul-farrak-shapes`.
  - `gnomeregan-shapes` (Gnomeregan build §3.9, WP-G1; 60 s, six cycles = 360 s, one boss a cycle, heroic numbers in
    `pct=`): cycle 0 Techbot (TB1: two 5 yd Lag Spikes where a member stood; TB6 + TB7: two Rubber Band owners at once,
    a 6 yd RunOut, each one's 6 yd save point set at 2 s and bursting at 5 s on everyone but its owner, spikes under
    each owner at 2 s and 3.5 s, 12 bug echoes near members on each spike; TB8: two Battle Nets; TB3 + TB4: three
    Duplications on a twin listed as a kill target, Patch twice listed for kicks and twice as a never-kick entry);
    cycle 1 Viscous Fallout (the creature follows its tank for 36 s, `saturated` judging it in an armed pool; six
    Sloughs of 7 to 9 yd under it, two 5 yd globs and their pools, Volley pools under everyone twice, 30 Leaking pools;
    then two Marked 10 carriers spreading 6 yd and Half-Life twice: a 10 yd Stack for Marked 4+ and a keep-out for the
    rest); cycle 2 Electrocutioner 6000 (`movecost 4` with the 11-12 yd band for 56 s, two pairs of Marked 6 carriers;
    the 8 yd donut and the 15 yd circle in turn, twice; three pairs of 40 degree Megavolt cones; Chain Bolt kicks with
    the 10 yd and the 6 yd spreads; two 10 yd discharges from the carriers and two circles on a carrier; the healer
    past 13 yd reported); cycle 3 the Alert System (MA1 twice: a 40 degree light on a member, dark 2 s, 60 degrees
    clockwise in 3 s; MA2-MA4: two opposite 30 degree lights for 42 s at 12 degrees a second, reversing every 15 s
    after a 2 s stop, +10% per Spotted; §7 #21: past 30 yd every 3 s); cycle 4 Crowd Pummeler (combinations of 3, 5
    and 8 punches from the creature along your facing: the halves to 30 yd either side of the center line, Pummel
    12 yd, Clinch 12-40 yd, the 8 yd Uppercut lane, all registered at the call, strikes at n x 1 s + 0.8 s then 1.2 s
    apart, One-Two pairs from the fourth punch) and The Big One twice (the creature steps back 15 yd and walks home at
    3 yd/s under an 8 yd Stack); cycle 5 Thermaplugg (plates 25 yd out on the face bearings, two then three after an
    Override, the soaker Marked and the tank last; two walking bombs at 4.6 yd/s with a RunOut on the mark; 3 yd mines
    and their 6 yd rings under everyone; a Detonator kick) and the Whole Workshop, reported (20 mines, 45 projectiles at
    2 yd/s, two lights on the creature walking 10 yd, two fist combinations from a point 50 yd out, Justice's donut).
    Tags 1, 3-6, 20-27, 40-42, 44-46, 48, 50, 52, 54, 60-64, 70, 74, 75 gated and barred on the reference members too,
    10-12, 43, 71, 77 group bars, 2, 47, 51, 53, 72, 73, 76, 80-85 reported (`kGnBarTags`, `kGnGroupTags`,
    `kGnReferenceTags`, `kGnReportedTags`); one block per boss (Techbot 1-19, Fallout 20-39, Electrocutioner 40-49,
    the Alert System 50-59, Pummeler 60-69, Thermaplugg 70-79, the hard mode 80-89), mirrored by the bosses' Logic
    headers in mod-dungeon-bosses `Gnomeregan/`: change both together. The sweep runs `gnomeregan-shapes:6`, one sweep
    for this drill alone, 360 s: `mechanics_sweep.py run --programs gnomeregan-shapes:6 --duration 360 --iterations 5
    --step 100 --jobs 6 --sweep gnomeregan-shapes`. Host tests: `tests/gnomer_drill_test.cpp` (the program parses, the
    tag blocks, the new steps' judges), with BM-G's `tests/gnomer_bmg_test.cpp`.
  - `uldaman-shapes` (Uldaman build §3.9, WP-G1 rows 1-4 and WP-G2 rows 5-11; nine 60 s cycles with `cycle=<k>/9`,
    one boss a cycle, all nine by default, 540 s): cycle 0 Revelosh heroic (25 Wild Sparks of 3 yd drifting at walk
    speed through the group and back, one more per color fired; surges of one, two and three colors: Spread 7, 4 yd
    circles under everyone, 10 yd on the creature; two Command the Shaft kicks; the Grounded Shaft 12 yd off as six
    2 s arcs, each a Soak of one ordered by Marked ascending capped at 3 that hands its soaker a stack); cycle 1 the
    Lost Dwarves heroic (a `partner ... who=tank` swap every 15 s the tank follows, Olaf's Guard as a 120 degree 10 yd
    light 6 yd to the creature's right turning in 2 s steps every 8 s toward the most players with a Shield Bash every
    2 s, Volley pairs, Laps from either room end through a player, two play-call kicks, Shield Bounce and Over the Top
    as a Stack on the 6 yd shadow 5 yd behind Olaf with the 60% outside it); cycle 2 Ironaya heroic (colors as Marked
    stacks: tank Arcane 3, healer Holy 1, then Holy 2 and Arcane 4 twice; hammers as a Soak of the color's count with
    the other color's 8 yd circle on the same spot, one then both colors; Wrath of Light as an 8 yd spread; Judgment's
    four 4 yd runes, one Stack per rune for its one stack value, Holy and Arcane on the two diagonals, the stone
    outside each carrier's own rune; the Conduit as a never-flipping `partner` the DPS bots leave alone); cycle 3 the
    Obsidian Sentinel heroic (Excavation's Rubble, Pit and Trench, all ending at the switch to Destruction, the
    creature chasing its tank off them; a backlog shard and Splinter's new one as `partner` twins on the tank; the
    Lance with an Obsidian Mirror from each living shard, `anchor=twin`; the Slam, the donut, Reconstitute to kick);
    cycle 4 the Ancient Stone Keeper heroic (gales of two, three and four Hides from point sources 90 degrees apart
    and 3 s apart round six pillars, BM-U's `from=`, `inturn=1` and `watch=1`; two storms sliding downwind into a lee
    of the first source during the first and the last gale and lasting; Scouring Sands between gales); cycle 5 Galgann
    heroic (an Amplify carrier as 1 Marked; fuses as `crawl` touch Soaks at 4 yd/s to charges 16 yd out, the carrier
    excluded, each with the 8 yd half circle cave-in at its charge landing as it arrives, one then two at once; a
    charge's Burning Rubble all cycle; firebombs under everyone); cycle 6 Grimlok heroic (the creature chasing its
    tank out of tank-only fields at its feet, `saturated` judging the tank; the basilisk as a `partner` twin; the
    Windfury Stack for `role=rangedheal`; Magma landings and fields; the six arcs between four totem spots; Chain Bolt
    kicks with their spread, no Weakened; Earthen Spikes); cycle 7 the Stone Keepers heroic (the awake Keeper and two
    heirs on the creature at +15% a core, Core Bursts on the corpse, the Restless Ring from the sleepers' pedestals and
    the echoes from the dead Keepers', a pedestal's cast tagged by power as live: 104 Trample, 105 Fault Line, 106
    Boulder); cycle 8 Archaedas heroic (nine marchers on chords of the 31 yd ring, three a wake, a Shatterpoint timed
    to each wake's crossing, six Guardians out and back on the star chords, four Warders with their 8 s cracks,
    Tremor) and the Makers' Lights' load, reported (colors, eleven colored lanes, two hammers, and two Walls of Stone
    8 s apart as live: 70 yd across over 70 yd at 10 yd/s, two fronts on one cut of 4 yd two-colored pieces,
    `segments=4`). `kUlBarTags` gated and barred on the reference members too (`kUlReferenceTags`), `kUlGroupTags`
    group bars (5, 6, 26, 40, 66, 80, 82, 96), `kUlReportedTags` reported (23, 29, 43, 67, 74, 75, 85, 86, 90, 99,
    120-123); `kUlLiveOnlyTags` (74, 75, 82, 85, 86) are the live clears' tags the drill never posts (82 Galgann's
    shake is the live group failure, 80 the drill's missed fuse); one block per boss (Revelosh 1-19, the Lost Dwarves
    20-39, Ironaya 40-59, the Sentinel 60-69, the Ancient Stone Keeper 70-79, Galgann 80-89, Grimlok 90-99, the Stone
    Keepers 100-109, Archaedas 110-119, the Makers' Lights 120-139, `UlGateOf`), mirrored by the bosses' Logic headers
    in mod-dungeon-bosses `Uldaman/`: change both together. The sweep runs `uldaman-shapes:9`, one sweep for this drill
    alone, 540 s:
    `mechanics_sweep.py run --programs uldaman-shapes:9 --duration 540 --iterations 5 --step 100 --jobs 6 --sweep
    uldaman-shapes`. Host test: `tests/uldaman_drill_test.cpp`.
- `.mech bots [all]`: per bot in the GM's group (`all`: every bot on the map, to check the gate on bot-only groups):
  the boss-mechanics strategy status, mode, target and distance, time left to leave, counters, ledger hits. The report
  is part of the playerbots glue; a build without playerbots prints that bot support is not compiled.

- `.mech list`: id, kind, shape, color, tag, time to resolve and to expiry, marker count, and the flags projectile,
  mine, persistent, decoy.
- `.mech markers [range]`: every live marker within range (100 yd) of the GM, one line each: mechanic id, layer
  (outline / fill), display decoded (shape, color, ladder step, line aspect k), the scale the creature really has and
  the one the server asked for, native and current display, x y z o, distance and bearing from the GM (absolute and
  relative to the GM's facing), and the drawn extent the server intends (a line's length k x scale and its far end).
  With `Debug = 1` the same line is logged for every marker spawn, display swap and scale change.
- `.mech ledger [name]`: per encounter, per-player failure counts by tag; with a name, also that player's last ten
  events.
- `.mech weakened n`: sets n stacks on the selected player (yourself when none), for the threat check.
- `.mech palette out in [cross] [cell]`: the test encounter's get-out and get-in colors for new test mechanics (any
  colors), and optionally the second-axis lane and crossing cell colors (default yellow, purple).
- `.mech clear`: ends the `.mech test` encounters only (markers, mechanics, ledger, the Weakened they stacked), drops
  combat with the test owner and despawns it. A real boss fight on the map keeps its mechanics.
- `.mech clear all`: ends **every** encounter on the map, real bosses included (the boss's next registration then
  runs as a bare implicit encounter: default palette, no boss state binding, no failure listener).
- A mine without `life=` never expires, so it keeps the test owner from its idle despawn: `.mech clear` it.

## Training dummy (300402, M4)

The Mechanics Training Dummy (`npc_boss_mechanics_dummy`, `src/MechanicDummyAI.h/.cpp`) runs a drill program on
itself as the boss stand-in, so players (no GM needed) and their bots can practice. Spawn it with `.npc add 300402`.

- **Engage**: hit it. It begins its own encounter, scoped to the player who engaged it (a pet's owner; a GM's hit
  picks a fighting non-GM player), and runs the program for that player's group (raid) on a loop. It never dies,
  moves or attacks: hits leave 1 health, a **40% floor** is put back every second (above every execute range), it
  turns in place to face the top of its threat list (the tank of the frontal exemption and `pick=nontank`). Its level
  follows the scope player (percent damage reads it).
- **Scope**: only the scope player's group and the players fighting it are hit (`Registry::IsInTestScope`), never a
  bystander. Every second the scope set becomes the scope player plus the players in combat with it (within 60 yd):
  a player who walks off drops out. When the scope player's group has left the fight while others still fight, the
  program restarts for one of them (and the last group leaves the scope).
- **Gossip** (talk to it): the program (every drill then barrage and minefield, one drill, or barrage only), the
  damage (none: failures still count; 1 flat per hit, the default; or **percent**: each mechanic's own `pct=` of
  reference health, 20% for most, as a dungeon boss would hit), "whisper me the failure report" (the ledger by player
  and tag, or the last fight's once it ended), and "stop". A choice made while it is engaged restarts the program at
  once (the ledger is kept); otherwise the program starts on the next engage. **While a program runs, only the scope
  player's group (raid) or a GM may change or stop it**; anyone may start one on an idle dummy and read the report.
- **`.mech dummy <program|stop|report> [dmg=<n>|dmg=pct]`** (GM, the dummy selected): the same, from the command line.
- **Programs** (`Drill::ParseProgram`): `all` (the default: `smite,cookie,fenrus,soaks,ras,alexei,barrage:30,
  minefield:30`), `none` (the encounter and scope only), or comma-separated entries `<name>[:<n>]`: a drill name (n =
  cycles, default the drill's), `lanes` (n = cycles, default 3), `barrage`, `minefield` or `uminefield` (n = seconds,
  default 30). Entries run one after another, 4 s apart; barrage and minefields use the `.mech barrage` /
  `.mech minefield` defaults around the scope player.
- **A failed entry** (a step that no longer parses, for example a spell row missing after a deploy, or nobody alive to
  land on) is skipped; it is logged at `LOG_ERROR`, whispered to the scope player, and recorded on the encounter (the
  sim reads it with `Sim::TakeProgramErrors`).
- **What ends the encounter**: an evade (every player beyond 60 yd or out of combat, checked every second; or 2
  minutes with no valid player in combat with it, e.g. only pets), the gossip stop or `.mech dummy stop`, death (only
  by force), despawn, and `.mech clear all` (the dummy then stays quiet, in combat with no program, until the next
  engage or gossip choice). `.mech clear` leaves it alone. The end drops the pending steps, mechanics, markers,
  ledger, and the Weakened and Marked (drill) stacks it gave.

## Bots

Playerbots dodge every `Zone` (and `Frontal`, unless the tank exemption covers them) from the registry's exact
geometry, never from the markers. The glue (`MechanicBot*`) compiles only when mod-playerbots is enabled
(`MechanicBotGuard.h`: `MOD_PLAYERBOTS` and `__has_include("PlayerbotAI.h")`); without it `AddSC_boss_mechanics_bots`
is empty and `.mech bots` says so. No mod-playerbots or core edits.

### Strategy

| Kind | Name | Relevance |
| --- | --- | --- |
| strategy | `boss mechanics` (generic: combat and non-combat engines) | |
| trigger / action | `boss mechanic reposition` -> `boss mechanic move` (a `MovementAction`, `MOVEMENT_FORCED`) | 96 |
| trigger / action | `boss mechanic hold` -> `boss mechanic hold` (stop, clear the motion master, face) | 95 |
| trigger / action | `boss mechanic face` -> `boss mechanic face` (turn to the look-away facing) | 94 |
| multiplier | `boss mechanic lock` | |
| value | `boss mechanic state` | |

Both triggers run the brain once per game-time millisecond. It keeps a view of the registry (rebuilt on a registry
revision change, every 200 ms while not Idle, every `MovingAnchorRecheckMs` with unit-anchored hazards, every second
while Idle on a map with mechanics) and runs the mode machine:

- **Idle**: nothing relevant. A hazard is relevant when its windows meet `[now, now + HorizonMs]` and the bot could
  reach its region (bounds + margin) before its first window plus 2 s, plus 3 yd: an open or endless hazard (a
  persistent zone, a 120 s mine) keeps only the bots near it in Watch. A relevant hazard -> Watch.
- **Watch**: relevant hazards; the spot and the current motion are safe. Spot unsafe -> solve -> Escape (while the
  solve waits for the rate limit or the per-map budget, the lock already acts as in Escape). Only the bot's current
  spline (follow, chase) crosses a hazard -> re-route: a solve with the spline's end as the role anchor and without
  the bot's own spot, offered only targets at least 1 yd closer to that end (so a narrow gap is tried at the reduced
  margin instead of settling for a spot that makes no progress); a clean target -> Escape there, then straight back to
  Watch, where the stock motion resumes (and is re-routed again if it still crosses). No clean way around, or the
  spline's end is itself unsafe -> Hold where it stands (until the hazard ends, at most `HoldCapMs`).
- **Escape**: walking the solver's path. Within 0.6 yd at a spot that is safe (or once our spline has ended), or the
  move we sent ended short at a spot that is safe anyway -> Hold. (An exit lies 0.5 yd beyond the margin, so a bot
  stopped 0.6 yd short would still stand in it.) Path or target turned unsafe -> re-solve; a plan from the
  reduced-margin pass is re-checked at the reduced margins. A clear Fallback (its path spends no time inside an exact
  hitbox while hot) never passed the margins, so it walks on while the rest of its way stays clear and its end stays
  outside every exact hitbox; a hot one, or one that breaks a hard region, is solved again (`Solver::FallbackHolds`, M4:
  re-solving a clear Fallback on every view rebuild turned bots round in a crowd and cost hits). No progress (0.5 yd)
  for 500 ms since the escape began or the bot last moved (re-sends do not restart this clock; refused sends count as no
  progress) -> re-solve; the same target again -> released. Rooted, stunned or polymorphed with no progress ->
  released until it can move. One escape past 2 x its planned travel + 1.5 s, or an unbroken run of escapes past 10 s
  -> released.
- **Released** (Watch for 1.5 s, or until a root ends): the stock AI has the bot back. Nothing is locked, no cast is
  broken and an unsafe spot is not solved, so a stuck or rooted bot heals, casts and follows; then it tries again.
- **Hold**: at the safe spot until `holdUntil` (latest window end it answers, capped at `HoldCapMs`) -> Watch. Spot
  unsafe -> re-solve; out of the role band for `RoleSlackMs` -> Watch (stock movement takes it back, policed), never
  while a task holds it (below). A NoPath to the bot's own spot goes straight here (no move, no escape clocks, no late
  arrival counted): the hold action stops the motion under way, the spot is solved again at the solve rate limit, and
  after 2 s without a way out (`NowhereToGo`) casts run again.
- **Freeze** (M3, HoldStill, decision §7.4): from the window start - `SafetyMarginMs` - `Freeze.SettleMs` to its end
  + `SafetyMarginMs` the bot does not move at all, not even for a new Zone: no solve, every movement action blocked
  (ours too), foreign motion stopped; casts (any length) and facing allowed. Before the window the solver only offers
  targets reached by its start. Released bots are never frozen. A HoldStill that goes before its window ends
  (`.mech clear`, the boss died, a map change) unfreezes the bot at once.

"Safe" means `Solver::TargetOk` from M3 on: hazards (as M2) plus the player kinds (regions to stand in, carried shapes
to keep allies out of, the freeze deadline, the parking rule). `leaveBy` stays hazard-based, plus the latest start to
reach an unmet region, so a heal in Hold finishes only when it ends in time.

**Stock kicks** (M5, `boss kick order` multiplier, `Kick::JudgeStockKick`): while a descriptor with an interrupt list
applies, a stock cast-stopper is dropped on a do-not-kick cast, a cast another bot claimed, a listed cast (`boss kick`
owns those) or an unlisted one while a listed cast is due before the kick is back. A real kick (not a stun or silence
used as one) is also dropped on an encounter unit that is casting or channeling nothing interruptible (Corvane's leash
in the Ravenian fight): it would stop nothing and sit on cooldown when the listed cast starts.

SM HEROIC-1 fixes 4 and 5 (the Library's Open the Index), narrowed in review R3: a real kick on an unlisted cast
holds for an expected listed cast (priority 2 or more) due before the kick is back, when this bot reaches its caster
and is the kicker the assignment would send for it or that one's single backup; otherwise the covered rule above
applies (rewards such as a priority-1 Rebuke never reserve, and other kickers still kick trash). A kick that took a
claim is kept by its kicker, for every listed cast it would stop on that unit; one still running 400 ms after it (plus
the spell's travel) did not stop (a dodge, a parry, a miss), and its claim goes back at once so the next kicker takes
the cast, once per cast (a second failure, as on a caster immune to interrupts, keeps the claim). A claim whose kicker
died or left the map is released by the next bot that plans. `.mech bots` shows "landed n (resisted n)".

**Sight walks while held** (SM HEROIC-1 fix 3): a focus pick out of the bot's line of sight is walked into sight by the
focus action's own MoveTo in Idle and Watch, as before. In Hold the hold would stop that walk ("lock leak in hold"), so
the action asks the brain instead; the brain routes it round the hazards as its own walk when the ask is fresh and the
bot is not under a task hold, a release or a move cost, and the sight point is safe and in bounds. Until then, and
when it cannot, the bot attacks the best pick in sight. Escape and Freeze do not walk. `.mech bots` counts "sight
routes n (n refused)".

**Dispel conditions** (Stratholme X1, `MechanicDescriptor.h`): a `DispelEntry` takes a `when` condition (fifth
constructor argument), judged on the afflicted member. While it does not hold the aura is held: it is never the listed
pick (`Desc::OrderDispels` leaves out `Affliction::held`), not even when urgent, and while the descriptor has such an
entry the overridden `party member to dispel` passes over a member whose every aura of the type is held, so the stock
cure rows leave it alone too. A bot curing itself through its own self-cure rows (`NeedCureTrigger` on `self target`,
which reads `PlayerbotAI::HasAuraToDispel`) is not covered. Conditions gained three kinds for it: `NearPlayer(yd)`
(another live player within `yd` of the unit on the plane, and within 6 yd of its height like the registry's
circles; the view finds the nearest one within the largest range asked),
`AllOf({...})` and `Not(c)`. Maleki's Icy Death, dispelled only with no ally within 8 yd and not during the Eye:

```cpp
d.dispels.emplace_back(SPELL_ICY_DEATH, 2, false, 0ms, Condition::AllOf({
    Condition::Not(Condition::NearPlayer(8.f)), Condition::Not(Condition::Phase(PHASE_EYE)) }));
```

`.mech desc` prints the condition after each dispel entry.

### Tasks (M3)

The view gives each bot its tasks (`BotTask`: mechanic, kind, role, window). The brain:

- **Holds for its tasks**: a bot whose spot passes `TargetOk` holds it from registration to the task's window end +
  `SafetyMarginMs` for every role but Avoider (it only keeps out of other players' circles; Watch polices its motion)
  and Frozen (the Freeze mode): a Stack leader stays put while the others come, a claimer stays in its soak, a carrier
  keeps its clear spot, a tank stands still during a Frontal warning so the cone the others dodge does not move.
- **Refreshes allies before every solve** (`RefreshAllies`) and publishes the plan right after it
  (`PublishReservations`: the target, its look-away facing, slot and claim); drops every reservation when it has no
  task left, is released, dies, goes Idle or loses the strategy. A new `ReservationRevision` re-reads the player kinds
  (not the whole view) for every bot that is not Idle. A self-trigger aura (`SelfTrigger`) is polled every step; a
  stack change rebuilds the view and lets the next solve skip the rate limit.
- **Tracks** a hard region on a moving anchor (a soak on a walking player): within `TrackSlackYd` of its inner edge it
  re-solves with `Input::roleSolve` (the spot competes; the region score pulls it back in), at most once per
  `MovingAnchorRecheckMs`.
- **Look-away** (decision §7.6): a carried cone or line with `FollowFacing` gets the free facing nearest the bot's
  victim (`Plan::facing`, or the free arc at its spot). Over each of its windows (+- `SafetyMarginMs`) the face action
  holds that facing and the lock and waker stop whatever would turn the bot (see Lock); a new facing is republished
  when it moved more than 5 degrees. The others pose that cone at the published facing +- `LookAway.MarginDeg` (not
  `FacingSlackDeg`: the carrier holds the facing itself), and the carrier keeps them a hair over that margin out, so
  an ally the carrier cleared never sees itself inside.
- **Tank facing** (decision §7.5, `TankFacing.Enable`): the exempt victim of a tank-exempt Frontal or Zone sourced on
  a creature remembers that source for the fight, with every distinct cone or line of it that faces the victim (facing
  offset within 45 degrees; a rear or side shape needs no facing and is never remembered, so the melee behind the boss
  never make the tank circle it). Between warnings, every 500 ms: when one of those shapes, posed at the source facing
  the tank (+- `FacingSlackDeg`, `SafetyMarginYd`), holds a group member's planned spot, the tank walks to the nearest
  ring point (every 15 degrees, radius within [both combat reaches + 1, melee range - 0.5]) where none does and whose
  spot and path are safe. During a warning it holds (above); a warning that starts while it walks stops the walk on
  the spot. While a source is remembered, the lock blocks stock `tank face`. A facing hold on the source
  (`HoldTankFacing`, Scarlet Monastery SM-BM) skips the walk and stops one in progress, as a warning does. The
  descriptor's protect list (Stormwind Stockade BM-S, below) adds friendly units the walk spares where it can.
- **Tank parking** (`Park.Enable`): for a `Park` zone whose parked unit's victim is the bot, `Input::park` gets the
  unit's spot, its stop distance (combat reaches + 0.5) and chase trigger (its melee range) and `Park.DepthYd`; the
  solver moves the tank to where the chasing unit stops that deep inside the zone, and the tank holds there while the
  zone lives (`Park.HoldCapMs` per zone). Drag-out: the bot's victim stands in, or within 3 yd of, a lasting hazard
  (an interval hot 2 s more) the bot or another group member is eligible for (a `role=nontank` puddle the melee
  stand in) -> the same, with the stop that deep outside every such hazard. The hold cap runs per drag-out episode
  (`Solver::DragOutCapped`, Gnomeregan fallout fix B): its clock runs only on the hazards the drag has not yet
  satisfied (`Solver::DragUnsatisfied`: the victim short of `Park.DepthYd` outside them), so a done drag ends its
  episode and each new pool under him gets a fresh `Park.HoldCapMs`; a drag that hit
  the cap rests 4 s and then starts a new episode (a fight-long pool, Viscous Fallout's Slough, used to get 8 s per
  fight). When the drag-out's clean, reduced-margin, grace and pocket passes find nothing (fix A, at 30+ pools every
  ring point round the boss's pool lay in another pool): the wide pass puts his stop on 24 bearings round him out to
  28 yd, clear of every lasting hazard by `Park.DepthYd`, inside the bounds (a Move, pass "drag wide"); nothing clean
  there either, the clip takes a clean tank spot whose stop lies outside every pool (it may graze the depth band),
  reached through standing ground zones (`Hazard::crossable`) and nothing else for at most `Park.ClipMaxMs`, least
  time inside first (a Fallback with `Plan::crossMs`, pass "drag clip"). Found nothing, the Fallback stands as before.
  Round 3 (HEROIC-3 fix 3): a drag-out's candidates also score where the boss stops (`Solver::Detail::DragScore`):
  1 per yard beyond 8 yd from the group's center, at most 5 (the center of the members in combat within 40 yd of the
  boss, at least two, `Solver::DragGroupCenter`; review R2-M1), 25 when the group lies within 60 degrees of his
  facing toward the tank (frontals and cleaves stay off it), 1 per yard short of 8 yd inside the fight's bounds
  (`Within`: the walls), and up to 6 for the share of his stop's floor (it and 5 yd round) under lasting pools, so the
  pool trail curls round the group on open floor, behind his back. Park zones and every other solve score as before.
- **Healer sight** (role band v2, soft, decision §7.11): healers in combat score Sight (the nearest group tank at
  `Healer.SightWeight`, other members at half, at most `Healer.MaxSightChecks` rays per solve) and Reach (members
  beyond `HealDistance - 2`). The rays go to the tank first, one per candidate, best score first, skipping candidates
  in the shadow of one already found blocked (within 2 yd of the ray's line beyond it), then to the other members of
  the candidates that see the tank; a candidate not checked counts as out of sight. Once a second, in Watch, a ray to
  the tank; out of sight -> a role solve, which moves the healer only when a better spot exists (else no new one for
  5 s).
- **Ranged sight** (Maraudon CLEAR2): ranged DPS in combat (not healers or tanks) score Sight on their current
  target (the victim, else the "current target" value) at `Ranged.SightWeight`, at most `Ranged.MaxSightChecks` rays
  per solve, no Reach; in every solve (escapes included) a spot that sees the target scores ahead of an otherwise
  equal one that does not. Once a second, in Watch, a ray to that target; out of sight -> the same role solve and
  5 s backoff as the healer's. A wide occluder can put every seen spot beyond the solve's candidates;
  DC's spell-range standoff ring covers that case.
- **Route search** (§3.8): when a follow motion crosses hazards and the one-hop re-route finds nothing (and was not
  merely deferred), the next brain step runs `Solver::Route` towards the motion's end (at most once per
  `Route.RetryMs` per bot, one unit of the per-map budget; that step does nothing else, route or not). A route
  becomes an Escape that walks its waypoints (the move action sends one leg at a time): the next leg starts within
  0.6 yd of the waypoint or once the leg's spline ended, and only when the straight line from where the bot stands to
  the next waypoint passes the path check at the route's margin (`RouteAdvanceOk`; else it walks on to the waypoint).
  It ends at `RouteHandoff`'s waypoint, where stock follow takes over. A leg that needed the reduced margin is
  re-checked at the reduced margins. No route: hold, as before.
- **Soft detour** (Stratholme X1): a solve's Move into a hard region whose path crosses a soft blocker (another
  carrier's circle at its live spot, `Solver::SoftCrossed`) asks for the region route below, under its rules; the route
  is taken only when it crosses no soft blocker, else the bot keeps walking the straight Move.
- **Region route** (M4): a solve whose Fallback breaks a hard region (a Stack, Cluster, Bait range or Spot the bot
  cannot reach straight, because its way in crosses a Zone that is hot by then: the Alexei Assembly member behind the
  Out of bounds circle) asks for `Solver::RegionRoute` on the next brain step, under the route search's rules
  (`Route.Enable`, `Route.RetryMs`, one budget unit, nothing else that step), while the bot still walks or holds that
  Fallback. A found route is an Escape over its waypoints to a spot that passes the full check (the re-check holds its
  end to it, not only to the hazards) and goes onto the reservation board; it holds the region's window there. One
  goal per call (one Route search, so one budget unit costs at most one Route: two cost 1.5 ms in the worst host
  bench, over the 1,000 µs route budget); when that goal's route fails or arrives late, the next goal goes on the next
  brain step, up to two goals. The request stays pending while the Fallback still breaks its region and only the
  retry clock or the budget is missing, and a Fallback that breaks a hard region is never kept by the Escape
  re-check: it is solved again on every view change (STAGE-M4-R-REPORT m-4, m-10).
- **Crossing a standing zone** (Gnomeregan fallout fix E): a region route and the bot's own walk to the melee ring (a
  strand route, the route in past a refused chase; never a follow re-route) that find no clean route search once more
  with the standing ground zones as soft blockers priced at `RouteParams::crossCost` a cell (time inside against the
  detour), every other hazard still blocking. Which zones (`Hazard::crossable`, `ViewRules::CrossableByDefault`, since
  bot-pool-crossing A): every persistent shape on a point (a ZoneSet too) whose only cost is the registry's damage: it
  deals some (a telegraph-only zone's cost is the script's, unknown to the health gate), no Weakened, no rider spell,
  and not `NoCross()`. `Crossable()` lifts those three cost refusals (no registry damage, Weakened, rider) and nothing
  else. Never a mine, a projectile, a front, a lethal wall, a decoy, a unit-anchored or synthetic shape, nor one still
  arming or with under 2 s left. The route is taken when its time inside them (exact hitboxes) is at most
  `Route.CrossLastingMs` and the health gate passes; a clean route always comes first. The Escape re-checks the rest of
  such a plan (`Plan::crossMs` > 0, also the drag-out clip) with `Solver::CrossRestOk`: every other hazard still blocks,
  and its time inside crossable zones (those that turned hot since included) stays within its budget; its end still
  passes the full check (a clip's: the hazards only). A crossing route never hands off to stock follow inside a pool
  (`RouteHandoff`). The header defaults (`Params::dragClipMaxMs`, `RouteParams::crossLastingMs`, `Hazard::crossable`,
  the health gates) are off; the bot view and brain set them. Health (bot-pool-crossing B): a crossing route, a drag-out
  clip and the rest of a crossing under way are priced by their own path (`Solver::CrossDamage`): each zone keeps its
  own clock, every separate stay in one (an entry, a re-entry) costs a tick at once and one more per tick inside, `1 +
  floor((stay + 100 ms) / tick)` (the 100 ms, `kCrossTickJitter`, covers the server's pass clock catching up after a
  late map update), a linger (tick 0) one hit a stay, overlapping zones each charge theirs, a ZoneSet's circles are one
  zone (`Hazard::crossTickDamage`, the bot's role share, and `crossTickMs`). The path is sampled every 0.25 yd and a
  sample within half of that of a hitbox counts as inside, so a graze between two samples is charged and a stay is never
  measured short. A route or clip is kept only when it deals nothing or leaves the bot at or above
  `Route.CrossMinHealthPct` of max health (`Solver::CrossAffordable`). A crossing under way finishes when its rest does
  the same; the zone the bot already stands in has paid its entry tick and costs `ceil(stay left / tick)` (the bot does
  not know the zone's phase). Below the floor it finishes only when turning back the way it came costs more and the rest
  would not kill it, otherwise the re-check fails and the bot re-solves to the nearest way out
  (`Solver::CrossRestHealthOk`). Accepted limits: the price ignores armor, resistances and absorbs (conservative) but
  also damage-done auras on the boss and damage-taken auras on the bot (not conservative); a pet following its owner
  through the pool takes the same ticks and is not priced. Known limit (re-review n2): the crossing search weighs zones
  by time, not damage, so when the crossing it finds is refused on health no other crossing is tried, though a cheaper
  one (one thick pool instead of three thin ones, a weaker zone) may exist; the bot stays stranded until health or the
  zones change. Round 3 (Gnomeregan HEROIC-3 fix 1): a crossable pool still
  arming or with under 2 s left is a soft blocker too (priced while hot), never a wall; and once a bot's job routes
  (region, melee ring, cast range) have found nothing for `Route.CrossStrandedAfterMs` (failures under 3 s apart), its
  cap rises to `Route.CrossStrandedMs` (`Solver::CrossCapFor`, `Solver::NoteJobRoute`); a found route resets the clock.
- **Range strand** (Round 3, HEROIC-3 fix 2): a ranged or healer bot (a role band with a floor) more than
  `LockRules::kRangeStrandSlackYd` (8 yd) beyond its band (out of cast range of its target, or of its tank for a
  healer) for `Bots.RangeStrandMs`, not under a task hold, an escape, a freeze, a release, a move cost or a
  descriptor's preferred band, routes to the first point of its band's outer ring safe over the horizon (its own walk,
  so it may cross as a job route), but only where the brain is in its way: it is held (Hold refuses the stock
  `reach spell` walk) or hazards lie on the straight way in. Otherwise the stock walk goes as before.

Role solves, region tracking, tank re-facing searches and routes count in the 8-per-map-update budget.

Solves are rate-limited by `MinSolveIntervalMs`, except the first after a registry change, and limited to 8 per map
update across all bots of a map (the rest solve on the next update). Our move clears the pending wait of the last move
(ours or a foreign `MOVEMENT_FORCED` hold) so the escape is never refused; a move to the same target is re-sent at
most every 250 ms (after a refused send, a partial path or a spline that ended short).

### Solver

Candidates (the bot's spot, exits, rings, the role ring, lane-frame points) are kept when their straight-line arrival
is safe at the full margin, then validated in score order, in passes that each spend at most `MaxPathChecks` new
navmesh path calls (paths found earlier are reused):

1. a clean path at the full margin (`SafetyMarginYd`) -> Move;
2. a clean path at the reduced margin (each hazard's anchor drift + 0.25 yd; `SafetyMarginMs` stays): the bot slips
   through a gap narrower than two full margins, between two mines for instance. The target itself is still safe at
   the full margin, so the bot never holds inside a margin -> Move (counted as "reduced margin");
3. only when an armed or arming mine allows grace: a grace crossing at the full margin -> GraceMove;
4. Fallback: the candidate with the fewest hazards hot from its arrival, then the least time inside the exact hitboxes
   (no margin) on its straight line, then the nearest; candidates known to have no path are skipped and the first
   walkable one down that ranking is taken. No path to it: the next ones are asked (at most eight probes, and the
   solve's path calls stay within three passes and one), a path of theirs taken when it keeps the hard bounds and ends
   within 3 yd (3D) of its candidate. None -> NoPath: straight to the nearest exit (else the first candidate) that lies
   in the hard bounds and whose straight line stays on the navmesh (`PathOracle::Straight`, one probe and one Detour
   ray, at most 12 per solve); none -> the bot stays where it is (Ragefire Chasm: bots walked blind over a ledge into
   lava; `tests/nopath_test.cpp`). Only the top nine
   of the ranking are ever read (eight probes, then one with a known path), so a straight-line walk stops once it
   cannot enter them any more (M4: the same answer, a third less time on a lane-set Fallback). A lethal hazard
   ([Lethal](#lethal-stratholme-x4)) takes no part in passes 2 and 3 (full margin, no grace) and is never crossed by
   the Fallback or NoPath.

Path walks skip a sample's test against a hazard that is not hot at that sample's time (outside its window, widened
as the windows are; never a projectile, whose window can run past its end in the margin band, nor a hazard the walk
started in): the same answer as testing it, about 40% less time when a lane set's 40 yd lines reach every sample of a
leg but are hot for half a second of it (M4). A circle region the bot is outside adds twelve entry points on its edge,
15 to 120 degrees round from the nearest one either way (M4): when another player's landing circle blocks the
straight way in, the nearest clear way in lies round the edge, between the edge and what the bot can reach in time,
which the rings and the half-radius points miss (the Fenrus healer that stood still and took the leap).

Within a pass, candidates whose straight line passes the path check are tried first; the others (their straight line
crosses a hazard while it is hot, the common case under a barrage) only when none of the first validated. Before a
candidate costs a path call, a navmesh probe (one Detour `findNearestPoly` within 1 yd around it and 5 yd up and down,
with the bot's polygon filter) drops it when no walkable polygon lies within 1 yd (inside a wall or a pillar), or
snaps it onto the navmesh and checks it again where it landed (up to 64 probes per solve). The path call accepts
`PATHFIND_NORMAL` and `PATHFIND_INCOMPLETE` paths that end within 3 yd of the asked point, whose last hop the navmesh
carries (a Detour ray, or mesh under every half yard of a short hop: `PathGenerator` appends the asked point unclamped
to a path that never leaves the bot's polygon, a blind line off a rim) and none of whose hops drops more than a slope
does; the solver validates and scores the real end, never the asked point.

### Route search

`Solver::Route` (`MechanicRoute.h`, pure) finds a way around hazards towards a goal (the end of a follow motion) when
the greedy one-hop re-route makes no progress, e.g. behind a U-shaped wall of overlapping mines:

- **Grid:** the box around the bot and the goal padded by `Route.PadYd`, cells of `Route.CellYd`, grown so the grid
  stays within `Route.MaxCells`. A cell is blocked when its center lies within a hazard's reduced margin (drift +
  0.25 yd) plus half a cell diagonal at the time the bot would get there (a zone over by then does not block), for the
  hazards hot before the bot could walk twice the way, or the way plus twice `Route.PadYd`. Each hazard pose tests only
  the cells of its own outline, row by row (a circle, and half-planes for a line or a cone of at most 180 degrees), with
  the exact distance. Regions and the bot's own carried shapes do not count. The bot's and the goal's cells are never
  blocked, and
  a blocked cell within two cells of the bot is freed when the bot can walk straight to it (the grid's half diagonal
  boxed in a bot standing within a cell of a margin, M4).
- **Grown box (M4):** no route in the box although the search (or the sealed-off goal's cells) reached its edge,
  while hazards cross that edge: the box grows once round the obstacle they form (the hazards whose outline, bounds
  plus margin, crosses the edge, and every hazard within 3 yd of one of them), at most `RouteParams::growYd` (32 yd)
  per side, and the search runs again. A bot deep in a U of mines has its way out behind it, out of the mouth and
  round an arm, which the bot-goal box does not hold (the M3 playtest's bot left behind). A true enclosure never
  reaches the edge and never grows.
- **Soft blockers (Stratholme X1):** other players' Spread/RunOut circles at their live spots
  (`Input::softHazards`: the view adds every other live carrier that is not a human at its current spot, 0.5 yd of
  slack, besides the hard circle at its planned spot) cost `RouteParams::softCost` (4 cells' walk) more per covered
  cell entered while hot, and never block. A string-pulled leg may cut the margin band but never enters more cells of
  the circles themselves than the grid path it replaces; when that takes more than `Route.MaxLegs` legs the pull lets
  each leg cut 2 such cells, then drops the rule (`RouteStats::softPullDropped`). Solve and every other check ignore
  them. Barthilas's healthy bot crossing to the Well Ward walks round the Infected ones still on their way to the Sick
  Ward, and still crosses when the carriers wall the way. A carrier keyed on an aura (`SelfTrigger`: the Contagion
  RunOut, re-registered every 2 s with a 4 s warning) is a blocker from now to the end of its window, not only in
  its resolve window (`ViewRules::SoftCarrierTiming`, F-1b); other carriers keep their own window. Cost (host,
  2,304 cells, 30 mines): no carriers about 0.1 ms; 5 overlapping carriers 0.1 ms (3 legs); 10 in a zigzag over
  the goal 0.77 ms (relaxed pull, 8 legs).
- **Search:** a goal walled in by lasting hazards is found by a small flood fill first (no route, no A*); else
  8-connected A*, no corner cutting, octile heuristic, no route longer than the box's perimeter, at most
  `Route.MaxExpansions` expansions. Non-finite input or a goal over 500 yd away: no route.
- **Legs:** the grid path is string-pulled into at most `Route.MaxLegs` straight legs (at the full margin when the
  route fits, else at the reduced one), each walked on the navmesh path and checked like a solve's path (full margin,
  else reduced; never grace). A leg the navmesh rejects blocks the cells around it and the search runs once more.
  Navmesh path calls are capped by `MaxPathChecks`.
- **Result:** `Move` with `path`, `waypoints` (the legs' ends) and `arriveAt`, or `Safe` (no route: hold).
  `RouteHandoff` gives the first waypoint from which the straight line to the goal is clean at the full margin.
- **Cost (host, tests/route_test, medians):** 4,096 cells, 30 mines, 6 legs: about 0.4 ms; the same with a rejected
  leg, a second search and all 8 path calls: about 0.75 ms; bot enclosed: about 0.06 ms; goal enclosed: about
  0.02 ms; 30 lines (30 x 3 yd): about 0.27 ms; 30 cones (60 degrees, 25 yd): about 0.47 ms; 24 projectile lines:
  about 0.56 ms. M4: bot enclosed by a ring the box cuts (grown once, two searches): about 0.14 ms; a bot deep in the
  layout=u minefield (grown box): about 0.15 ms, with a rejected leg and the retry (three searches): about 0.21 ms.
  `Route.MaxCells` and `Route.MaxExpansions` are capped at 16,384 (a larger box costs more).

### Player kinds (view)

`BuildInput` turns every kind into solver input for one bot; `RefreshAllies` rebuilds that part right before every
solve, and `PublishReservations` puts the bot's target on the registry's reservation board right after it, so bots
solving one after another on the map thread never pick colliding spots (decision §7.1: no messaging, no leader).

- **Planned spot** of another player: its live reservation on that mechanic; else, for a bot, its plan target
  (Escape, Hold, Freeze; through `BotViewHooks::plannedSpot`); else a bot's current spot + 0.5 yd (+ its speed × 250 ms
  while moving); a human's current spot + `HumanSlackYd`.
- **Judge window:** `[resolveAt, resolveAt + PostResolveHoldMs]` (a pending Detonate pulls it to now); lasting
  Stack/Soak `[resolveAt, until]`; HoldStill `[resolveAt, expireAt]`. Every eligibility test is
  `Registry::EligiblePlayers` (the registry's own candidates), never a playerbots role.
- **No warning, no job** (F-1b, R-1-KIT F2): a Spread or RunOut registered with no warning and no persistence
  (`resolveAt <= createdAt`, `ViewRules::Undodgeable`) is left out of the view. That is a script's hit routed through
  the registry (the kit's `RegistryHit`: a RunOut from the boss of reach + 10 yd on its targets, the tank among them);
  it resolves on the next tick, and shown to the bots it told a targeted tank to leave a 20-40 yd circle round the
  boss.

| Kind | The bot is | Solver input |
| --- | --- | --- |
| Spread, RunOut (group) | a carrier | its circle carried (no other eligible player inside); slot ring by guid rank |
| | eligible | each other live carrier's circle as a hazard at its reservation, or a human's spot<sup>2</sup> |
| RunOut `From(Owner)` | a carrier | a circle hazard on the owner (drift as M2) |
| Stack | anchored on the bot | Leader: nothing to reach (the brain holds) |
| | eligible | a region: the shape at the anchor's planned spot (a bot's plan), or live + a drift pose |
| Stack `Cluster(n)` | the leader (sticky claim, else the medoid) | Leader: hold |
| | eligible | a region of r/2 around the leader's spot (everyone within r of everyone) |
| Soak | a claimer (`Assign::SoakClaimers`; a group: `ExclusiveSoakClaimers`) | a region on the shape over its window |
| | eligible, no claim (or count 0) | the shape as a hazard over its window (decision §7.3) |
| Bait | the picker (sticky claim, else `BaitPick`) | hazard on the owner, `max(othersRange, humans) + 2`<sup>1</sup> |
| | eligible, not the picker | a region of `othersRange` around the owner; the picker's landing<sup>1</sup> |
| HoldStill | listed (targets, else eligible) | `Freeze{resolveAt - SafetyMarginMs, expireAt}` |
| Spot | listed | a region of r at its own spot |
| Jump | eligible | nothing (not a hazard); a Jumper task: the brain hops for it ([Jump](#jump-stratholme-x3)) |
| Hide | placed (eligible, in range) | a region at its spot; each live blocker a small hazard (Hide, below) |
| Gaze | eligible, in range (+5 yd) | a look-away duty over the look window and a Looker task (Gaze, below) |
| Line Soak/Stack, `EndBacksOff` | its `to` end | a region round its back-off spot, a Member task (SM-BM, below) |
| Zone | anchored on the bot | carried shape (OnBot); a turning cone or line picks the facing nearest its victim |
| | aimed at the bot (`to`) | carried shape (AimedAtBot, the registered length) |
| | on another bot with a plan | one more pose at that bot's planned spot (a synthetic copy) |
| Frontal/Zone, tank-exempt | the exempt victim | not a hazard; a Tank task (tank facing) |
| Zone with `Park` | the parked unit's attacker | a Parker task (tank parking) |

<sup>1</sup> The landing circle (`Radius`) around the other players' planned spots (picker), or around the picker's
reservation or a human picker's spot (others)<sup>2</sup>; none when the radius is 0 (the hit lands on the pick only).
The picker also gets `FarFrom` the owner.

<sup>2</sup> M4 (`ViewRules::PlaceOtherCircle`): a group bot's circle goes into the others' view only once it planned
for the mechanic (its reservation on it: every solve with a task publishes one, and a claim role holding its spot
does). Until then it is about to move for it itself, and its own side (the carried circle, the picker's hazards on
the others' planned spots) keeps everyone out. Placing it at its current spot made the others yield first, and the
carrier then saw them clear and stayed: a Ras runner in the middle of the stack pushed the stack out of its region.

A region's margin is `SafetyMarginYd`, at most half its inner radius; a moving anchor's drift (as poses, capped the
same way) shrinks it further. Reservations: `until` = the task's window end, `claim` for claimers, pickers and leaders;
a bot no longer tasked on a mechanic is unreserved. With `Debug = 1` the self-check also compares the solver's
containment of Stack, Soak and Spot regions and of unplanned carrier circles with `Registry::ContainsPoint`.

### Drop spot rule (Stratholme X2)

A circle that follows a player and lands where they stand is a Zone anchored on that player (`AnchorOn`; the kit's
`FollowThenLand`), and a lane from the boss to a player is a Line whose `to` end is that player. The player carries
it: the view keeps the allies out of it (above). `DropSpot(rule)` adds where the carrier's bot takes it before it
lands (`DropSpotRule`, `MechanicRegistry.h`; pure parts in `src/MechanicDropSpot.h`, solver terms in
`MechanicSolver.h` "Drop spot"; tests `tests/drop_spot_test.cpp`). Bots only: the hitbox, the marker and the resolve
are unchanged.

```cpp
// Nerub'enkan's Web Spray: onto an old web (it may step in 0.8 s before the landing), else the plaza's edge, away.
DropSpotRule rule;
rule.Room(plazaCenter, 30.f).Edge().Away();
for (Web const& w : webs)
    rule.Prefer(w.pos, w.radius, w.handle.id);
Mechanic::Circle(me, target, 5.f, 3000ms).AnchorOn(target).Damage(25.f).Weakened().DropSpot(rule);
// The Baron's Death and Decay: off the bone piles. The Deathcharger lane: a lane that misses the group and the piles.
Mechanic::Circle(me, target, 6.f, 3000ms).AnchorOn(target).DropSpot(DropSpotRule().Room(center, 30.f).Edge().Away()
    .Avoid(pile1, 1.f).Avoid(pile2, 1.f));
Mechanic::Zone(me, ZoneSpec{ Anchor(me), Shape::Line(30.f, 6.f), Anchor(target) }, 3000ms)
    .DropSpot(DropSpotRule().Avoid(pile1, 1.f));
// Galford's Holy Fire: behind the group (it moves along the hall), against a wall or onto old fire's rim.
Mechanic::Circle(me, target, 4.f, 6000ms).AnchorOn(target)
    .DropSpot(DropSpotRule().Room(hallOrigin, hallAngle, 58.f, 20.f).Edge().Behind(hallAngle)
        .Prefer(oldFire, 4.f + 2.f));
```

| Rule part | What the carrier's solve does |
| --- | --- |
| `Room(...)` | a circle, a polygon (3+ points) or a frame's box; a spot outside it costs more than anything else |
| `Edge()` | 2 points per yard farther than 2 yd from the room's edge; candidates 1 yd inside it, every 3 yd |
| `Away()` | a reward of 0.6 per yard from the counted allies' centroid (up to 25 yd); candidates on 8 bearings away |
| `Behind(facing)` | 4 per yard the landing (its radius included) reaches ahead of that centroid along `facing` |
| `Prefer(c, r, id)` | the landing center 0.5 yd inside: a 40 bonus, and edge and away stop counting there |
| enterable (`id`) | its Zone stops being hot for the carrier `MaxDwell` before the landing; staging before: 25 to 0 |
| `PreferUnit(guid, r)` | as `Prefer(c, r)` round a live unit, re-read at every view build (BM-MA1, F87) |
| `Avoid(c, r)` | the carried shape covering the circle (0.5 yd pad) costs 20 + 10 per yard |
| `MaxRange(yd)` | 5 per yard beyond `yd` from the owner |
| `MaxDwell(ms)` | how long before the landing an enterable spot opens (default 800) |
| `Within(bounds)` | hard bounds for the carrier's spot (Spot bounds, below); one area is also the room without `Room` |

`Away` is a tie-breaker: its reward is below a yard of walking, so alone it never moves a carrier whose spot is
clear; pair it with `Edge` or `Prefer`. A script that punishes standing in an enterable spot checks its `MaxDwell`
with `DropSpot::DwellFits(maxDwell, stuckAfter)` (`kEnterableExitMs`, 1 s, is the way out after the landing).

A yard of walking costs 1, so the rule reads as the build specs write it: onto a preferred spot, else next to an
enterable one until it opens, else the edge away from the group; behind, off the avoid points and inside the room
always. The carried shape's hard rule (no counted ally inside it at the landing) and its arrival deadline stay: a
spot the carrier cannot reach before the landing is never offered. While the rule's shape lives the carrier's role
band does not count (a melee carrier leaves the boss for the drop; stock movement brings it back after).

Bots: a carrier whose spot is clear only holds, so the brain runs one role solve per carried shape with a rule (its
spot competes; `NeedsDropSolve`), and with an enterable spot one every 250 ms from its opening until the bot stands in
it (never in the last `SafetyMarginMs`). The view lifts the enterable Zones (`Solver::LiftEnterable`) for the carrier
only; once the drop's mechanic is pruned, the view is rebuilt from the registry and the old web is whole again, so
the bot steps out (inside its grace on Nerub'enkan's webs: the dwell is about `MaxDwell` plus the way out). With
several drops at once the earliest landing's rule counts. Tank parking and the drop rule do not combine: a script
gives a tank carrier one or the other.

### Spot bounds (Stratholme F-1b)

`Room` is soft: the drop rule scores a spot outside it, and other terms can outweigh that. A room with a door needs a
hard limit (the Baron's oval: a spot past the east wall is the corridor behind his door, and his stock leash evades
him there). `SpotBounds` (`MechanicRegistry.h`; pure parts `Solver::Bounds` and `DropSpot::InBounds` /
`PathInBounds` in `src/MechanicDropSpot.h`; tests in `tests/drop_spot_test.cpp`) is the union of areas (`Polygon`,
`Circle`, `Box` in a room frame, `Rect`; each with a z band, like the kit's arena regions) minus `KeepOut(c, r)`
circles; `PathInside()` also holds the walked path to it once inside (the navmesh walks through a closed door).

```cpp
SpotBounds const room = SpotBounds()
    .Polygon({ /* the oval's walls, the east wall at its real line */ }, floorZ - 3.f, floorZ + 5.f)
    .KeepOut(baronDoor, 6.f).KeepOut(ramsteinDoor, 6.f).PathInside();
Mechanic::Circle(me, spot, 4.f, 6000ms).Park(me).NoTelegraph().Eligible(tankOnly).Within(room);
Mechanic::Circle(me, target, 6.f, 3000ms).AnchorOn(target).DropSpot(DropSpotRule().Edge().Away().Within(room));
```

- `MechanicRef::Within(bounds)` (any kind but a decoy): while the mechanic is in a bot's view and its owner is in
  combat with the bot, every solve of that bot keeps them (`Solver::Input::bounds`; equal sets are added once, all
  sets hold). `DropSpotRule::Within(bounds)` binds the carrier the same way.
- Solve: a moved-to candidate outside the bounds is dropped before scoring, a path whose real end is outside (or, with
  `PathInside`, that leaves them after entering) is refused (`SolveStats::outOfBounds`); the Fallback ranks one
  outside after every one inside. The bot's own spot is never refused: a bot standing outside may stay, and walks in
  when it moves. A parked boss's stop (`ParkOk`) keeps the bounds too, so the tank never drags him into a keep-out
  circle. The route search walls off every cell outside a `PathInside` set the bot stands in.
- The bounds do not pick the Park zone's own spot: the script does (the kit's `PickFloorSpot`); it should use the same
  room.

**Role scope and Strict (Blackrock Depths WP-DS, Lord of the Lake).** `SpotBounds::For(bits)` binds some roles only
(`BoundsFor::Tank`, `Healer`, `Melee`, `Ranged`; default `All`): tank and healer by the module's role provider (the
owner's victim is the tank), the damage dealers by playerbots' `IsMelee` (`BotViewHooks::selfMelee`; unknown: either
bit). `SpotBounds::Strict()` makes the bounds hold the bot's own spot too: `Solver::TargetOk` fails outside them
(`DropSpot::StrictBreaks`), so a bot outside solves and walks in (each area offers the point 1.5 yd inside its edge
nearest the bot and its middle, `Solver::Detail::StrictCandidates`), Watch re-routes a stock chase that ends outside,
and the bot stays in Watch (not Idle) while strict bounds bind it. The Fallback counts the own spot's break too.
Bounds live on a mechanic; a fight-long set rides on a carrier that does nothing else, a Spot with no spots:

```cpp
// No behind: the melee and the tank stay on the causeway (behind the giant is the lava).
SpotBounds const causeway = SpotBounds().Polygon({ /* the causeway */ }, floorZ - 3.f, floorZ + 5.f)
    .For(BoundsFor::Melee | BoundsFor::Tank).Strict();
_causeway = Mechanic::Spot(me, {}, 600s).NoTelegraph().Within(causeway);   // re-registered if it runs out
// Keep one player in the reach band: a lasting Soak of 1 on the band (a two-point line), tanks only. The others are
// not eligible, so it never pushes the melee out of the band; a human tank inside fills it.
_reach = Mechanic::Soak(me, Shapes::Line(Anchor(bandA), Anchor(bandB), 6.f), 1, 0ms)
    .Persistent(600s, 1000ms).MissedSoak(MissedSoakMode::Never).Eligible(tanksOnly).NoTelegraph();
```

The reach band moves in with each crumble: cancel and re-register both with the new geometry (the Soak's line is fixed
at registration). Firelord's Breath itself stays the script's (no player in reach for 3 s); the Soak only places the
bot. `.mech bots` shows the strict break as an unsafe spot in Watch; host tests `tests/descriptor_ds_test.cpp`.

### Lethal (Stratholme X4)

A lethal wall (the kit's `LethalWall`: The Unforgiven's Cordon, Galford's Pyre and north wall) kills whoever stands
in it, so a bot must never plan a way across it, not even the least bad one. `MechanicRef::Lethal()` marks a Zone or
Frontal for that (`Judge::LethalFits`: not a mine, whose grace is a crossing rule of its own, and not a decoy, which
bots never see). Set it in the registering statement (refused after the commit, like `Decoy()`); `Decoy()` is then
refused too. Bots only: the marker, the resolve and the eligibility are unchanged (the kit's `OnResolve` does the
killing). `.mech list` flags it `lethal`.

```cpp
// A street of the Cordon: a telegraph-only persistent line, armed 2 s after the pull grip; whoever is inside dies.
Mechanic::Zone(me, ZoneSpec{ Anchor(from), Shape::Line(length, 3.f), Anchor(to) }, 2000ms)
    .Persistent(fightLength, 250ms).NoFillTimer().Lethal()
    .OnResolve([this](BossMechanics::ResolveResult const& r) { /* the strike spell on every r.hits */ });
```

- **View** (`ViewRules::LethalTiming`): the hazard is hot from the moment it is registered (an Instant or Interval
  keeps its end), so a bot never starts across in the 2 s before the wall arms. The fallibility roll never hides it
  (`Fallibility.*`: a misread wall is a dead bot). `Solver::Hazard::lethal` carries the flag.
- **Solve**: pass 1 as any hazard; pass 2 (reduced margin) keeps its full margin, so no gap between two walls is
  slipped through at 0.25 yd (`ReducedMargins` leaves it alone); pass 3 never grants it a grace (`AnyGrace` ignores
  it, `CheckPath` never counts a grace on it).
- **Fallback**: a candidate whose straight line enters a lethal hazard while it is hot, or ends inside one, is out of
  the ranking like one with no known path (`Detail::CrossesLethal`, against `Detail::LethalOnly`: the lethal hazards
  alone at drift + `tightMarginYd`; screened lazily, only the candidates the ranking reaches). The floor of the
  ranking (fewest hot hazards) is taken among the lethal-free candidates. Down the ranking the first candidate whose
  real path (known, else the oracle's, at most 8 new ones) keeps out is taken; none -> NoPath.
- **NoPath**: the nearest exit whose straight line keeps out and stays on the navmesh; none -> the bot stays where it
  is (a NoPath to its own spot; its next solve tries again). `SolveStats::lethalSkipped` counts the candidates, paths
  and exits refused.
- **Escape**: `FallbackHolds` refuses a rest of the way that enters a lethal hazard (the wall armed or moved since
  the plan), so the escape is solved again.
- **Route search**: blocks its cells like any hot hazard, and every leg passes `CheckPath` at the full margin or at
  `ReducedMargins` (which keeps a lethal one's full margin): a route never crosses it.
- **Leaving**: a bot inside a lethal hazard's margin band (not the wall) may still step out on its own side (the path
  check's start exemption: never deeper); a path across, or one that ends inside, is refused.
- **Pets** (F-2b, R-2-FW m-4): the kit strikes pets too, and a follow pet stands 2 yd beside its owner. A bot with a
  live pet or guardian keeps a lethal hazard `ViewRules::LethalPetExtraYd` farther off (its margin reaches the follow
  distance + 1 yd, 3 yd), counted as drift so the reduced-margin pass and the Fallback's lethal screen keep it too.
  Not a lethal hazard that spares pets (Blackrock Spire F-3): one eligible to players only (`Eligibility::playersOnly`,
  the drill's `only=member`) or one whose owner declares `MechanicRef::SparesPets()` (the kit's `LethalRing` with
  `pets = false`: Drakkisath's duel ring pushes pets out). With the margin, a pet owner challenged in the duel ring
  found no spot: the ring forbade 8.0 yd and out, the Thunderclap 8.75 yd and in. Players only implies sparing pets:
  an owner whose own strike hits pets (outside the registry's judge) must not set `playersOnly` on a lethal hazard.
- **Movement spells** (F-2b, R-2-B for X4): in Idle and Watch the lock refuses a gap closer whose straight way to its
  landing enters a lethal hazard (`Landing::CloserCrossesLethal`: Charge, Intercept, Heroic Leap, Shadowstep, Death
  from Above over a wall to a target beyond it), and a mover that lands away whose way does (`Landing::AwayPoint`, 20
  yd: the named `blink back` / `disengage` away from the current target, a LEAP spell along the facing, a LEAP_BACK
  one against it). Counted in `landingBlocks`. Escape, Hold and Freeze block every mover anyway. A cast at a position
  is not judged (its point is the action's own).
- **Limits**: stock motion (follow, chase) is policed by Watch as before (the re-route, else hold; also while
  released, as long as the bot's spot is safe); a released bot whose own spot is unsafe is not. The pull grip is the
  kit's (`LethalWall`).

Tests: `tests/lethal_test.cpp` (LethalFits, LethalTiming, the reduced margin, no grace, the Fallback ranking and its
paths, NoPath, FallbackHolds, leaving the band, a pet's margin, the movement spells, and a cost line: four Cordon
streets and 27 circles round a bot, about 0.25 ms per Fallback solve on the host, less than the same walls
unflagged).

### Jump (Stratholme X3)

Timmy's Jump Rope (Stratholme TC8, TC9; ST ruling 17, handoff §7 #6): a rope sweeps the square when a cast ends and
trips everyone on the ground. `Mechanic::Jump(owner, spec, warn)` (or `Jump(owner, at, r, warn)` for a circle) is that
sweep: at `now + warn` the resolve spell hits every eligible **player** inside who is on the ground (pets are spared:
they cannot jump), with the Zone options (`Damage`, `School`, `Rider`, `Weakened`, `OnHit`, `Tag`, `Color`,
`NoTelegraph`, `NoFillTimer`, `Eligible`, `Within`). It draws its shape like a Zone; the fill reaching the edge is the
moment to be in the air. `onResolve`'s `hits` are the tripped, its `cleared` the players inside who were in the air.

```cpp
// TC8 + TC9: three 2 s skips back to back; each trip 25% plus Weakened and a 1 s knockdown.
Mechanic::Jump(me, Shapes::Circle(Anchor(squareCenter), 52.f), 2000ms).Damage(25.f).Weakened()
    .Rider(SPELL_TRIP_KNOCKDOWN).Tag(9).Color(Color::Yellow);
```

**In the air** (`Registry::JumpClearBy`, pure rule `Jump::Clear` in `src/MechanicJump.h`, judged once at the resolve
tick before the cast):

- `Unit::IsFalling()`, the movement flag test: a client's jump sets `MOVEMENTFLAG_FALLING` from take-off to landing
  (never `Player::IsFalling`, a Z test that is false on the way up);
- a bot's hop in flight at the resolve: its brain noted the hop on this Jump (`Registry::NoteHop`) and the bot's
  spline is still that hop's (same spline id, not finalized), or the registry saw it cover the resolve. A server-side
  jump is a parabolic spline, which `Unit::IsFalling` does not see;
- the fallback, `BossMechanics.Bots.Jump.CountPlanned = 1` (off by default): a bot whose brain launched (or tried to
  launch) a hop for this Jump whose planned air time covers the resolve counts as in the air even when the spline was
  cut or refused. A bot that could not hop at all (rooted, stunned, frozen) has no note and is tripped like a player.

**A late resolve tick** (F-2b, R-2-FW m-1): a loaded world can judge the resolve on a map update 300-400 ms late, after
the hop landed and the walk under it launched a new spline. The sweep is judged at the resolve (`resolveAt`; an early
detonation at its own moment), not at the late tick, and the registry samples every noted hop on each map update until
then (`Registry::SampleHops`, pure `Jump::SampleHop`): the air time it saw (same spline id: launch + time passed), or
its planned landing when a new spline replaced it at or after that landing (less one map update) with no cut seen
(dead, stunned, rooted, feared, confused, another controlled motion, falling). A hop replaced earlier, or with a cut
seen, counts only as far as it was seen. The fallback's Planned window reads the resolve too.

**Bots** (`MechanicBotBrain.cpp` StepJump; config `BossMechanics.Bots.Jump.*`):

- The view gives every eligible bot a Jumper task on the resolve: no hazard (the floor is safe for a bot that hops), no
  region, no reservation, no hold (it keeps fighting and moving until the hop).
- The hop: a parabolic `MotionMaster::MoveJump` in place (a 0.15-0.25 yd step along the bot's facing, which keeps the
  facing), or, for a bot on a live walk (an escape, a follow, a chase), along its walk (F-2b, R-2-FW m-2,
  `Jump::SpeedsAlong`): toward the walk's next corner as far as its run speed carries it in the hop, clipped to the
  corner (a corner under 0.5 yd away: in place), never across a lethal hazard (in place then). A player runs and jumps
  at once; a run of skips costs the bot no ground. `HopMs` long (800), timed to land `LandAfterMs` (250) after the
  resolve, so the bot is in the air when the resolve tick comes (up to a full map update late). A later brain step
  launches a shorter hop that still lands then (at least 300 ms); at or after the resolve it is too late (`hopsLate`).
  The apex follows the length like a real jump (about 1.5 yd at 800 ms), capped at 1.6 yd. One hop covers every Jump
  whose resolve comes before it lands.
- No hop: outside the swept shape and too far to walk in by the resolve; a HoldStill freezing the bot; rooted, stunned,
  feared or anything else that makes `CanMove()` false; a vehicle, a transport, a taxi; swimming or flying; already
  falling (`hopsBlocked`). The swimming test reads the client's swim flag (`Player::IsInWater`), which a playerbot
  never has, so a swimming bot still hops; kept so for now, since the liquid read (`BotSwims`) would change Jump
  hops on every map.
- Before it: the next hop's start (`MechanicBotState::nextHopAt`; only Jumps whose sweep the bot can be inside by their
  resolve, F-2b R-2-FW N-3) caps `leaveBy`, so the waker breaks a cast that would end after it, and the lock refuses a
  cast-time spell that would (in Idle and Watch too): the hop moves the bot, which stops a cast.
- During it (under a second): the hop sits in the motion master's controlled slot, over the walk, follow or chase, which
  resume when it lands. The brain step ends at once, and the lock refuses every action, ours included and released or
  not, uncounted (`BotBrain::Hopping`): a move or an attack (`MotionMaster::Clear`), a facing spline or a cast's turn
  would cut it. An Escape's stuck clock waits the hop out and its ceiling moves by the ground the hop gave up
  (`Jump::HopLostMs`: none along the walk, all of it in place); the reposition and hold triggers ignore it.
- `.mech bots` prints `x3 jumps: hops (along the walk), refused, could not hop, too late`; with `Debug = 1` the registry
  logs per resolve `Jump <id> (tag <n>): <k> in the air (<a> falling, <b> hop, <c> planned), <g> on the ground, <h>
  hit`, and the brain each hop and each reason not to.

**Fallback** (ruling 17): if the guided clear shows the hop is not reliable (bots tripped although `.mech bots` shows
their hops), set `Jump.CountPlanned = 1`: the hop still plays, and a planned one counts.

Drill: `stratholme-jump` (above). Tests: `tests/jump_test.cpp` (the filter, the hop timeline, the MoveJump speeds,
who counts as in the air, a 400 ms late resolve tick, the hop along a walk under three back-to-back skips plus a
RunOut, a brain-tick and resolve-tick timing model, chained 1.5 s skips over the whole config range, and the drill's
rows).

### Hide (Blackrock Depths WP-HK)

Bael'Gar's Molten Furnace (Blackrock Depths BG4; hub BD1, library L31): a 5 s cast, then a wave of heat hits everyone
he can see; only line of sight behind a Boulder saves you. `Mechanic::Hide(owner, spec, warn)` is that wave: at
`now + warn` the resolve spell hits every eligible **player** within `spec.rangeYd` of `spec.source` (on the plane;
the shape's `zTolerance`, default 10 yd, in height) whom the source can see, with the Zone options (`Damage`,
`TankDamage`, `School`, `Spell`, `Rider`, `Weakened`, `OnHit`, `OnResolve`, `Tag`, `Eligible`, `Within`,
`ZTolerance`). Pets are never judged (bots cannot hide them). No marker: the blockers are the tell, the script plays
its cast and emote. `onResolve`'s `hits` are the players seen, its `cleared` the ones that were hidden.
`Mechanic::Contains` / `ContainsPoint` answer "in range and seen now".

```cpp
// BG4: the live Boulders as blockers, Bael'Gar the source (the owner when none is given).
HideSpec furnace(me);
for (ObjectGuid const& g : _boulders)
    if (GameObject* go = me->GetMap()->GetGameObject(g))
        furnace.Blocker(go->GetGUID(), go->GetPosition(), 2.5f);
_furnace = Mechanic::Hide(me, furnace.Range(60.f), 5000ms).Damage(IsHeroic() ? 95.f : 80.f)
    .School(SPELL_SCHOOL_FIRE).Spell(SPELL_MOLTEN_FURNACE_RESOLVE).Tag(BG4);
```

**The judge is real line of sight** (`Registry::HideSees`): `source->IsWithinLOSInMap(player, ..., eyeHeight,
reachYd)`, all checks, so the map's dynamic tree counts and a game object whose display has a collision model blocks
it (Boulder display 3711 Lavarock01, about 5 by 5 by 10 yd; `GameObjectModels.dtree`). It is judged once per player at
the resolve, before the cast, so the filter, the result and the log agree. `eyeHeight` (`HideSpec::Eye`; default the
source's collision height) is where the ray starts above the source's feet: a giant taller than the rock sees over it.
`reachYd` (`Reach`, default 0) starts the ray that far toward the target; the core's default for spells is the
caster's combat reach, which for a giant next to a Boulder would start the ray past it. A source that is gone judges
from its last pose. **Not yet confirmed in game** (HANDOFF §10): that a summoned GO with display 3711 blocks the ray on
map 230. If it does not, the blocker's display is a parameter (`display=` on `.mech test hide`; the script's own GO
template): the fallback is 5736 (Lavarock02).

**The blockers are for the bots** (`HideSpec::Blocker`: a game object's guid, read live and dropped once it is gone,
a melted Boulder; or a fixed point; each with its footprint radius). The registry places every eligible player in
range behind one (`Registry::PlaceHide`, pure `Hide::Assign` in `src/MechanicHide.h`) at the commit, and again before
the resolve when a blocker is gone, the players in range change, or the source moved 2 yd:

- each blocker takes at most `share` (2) players while there are enough blockers, more when there are too few
  (`Hide::Capacity`: three Boulders for five players hold 2 + 2 + 1);
- players take the nearest blocker greedily, then moves and swaps lower the longest walk (the last player to reach
  cover sets the pace), then the total (`Hide::AssignBlockers`);
- behind one blocker the spots stand side by side across the shadow (at most 1.5 yd apart, within 80% of its width),
  `behindYd` (3) past its far edge on the line from the source through its centre, sorted by the side each player
  comes from, so nobody crosses; each spot is put on the floor and judged with a real ray: one the source sees, one on
  a lasting zone (a lava crack, a mine: the bot would stand in it) or one off the floor is moved closer (half depth),
  farther (+1.5 yd) or straight behind the centre, and a blocker whose spots are all bad is left for the others.

The bot view (`HideKind`) gives a placed bot a region of `spotRadiusYd` (1.5) round its spot over the judge window
and a Member task (it holds there through the wave), and makes every live blocker a small hazard until then (its
footprint plus 0.5 yd): a bot on the source's side cannot walk straight through the rock, so its solve breaks the
region and the region route (M4) walks it round. Host check (`tests/hide_test.cpp`): 200 random rooms, five bots
within 20 yd of the boss and three Boulders 8-12 yd out, a 5 s cast: every bot reaches its spot in the shadow by the
wave, none walks through a rock, none plans late.

Two or more Hides of one owner live at once (a later gale registered before the earlier one resolves) need
`InTurn()` on each, and storms that drift during the cast need `WatchZones()` (Uldaman additions (BM-U) below):
without them every live Hide's region binds at once and the spots are judged against zones only when placed.

`.mech test hide <range> <ms>` summons the blockers (the stock Fire Plume Ridge Hot Spot 148503, display 3711) round
the selected creature and registers the Hide from it; `.mech list` adds the blockers alive and the spots placed. The
drill row is `blackrock-depths-shapes`'s tag 16 (Bael'Gar BG4 heroic, cycle 0 at 52.5 s: three blockers 10 yd out, a
5 s cast, 95% fire, the blockers gone by 59.5 s; gated). The bot rule generalizes mod-playerbots' hand-made hides
(`NaxxActions_Sapphiron.cpp`, Sapphiron's ice blocks; `ICCActions_SG.cpp`, Sindragosa's tombs): no code is taken
from them.

### Gaze (Scarlet Monastery SM-BM)

Ironspine's heroic Glare (Scarlet Monastery GY IR6, build F13; shared doc "Look away", Deadmines addition 2): every
6 s while the Eye is loose, a 2 s cast; anyone facing the Eye when it lands is held in its gaze (a 2 s stun).
`Mechanic::Gaze(owner, spec, warn)` is that cast: at `now + warn` the resolve spell hits every eligible **player**
within `spec.rangeYd` of `spec.source` (on the plane; the shape's `zTolerance`, default 10 yd, in height) whose front
arc holds the source, with the Zone options (`Damage`, `TankDamage`, `School`, `Spell`, `Rider`, `Weakened`, `OnHit`,
`OnResolve`, `Tag`, `Eligible`, `Within`, `ZTolerance`). Pets are never judged (they never turn away). No marker: the
cast and the emote are the tell. `onResolve`'s `hits` are the players caught, its `cleared` the ones who looked away.
`Mechanic::Contains(owner, h, player)` answers "in range and facing the source now"; `ContainsPoint` (no facing):
"in range".

```cpp
// IR6 (heroic): the Eye's gaze, Ironspine the owner. The stun is the cost (no damage, no Weakened).
BossMechanics::GazeSpec glare(eye);                         // the source; unset: the owner
_glare = Mechanic::Gaze(me, glare.Range(40.f), 2000ms).OnHit([](Unit* u) { u->CastSpell(u, SPELL_GLARE_STUN, true); })
    .Tag(IR6);
```

**The judge** (`Registry::StepGaze`, pure `Gaze::Faces` in `src/MechanicGaze.h`): at the resolve each eligible player
in range is judged once by its server orientation (a human's last facing update; a bot's look-away turn): the source
inside the front arc (`GazeSpec::Arc`, default 180 degrees: the front half, the client's own "in front" test; the edge
counts as facing; a player within 0.5 yd of the source always faces it) is caught. `Arc(360)` catches everyone in
range.

**The bots** (`GazeKind` in the view, `BotFacing::UpdateLookAway`): an eligible bot within the range + 5 yd
(`Gaze::kReachSlackYd`: it may walk in) owes a look-away over the look window, `[resolve - lead, resolve]`
(`GazeSpec::Lead`; 0, the default, is the whole warning), widened by `SafetyMarginMs`. Its facing is the one nearest
its victim that keeps the source out of the arc widened by `LookAway.MarginDeg` (`Gaze::ChooseFacing`): a melee bot
whose boss stands clear of the Eye keeps facing and hitting the boss; one whose boss stands beside the Eye turns to the
arc's edge and stops swinging for the window. Everything else is the carried-cone look-away (M3 decision §7.6): the
face action turns the bot, the lock refuses a facing action, a facing cast or a swing at a target inside the arc
(ranged stop casting on the Eye for the flash), and the waker breaks a cast that would turn the bot back. A Looker task
holds the bot's spot over the window only (a walk turns a unit along its spline; it may still escape a hazard, facing
along its path). A carried cone and a gaze at once: the gaze wins where they disagree. Several gazes: the facing that
clears the most of them. Host check (`tests/sm_shapes_test.cpp`): 2,000 random bots, sources, arcs and victims; the
chosen facing never faces the source, and keeps the victim whenever the victim is clear. `.mech test gaze`; the drill
row is `scarlet-monastery-shapes` `glare` (G1). **Limits**: no line of sight (a wall between does not save you; use
`Hide` for that); the judge reads the facing the server last got from a human client, so a player who turns with the
mouse only on the client is judged at the facing of the last movement packet (WoW sends one on every turn while
moving and on stop).

### Scarlet Monastery additions (SM-BM)

Bot-side rules for the Scarlet Monastery build's register (F2, F6, F7, F15). All additive: no existing option or
default changed.

- **`EndBacksOff(yd)`** (F2, Vishas's heroic Torment: an 8 s beam from Vishas to a random player, the whole group on
  the line, the tank included). On a Line Stack/Soak whose `to` end is a unit (`Shapes::Line(Anchor(me),
  Anchor(target), width)`), in the registering statement: the line is made at least `yd` long (hitbox and marker;
  `Shapes::Line` measures the distance at registration). The `to` player's bot is never a claimer or an avoider of it:
  it gets a region of 1.5 yd round its back-off spot (`ViewRules::BackOffSpot`: where it stands once that is `yd` from
  the source on the plane, else `yd` from the source along the line) over the judge window and a Member task, so a
  targeted tank at melee walks straight back 10 yd and holds (the soakers need the room); a ranged target already
  past `yd` holds where it stands. The claimers' region runs from the source to that end's planned spot, less 1 yd
  (`ViewRules::BeamRegionOf`), so nobody plans to stand past the tank. A human `to` end is not moved; the claimers then
  measure to the back-off spot all the same (the hitbox reaches it).
- **`TankNearSource(yd)`** (F2): a tank claimer's region is the first `yd` of the line from its source (the tank soaks
  at the boss's end; the others fill the rest). The tank is the role provider's (the owner's victim).
- **`Ordering::roleLast`** (F7, Whitemane's Vigil Flame: a 1-body Soak following its carrier, the tank last). Players
  of that role claim only the slots the others cannot fill: `Assign::SoakClaimers` runs its first three steps (inside
  now, sticky claims, bots in time) over the other players first, then over them, and only then step 4 (late bots,
  best effort; the others first). So a late non-tank never takes the slot from a tank who can make it (an unshared
  flame is lethal; STAGE-R-1-FW M-1). A last-role player standing
  inside is not given a claim another player can take (it is an avoider and steps out); with nobody else eligible it
  claims as before. Combine with `Eligible` (no Seared: `auraSpell` with `maxStacks = 0`; not the carrier: a
  `carriers` set) and any aura `Order`.

```cpp
// VI4 Torment (heroic): everyone available but the target soaks, the target backs off when it is the tank.
BossMechanics::Eligibility soakers;
soakers.carriers = AvailableBut(target);                    // the script's own set (interrogated players left out)
_torment = Mechanic::Soak(me, BossMechanics::Shapes::Line(BossMechanics::Anchor(me), BossMechanics::Anchor(target),
    3.f), uint8(soakers.carriers.size()), 1500ms).Eligible(soakers).Persistent(8000ms, 1000ms).EndBacksOff(10.f)
    .TankNearSource(4.f).MissedSoak(BossMechanics::MissedSoakMode::Never).Tag(VI4);
// WM5 Vigil Flame: one body besides the carrier (who stands in it: keep it out of the count), never a Seared
// player, the tank only when nobody else can.
BossMechanics::Ordering tankLast;
tankLast.roleLast = BossMechanics::Role::Tank;
BossMechanics::Eligibility flame;
flame.carriers = EveryoneBut(carrier);                     // the script's own set
flame.auraSpell = SPELL_SEARED;
flame.maxStacks = 0;
Mechanic::Soak(me, carrier, 6.f, 1, 2000ms).Eligible(flame).Order(tankLast).Tag(WM5);
```

- **`HoldTankFacing(unit)`** (F6, Thorne's Sow and Prune, library L41: the Sow carriers plant in the furrow inside his
  Prune cone on purpose). On any kind but a decoy: while it is active the bot tank of `unit` (nullptr: the owner) never
  walks round it to re-face it, though a group member's planned spot (a Spot in the remembered frontal) asks for it;
  a re-facing walk in progress stops on the spot (`refacingStops`). `Mechanic::HoldTankFacing(owner, source, ms)` holds
  without a mechanic (0 ms: until `ReleaseTankFacing(owner, source)` or the encounter ends): from the Sow to the Prune
  that cuts the seedlings, say. Escapes (Holy Water), parking and drag-out (blessed ground) still move the tank; the
  stock `tank face` stays blocked while the source is remembered, so nothing else turns the boss. `.mech bots` counts
  the skipped checks (`held`).

```cpp
// GD1 Sow: the carriers' furrow spots; the tank keeps Thorne facing the furrow meanwhile.
_sow = Mechanic::Spot(me, furrowSpots, 5000ms, 3.f).HoldTankFacing().Tag(GD1);
Mechanic::HoldTankFacing(me, me, 9000ms);                   // or: until the Prune that cuts them
```

- **`Persistent` on Spread and RunOut** (F15, Crell's Blade window: everyone 6 yd apart for about 10 s). Every
  carrier's circle is judged at every tick from the resolve to `until` (tick 0: once, then the rings linger), each tick
  one `onResolve` (pass = the tick; pass ids `Judge::CarrierPass(tick, carrier)`), the rings kept on their carriers.
  Weakened per hit, or `WeakenedOncePerPlayer`; no damage keys make it telegraph only. The bots read the judge window
  `[resolve, until]` (an Interval): every carrier keeps the others out of its circle and holds (a task hold) for the
  whole window, the others plan against each carrier's circle at its reservation; so a lasting spread also pins the
  melee where they stand (they leave it only to dodge a hazard).

```cpp
// AR7 the Blade window: a lasting 6 yd spread for the dash chain's 10 s (telegraph only; the dashes hit).
_bladeWindow = Mechanic::Spread(me, 6.f, 1000ms).Persistent(10000ms, 1000ms).Tag(AR7);
```

- **F5** (Loksey's Mark trail): no new option. The trail composes from a `Bait` and per-marker `Circle` Zones; a trail
  option is built only if G1's `mark-trail` drill row fails its bar (§7 #6 A).

### Rolling fronts (Blackrock Spire WP-RF)

Shared doc BS5 and library L25 (designer ruling 54): a band that rolls over the floor at a set speed and hits whoever
it passes over; the safe slot is marked. Two shapes, both Zones (`Kind::Zone`) with a single-pass projectile timing, so
the resolve, the hot windows, the solver, the route search and `.mech` reuse the projectile code (`src/MechanicFront.h`
holds what is front-specific; host tests `tests/front_test.cpp`):

- **Rolling cone front**, `ConeFront(owner, apex, ConeFrontSpec, warn)`: the hitbox is `Cone(360 - sliceDeg, endYd)`
  on the apex, facing away from the slice; the projectile's s is the radial distance from the apex.
- **Rolling line front**, `LineFront(owner, start, LineFrontSpec, warn)`: the hitbox is `Line(travelYd, widthYd)` from
  the start line's middle along `facing`, minus the gaps; s runs along `facing`.

```cpp
// Emberseer EM2 + EM3 (normal, 7 stacks): the nova, then ring 1 with it and ring 2 two seconds later, its slice
// turned 45 degrees clockwise and shown as ring 1 launches; the tank leads him into each slice.
float const nova = 7.f + 0.3f * stacks;
Position const spot = me->GetPosition();                         // where he stood as the warning began
Mechanic::Circle(me, spot, nova, 2500ms).Damage(30.f).School(SPELL_SCHOOL_FIRE).Weakened().Tag(EM2);
ConeFrontSpec ring{ firstSlice, 60.f, nova, 45.f, 4.f, 8.f };   // slice bearing, slice, start, end, band, speed
MechanicHandle r1 = Mechanic::ConeFront(me, spot, ring, 2500ms).Damage(30.f).School(SPELL_SCHOOL_FIRE).Weakened()
    .Tag(EM3);
Mechanic::FrontSafe(me, r1, me, nova + 12.f);
// ... at ring 1's launch (2.5 s later):
ring.sliceBearing = Front::SliceBearing(firstSlice, 1, 45.f);
MechanicHandle r2 = Mechanic::ConeFront(me, spot, ring, 2000ms).Damage(30.f).School(SPELL_SCHOOL_FIRE).Weakened()
    .Tag(EM3);
Mechanic::FrontSafe(me, r2, me, nova + 12.f);

// Rend RG6 heroic: two walls from the portcullis (x 194) to the way-in door, 3 s apart, gaps on opposite sides, off
// the live pools, the second within 20 yd of the first.
LineFrontSpec wall{ Geo::kPi, 86.f, 40.f, 4.f, 8.f, {} };        // facing, travel, width, band, speed
float const g1 = *Front::PlaceGap(40.f, 8.f, pools, frand(0.f, 1.f));
wall.gaps = { { g1, 8.f } };
Mechanic::LineFront(me, portcullisMiddle, wall, 3000ms).Damage(25.f).School(SPELL_SCHOOL_FROST).Weakened()
    .Rider(SPELL_FROZEN_2S).Within(arena).Tag(RG6);
wall.gaps = { { *Front::PlaceGap(40.f, 8.f, pools, frand(0.f, 1.f), -Front::SideOf(g1), 0.f, g1, 20.f), 8.f } };
Mechanic::LineFront(me, portcullisMiddle, wall, 6000ms).Damage(25.f).School(SPELL_SCHOOL_FROST).Weakened()
    .Rider(SPELL_FROZEN_2S).Within(arena).Tag(RG6);
```

- **Timing.** The band (`bandYd` thick) launches at `now + warn`: a cone front's band has its inner edge on `startYd`
  then (the nova's edge) and the front is over once that edge passes `endYd`, after `(endYd - startYd) / speed`; a line
  front's band has its back edge on the start line and is over once that edge passes `travelYd`. Ground behind the
  launched band is never hot (`ProjectileParams::start`, `src/MechanicMath.h`): **the disc inside a cone front's start
  radius is clean for every ring of the pulse once the nova has gone off** (a designer question in the WP-RF report).
- **Hits.** Everyone eligible the band passes over, once (the projectile sweep: a slow map tick never skips a player);
  the options of any Zone (`Damage`, `TankDamage`, `School`, `Spell`, `Rider`, `Weakened`, `OnHit`, `OnResolve` once
  after the band passed everything, `Eligible`, `TankExempt`, `Within`, `Tag`, `Color`, `NoTelegraph`, `Decoy`).
  Refused on a front: `Persistent`, `Projectile`, `ProjectileUnit`, `OutAndBack`, `FacingOffset`, `Rear`,
  `ExcludeSourceEnd`, `AnchorOn`, `Park`, `DropSpot` (a WARN). The apex or start is a point (`Anchor` orientation
  ignored). A line front with no gap warns (it cannot be dodged).
- **The safe slot for the bot tank.** `FrontSafe(owner, front, parked, untilYd, gap)` registers a bots-only Zone on the
  front's slice (a cone on the apex) or gap `gap` (a lane along the facing): nobody is eligible, nothing draws, and
  `ParkTogether(parked)` sends the bot tank of `parked` (default the owner) into it with the boss (the boss's chase stop
  `Park.DepthYd` inside it, the tank inside too: `Solver::Park::together`, unlike `Park` whose tank stands outside the
  zone). It lives from now until the band's back edge passes `untilYd` from the apex or start (0: the whole front);
  among several live `ParkTogether` zones the tank takes the newest (the next ring's slice). The tank's own safety is
  the front itself (it is in its view like for anyone).
- **Placement rules** (pure, for the scripts, KT-B2 and the drill): `Front::SliceBearing(first, ring, turnDeg)` (each
  ring turned clockwise), `Front::PlaceGap(wallWidth, gapWidth, blocked, u, side, edgeYd, near, within)` (a gap clear of
  blocked lateral intervals, on a side, within `within` of `near`), `Front::BlockedBy(line, pose, centre, r)` (a pool's
  lateral extent on the wall), `Front::GapClear`, `Front::SideOf`.
- **Telegraph** (`DrawPath::Front`, `Front::ConePieces` / `LinePieces`): a cone front draws its hitbox's outline (a wide
  cone: 300, 315, 330), its slice in the get-in color (a cone, its angle rounded **down** so the drawn slice is never
  wider than the real one; none below 30 degrees) from the registration, and from the launch the band itself, an **arc
  band** (an annular sector of the front's angle, rounded up, its hole's ratio rounded down to the ladder 0.5-0.925 so
  the drawn band is never thinner than the hitbox's; scale = the band's outer radius; a band thicker than half its
  radius draws the filled cone). A line front draws, per wall segment, the lane it still has to sweep (outline, its
  start following the wall's back edge in steps of the segment's width), each gap's lane in the get-in color, and the
  wall itself (a line across, `bandYd` wide, moved by a spline every step). Moving pieces step every
  `Front::MarkerStepMs` (the band moves 0.8 yd a step: 100 ms at 8 yd/s, within 50 ms and FollowIntervalMs) and aim one
  step ahead. No fill timer (the band is the timer), no ground snap. The wide cones and the arc band are new marker
  displays (+34..+93 of each color block, `BossMechanicsIds.h`; core `apps/dbc-tools/patch_bossmechanics_markers.py`):
  **the BM build and the patch-M with them deploy together** (a 300 degree Zone cone drew a disc before; it now names a
  wide cone display). Every look is unconfirmed until seen in game.
- **Bots.** The view gives a gapped wall to the solver as one Line hazard per segment between its gaps
  (`Front::Segments`; same id, same timing), so a gap is plain safe floor; a cone front's hazard reads s radially
  (`ProjectileS` in `ForEachWindow` and the route raster). The solver adds slice candidates for a cone front (the
  slice's middle and edges at the bot's distance, 3 yd nearer, and just outside the band's start) and pulls spots in a
  cone front's reach toward the band's start (`Detail::FrontPull`, half a yard of walking per yard past 2 yd beyond
  it: the rings of a pulse start at the nova's edge, so a spot near it can duck into the nova's disc behind the first
  ring). With a front in the view the Fallback (nothing clean over the horizon: two fronts whose slots do not
  overlap) ranks, after the time inside on the way, the target whose first window opens latest first, keeps a front
  Fallback while its end stays clear until that window (`Plan::clearUntil`, `FallbackHolds`), and never lets a spot
  outside the hard bounds (`Within`) set its floor: the bot stands in the first slot as the first front passes and
  crosses behind it to the next one. Give a line front `Within(arena)`: outside the room every spot is "safe".
- **Walls in the Fallback (Blackrock Spire F-3).** With a wall (a line front) in the view, the spot the bot stands on
  joins the Fallback's floor even when it is not hazard-free: a spot in the first gap never is (the second wall comes
  through it), while a spot in the second gap is, from an arrival behind the first wall, and without its own spot in
  the ranking the bot left the first gap at once on a way through the first wall (the live sweep's Zone/11: the first
  wall on nearly every member in 4 of 5 iterations). The Fallback's exact walk also checks each sample from
  `startDelay` + one map update (`Detail::kSweepLagMs`) before its planned time (`Params::earlyMs`): the live bot
  leaves at once and the registry sweeps the band since the previous update, so a way that clips the first wall's
  trailing edge is not a clean one (the plan's `exposure` is still measured at the planned times, R-3 m-2). Cone
  fronts keep the floor as before.
- **A shape on the bots during the walls (F-3b, R-3 m-1).** The own spot is on that floor whatever else will land on
  it, and its walk is zero-length, so it outranked every way that crosses anything: a bot waiting in the first gap
  held its spot under a circle dropped on it until a step out no longer fit. In Rend's real fight that is Gyth's mark
  (a 4 s cone; refused while Gyth hovers for the sweep, so only one marked just before the call, or while Gyth is
  still walking in) and, in heroic, Shadowflame (the round after the sweep: its circles land under every player 13 s
  after the call, while the second wall rolls, and leave 6 yd pools armed 0.5 s later, which no solver dodges). When a
  non-wall hazard will be hot on the bot's spot, the spots within 20 yd in the same gap join the floor too: the first
  wall to reach them is the one that reaches the bot's spot, the straight way there touches no wall's exact hitbox,
  and no non-wall hazard is hot there from the arrival on. `tests/front_test.cpp` gates it (heroic two walls, a circle
  on every bot 3.5 s after the call, 3 s warning, 360 drops and 720 wall passes): live, circle / wall hits 2 yd 11 / 1
  -> 0 / 1, 5 yd 21 / 6 -> 0 / 4; on the model's own timing 8 / 0 -> 0 / 2 and 51 / 31 -> 0 / 26. The trade-off: the
  own spot alone stays on the floor (dropping it when hot, or putting every spot clean of non-wall hazards on it,
  brought back 22-48 wall hits), and a drop at the second wall's launch (6 s, 3 s warning, 5 yd) takes a few more wall
  hits on the model's own timing (21 -> 32; live 9 -> 7) for no circle hits (6 -> 0). Walls alone are unchanged.
- **What the bots can and cannot do** (`tests/front_test.cpp`, the brain model with the room's walls): Rend's normal
  wall, 0 hits; heroic two walls with the second gap within 20 yd of the first, 0 hits in 360 wall passes (also on the
  live timing, `BrainModel::Config::Live`); with the gap anywhere on the other side (up to 32 yd apart), 35 in 360 (a
  crossing of more than about 20 yd behind the first wall does not fit in 3 s). The drill's row 24
  (`tests/brs_upper_followups_test.cpp`, Rend's walls in a 20 yd `inside=` circle): no first-wall hits; second-wall
  hits only with the gaps more than 16 yd apart (8-13% of those passes), where the circle leaves no room to cross in
  time. Emberseer with the group close (within 9 yd): no ring hits in 2,000 ring passes; the nova and
  the first ring together are out of reach for a bot (or a player) across the boss from a random slice beyond a few
  yards, or inside a nova of 10 yd or more (13+ stacks): 57 nova hits in 700 nova passes there; with the ranged at
  15 yd, 65 ring hits in 900. Both are design questions (the WP-RF report), not solver work.
- **Cost.** Four 315 degree rings and the nova in one view: a solve under 1.2 ms mean (M5's budget: 2 ms), the route
  search 0.6 ms (it finds nothing: every cell is hot at some moment).

Drill `rolling-fronts` (`MechanicDrill.h`, three 40 s cycles: Emberseer normal (7 stacks, 2 rings) and heroic
(14 stacks, 4 rings) pulses on the rolling front rulings, with the dummy parked in each slice: ring 1 from the nova's
edge shown 5 s ahead, the nova 2.5 s later, the later rings from the apex at the nova (`at=prev`, `start=0`) with the
`next=` hint; then Rend's wall and its heroic second wall, its gap within 20 yd of the first. Ledger tags 1-8: the
later rings (3, 6) and the second wall (8) are gated by the sweep's bar (`Drill::FrontBarTag`, `DRILL_BARS`), the
novas, first rings and first wall reported). `.mech test` grammar:

```
.mech test conefront <end> <ms> [slice=60] [bearing=<deg>|turn=<deg>] [start=0] [band=4] [speed=8] [park=1 until=<yd>]
.mech test linefront <travel> <ms> [width=40] [gap=8] [side=any|left|right|other] [apart=<yd>] [band=4] [speed=8]
    [facing=<deg>] [segments=<yd>]
```

A `conefront` rolls from the anchor point (`at=prev`: the last point circle's centre, the nova); its slice is random,
`bearing=` degrees from your facing, or `turn=` degrees clockwise from the previous `conefront` of the command or drill
run. `park=1` (a selected creature): `FrontSafe` for it, `until=` its end. A `linefront` is a wall across the anchor
point (the middle of the swept area) along your facing turned by `facing=`; `side=other` puts its gap across the
centreline from the previous `linefront`'s, `apart=` at most that far from it. The damage keys as a circle.
`segments=<yd>` (Uldaman F-2d, the Makers' Lights' Wall of Stone) cuts the wall into alternating two-colored pieces
that wide (a random first color and phase, as the kit's colored wall) and puts a gap at every piece of color 0; a
`side=other` linefront of the same `width=` and `segments=` right after takes color 1 of the same cut (the other
color's front). `gap=`, `edge=` and `apart=` are not read with it.

**Ring orbit (Blackrock Spire WP-SF).** When a bot's view holds a sequence of cone fronts that start at the apex
(Emberseer's rings 2-4), the solver's `Detail::RingOrbit` step moves the bot to the side of its current slice nearest
the next ring's slice, close to the boss, and picks the earliest clean departure once the current band has passed.
The step is planned with no start delay (`Detail::kOrbitStartDelay`, F-3): it starts from a hold, and live the brain's
`MoveTo` has the bot on its way at the next map update. Planned with `StartDelayMs` (150 ms) it left the slice that
much early, into the trailing edge of the band the registry sweeps (the live sweeps' heroic rings 2-4, 17-20% of the
passes; 25-28% in the brain model on the live timing, 6-9% now).
Bots with hard regions, carried shapes or a park (the parked tank) skip it, and without such a sequence the solver
behaves as before. A ring of a sequence that has a next ring sets `ConeFrontSpec::nextTurnDeg` (that ring's turn,
clockwise degrees; 0 on the last): the hint tells the orbit which way the next slice turns. The dungeon kit's
`FrontDirector` sets it.

### Taunt swap (Blackrock Spire WP-TS)

Designer rulings 62-64 and shared doc BS7: at exactly 10 players a flex dungeon boss may stack a debuff on its tank,
and the other tank takes it over at a stack count. Files: `src/MechanicTauntSwap.h` (pure rules, the taunt table;
`tests/taunt_swap_test.cpp`), `src/MechanicBotTauntSwap.h/.cpp` (the glue). No mod-playerbots edit.

**Boss data.** A `TauntSwapEntry` in the descriptor: the boss (`bossEntry`, or `TauntSwapEntry::ForUnit(guid, ...)`,
or neither for the encounter owner), the debuff, the stack count (default 3) and a `when` judged on the boss. Stacks
are those the boss itself put on the tank (`GetAura(spell, boss)`), so two wolves with one debuff id count apart;
`.AnyCaster()` counts every caster's. The boss registers the entry only where the swap applies: in a flex dungeon only
when the pull's held count is exactly 10 (ruling 63, the kit's `TankSwapOn(n)`), never by counting tanks.

```cpp
if (DungeonKit::Flex::TankSwapOn(n))
    d.tauntSwaps.emplace_back(NPC_MOTHER_SMOLDERWEB, SPELL_WIDOWS_BITE, 3);
// Halycon and Gizrul: one entry per wolf; the tanks trade them.
d.tauntSwaps.emplace_back(NPC_HALYCON, SPELL_TORN_HIDE, 3);
d.tauntSwaps.emplace_back(NPC_GIZRUL, SPELL_TORN_HIDE, 3);
// "The second tank picks up Gizrul on arrival" (a target entry, not part of the swap).
d.targets.emplace_back(NPC_GIZRUL, 1, Who::AssistTank);
```

**Rules** (each tank decides on its own, from the same facts; `TauntSwap::Decide`). A swap boss is a live encounter
unit in combat that an entry names, its `when` holding. The tanks are the bot's group members on its map with a tank
spec (`PlayerbotAI::IsTank`), humans included.

- The boss's victim holds it. The victim is the caster of the last taunt on the boss when there is one
  (`TauntSwap::EffectiveVictim`): the boss turns only at its next AI update, after every player's in the map update,
  so a third tank stepping after the taunter would otherwise see no answer and taunt too.
- When the victim is a tank with `swapAtStacks` or more, another tank whose own stacks of that boss's debuff have
  fallen off (0) and whose taunt is ready taunts it (user ruling 2026-11-15: "they should taunt when the debuff has
  fallen off of them"): one that holds no swap boss first, then the lower guid. One taunter per boss. A tank with 1 or
  more stacks never taunts that boss, however high the victim's stacks; with no tank at 0 and ready, the victim keeps
  the boss (the stacks grow: the tank's own failure).
- A tank holding two swap bosses gives one to a tank holding none at once (the trade): among the bosses whose debuff
  is gone from the free tank, the one where the holder has the most stacks (ties to the first entry); none, no trade.
  Gizrul arriving on the main tank goes to a second tank still carrying Halycon stacks ("the second tank picks up
  Gizrul"); a swap that left one tank with both wolves ends in one wolf each.
- **Hold-off**: every other tank keeps off a boss another tank holds until it is picked to taunt. The `boss taunt
  swap` multiplier zeroes its actions aimed at that boss (kicks excepted) and its area taunts; the waker stops its
  melee, drops the boss as its current target and breaks a cast at it; the strategy's target exclusions (tank, dps
  and debuff targets) keep the stock pickers off it, and the `boss kill target` focus leaves it out. Without this the
  debuffed tank would pull the boss back with threat once the 3 s taunt ends (or taunt it back on the stock "lose
  aggro" trigger: an explicit main tank does), and the waiting tank could rip it early.
- A boss on a non-tank, or on nobody, is not judged: the stock taunts take it back as before.
- A tank keeps the swap boss it holds as its focus over the list's picks (`Focus::swapHold`), so the assist tank's add
  entry does not walk it off a wolf it took in a trade.

With the designed 15 s debuff and a hit every 6 s the waiting tank is at 0 again when the other reaches 3
(`taunt_swap_test` runs the timelines: Smolderweb and the wolves peak at 3 with no wait past the count; under Call of
the Pack's 4 s bites a holder at 3 sometimes waits for the other tank's debuff to fall off, still peaking at 3).

**Taunts** (`TauntSwap::kTable`, by spell id: playerbots' `IsTauntAction` knows only the stock action classes): Taunt
355, Hand of Reckoning 62124, Growl 6795, Dark Command 56222, Insult 203722 (rogue tank), Demonic Taunt 200839 (Dark
Apotheosis), Earth Shock (the highest rank known; a tank only: it taunts under Rockbiter), Mocking Blow 694, then
Righteous Defense 31789 at the victim, never while the victim holds two swap bosses (it taunts up to 3 of the victim's
attackers and would hand both wolves to the taker; `TauntSwap::FriendTauntAllowed`). Never cast by the swap: the area
taunts (Challenging Shout 1161, Challenging Roar 5209, Challenging Howl 59671; blocked while the tank keeps off a boss)
and Death Grip 49576 (it moves the boss). The swap is the `boss taunt swap` trigger and action at `ACTION_RAID + 3`
(above the focus): the taunt when in reach and line of sight, else an attack on the boss to walk in; then the boss as
the target.

**Assist tank** (`Who::MainTank`, `Who::AssistTank`): the main tank is playerbots' `IsMainTank` (the group's main
tank flag, else its first live tank); every other tank is an assist tank. `Who::Tank` still means both.

**Drill** `taunt-swap` (Descriptor Training Dummy 300403, which is tauntable; not in the descriptor loops): two tanks;
the dummy stacks Taunt Swap (drill) 205024 (15 s from the last stack, up to 10) on its victim every 6 s and the tanks
trade at 3; an add for the first 12 s that the assist tank picks up. A tank taunts only once its own stacks have
fallen off, and 15 s at a stack every 6 s clears the giver by the taker's third stack, so a 60 s run shows a swap every
18 s (three), each tank peaking at 3.

**Check**: `.mech desc` prints each entry and, per swap boss, its victim and the victim's stacks; `.mech bots` prints
the `ts taunt swap` line per bot (holds, keeps off, the pending taunt and why, swaps and trades, refused casts, walks
in, attacks stopped, actions blocked, the most stacks it held). Debug (`BossMechanics.Bots.Debug`) logs each swap.

### Pass (Blackrock Spire WP-PS)

Shared doc BS6, library L26 Hot Potato, designer ruling 57: the player holding something (an aura, usually with an
item in the bags) throws it on to another player; boss data says who may catch it, the range, the pick among the
catchers, when to throw and how long a catcher holds first. Bots throw by it, humans by hand. Solakar's Father Flame is
the first use; Lady Vashj's Tainted Core (mod-playerbots' own chain today) is the next. Files: `src/MechanicPass.h`
(pure rules: pick, triggers, ready spots, the per-map slot; `tests/pass_test.cpp`), `src/MechanicBotPass.h/.cpp` (the
glue), `PassEntry` / `PassTrigger` / `PassHold` and `Condition::AnyOf` in `src/MechanicDescriptor.h`. No mod-playerbots
or core edit.

**Boss data.** A `PassEntry` in the descriptor (`d.passes`). The holder is whoever carries `holderAura`.

```cpp
Descriptor d;
d.passes.push_back(PassEntry::WithItem(SPELL_FATHER_FLAME, ITEM_FATHER_FLAME, 30.f)
    .CatchWhen(Condition::AnyOf({ Condition::LacksAura(SPELL_SCORCHED_HANDS),
        Condition::HasAura(SPELL_SPEAR_WOUND) }))
    .Prefer(Condition::HasAura(SPELL_SPEAR_WOUND))                  // heroic: the wounded first
    .FarFrom(NPC_SOLAKAR).FarFrom(NPC_ROOKERY_HATCHER).KeepFrom(15.f)
    .FewestZones(TAG_EGGS, 4.f)                                     // the egg clutches, registered Tag(TAG_EGGS)
    .When(PassTrigger::UnitNear(NPC_SOLAKAR, 15.f, Condition::HasAura(SPELL_WARDENS_HUNT)))
    .When(PassTrigger::UnitNear(NPC_ROOKERY_HATCHER, 15.f))
    .When(PassTrigger::HeldFor(holdMs))                             // 6 / 4 s normal, 4 / 3 s heroic (5 / 6+)
    .MinHold(2000ms, Condition::HasAura(SPELL_SPEAR_WOUND))        // sear the wound first
    .Flight(1000ms).Room(48.5f, -338.f, 107.5f, -252.5f));
Mechanic::Describe(me, std::move(d));
```

| Part | What |
| --- | --- |
| `WithItem(aura, item, range)` | the holder uses `item` on the catcher (`ImbueItem`); the item's spell moves the aura |
| `WithSpell(aura, spell, range)` | the holder casts `spell` at the catcher (a server cast if it does not know it) |
| `MovingAura(aura, range, after, ms)` | the module moves the aura, puts `after` on the thrower for `ms` (the drill) |
| `CatchWhen(c)` | judged on each candidate; default anyone. `Condition::AnyOf` is new (Not of AllOf of Nots) |
| `Prefer(c)` | ranked before everyone else (still subject to CatchWhen) |
| `FarFrom(entry)` | catchers far from the nearest live unit of each entry (0: the encounter owner) score higher |
| `KeepFrom(yd)` | a ready spot stays at least this far from those units |
| `FewestZones(tag, yd, w)` | each live mechanic tagged `tag` within `yd` (edge; circles, donuts) costs `w` yd (10) |
| `When(PassTrigger)` | `HeldFor(ms)`, `UnitNear(entry, yd, when)`, `Casting(entry, spell, yd)`, `Mechanic(tag, ms)` |
| `PassTrigger::Urgent()` | any one trigger fires the throw; an urgent one goes through the minimum holds |
| `MinHold(ms, when)` | a new holder keeps it `ms` from its catch while `when` holds on it |
| `Flight(ms)` (1500) | no second throw by that holder, and the throw is not judged, for this long |
| `ReadyCatchers(n)` (1) | the best `n` catchers walk to a ready spot (0: none moves) |
| `NoSight()` | no line of sight needed between the holder and the catcher |
| `Room(box)`, `RoomCircle(c, r)` | ready spots stay inside |
| `ActiveWhen(c)` | judged on the owner: the pass idles while it fails |

**Rules** (`Pass::RankThrow`, `RankReady`, `PickReady`, `ThrowTarget`, `ThrowDue`, `SpotFit`, `RankSpots`):

- Catchers: the holder's group members on its map (humans too), alive, not GMs, `CatchWhen` holding. A throw goes to
  one within `range - 0.5` (3D, edge to edge) and in the holder's line of sight (unless `NoSight`). Order: `Prefer`
  first, then the score (the distance to the nearest FarFrom unit, capped at 40 yd, minus `w` per counted zone), then
  the lower guid.
- Ready catchers: the same order over every eligible catcher, out of range or sight costing (a yard per yard beyond
  `range - 4`, 15 for no sight), so the best one walks into reach. Both picks are sticky: the one in place keeps it
  unless another of the same preference scores 5 yd more. The throw goes to the first ready catcher when it can catch
  now, else to the best one who can. The boss's tank never walks (it keeps the boss where it is); humans never walk.
- The throw is due when a trigger fires, unless a minimum hold whose condition holds on the holder has not run out (an
  urgent trigger goes through it) or the holder's last throw still flies. `HeldFor` counts from the catch (the first
  holder: from when the book first saw it).
- A flight that runs out with the thrower still holding is a failed throw; two in a row at one catcher leave it out
  for 5 s (the Vashj chain's re-plan without the catcher).
- Ready spot: a ready catcher bot whose own spot is fit holds it (no counted zone within `yd`, `KeepFrom` met, within
  `range - 4` of the holder on the same floor, in its sight, 4 yd from the other ready catchers' spots); else it walks
  to the cheapest of 96 candidates (rings round it and round the holder; cost = the walk + 30 per zone + 5 per yard
  short of KeepFrom + 20 per yard short of 4 yd from another ready spot; out of the room or the holder's reach: never),
  probed in that order (at most 8): on the navmesh, out of the bot's hazards for 3 s, in the holder's sight, and
  cheaper than standing still. The spot is reserved on the map's book. At it, the bot holds up to 8 s: the
  `boss pass catch` multiplier zeroes the stock movement actions (not the brain's, not a taunt swap); the brain still
  escapes hazards first (the lock blocks the walk in Escape, Hold and Freeze).

**Bots.** `boss pass throw` (trigger and plain `Action`, `ACTION_EMERGENCY + 3`, never blocked by the lock): the item
on the catcher (`ImbueItem`, the Vashj `ThrowCore` pattern: credit Crow, mod-playerbots #1888 / #2892), the spell, or
the aura moved. `boss pass catch` (trigger and `MovementAction`, `ACTION_RAID + 4`): the walk to the ready spot.
`boss pass catch` multiplier: the hold. The waker (`BotPass::AfterTick`) breaks a holder's cast in progress for a due
throw and wakes the holder and a catcher that starts walking. The book (one per map, `Map::CustomData`
`mod-boss-mechanics-pass`) is brought up to date by the first bot that looks in a game-time millisecond, at most every
100 ms (at once on a change of holder or a throw).

**Check**: `.mech desc` prints each pass (the throw, range, catch rule, triggers, holds) and who holds it now;
`.mech bots` prints a `ps pass` line per bot (its role, the throw due and why, its throws, refusals, casts broken,
walks, spots picked, no spot found, moves held) and the book (holder, first ready catcher, throws, catches, failed
throws, other changes, drops). Debug (`BossMechanics.Bots.Debug`) logs each throw and walk.

**Drill** `pass` (descriptor drill, on the Descriptor Training Dummy 300403 or the sim; not in the loops):
`describe pass,debuff 205009 n=1,pass-eggs`. One member gets Marked (drill) 205009, the holder; the module moves it
(`MovingAura`) and puts Baited (drill) 205008 on the thrower for 8 s (the drill's Scorched Hands); catchers far from
the dummy (ready spots 10 yd off it) and off the eggs; the holder throws once the dummy is within 8 yd or after 5 s,
never before 1.5 s; two ready catchers. `pass-eggs` (a `.mech drill` too) lays 40 egg circles (2 yd, within 25 yd of
the selected unit, 50 ms apart, 16 s, `tag=60`, no marker, `pct=0`: 1 damage a tick in the dummy's flat mode) three
times 20 s apart; the ledger's `Zone/60` counts egg contacts. About 64 s.

**Cost** (`tests/pass_test`, host, `-O1`): a solve with the Rookery's 33 real clutches (live gameobject 175124) about
0.1 ms, with 40 zones about 0.1 ms, with one zone per egg (138) about 0.2-0.45 ms; a route across the room with them
0.35-0.45 ms; the pass's own rules per update (9 catchers ranked twice, 96 spot candidates, 40 zones) about 12 us.
All well under M5's 2,000 us. Only 6% of the Rookery's floor is fit to catch on with the holder in the middle and
Solakar at his spawn (no clutch within 4 yd and 15 yd from him), so the walk to a ready spot matters.

**Catcher supply** (the heat table of SP SK4/SK5 as a model, throws on HeldFor alone): fewest / mean eligible catchers
at a throw over 120 s: normal 5 (6 s holds, Scorched 15 s) 2 / 2.2; normal 10 (4 s, 25 s) 4 / 4.6; heroic 5 (4 s,
10 s) 2 / 2.1; heroic 10 (3 s, 25 s) 3 / 3.7.

**Limits**: one holder per entry (a second player with the aura is ignored while the first holds); the counted zones
are circles and donuts by their outer radius; a human holder is never thrown for; a lost holder (nobody holds) gives
nothing to the bots (the boss's Soak pickup is the script's, SK7).

### Holds and the dispel rank key (Blackrock Depths WP-DS)

Shared doc BD3: one generic boss data rule, "hold action A on unit U while U has aura X" (`HoldEntry`,
`src/MechanicDescriptor.h`), instead of one-off rules per boss. The unit is a guid (`OnUnit`), an entry, or entry 0
(any non-player unit); the aura (0: always) and an optional `when` are judged on it; a dead unit is never held.

```cpp
Descriptor d;
// Eviscerator's Spell Eater: no magic damage on him while the shell is up (a Purge of the shell is the reward).
d.holds.push_back(HoldEntry::Damage(NPC_EVISCERATOR, SPELL_SPELL_EATER, kSchoolMaskMagic));
d.purges.emplace_back(NPC_EVISCERATOR, SPELL_SPELL_EATER, 2);
// Angerforge's Commanding Aura: no kick on an add that has it.
d.holds.push_back(HoldEntry::Interrupts(NPC_ANVILRAGE_OFFICER, SPELL_COMMANDING_AURA));
// The Seven's shades: not attacked at all while incorporeal (the kill order skips them).
d.holds.push_back(HoldEntry::Attacks(0, SPELL_INCORPOREAL));
// Gerstahn: Shadow Word: Pain on the player with the most Doubt first.
d.dispels.push_back(DispelEntry(SPELL_SHADOW_WORD_PAIN, 2).MostStacksFirst(SPELL_DOUBT));
```

- `Damage` (school mask): the focus multiplier zeroes a cast aimed at the unit whose spell deals damage (direct,
  weapon, leech, power burn, periodic damage or leech) in a held school; a wand's Shoot counts by the wand's damage
  school; a cast or channel already going when the hold comes up is stopped (the waker's `AfterTick`). Kicks, slows
  and curses without damage go on, and so do white swings.
- `Interrupts`: `boss kick` leaves the unit's casts out (and its due casts out of the overload hold); the kick
  multiplier drops a stock kick on it, and a stun or silence while it is casting, with or without an interrupt list.
- `Attacks`: the unit is ignored (`Desc::IsIgnored`, `TargetRules::MayBeIgnored`): every ignore-list rule applies (no
  damage, pets pulled off, no AoE count, no kick, out of the kill order).

`MostStacksFirst(aura)`: among afflictions of equal urgency and priority, the member with the most stacks of `aura`
(any caster, `Unit::GetAuraCount`) goes first, then the time-left order. Entries without it are unchanged.

`NearPlayer(yd)` (Livewire's `when = Not(NearPlayer(8))`, wave 2) counts the candidate's allies: the view takes the
nearest other live player on the unit's map (in a dungeon, the group), on the plane and within 6 yd of height; pets
and creatures never count, and 8 yd exactly is near.

**Check**: `.mech desc` prints each hold (the action, the school mask, the aura, the condition, and the live encounter
units it covers by its aura now) and the rank key after a dispel entry; `.mech bots` adds "holds: damage casts blocked
n, stopped n" to the targets line and "(held n)" to the stock kicks dropped. **Drills** (descriptor drills, not in the
loops): `hold-magic` (two adds shelled with the purgeable buff), `hold-kicks` (two casters, the one with Aiming never
kicked), `dispel-stacks` (Magic Affliction cured on the member with the most Taunt Swap stacks first); presets of the
same names. **Limits**: a hold binds the bots only (a human may still hit or kick); pets' own spells on a Damage-held
unit are not stopped (only an `Attacks` hold pulls pets off); an AoE centered elsewhere that clips a held unit is not
held. Host tests: `tests/descriptor_ds_test.cpp`.

### Zul'Farrak additions (BM-1)

Four small options for the Zul'Farrak build (HANDOFF §3.11, gaps F11, F14, F17, F33); each is off by default.

| Option | Where | What |
| --- | --- | --- |
| `IgnoreEntry(...).For(Who)` | descriptor | only bots of that role ignore it (`Desc::Fits`); default `Who::Any` |
| `HealUntilEntry(aura, pct, readAs)` | `healUntil` | bots read a carrier below `pct` as at most `readAs` (80) |
| `SeenOnlyWith(type)` | any drawn kind | markers carry invisibility `type` (0-11): seen only by players detecting it |
| `HealerWithinTankReach()` | Soak | no bot healer claims it while it lies past healer reach of its nearest tank |

```cpp
Descriptor d;
// Ukorz (F33, gap 14): DPS bots leave the disfavored boss out (attacker counts, damage, pets); the tank holds it.
d.ignores.push_back(IgnoreEntry(NPC_RUUZLU, Condition::Custom(...)).For(Who::Dps));
// The Pyramid (F17): bot healers keep healing a Grievous Wound carrier on to 95% (the script removes it there).
d.healUntil.emplace_back(SPELL_GRIEVOUS_WOUND, 95.f);
// Zum'rah (F11, F14): walker-only graves; a soul a bot healer only takes within its tank's reach.
Mechanic::Circle(me, pos, 5.f, 3s).Damage(30.f).SeenOnlyWith(11);
Mechanic::Soak(me, soul, 2.f, 1, 26s).OneClaimPerBot().HealerWithinTankReach();
```

- **Ignore for one role** (`IgnoreEntry::who`, `Desc::IgnoreConcerns`): `Desc::IsIgnored(d, u, ctx, bot)` applies a
  role entry only to a bot that fits it (no bot facts: only the `Any` entries). Everything an ignore entry does
  applies to those bots alone: the unit leaves their `attackers` value (so the stock AoE triggers and the YAML
  `enemies_within` count one boss fewer), the target filter, their kill order, their damage and their pets'. Tanks and
  healers keep it; a tank's own splash is a human's and stays. The bot's role is read only when an entry names one.
- **Heal until** (`Desc::HealReadPct`): while a unit carries the entry's aura (any caster) below `pct`, the percent the
  bots read is `min(real, readAsPct)`; several entries: the lowest; never raised. The playerbots fork applies it
  through `ai::health::SetHealReadHook` (`HealthUtils.h`, macro `PLAYERBOTS_HAS_HEAL_READ_HOOK`); this module installs
  `BotTargets::HealReadPct` beside the target filter (every described, not ending encounter on the unit's map). A fork
  without the hook logs it at startup and changes nothing. 80 sits under the shared 85% heal trigger and above the
  emergency lines (Lay on Hands, Sacrifice).
- **Seen only with** (`ActiveMechanic::markerInvisibility`, `Judge::SeenOnlyWithFits`): every marker of the mechanic
  gets the invisibility flag of `type` with value `Rules::kMarkerInvisibilityValue` (1) before it enters the map (what
  an aura 18 of that type would set, without an aura), so a player needs a detect aura (aura 19,
  SPELL_AURA_MOD_INVISIBILITY_DETECT) of that type with an amount of at least 1 to see it, and one without never
  gets the create packet. Set it in the registering statement,
  on a mechanic that draws. The hitbox, the ledger and the bots are unchanged; the resolve casts from a hidden marker
  (`Judge::ResolveFromMarker`), since an invisible caster does not detect a player who cannot detect it.
- **Healer within tank reach** (`ActiveMechanic::healerTankReach`, `Assign::HealerSoakOutOfReach`): a bot healer in
  combat (playerbots' `IsHeal`) is left out of the soak's claimants, and so keeps out of it, while its nearest live
  group tank stands farther than healer reach (`HealDistance - 2`, 36.5 yd) from the shape (0 when inside it); a
  claim it holds stays until that passes reach + 3 yd. It is the leash's own anchor and reach (STAGE-HEALER-RANGE), so
  the leash never pulls a claimer back off its soak. Humans and the other roles are unaffected; with no live tank the
  rule is off. With `OneClaimPerBot`, the healer is simply not in that soak's list.

**Check**: `.mech desc` prints `ignore ... (dps only)` and `heal until <aura> to 95% (read as 80%)`. `.mech` keys:
`seen=<type>` on any shape that draws, `healreach=1` on a `soak` or `crawl`. Host tests:
`tests/zf_bm1_test.cpp`.

### Gnomeregan additions (BM-G)

Two descriptor entries and one Soak option for the Gnomeregan build (HANDOFF §3.11, §7 #12 A, gaps F19, F20, F41);
each is off by default, so no other encounter changes.

| Option | Where | What |
| --- | --- | --- |
| `MoveCostEntry(aura, above)` | `moveCosts` | a bot with more than `above` stacks of `aura` makes no optional move |
| `RangeBandEntry(min, max).For(Who).KeepOut(...)` | `rangeBands` | ranged bots and healers prefer `min`-`max` yd |
| `Ordering::minStacks` | Soak `Order(...)` | players below that many stacks of `auraSpell` never claim |

```cpp
Descriptor d;
// Electrocutioner 6000, heroic (§7 #12 A): Static above 12 makes a bot stand; ranged bots hold 11-12 yd.
d.moveCosts.emplace_back(SPELL_STATIC, 12);
d.rangeBands.emplace_back(11.f, 12.f);
Mechanic::Describe(me, std::move(d));
// The Whole Workshop (F41): a bot at 8 dose or more takes a plate, the highest dose first.
BossMechanics::Ordering plates;
plates.auraSpell = SPELL_IRRADIATED;
plates.ascending = false;
plates.minStacks = 8;
ref.Order(plates);
```

- **Move cost** (`Desc::MoveCostly`, the brain's `ReadMoveCost` / `StepMoveCost`, the lock): stacks are
  `Unit::GetAuraCount` (the stack amount, any caster), read every brain step. While one entry holds, the bot answers
  every mechanic (a danger zone, a Spread, a region it must stand in) and nothing else. Its solves score the shortest
  way out (`Solver::Input::moveCost`: no role band, spacing, sight or reach term, the walk weighed
  `kMoveCostPathWeight` 3 times), and an escape stops on the first spot that passes `TargetOk` (the margin and the
  horizon still hold). Skipped: the chase valve and its walk-in, the strand and inner-chase routes, the route back to
  a stock motion, the recovery and band solves, the healer's sight and reach solves, the tank's re-facing walk, the
  drop rule's walk, the hold's release for the role band. A foreign motion already under way (a stock chase or
  follow) is stopped by a 500 ms hold (`LockRules::kMoveCostHoldMs`, renewed). The lock refuses every stock mover
  (movement actions, named movers, movement spells, moving items) in Idle, Watch and Hold, except `avoid aoe`
  (`LockRules::kMoveCostDodges`: a dodge goes, and its walk is not stopped for 1.5 s). Kept: tracking a region on a
  moving anchor, tank parking and drag-out, the target picks and the swing. Released bots are the stock AI's.
- **Ranged band** (`Desc::RangeBandFor`, `StepRangeBand`): in combat, a bot whose role band is a ranged one (a healer,
  or a ranged bot that is not a tank) and that fits `who` (Any: both) gets the band, 2D round the encounter owner, as
  its role band in every solve. Out of it for 1 s, a role solve at most once a second; a walk is taken when it ends in
  the band or 1 yd nearer, else none for 5 s (`LockRules::kBand*`). Never under a move cost. The first valid entry
  that fits wins; `min >= max` or a negative `min` is ignored. `.KeepOut(x, y, r)` (Gnomeregan F-2) clips 2D
  circles out of the band (a corner with no line of sight to the owner): a bot inside one is out of the band by its
  depth there (`Desc::RangeBandKeepOutYd`), and the band walk's solve takes them as strict bounds (its own spot
  inside one is no answer).
- **Minimum stacks** (`Assign::SoakRule::minStacks`): mirrors `capStacks` from below. Players under the floor are not
  claimants (inside or not, bot or human), but stay eligible: a bot below it keeps out of the soak as an eligible
  player with no claim, and a human below it who steps in still counts for the registry. Needs `auraSpell` (without
  it every player has 0 stacks). In a `OneClaimPerBot` group the floor holds on every soak of the group; the group
  order stays earliest resolve, then the lowest id (not the nearest plate; `DwellSoaks::Reprioritize` orders it).

**Check**: `.mech desc` prints `move cost: above N stacks of <aura>` and `ranged band: A to B yd from the owner`;
`.mech bots` prints a `bm-g` line (move cost on or off, motions and escapes stopped, movers refused, the band and its
walks). `.mech` keys: `order=<spell>:desc:min=<n>` on a soak; the program entry `describe move-cost` (Marked (drill)
above 4 stacks, the 11-12 yd band) is the drill stand-in. Host tests: `tests/gnomer_bmg_test.cpp`.

### Uldaman additions (BM-U)

Three opt-in pieces for the Uldaman build (HANDOFF §3.11, gaps F33, F34, F41); off by default, so no other encounter
changes.

| Option | Where | What |
| --- | --- | --- |
| `MechanicRef::InTurn()` | any kind but a decoy | bots take its region in turn with the same owner's other ones (F34) |
| `HideSpec::WatchZones()` | Hide | a good spot a lasting zone reaches is placed again (F33) |
| `Role::Ranged`, `Role::Melee` | `Eligibility::roles` | the ranged or melee half of the damage dealers (F41) |

```cpp
// The Ancient Stone Keeper's Veering Gale: one Hide per gale, 90 degrees on and 3 s apart, all registered at once.
for (uint32 k = 0; k < gales; ++k)
{
    HideSpec gale(Position(kGaleSource[(side + k) % 4]));     // a point 1 yd inside the wind side's middle
    for (Position const& pillar : kPillars)
        gale.Blocker(pillar, 1.9f);
    Mechanic::Hide(me, gale.Range(60.f).WatchZones(), Milliseconds(5000 + 3000 * k)).InTurn()
        .Damage(60.f).Tag(AK1);
}
// Grimlok's Windfury: a Stack for the ranged damage dealers and the healer.
BossMechanics::Eligibility windfury;
windfury.roles = Role::Healer | Role::Ranged;
Mechanic::Stack(me, spot, 6.f, 3000ms).Eligible(windfury).Tag(GK3);
```

- **In turn** (`Solver::Region::ordered`, `Detail::RegionWaits`): every hard region the solver sees binds at once, so
  two Hides 3 s apart behind two pillars had no common spot and every bot fell to the Fallback. An ordered hard region
  now waits while another open ordered hard region's window ends before its own opens (`q.to < r.from`): the bot
  serves the earliest window; once that Hide resolves (it leaves the view) or its window ends, `TargetOk` fails on the
  next one, the hold breaks and the bot solves again from where it stands (the late rule still applies). Windows that
  overlap still bind together; an unordered or soft region never waits and never makes one wait. Every reader of
  `RegionLive` (the solve, the Fallback count, the region route, the brain's checks) sees the same rule. Set it in the
  registering statement: an InTurn Hide places its spots at the commit.
- **The chain** (`Registry::PlaceHide`, `Hide::ChainOrigin`): an InTurn Hide costs each player's walk from their spot
  behind the owner's latest earlier InTurn Hide still pending, not from where they stand, so the gales' lees chain
  ("plan the next from that spot"). When that earlier Hide places again (its origin moves 0.1 yd), this one does too;
  when it resolves, nothing changes.
- **WatchZones** (F33): placement judged a lasting zone (a mine; a persistent zone outlasting the resolve) only at its
  pose when placed, so a storm drifting into a lee during the cast was not seen. With it, before the resolve a spot
  that was good when placed is placed again once such a zone covers any of five points (the spot and four on the
  ring of `spotRadiusYd`; `Hide::SpotSamples`), and candidates are judged on the same five points. A spot already bad
  when placed never re-triggers. A zone anchored on a moving unit is read at its live pose each step.
- **Melee and Ranged** (`RoleRules::RoleFits`): the role provider still answers Tank, Healer or Damage; a set naming
  Damage takes every damage dealer, one naming only Melee or Ranged takes that half, asked through
  `IsMeleeDamageDealer` (MechanicProviders.h). The playerbots glue installs playerbots' `IsMelee` (a bot's ranged
  strategy, a human's spec, the split `SpotBounds::For` and `Who::Melee` / `Who::Ranged` use); without playerbots
  the default is `RoleRules::IsMeleeSpec` (playerbots' IsRanged by spec: warriors, rogues, death knights, Feral,
  Enhancement and non-Holy paladins are melee; a paladin with no talent point too). `Any` is still Tank, Healer and
  Damage.

**`.mech` keys**: `inturn=1` on any shape; on a hide `watch=1` and `from=<yd>:<bearing>` (a point source that far off
the selected creature, the run's facing turned by the bearing; the blockers stay round the creature); `role=ranged`,
`role=melee`, `role=rangedheal` (healer and ranged) on any shape (not `last=`). Host tests: `tests/hide_test.cpp`
(ordered regions, the chain and WatchZones rules, and the Veering Gale bench: the Keeper's hall with its six pillars
and four gale sources, 120 runs of 2 to 4 gales 3 s apart, five bots each running the brain's loop: every bot hidden at
every gale in turn, against 54% before BM-U), `tests/role_rules_test.cpp`, `tests/drill_parse_test.cpp`.

### T1 world bosses additions (BM-W)

Three pieces for the T1 world bosses build (HANDOFF §3.11, decisions §7 #3, #10 and #22); off or unused by default
elsewhere, so no other encounter changes.

| Option | Where | What |
| --- | --- | --- |
| `ReferenceHealth.EntryKeys` | conf | the content key by owner entry; summons fall back to the summoner (F8) |
| `Eligibility::excludeAuras` | any kind | a bearer of any listed aura is not eligible (F19) |
| donut step 7 (ratio 0.20) | markers | a donut from 0.20 to 0.25 draws its hole (+94 / +95 of each color block; F29) |

```cpp
// Lord Kazzak's Brand of the Legion: the Stack skips the bearers of three other jobs.
BossMechanics::Eligibility brand;
brand.excludeAuras = { SPELL_TWISTED_REFLECTION, SPELL_MARK_OF_KAZZAK, SPELL_LEGIONS_SCAR };
Mechanic::Stack(me, Anchor(bearer), 8.f, 5000ms).Eligible(brand).Tag(KZ6);
// Azuregos's Arcane Implosion: safe within 10 yd, hit to 50 (ratio 0.20): drawn with its 10 yd hole.
Mechanic::Donut(me, Anchor(me), 10.f, 50.f, 3000ms).Color(Color::Purple).Tag(AZ4);
```

- **Entry keys** (`RefHealth::ParseEntryKeys`, `ResolveContentKey`): the open world and its continents are normal and
  unpinned, so a level 63 raid boss read normal row 60 (3,670), 11% under the level 60 raid reference (60h, 4,120).
  `DefaultContentKey` walks the owner, its `TempSummon` summoner and on up (creatures only; a player summoner ends
  the chain) and the first keyed entry gives the key; the inputs' empowered level passes through unless the key
  names its own (`e<N>`). A `.mech test` owner and the drill stand-in are not keyed (they read row 60 as before).
- **Exclusion list** (`Judge::ExcludedByAura`, `Registry::IsEligible`): checked after the stack band, at any stack
  count; pets follow their owner; an empty list asks nothing. The bots read the same `IsEligible`.
- **The 0.20 donut step** (`Ids::kDonutSmallStep`, `Ids::DonutRatio`): donut step 7 of `MarkerShape::Donut` /
  `DonutOutline` after the seven ladder steps, so every earlier id and step keeps its value. Ratios round down as
  before: 0.20 to 0.25 draw the 0.20 hole; below 0.20 two donuts (since 2026-12-29). The 18 displays are 91094 / 91095,
  91194 / 91195, ... 91894 / 91895 (fill / outline, colors red to black), made by
  `apps/dbc-tools/patch_bossmechanics_markers.py` (`donut_small`, `donut_small_outline`) into patch-M; until that
  patch and its server rows are deployed the client draws nothing for them.

**`.mech` keys**: `exclude=<spell>[:<spell>...]` (up to 8) on any shape adds the exclusion list (with `role=` and
`aura=`). Host tests: `tests/ref_health_test.cpp` (entry keys), `tests/judge_test.cpp` (the exclusion rule),
`tests/math_test.cpp` (the 0.20 step: a 10 / 50 donut draws its hole, the 18 ids), `tests/drill_parse_test.cpp`.

### T1 world bosses additions (BM-W2)

- **Open-world scope (HANDOFF §3.5 rule 27)** (`Judge::FindScopeSource`, `Judge::InScopeSet`,
  `Registry::ResolveScope`): on a non-instanceable map an owner whose encounter has a non-empty scope set limits its
  mechanics' candidates, eligibility and hits to the scope players and their raids, as the training dummy does. The
  world-boss frame (`OpenWorldBossAI::FeedFight`) feeds the threat list every second, so gatherers, passers-by and
  random bots within `OpenWorld.CandidateRadius` are never picked or hit. A summoned owner (a stalker, an add) with no
  scope of its own reads its `TempSummon` summoner's, and on up (at most `Judge::kMaxScopeChain` = 4 links). An empty
  set before the first feed, or no scope anywhere, reaches everyone in reach, as before. F-1b (R-1 FW m4): once the
  set has held a player this encounter (`Encounter::scopeFed`), an empty set again (the wipe tail, the second before
  a leash evade, only offline references) reaches nobody. Instance encounters (dungeons, raids) are unchanged; the
  test owner and the training dummy are unchanged on every map.
- **Descriptor drills** (§3.9 rows 5 and 7's adds): presets `taunt-swap-1` (the tanks trade at one stack: Brittle,
  Voidbound) and `world-bosses-adds` (Drill Adds first, a Drill Caster second for the damage dealers and the assist
  tank, as live Kazzak lists the infernal); program drills
  `world-bosses-swaps` and `world-bosses-adds` (not listed, not in the loops; judged by the descriptor counters, so
  sweep them alone).
- **`.mech` key** `oneclaim=1` on a soak: `OneClaimPerBot()` (a bot claims at most one live soak of the tag; Kazzak's
  two Brands). `crawl` always sets it.
- **`KeepOutIneligible()`** (F-1b, W2 request 4; `.mech` key `keepout=1` on a soak): a candidate of the Soak (alive,
  in scope and reach) who is not eligible (its `excludeAuras` or roles) gets the keep-out hazard and an Avoider task,
  as a non-claimer does: a Twisted Reflection bearer, a Mark carrier or another Brand's bearer stands clear of a Brand
  share. The Soak's own anchor never does; decoys never. Without it an ineligible player gets no task from a Soak.
  `world-bosses-shapes` Brands now match live: `need=3` others, eligible Marked 0 only, `oneclaim=1 keepout=1`.

Host tests: `tests/judge_test.cpp` (`TestScopeSource`: the world boss, the summoned stalker, the dungeon, the test
owner, membership, the emptied scope), `tests/view_rules_test.cpp` (`KeepsOutIneligible`),
`tests/drill_parse_test.cpp` (`oneclaim=`, `keepout=`), `tests/drill_plan_test.cpp` and
`tests/descriptor_test.cpp` (every preset and program drill parses).

### Zul'Gurub additions (BM-Z1)

The framework pieces of the Zul'Gurub raid build (core plan `.agents/plans/zul-gurub-build/`, HANDOFF §3.2.4; gaps
F8, F15, F16, F21, F23, F40, F49, decision §7 #3 A and #5 C). Each is opt-in, so no other encounter changes. Host
tests: `tests/zg_bmz1_test.cpp`, `tests/ref_health_test.cpp` (`TestMapTiers`).

| Piece | Where | What |
| --- | --- | --- |
| `ReferenceHealth.MapTiers` | conf | a map's content key per difficulty: normal and heroic 309 read 60h (F8) |
| `Mechanic::Quiet` (`NoAttack`, `AllowMove`, `Count`) | a kind | no casting in a window; the Gaze (F15, F16) |
| `Mechanic::ZoneSet`, `ZoneSetAdd` | a Zone | many lasting circles, one bot query, a ring budget (§7 #3 A) |
| `Mechanic::TauntSwapNow` | descriptor | a taunt swap on a script event: form change, drink, a watched tank (F49) |
| `KillTogetherWith`, `Mechanic::AddKillTogether` | descriptor | the three-way kill together, held at a floor (F23) |
| `KeepBuffEntry` | descriptor | the pledge: keep a buff, cancel it at a count (F40) |
| `PassTrigger::HolderWhen`, `CatcherWhen`, `Condition::BelowPct` | descriptor | the Jin'do carrier's triggers (F21) |
| `src/ZulGurubDrillTags.h` | drills | the ledger tags the drills and the live fights share |

```cpp
// Jeklik's Deafening Shriek (JK2): nobody may be casting when the 2.5 s scream lands.
Mechanic::Quiet(me, GuidSet(), 0ms, 2500ms).Tag(Drill::kZgTagShriek)
    .OnResolve([this](ResolveResult const& r) { for (ObjectGuid g : r.hits) SilenceIfCasting(g); });
// Mandokir's Threatening Gaze (MK5): 1 per 10 watched for 6 s after the 2 s cast and 1 s grace; moving is safe.
Mechanic::Quiet(me, watched, 6000ms, 3000ms).NoAttack().AllowMove().Tag(Drill::kZgTagGaze);
if (watchedTank)
    Mechanic::TauntSwapNow(me);                     // the other tank takes him (an entry with swapAtStacks 0)
// Jeklik's Liquid Fire (JK5): one set at the pull, a patch per bomb.
MechanicHandle fire = Mechanic::ZoneSet(me, ZoneSets::Spec().Tick(1000ms)).Damage(20.f).School(SPELL_SCHOOL_FIRE)
    .Color(Color::Orange).Tag(Drill::kZgTagLiquidFire);
Mechanic::ZoneSetAdd(me, fire, landing, 6.f, 2000ms, heroicHardMode ? 0s : 45s);    // 0s: never burns out
// Thekal's Blood Oath (TK1): level the three, hold each at 5% until all are there.
Mechanic::EditDescriptor(me, [&](Descriptor& d)
{
    Mechanic::AddKillTogether(d, KillTogetherSpec{ { thekal, lorkhan, zath }, 1, Who::Dps, 10.f, 5.f });
});
// Hakkar's pledge (HK5): keep the Favor until Blood Frenzy reaches the difficulty's count.
d.keepBuffs.push_back(KeepBuffEntry(SPELL_HAKKARS_FAVOR).CancelAtOwnerStacks(SPELL_BLOOD_FRENZY, frenzyCap));
// Jin'do's Delusions (JD1): the hexed tank first, else when the burn is too high.
d.passes.push_back(PassEntry::WithItem(SPELL_DELUSIONS, ITEM_DELUSIONS, 30.f)
    .Prefer(Condition::HasAura(SPELL_HEX))
    .When(PassTrigger::CatcherWhen(Condition::HasAura(SPELL_HEX)).Urgent())
    .When(PassTrigger::HolderWhen(Condition::BelowPct(50.f))));
```

- **Tier pins** (`RefHealth::ParseMapTiers`, `ResolveContentKey`): `<mapId>[h]:<level>[h|e<N>]`, one per map and
  difficulty; the empowered level passes through unless the pin names one. The order is EntryKeys, MapTiers,
  MapLevels, the owner's level. The world-boss entry keys and the dungeon pins are unchanged.
- **Quiet** (`Kind::Quiet`, `MechanicQuiet.h`, `Registry::StepQuiet`): the window is `[now + warn, now + warn +
  window]`; the listed players are `players`, else `Count(n)` random eligible ones, else every eligible candidate when
  it opens. Bots (`boss quiet` multiplier and `BotRaid::AfterTick`): no spell or item use with a cast time or channel
  that would still run at the window's start less `SafetyMarginMs`, none inside it, and a cast running into it is
  broken (the waker's AfterTick, then 500 ms of no cast-time spells). `NoAttack`: inside the window (with the margin)
  every spell (instants and heals too), item, swing, wand shot, taunt, kick, purge, dispel and pass throw is refused
  and the swing stops; movement actions are refused too unless `AllowMove`. The brain's own move, hold and face always
  run (a Quiet does not freeze: register a HoldStill beside it for that). Released bots are the stock AI's. The server
  posts `Acted` (ledger key `Quiet/<tag>`) for a listed player casting a non-melee spell (NoAttack: or swinging, or
  shooting) at any tick of the window, once per player, and fires `onResolve` at its end with `hits` = who acted.
  Instants cast inside the window are not seen by that poll: a script that must punish them hooks its own spells.
- **ZoneSet** (`MechanicZoneSet.h`, `Registry::StepZoneSet`): a Zone whose shape is a zero circle at its registration
  point (readers that do not know sets see nothing: a Hide's WatchZones, a pass's FewestZones, the telegraph); the
  registry knows it (`Contains`, `ContainsPoint`: a live circle; `HotWindows`: the circles not yet over; the set never
  expires by itself). Every `Spec::tick` (at least 100 ms) one resolve pass over the live circles, from a hidden caster
  at their center with a search radius over all of them (a player in two circles is hit once a tick); `onResolve`
  per pass. `ZoneSetAdd` returns a circle id (live from now + warn for `duration`, 0 = until removed); a circle under
  `ZoneSets::kMinRadiusYd` (0.5) is refused. Bots: the view expands a set into one Interval circle hazard per circle,
  the nearest `Bots.ZoneSetMaxCircles` (24) whose edge lies within the bot's reach over the horizon, all with the
  set's id and one perception roll. Rings: each circle draws one ring (the outline layer, the set's color, lifted like
  any marker, `SeenOnlyWith` honored) from its add to its end; the map's rings over every set stay within
  `Telegraph.ZoneSetMarkerBudget` (200), or the map's own in `ZoneSetMarkerBudget.Maps` ("309:300" by default, Zul'Gurub
  GAP-1; `ZoneSets::ParseBudgetMaps`, `BudgetFor`): drawing past it drops the oldest rings first
  (`ZoneSets::RingsToDrop`), and a circle that lost its ring keeps its hazard, its damage and the script's own spell
  look and is never drawn again. `ZoneSets::Spec::NoRings()` draws none. A set counts once against `MaxActivePerMap`.
  Jeklik caps her own fire (150 patches, 225 in the hard mode's low flight; the oldest goes out, ring and look with it)
  so that on 309 no burning circle ever loses its ring. The other 309 sets (Venoxis's clouds and holy ground, Mar'li's
  hard mode eggs, Gahz'ranka's puddles, the Edge's clouds) share the budget; they are small, their fights never overlap
  Jeklik's, and every ring goes at its encounter's end. Re-describing (`Registry::Describe`) keeps the unexpired
  `tauntSwapEvents` of the old descriptor (`TauntSwap::CarryEvents`, F-b).
- **Event taunt swap** (`TauntSwapEvent`, `TauntSwap::EventPending`, `Why::Event`): `TauntSwapNow` records the boss and
  its victim now on the owner's descriptor (bots see it on their next tick). While the boss still has that victim and
  the event has not run out (default 5 s), another tank of a `TauntSwapEntry` naming the boss taunts it whatever the
  stacks: one holding no swap boss first, then the lower guid; its taunt must be ready. Once another tank holds it the
  event is spent. An entry with `swapAtStacks` 0 swaps on events only and still keeps the other tank off.
- **Kill together** (`MechanicTogether.h`): `KillTogetherWith(entries, units, pct)` drops a candidate more than `pct`
  below the healthiest live partner (the candidate is never its own partner, so three Sons of one entry work by guid);
  `AddKillTogether` writes one such entry per unit and, with a floor, an Attacks hold per unit whose condition is
  `Together::FloorHeld`: held at or below the floor while every member is alive and found and one is still above it.
  An Attacks hold binds every bot, tanks included, for the few seconds the slowest member needs. Zul'Gurub BR-TK: a
  kill-together pick engages the focus even when it is the owner (Thekal's turn used to fall to the stock pickers); a
  partner out of the bot's sight is set aside for the pick but still levels the bars; two opt-in spec fields,
  `evenPct` (`TargetEntry::Even`: the healthier first once two are that far apart, before the current-target tie) and
  `levelHoldPct` (an ignore for the `who` bots on a member more than that below the healthiest other,
  `Together::LevelHeld`), keep the bars close. Both default to 0 (off). Zul'Gurub BR-F: the owner engagement, the
  unseen keep and the set-aside leveling apply to kill-together GROUPS only (`TargetEntry::Group`: `KillTogetherWith`,
  `AddKillTogether`); a pairwise `.KillTogether(partner, pct)` ranks and engages exactly as before, and `Even`
  compares a member with its own group only. A rule that must outrank a group member (Lor'Khan's shield first) is
  written by guid: a guid entry beats any entry one, and among guid entries the higher priority wins.
- **The pledge** (`KeepBuffEntry`, `Desc::KeepBuffCancels`, `BotRaid::AfterTick`): a bot carrying the buff cancels it
  (`AURA_REMOVE_BY_CANCEL`) once its own stacks reach `CancelAtStacks`, the owner's stacks of the counted aura reach
  `CancelAtOwnerStacks`, or `CancelWhen` holds on it. Bots never take the buff by this entry.
- **Pass triggers** (`PassTrigger::HolderWhen`, `CatcherWhen`; `Pass::Throwable`): HolderWhen fires while its condition
  holds on the holder; CatcherWhen while it holds on a catcher the holder can throw to now. Pair CatcherWhen with
  `Prefer` of the same condition so the throw goes there. `Condition::BelowPct(pct)`: the unit's own health.

**`.mech` keys**: `quiet <window s> <ms> [count=<n>] [noattack=1] [allowmove=1]` (the scope members, or n random
eligible ones); `zoneset <r> <ms> [count=<n>] [spacing=<yd>] [ring=<yd>] [tick=<ms>] [life=<ms>]` (one set of n circles
on a grid round the anchor, or evenly on a ring; `tele=0` draws no rings). **Check**: `.mech desc` prints the keep-buff
entries, the pending taunt swap events, the kill-together partners and the new conditions and triggers; `.mech bots`
prints a `zg quiet` line (windows, casts and attacks and moves blocked, casts broken, swings stopped, pledge buffs
cancelled) and the taunt swap line counts events. **Limits**: a ZoneSet's rings are not listed by `.mech markers`;
pets keep attacking in a NoAttack window (the judge counts the player's own actions); a ring dropped by the budget never
returns, even when older circles end.

### Zul'Gurub additions (BM-Z2)

The bot behaviors of Arlokk's fight (core plan `.agents/plans/zul-gurub-build/`, HANDOFF §3.2.4; gap F18, decision §7
#8 A; spec AR2, AR6, AR10). Each is opt-in. Host tests: `tests/zg_bmz2_test.cpp`.

| Piece | Where | What |
| --- | --- | --- |
| `Mechanic::Search` (`Searches::Spec`) | a kind | the honest search sweep: points, routes, a find within 8 yd (AR2) |
| `Searches::GridPoints`, `CoverSpacing` | pure | search points that leave no floor spot unfound |
| `Mechanic::Screen` (`Screens::Spec`) | a kind | bots ring a moving unit (the Mark) at 4 yd (AR6) |
| `DropSpotRule::AimOff(pad)` | drop rule | the Mark turns the lanes it carries off the raid (AR10) |
| `Mechanic::LockAim` | API | a lane aimed at a unit stops following it (the lock 2 s before the strike) |

```cpp
// The hunt (AR2): she hides; the searchers (everyone eligible: not the Mark) sweep the plaza for 15 s.
std::vector<Geo::Vec3> const plaza{ /* the plaza's outline, NAVMESH-REPORT 5 */ };
Searches::Spec hunt;
for (Geo::Vec3 const& p : Searches::GridPoints(plaza, Searches::CoverSpacing()))
    hunt.Point(p);                                        // drop the ones the floor does not hold; snap z
hunt.HideUnit(me->GetGUID().GetRawValue());
for (ObjectGuid const& clone : _clones)                   // heroic: found the same way
    hunt.HideUnit(clone.GetRawValue());
hunt.OnFound([this](uint64 hidden, uint32 /*index*/, uint64 finder) { _found.emplace_back(hidden, finder); });
_hunt = Mechanic::Search(me, hunt, 15000ms).Eligible(notMarked).Tag(AR2);
// In UpdateAI: reveal what _found lists, register the strike's Soak / RunOut / Line. Mechanic::Cancel(me, _hunt)
// stops the sweep (the bots go to the strike); without it the bots keep sweeping for the clones.
// The pack (AR6): the bots without a boss job ring the Mark at 4 yd while she is a troll.
_screen = Mechanic::Screen(me, mark, Screens::Spec().Radius(4.f).Slots(screeners), 30000ms).Eligible(dpsOnly);
// Shadow Pounce (AR10, heroic): a lane from each found clone through the Mark; the Mark's bot aims them off the raid.
MechanicHandle lane = Mechanic::Zone(me, ZoneSpec{ Anchor(clone), Shape::Line(95.f, 6.f), Anchor(mark) }, strikeIn)
    .Damage(100.f).Eligible(notMarked).DropSpot(DropSpotRule().AimOff().Within(plazaBounds));
// 2 s before the strike: the lanes stop following the Mark.
Mechanic::LockAim(me, lane);
```

- **Search** (`Kind::Search`, `MechanicSearch.h`, `Registry::StepSearch`): the window is `[now + warn, + window]`. Every
  `Spec::check` (250 ms): each candidate's walk since the last check searches the points within `sweptYd` (2) of it
  (`Searches::Sweep`, a runner passing through counts) and finds a hidden unit (read live) or point within `findYd`
  (8; `FinderOf`, nearest walk first); the roster (`Spec::searchers`, else the eligible candidates; `ExceptScreens()`:
  less the owner's live Screen holders) walks routes. `Searches::Plan` splits the unsearched points into one route per
  searcher, greedy on the earliest finish (a searcher keeps its current point), again when the roster changes, a
  searcher ran dry while another has two or more left, or one stalled (3 s without coming 1 yd closer: its points go
  to the others; it plans 30 s late; the stall holds until it moves 1 yd from where it stalled, F-b), at most every
  500 ms. A find calls `Spec::onFound` once (keep it short: set a
  flag; `Cancel` from it is safe); the search ends when everything is found or the window ends: `onResolve` (`hits`
  = the finders), one group `NotFound` (ledger key `Search/<tag>`) per thing still hidden, one INFO line.
- **Cover** (`GridPoints`, `CoverSpacing`): a square grid of spacing s leaves every spot within s / sqrt(2) of a point,
  and a searcher sweeping a point passes within sweptYd of it, so every spot is found when s / sqrt(2) + sweptYd <=
  findYd; `CoverSpacing` (7.8 yd at 8 / 2) keeps 8% under that for the outline's moved points (`EdgePoint`,
  `CornerPoint`). Arlokk's plaza: about 70 points; the worst floor spot 5.5 yd from a point (bound 6).
- **Bots** (`SearchKind` in the view): a searcher gets a region of `sweptYd` round its route's next point
  (`Searches::GoalOf`: the route and the searched points, never the hidden thing) and a Member task over the window;
  standing on it, the next one (the view rebuilds every 200 ms while not Idle); with its route done it holds its last
  point ("bots stay spread on their search points": right for Scatter the Herd, wrong for Ravage). Host model
  (`TestHuntModel`, 400 hunts each, the plaza, a hidden spot at least 25 yd from the Mark, bots moving 1 s after the
  vanish and pausing 350 ms per point): 19 searchers find her after 3.5 s median, 6.0 s p95; 9 searchers 4.5 s /
  11.3 s; 19 with 3 who never move 3.75 s / 6.25 s; never later than 15 s.
- **Screen** (`Kind::Screen`, `MechanicScreen.h`, `Registry::StepScreen`): the anchor is the Mark (a unit). Every
  500 ms the roster (`Spec::players`, else the eligible candidates, never the Mark, never a holder of the owner's
  other live Screens: `Screens::DropHeld`, F-b, so two Marks take disjoint rings) is read; at the open, when a holder
  leaves it, or when the slot count it wants changes, `Screens::Assign` gives the `slots` (0: one each up to the
  ring's capacity, 2 yd apart: 12 at 4 yd) nearest players a slot each, evenly round the ring in the order they stand
  (nobody crosses), the ring turned to them (or slot 0 at `Spec::Bearing`). Bots (`ScreenKind`): a region of `slotYd`
  (1.5) round the slot's point, on the Mark's planned spot (a bot Mark) or its live and drift poses (the brain tracks
  a moving anchor), and a Member task. Ends at the window or when the Mark dies: `onResolve` (`hits` the holders,
  `count` the percent of checks a holder stood on its slot). No damage, no failure.
- **AimOff** (`DropSpotRule::AimOff(pad)`, `MechanicAimOff.h`, `Solver::Detail::AimOffScore`): on a shape a player
  carries, the carrier's drop solve scores every lane it carries aimed at it (a Line whose `to` is the bot): each
  counted ally within `pad` (3 yd) beyond the hard rule's margin costs 10 + 5 a yard; it offers spots on rays from
  each lane's source turned off the group's centroid (0, 25, 50, 90 degrees, 6 / 10 / 15 yd and its own distance).
  The lanes then cross empty floor and the raid (whose bots dodge the lanes as posed at the Mark's planned spot)
  stands in the wedges. `.mech test ... to=member drop=aim` carries one.
- **LockAim** (`Registry::LockAimAt`): the lane's `to` becomes a point where the unit stands; the carrier stops
  carrying it and every eligible bot dodges it as a fixed lane; the marker stops following.

**`.mech` keys**: `search <window s> <ms> [find=8] [swept=2] [w=50] [l=55] [spacing=<yd>] [hide=<a>:<l>]
[hide2=<a>:<l>] [hide3=<a>:<l>]` (a room w by l centered on the anchor, l along your facing, its cover grid on the
ground, the hidden points a yd ahead and l yd left of the anchor: default the far left corner 4 yd in; the scope
members search; `role=`, `exclude=` narrow them); `screen <window s> <ms> [r=4] [slots=<n>] [slot=1.5]` with
`anchor=member` (or target, me): the eligible members ring that unit; `drop=aim` on a carried shape. `.mech list`
prints a search's progress and a screen's ring. **Limits**: a search point inside a pillar is the script's to drop
(its searcher stalls and the point goes round, unsearched); a human searcher is planned like a bot until it stalls;
the screen's holders are picked again only when one leaves (not when the Mark walks away from them); AimOff counts
the lanes' allies at their planned spots, so it moves the Mark once per drop solve (the allies then dodge).

### Zul'Gurub additions (BM-Z3)

Hakkar's pool ledger (core plan `.agents/plans/zul-gurub-build/`, HANDOFF §3.2.4, §7 #22 A; gap F20, ruling 162; spec
HK1-HK4, HK10-HK12, HK18). Opt-in: one new kind, `Kind::Pools`. Pure rules `src/MechanicPools.h`, glue
`src/MechanicPools.cpp`, bots `PoolsKind` in `src/MechanicBotView.cpp`. Host tests: `tests/zg_bmz3_test.cpp`.

| Piece | Where | What |
| --- | --- | --- |
| `Mechanic::PoolLedger` (`Pools::Spec`) | a kind | every pool and its state (poisoned, spoiled, grown) in one |
| `PoolAdd`, `PoolRemove`, `PoolSpoil`, `PoolGrow`, `PoolForCorrupted` | API | the script publishes the pools |
| `PoolsDrink` (`Pools::DrinkSpec`) | API | a drink: the Soak window before it, the drink itself (HK1) |
| `PoolsRead`, `PoolAt` | API | the ledger; the pool at a point (the Son drinking, Venom, a hidden Mark) |
| `PoolKillSpots` (`Pools::KillSpotRule`) | API | kill spots on clean floor first (HK2, §7 #22 A) |
| `PoolKillSpot` (`Pools::KillSpotHold`) | API | the off tank's park, the bots' hold off the spot, the ledger's watch |
| `PoolLaneAims` (`Pools::LaneAimRule`), `Pools::Crossed` | API, pure | the dives' aims; the pools a lane boils (HK10) |

```cpp
// At the pull: one ledger. Heroic: a carrier of Corrupted Blood spoils a pool it touches and keeps out of them all.
Pools::Deck deck = Pools::Deck().Outline({ /* the deck, NAVMESH-REPORT 10 */ }).Hole({ /* the interior block */ });
_pools = Mechanic::PoolLedger(me, Pools::Spec().CorruptAura(SPELL_CORRUPTED_BLOOD, heroic)
    .HolderAura(hardMode ? SPELL_MARK_OF_BETHEKK : 0).OnDeck(deck)
    .OnSpoiled([this](uint32 pool, uint64 by) { _spoiled.emplace_back(pool, by); }))
    .Color(Color::Purple).Tag(HK3);
// Each cycle: the drink at 60 s (Venom with Hethiss: a shorter lead; the Serpent's Blood: out 1.5 s before, grow 2).
Mechanic::PoolsDrink(me, _pools, Pools::DrinkSpec().In(60s).Lead(venom ? 4s : 8s).OutBy(hethiss ? 1500ms : 0ms)
    .Grow(hethiss ? 2.f : 0.f));
// Sons at 25 s: one kill spot each, clean floor first; the bot off tank parks each Son there before it dies.
std::vector<Position> spots = Mechanic::PoolKillSpots(me, _pools, me->GetPosition(), Pools::KillSpotRule().Count(n));
for (std::size_t i = 0; i < sons.size() && i < spots.size(); ++i)
    Mechanic::PoolKillSpot(me, _pools, sons[i], spots[i], Pools::KillSpotHold().Floor(40.f).Life(30s));
// A Son dies: its pool, live at once.
Mechanic::PoolAdd(me, _pools, son->GetPosition(), 8.f, 0ms, son);
// Hir'eek's dives (HK10): two lanes aimed by the ledger; the targets stand on the aims, the lanes lock, burn, boil.
for (Pools::LaneAim const& a : Mechanic::PoolLaneAims(me, _pools, me->GetPosition(), Pools::LaneAimRule()))
    ...;    // Mechanic::Spot(target -> a.aim), the Line at the target, LockAim; at the burn: PoolRemove(Crossed(...))
```

- **Pools** (`Pools::Pool`): a circle (8 yd; the spiders' 4 yd), live from `now + warn`, poisoned or spoiled, grown
  (`Spec::MaxRadius`, 16 yd: LESSONS Z59), flagged for the corrupted. The ledger deals no damage and casts nothing: the
  script's pool spell does (a 1 s tick reading `PoolAt` or a pool's `occupants`, refreshed every check). Markers: a
  ring in the ledger's color per poisoned pool, a disc in `Spec::spoiledColor` (black) per spoiled one, redrawn when it
  grows or spoils, at most `Spec::maxMarkers` (128); the script's own disc creatures carry the look (VISUALS).
- **Drinks** (`Pools::DrinkSpec`, `Pools::Drink`): the Soak window `[at - lead, at - outBy]` (8 s and 0 by default),
  the drink `[at, at + duration]` (8 s; the tenth: `Duration(Pools::kForever)`), `holdersOut` (the Marks step out for
  the drink, HK18; `HoldersStay()` when Hethiss is not drunk), `growYd` (HK12: a poisoned pool with a player in it
  during the drink grows once). The registry bumps its revision at every phase change, so the bots see the window
  open and close at once.
- **The judge** (every `Spec::check`, 250 ms; `Pools::Judge`): a player in a pool where they must not be posts a `Hit`
  once per entry: in a spoiled pool any time; in a poisoned one outside the window (a soaker), during the drink (a
  holder, with holdersOut), any time (an ineligible player, a heroic carrier); `Spec::grace` (1.5 s) on both sides of
  the window and of the holders' drink. At the window's close every eligible player who stood in no poisoned pool
  during it posts a `MissedStack` (ledger key `Pools/<tag>`), one INFO line, and `onResolve` fires: `hits` = who
  soaked, `cleared` = who missed, `pass` = the drink id, `count` = soaked. Heroic (`CorruptAura(spell, true)`): a
  carrier inside a poisoned pool spoils it for good (`Spec::onSpoiled`, then the markers); normal (`false`): the
  carriers soak too, in their own pool.
- **Assignments** (`Pools::Assign`, every check; same answer for every bot): holders always, every eligible player
  while a window is open. A kept assignment stays while its pool is poisoned, live and has room; the rest by distance
  to each pool's edge, `Capacity` per pool (`Spec::perPlayerSqYd` 10 sq yd 1.5 yd inside the edge: 13 in an 8 yd
  pool, NAVMESH "a pool holds 20 at 10 sq yd"), past every capacity the nearest anyway. Normal HK4: the carriers take
  the pools the script flagged (`PoolForCorrupted`), else the poisoned pool farthest from the owner, and nobody else
  does (unless it is the only one). A poisoned pool whose middle a spoiled one covers is no soak.
- **Bots** (`Pools::PlanFor`, `PoolsKind`): each pool near the bot (the nearest `Spec::botPools`, 24, whose edge is in
  its reach) is an Interval hazard from its landing, forever, rebuilt before every solve (synthetic). In the window a
  soaker's poisoned pools are free floor (it is poisoned anyway) and its assigned pool is a hard region with a Member
  task to the close; at the close the pools are hazards again and the bot walks out. A holder's own pool is its region
  until the next drink it steps out for. A heroic carrier and an ineligible player keep out of every pool. Spoiled
  pools are hazards for everyone, always.
- **Kill spots** (`Pools::KillSpots`, §7 #22 A): candidates every 2 yd on the deck (`Spec::deck`; none: a square
  round the focus), 3 yd off its edges and holes, 8 yd off `avoid` points (the stair heads), outside every pool by the
  Son's margin (2 yd: a Son in a pool heals), `apartYd` (pool + margin: each Son dies outside the pools of the ones
  before it) from the wave's other spots. Cost: the new pool's share over old pools x 10, off the deck x 2, 0.2 a yard
  outside the band (`nearYd` 14 to `farYd` 30 round the focus). Clean floor first; overhang (which saves floor) next;
  overlap last; with no spot left the margin is dropped (`relaxed`). Host model on Hakkar's deck [navmesh estimate]:
  two Sons a wave put 12 of the first 20 pools on clean floor (13 of 30 at three a wave). Cost (F-b, R-FW m6): the
  deck tests run once per cell per call, a cell's disc samples are tested against the deck once, and cells run in
  order of their band cost (a lower bound), stopping once none can win: the same spots as the plain scan (pinned by
  `TestKillSpotsSame`), 2-6 ms a 3-Son wave at -O2 on the real deck (30-65 ms before).
- **`PoolKillSpot`**: the Venoxis and Thekal park pattern (a Circle of `radiusYd` at the spot, `Park(unit)`,
  `NoTelegraph`, tanks only, `Within(bounds)`), an Attacks hold on the unit while it is at or below `floorPct` and off
  the spot (a Custom condition reading the unit, expiring with `life`), and the ledger's watch: when the unit dies,
  more than `radiusYd` + 2 yd off the spot is a group `OffSpot`, on it but inside a pool a group `Hit`; the park is
  cancelled. The holds stay in the descriptor (one per Son, inert once it is dead).
- **Lane aims** (`Pools::AimLanes`, HK10): bearings every 5 degrees from the origin, `minSepDeg` (30) from each other
  and their reverses. While the deck's clean share is at or above `boilBelowClean` (0.6) a lane crosses as few pools
  as it can; below it each lane takes the most floor back for its stacks (reclaimed sq yd + `spoiledBonusSqYd` 120 a
  black pool - `stackCostSqYd` 60 a Fumes stack; a black pool is 3 stacks, a poisoned one 1), within `maxStacks` (4)
  over the lanes (each lane still to aim keeps the cheapest bearing's stacks) and keeping `keepGood` (3) poisoned
  pools; over every budget the cheapest bearing. `avoid` players cost 100 each. The aim point: `aimYd` (15) out, else
  the nearest distance on the deck and out of every pool. `Pools::Crossed` (any touch counts) and `FumesStacks` give
  what the burn boils and costs.

**`.mech` keys**: `pools <r> <ms> [count=6] [spacing=<yd>] [ring=<yd>] [spoiled=<k>] [holder=<aura>]
[corrupt=<aura>] [spoils=1] [drinks=1] [apart=30000] [lead=8000] [out=0] [drink=8000] [grow=<yd>] [stay=1]
[life=<ms>]` (a ledger of n pools of r round the anchor on the ground, the first k black, and its drinks, the first
after <ms>; the scope members soak; life= ends the ledger, G2; G2 row 5); `killspot <r> <ms> [floor=40] [life=30000]
[auto=1] [near=14] [far=30] [add=<entry>]` with a creature selected (its kill spot at the anchor point, `shift=` and
`at=` move it, `auto=1` the ledger's clean spot; `add=` every live add of that entry on the owner's encounter instead,
each on its own spot, G2; the owner's newest ledger judges, one is made when there is none; G2 row 6); `pledge <n>
<ms> [buff=205021] [count=205008] [step=2000] [max=<k>]` (BM-Z1's keep-buff entry: the members' buff cancelled at n
owner stacks, the owner gaining one every step; early and late drops are `Acted` and `Hit` under `tag=`; its handle is
an empty Spot; G2 row 15).
`.mech list` prints the ledger (pools by state, the phase, the assignments, the last drink's verdict, the kill spots).
**Limits**: the ledger never moves a pool (a Son's pool lands where it dies); the bots' kill spot is the tank's park,
which holds the tank's current victim only (a second Son waits off its spot under the hold); `occupants` count
players only (the script tests a Son with `PoolAt`); a heroic carrier that loses the aura becomes a soaker at the next
check (the assignment runs again); the deck is the script's polygon, the bots still walk the navmesh.

### Stormwind Stockade additions (BM-S)

Two opt-in pieces for the Stormwind Stockade build (core plan `.agents/plans/stormwind-stockade-build/`, HANDOFF
§3.11, §7 #19 A, #22 A, #23 A, ruling 39; gaps F33, F51). Off by default, so no other encounter changes: a Spread
without `RadiusPerStack` keeps one radius, and an empty protect list leaves the tank's re-facing walk exactly as M3
built it. Pure rules `src/MechanicSpreadRange.h` and `src/MechanicViewRules.h` (`FrontalProtectedWeight`,
`ScoreFrontal`, `RefaceWanted`, `RefaceOrder`); host tests `tests/stockade_bms_test.cpp`.

| Piece | Where | What |
| --- | --- | --- |
| `MechanicRef::RadiusPerStack(aura, perStackYd, maxYd = 0)` | Spread | each player's radius from its stacks (F33) |
| `Mechanic::SpreadRadius(owner, h, player)` | API | that player's radius now (0: no such live Spread) |
| `Mechanic::SpreadPairRange(owner, h, a, b)` | API | the range of a jump between two players: the larger radius |
| `Mechanic::SpreadReaches(owner, h, a, b)` | API | does a jump between them reach now (2D, the height tolerance) |
| `SpreadRange::RadiusFor`, `PairRange`, `Reaches` | pure | the same rule on plain numbers (a script's own math) |
| `FrontalProtectEntry(entry, weight, when)`, `ForUnit(guid, ...)` | `frontalProtects` | units the tank spares (F51) |

```cpp
// Hamhock, heroic (§7 #19 A, #22 A): Static widens each player's jump circle by 1.2 yd a stack, persistent in combat.
_static = Mechanic::Spread(me, 8.f, 2000ms).Persistent(kFightMs, 500ms).RadiusPerStack(SPELL_STATIC, 1.2f)
    .NoFillTimer().Color(Color::Purple).Tag(HH3);
// Chain Lightning's jump test in the script, the same rule the bots avoid (the larger of the two radii):
if (Mechanic::SpreadReaches(me, _static, struck, next))
    Jump(struck, next);

// Bazil, Lights Out (ruling 39): the bot tank turns the Flurry away from the lit lanterns as well as the group.
Mechanic::EditDescriptor(me, [](Descriptor& d)
{
    d.frontalProtects.emplace_back(NPC_GUARD_LANTERN, 1.f, Condition::LacksAura(SPELL_LANTERN_DARK));
});
```

- **Per-player Spread** (`ActiveMechanic::radiusByAura`, `Registry::SpreadRadiusOf`, `SpreadPairRange`): a player's
  radius is `radius + perStackYd x stacks` (`Unit::GetAuraCount`, any caster), at most `maxYd` when set, never below
  `SpreadRange::kMinRadiusYd` (0.5), read whenever it is judged, drawn or planned (no re-registration on a stack
  change). The pair rule (§7 #22 A): a jump between two players uses the larger of their radii, never the sum. Every
  reader uses it: the resolve (each carrier's pass searches the widest candidate circle, `SpreadRange::PassRadius`, and
  judges each player at the pair range, `ResolveContext::pairCarrierYd`), `ContainsPoint` / `Contains` (each carrier
  at the pair range with `who`; no `who`: the carrier's own radius), the telegraph (each carrier's ring and fill at its
  own radius; a ring whose radius moved is drawn anew) and the bots' view (each other carrier a hazard at the pair
  range; the bot's own side one carried circle per distinct pair range, `SpreadRange::GroupByPairRange`). Spread only
  (RunOut and Quiet refuse it with a WARN); combines with `Count`, `Targets`, `SelfTrigger` and `Persistent`. A
  non-carrier eligible player (a `Count(n)` Spread) still keeps out at the pair range with its own radius.
- **Frontal protect list** (`Descriptor::frontalProtects`, `BotRole::ProtectedUnits`, `FrontalScoreAt`,
  `TankRefacePlan`): the tank-facing walk (Bots, Tank facing) also scores the protected units its remembered front
  shapes hold at each ring point: live units of `entry` within the shapes' reach + margin + 2 yd of the source (or the
  one unit `guid`), whose `when` holds on the unit (`FactsOf`, so `LacksAura` / `HasAura` / `Custom` work), weighted
  (a unit listed twice counts its largest weight once; a weight that is not positive and finite counts nothing). The
  walk starts when the frontal holds a group member or any protected weight (`RefaceWanted`), every 500 ms between
  warnings as before. **Priority rule** (`RefaceOrder`): a group member is never put in the frontal to spare a unit.
  Ring points that hold no member and no protected unit come first, nearest first (M3's order); only when none of
  them passes the path checks, the member-free points that hold less weight than the tank's spot does now, least
  weight first, nearest first among equals. With the frontal holding a member now, any member-free point is a gain.
  So when every bearing holds some lantern, the tank spares the most weight it can and holds still when no point is
  better (the hard mode accepts losing some, ruling 39). The descriptor is the bot's active encounter's (the same view
  as the kill order); the list applies to every remembered frontal source of that encounter. Bots only: a human tank
  sees nothing new.

**Check**: `.mech desc` prints `frontal protect entry <n>: weight <w>` (or `unit <guid>`) per entry; `.mech` key
`perstack=<spell>:<yd>[:<max>]` on a spread; the program entry `describe frontal-protect` (the copies ignored and
protected, weight 1) is the drill stand-in (G1 row 8). **Limits**: the protected units are a soft score at the tank's
ring points only: a bot that is not the tank never moves for them, and no other mechanic avoids them; the walk keeps
M3's three path checks, so on a crowded ring it may stop at a point that spares less than the best. An any-of Stack
region (Lights Out, F53) is not built (§7 #23 A: the script assigns lanterns per player).

### Dire Maul additions (BM-D3)

Guard Mol'dar's bait and Guard Slip'kik's Yank (core plan `.agents/plans/dire-maul-build/`, HANDOFF section 3.11;
F56, F65; section 7 #20 A and #21 A). Each is opt-in. Host tests: `tests/clear_line_test.cpp`.

| Piece | Where | What |
| --- | --- | --- |
| `HideSpec::Geometric()` | Hide | judged by the blockers' plane shadow, not line of sight (no-collision pillars) |
| `Hide::FirstOnLane(src, to, blockers, halfWidth)` | pure | the first blocker a lane runs into (Charge into a pillar) |
| `DropSpotRule::ClearLine(pad)` | drop rule | the carrier's line from the source crosses no lasting hazard (the Yank) |
| `DropSpotRule::KeepFarthest(lead)` | drop rule | the carrier stays `lead` yd beyond the farthest other member |
| `ClearLine::FarthestPick(src, players, current, stick)` | pure | who the Yank hooks (stick 0), who carries the line |

```cpp
// Mol'dar GM2/GM3: the mark names a player; the bait puts the nearest standing pillar between them and him. Only the
// standing pillars, as points; no damage (the Charge lane is its own Zone).
HideSpec bait(me);
for (Pillar const& p : _pillars)
    if (p.standing)
        bait.Blocker(p.pos, kPillarRadius);
Mechanic::Hide(me, bait.Geometric().Range(60.f), markMs).Eligible(Eligibility{ .carriers = { marked } }).Tag(GM3);
// At the Charge: the lane to the marked player's spot, and the pillar it runs into (if any).
std::uint32_t const hit = Hide::FirstOnLane(ToVec(me), ToVec(markedSpot), standingPillars, 3.f);  // 6 yd lane
// Slip'kik GS5: the standing line, on whoever is farthest (re-picked every second with a 3 yd stick; on a change
// cancel and register again), no damage, nobody else eligible; the Yank itself picks with stick 0 at the mark.
uint64 carrier = ClearLine::FarthestPick(ToVec(me), players, _lineCarrier, ClearLine::kDefaultStickYd);
_line = Mechanic::Zone(me, ZoneSpec{ Anchor(me), Shape::Line(80.f, 2.f), Anchor(carrierGuid) }, untilNextYank)
    .NoTelegraph().Eligible(Eligibility{ .carriers = { carrierGuid } })
    .DropSpot(DropSpotRule().ClearLine().KeepFarthest().MaxRange(35.f).Within(hall));
```

- **Geometric** (`HideSpec::geometric`, `Registry::HideSees`): a player is hidden when the source's ray to them passes
  within a live blocker's radius of its center with the player beyond it (`Hide::InAnyShadow2d`; the blockers alive
  now, `Registry::HideLiveBlockers`: a game object while spawned, a point always). The placement (`PlaceHide`), the
  resolve (`StepHide`) and `ContainsPoint` read it; the "no collision model" warning is off. Line of sight is never
  blocked by it, so casters and healers keep sight past the pillars (section 7 #21 A). Everything else is the Hide kind
  as built: the eligible players in range are placed behind the blocker with the shortest walk, `behindYd` (3) past its
  far edge, and walk round the blockers. Host check: a marked player anywhere in Mol'dar's pit (the ring centered at
  (404.7, -3.2), radius 20, six pillars from bearing 30), Mol'dar up to 6 yd off his spot: 500 of 500 placed in a
  shadow behind the nearest pillar (the longest walk 20.6 yd), and the 6 yd lane to every spot runs into a pillar.
- **FirstOnLane**: the lane's center line comes within `blocker radius + halfWidth` of a blocker's center, the center
  lies ahead of the source and no farther than the target plus its radius, and the source does not stand in it; the
  nearest along the lane wins. A spot in a blocker's plane shadow always gives a hit (4,000 random checks).
- **ClearLine** (`Solver::Detail::ClearLineScore`, `MechanicClearLine.h`): for each lane the carrier carries aimed at
  it, the straight line from the lane's source to a candidate spot is sampled every 0.5 yd; each lasting hazard
  (a persistent zone or a mine, armed or arming; not an instant hit, a projectile, a front or another player's
  shape; still there at the landing; not one holding the source) its band reaches (half the lane's width + `pad` (1)
  + the hazard's margin) costs 60 + 10 a yard of depth (up to 4). Spots round the source at the carrier's distance
  and 3 yd farther, its bearing turned up to 180 degrees, are offered. The carrier solves once for the lane and again
  (at most every second) while its own line is crossed: a trap thrown across it. Host model (300 floors, 3-9 traps
  6-30 yd out, the carrier 22-30 yd out): every crossed line with a clear spot the straight walk reaches comes clear
  (normal 115 of 115; heroic with tripwires 84 of 84), none gets worse.
- **KeepFarthest** (`Solver::Detail::FarScore`): 3 a yard the carrier stands short of the farthest other group member
  (`Input::standing`) from the source plus `lead` (2); the candidates go out to that distance. It re-solves (at most
  every second) while short. Pair it with `MaxRange` and `Within` so the carrier does not leave the room or its range.
- **Who carries it**: the script's. While the rule's shape lives the carrier's role band does not count (as for every
  drop rule), so a standing line on a ranged bot leaves its band for the fight: `MaxRange` keeps it in casting range.

**`.mech` keys**: `hide ... geo=1` (Geometric); `drop=clear`, `drop=far` on a `line ... to=member` (ClearLine,
KeepFarthest at their defaults). **Limits**: the clear line reads the hazards in the carrier's view (its reach); the
farthest pick counts players only; FarthestPick is the script's to call (the registry does not re-aim a lane).

### Dire Maul additions (BM-D1)

Five opt-in pieces for the Dire Maul build (core plan `.agents/plans/dire-maul-build/`, HANDOFF §3.11; gaps F18,
F23, F44, F46, F58). Off by default, so no other encounter changes: the new condition kinds and `Who` values are new
enum values nobody else names, a Soak without `roleLater` claims in F7's order, and a Park without `ParkClear` leaves
`Solver::Park::avoid` empty and solves as before. Pure rules in `src/MechanicDescriptor.h`, `src/MechanicAssign.h`
and `src/MechanicSolver.h`; host tests `tests/dm_bmd1_test.cpp` (and the parse keys in `tests/drill_parse_test.cpp`).

| Piece | Where | What |
| --- | --- | --- |
| `Condition::NearPlayerLacking(aura, yd)` | any `when` | another live player without `aura` within `yd` of it (F44) |
| `Condition::OwnerStacksAtLeast(aura, n)` | any `when` | the encounter owner has `n`+ stacks of `aura` (F23) |
| `Who::Weapon`, `Who::Spell` | `Who` | damage dealers by damage kind: melee and hunters / the other ranged (F46) |
| `Ordering::roleLater` | Soak `Order` | a middle claim tier: after everyone else, before `roleLast` (F58) |
| `MechanicRef::ParkClear()` | after `Park` / `ParkTogether` | the parked stop also clears every lasting hazard (F18) |

```cpp
// Kalendris: dispel Pain only when no Pain-free player stands within 15 yd of the carrier.
d.dispels.emplace_back(SPELL_PAIN, 1, false, 0ms, Condition::Not(Condition::NearPlayerLacking(SPELL_PAIN, 15.f)));
// Lethtendris: Pimgib left alone until she has 4 Gorged, then killed first.
d.ignores.emplace_back(NPC_PIMGIB, Condition::Not(Condition::OwnerStacksAtLeast(SPELL_GORGED, 4)));
d.targets.emplace_back(NPC_PIMGIB, 2, Who::Dps, Condition::OwnerStacksAtLeast(SPELL_GORGED, 4));
// Kalendris heroic: weapon users on the Magister, casters on the Shade.
d.targets.emplace_back(NPC_MAGISTER, 2, Who::Weapon);
d.targets.emplace_back(NPC_SHADE, 2, Who::Spell);
// Kreeg's mug: fewest Drunk first, the DPS, then the tank, the healer last.
Ordering mug;
mug.auraSpell = SPELL_DRUNK;
mug.roleLater = Role::Tank;
mug.roleLast = Role::Healer;
Mechanic::Soak(me, mugSpot, 2.f, 1, 5000ms).Order(mug).OneClaimPerBot();
// Zevrim: the tank's lane; the bot tank holds him on it and out of every pool and old wall.
Mechanic::Line(me, altar, laneEnd, 3.f, 2000ms).Park(me).ParkClear();
```

- **NearPlayerLacking** (`UnitFacts::nearLacking`, `References::lacking`, `FactsOf`): per asked aura, the nearest
  other live player on the map without it, within the largest range asked for that aura, measured as `NearPlayer`
  measures (on the plane, within 6 yd of height). Pets and creatures never count; the unit itself never counts.
- **OwnerStacksAtLeast** (`Context::ownerStacks`, `References::ownerAuras`, `ContextOf`): `Unit::GetAuraCount` on
  the encounter owner, so it reads the owner's stacks whatever unit the entry judges (Pimgib's ignore and target
  entries read Lethtendris's Gorged). No owner: 0 stacks; `n = 0` always holds.
- **Who::Weapon / Who::Spell** (`BotFacts::hunter`, filled from the class in `BotFactsOf` and the range band read):
  damage dealers only, like `Melee` / `Ranged`; tanks and healers never fit either. `Ranged` still counts hunters.
- **roleLater** (`Assign::Claimant::later`, `SoakClaimers`): the claim passes run over three tiers (everyone else, the
  `roleLater` players, the `roleLast` ones), each with F7's inside, sticky and on-time steps, then the late bots in
  tier order. A player whose role matches both is `roleLast`. Within a tier the aura order ranks as before.
- **ParkClear** (`ActiveMechanic::parkClear`, `BotRole::FillPark`, `Solver::Detail::ParkStopOk`,
  `ParkCandidates`): the chosen Park zone's `avoid` gets the bot's own lasting hazards (hot now and for 2 s more) and
  the lasting zones other members are eligible for, wherever they lie, the parked zone itself aside; the boss's stop
  must then lie `Park.DepthYd` inside the zone and that far outside every one (the stay rule included: a boss in reach
  inside the lane but in a pool is moved). On a Line zone it also offers tank spots every 2 yd along both sides. The
  hold cap (`Park.HoldCapMs` per zone) and the drag-out after it are unchanged.

**`.mech` keys**: `later=tank|healer|dps|nontank` on a soak (Ordering::roleLater; `last=` alongside);
`parkclear=1` with `park=1` on a circle, donut, cone, rearcone or line. `.mech desc` prints the conditions ("when a
player without <spell> is within <yd> yd", "when the owner has <n>+ stacks of <spell>") and the roles ("weapon",
"spell"). **Limits**: a narrow lane leaves few parking spots (with a 3 yd lane the boss stays only when he already
stands on it: the tank steps out within his reach); a lasting hazard counts only once it is hot (a pool still in its
warning does not); NearPlayerLacking scans the map's players per asked aura (instances only hold a handful).

### Dire Maul additions (BM-D2)

Three opt-in pieces for the Dire Maul build (HANDOFF §3.11; gaps F60, F61, F62b), for Guard Fengus's chase and
Captain Kromcrush's squad. Off by default: an empty `Descriptor::controls` plans nothing, a hold names
`HoldEntry::Action::Controls` only when a script adds one, and a Zone without `Flee` builds as before. Pure rules in
`src/MechanicControlRules.h` and `src/MechanicFlee.h` (plus the descriptor side in `src/MechanicDescriptor.h`); the
glue in `src/MechanicBotControl.cpp` and `src/MechanicBotFlee.cpp`; host tests `tests/dm_bmd2_test.cpp`.

- `ControlEntry::Kinds(entry, kinds, worth)` in `Descriptor::controls`: `boss control` spends a slow, root, stun,
  knockback or taunt on the unit, one bot at a time (F61). Builders: `.OnUnit(guid)` (one unit), `.WhileAura(aura)`
  (Kromcrush's chase order), `.For(who)` (the casters' role), `.Worth(kind, w)` (full, half or spent),
  `.Order({...})` (spend order at equal worth), `.Gap(ms)` (one control per gap), `.Protect(aura, yd)` (the mark: its
  bearers never cast, the unit is due within `yd` of one, nearest first, a knockback must push away from them) and
  `.KnockbackByScript()` (a dungeon boss voids player knockbacks in the core: the script pushes from SpellHit).
- `Desc::SetControlWorth` / `Desc::ResetControlWorth` inside `EditDescriptor`: the script's own count moved (a
  landing, a new chase).
- `HoldEntry::Controls(entry, aura, kinds)` in `Descriptor::holds`, `.FreshOnly()`: stock rotations do not spend
  those kinds on the unit; FreshOnly frees a kind no control entry values any more (F62b).
- `MechanicRef::Flee(Flee::Spec)` on a Zone circle anchored on the chaser: its eligible bot runs planned legs past
  pillars, toward the ranged, from a chaser faster than it (F60).
- `BossMechanics::ControlKindsOf(info)`: the kinds a spell spends as the picker reads them (a boss counter can share
  it).

**How a control is picked.** The spell itself says what it spends (its effects, cached per id): each bot scans its
own spellbook and its pet's, so a reworked class's control needs no table row. The class table in
`MechanicControlRules.h` is the preference within a kind and the documented kit; `kNever` ids are never cast; crowd
control (fear, sap, polymorph, incapacitate...) is never a kind. Ranking: higher worth, then fewer other valued kinds
spent (a plain knockback before Typhoon's knockback and daze), the entry's order, the table, the shorter cooldown.
Every bot runs the same plan (`Control::Assign`, the kick picker's shape, 600 ms deferral); a claim
(`Registry::ClaimCast` with `Control::kClaimSpell`) keeps the unit to one control per gap. While the brain walks,
holds a spot or freezes only instants go, else casts up to 1.5 s; no cast runs into a Quiet window. A stunned,
rooted or knocked back unit takes nothing; a slowed one no second slow. A knockback is offered only when the core
lets it land (not a world or dungeon boss, not knockback immune, not a giant or vehicle) or the entry says
`KnockbackByScript`.

**The flee runner.** The zone's eligible bot does not see the circle as a hazard; it gets a 2 yd region at the
planner's leg end (`BotTaskRole::Runner`): legs of `legYd` scored by the gap the chaser still has to cover when the
runner arrives (round a pillar that blocks the chaser's straight line), no running past a chaser, the toward set's
band (`nearYd`..`farYd` from the group's ranged by default), the look-ahead into walls and pillars and the turn from
the walk under way, which is kept while it still scores. A runner's legs restart the 10 s escape chain cap. Several
flee zones on one bot (Kromcrush's squad, a circle per member) are one plan with every anchor a chaser.
`TankStays(true)`: a tank runner stands (Fengus on normal). `Rest(yd)`: stand while every chaser is held and farther.

```cpp
// Guard Fengus (D12): any kind while a mark is within 8 yd; taunt always held, the rest while fresh.
d.controls.push_back(ControlEntry::Kinds(NPC_FENGUS, kAllControlBits).Protect(SPELL_MARK, 8.f)
    .KnockbackByScript());
d.holds.push_back(HoldEntry::Controls(NPC_FENGUS, 0, ControlBit(ControlKind::Taunt)));
d.holds.push_back(HoldEntry::Controls(NPC_FENGUS, 0, kAllControlBits & ~ControlBit(ControlKind::Taunt)).FreshOnly());
// On each landing (worth from the boss's own count) and each new mark:
EditDescriptor([&](Descriptor& x) { Desc::SetControlWorth(x, NPC_FENGUS, 0, ControlKind::Slow, kControlHalf); });
EditDescriptor([&](Descriptor& x) { Desc::ResetControlWorth(x, NPC_FENGUS, 0); });
// The chase circle on him, only the marked player eligible:
Mechanic::Circle(me, Anchor(me), 5.f, 2000ms).Persistent(30s, 500ms).Eligible({ .carriers = { marked } })
    .NoTelegraph().Flee(Flee::Spec().Blockers(kPillars).TowardRoles(Flee::kTowardRanged).TankStays(!heroic));
// Captain Kromcrush (D14): per squad entry while it carries the chase order; a flee circle per chasing member.
d.controls.push_back(ControlEntry::Kinds(NPC_OGRE, kAllControlBits & ~ControlBit(ControlKind::Taunt))
    .WhileAura(SPELL_ORDER).Protect(SPELL_LITTLE_ONE));
```

**`.mech desc`** prints each control entry (worth per kind, gap, protect aura, knockback by script) and labels a
Controls hold with its kinds; **`.mech bots`** adds a `controls:` line (cast, refused, held, the plan).
**Limits**: a pet's autocast of a held kind is not dropped (autocast is the core's, not a bot action); a stock
action that casts through its own path (not a `CastSpellAction`) is not held; the flee planner sees pillars only as
the script lists them, the navmesh only through a line-of-sight ray and the hazard check at arrival.

### Wailing Caverns additions (BM-W1)

Three opt-in pieces for the Wailing Caverns build (core plan `.agents/plans/wailing-caverns-build/`, HANDOFF §3.11,
§7 #10 A, rule 78; gaps F18, F25, F27). Off by default, so no other encounter changes: a mechanic without `PhaseMask`
draws in its owner's phase and filters nobody by phase, an empty aim list leaves the tank's re-facing walk exactly as
BM-S built it, and a drop rule without `LongestRay` adds no spot. Pure rules `src/MechanicJudge.h` (`PhaseMaskFits`,
`MarkerPhase`, `InPhase`), `src/MechanicViewRules.h` (`FrontalAimWeight`, `ScoreFrontal`'s aim, `RefaceWanted(now,
aimTotal)`, `RefaceOrder`) and `src/MechanicDropSpot.h` (`PickLongestRay`, `LongestRayStandYd`); host tests
`tests/wc_bmw1_test.cpp`.

| Piece | Where | What |
| --- | --- | --- |
| `MechanicRef::PhaseMask(mask)` | any kind | markers and resolve caster in `mask`; units outside it never eligible |
| `FrontalAimEntry(entry, weight, when)`, `ForUnit(guid, ...)` | `frontalAims` | units the tank aims a frontal at |
| `DropSpotRule::LongestRay(standYd, rayYd = 60, radiusYd = 3)` | drop rule | the carrier on the longest free ray |
| `.mech test ... phasemask=<mask>`, `drop=ray` | `.mech` | the same on test shapes (`drop=ray`: `LongestRay(0)`) |

```cpp
// The Shared Dream (rule 78): dream only, awake only, both worlds.
Mechanic::Circle(me, pos, 6.f, 3000ms).Damage(30.f).Eligible({ .auraSpell = SPELL_DREAMING, .minStacks = 1 })
    .PhaseMask(2);
Mechanic::Line(me, me, target, 8.f, 1500ms).Damage(25.f).Eligible({ .excludeAuras = { SPELL_DREAMING } })
    .PhaseMask(1);
Mechanic::Circle(me, patch, 5.f, 1000ms).Persistent(30s, 1000ms).Damage(5.f).PhaseMask(3);
// Verdan, heroic (F25): the bot tank turns the Slam onto the Living Vines, never onto the group.
d.frontalAims.emplace_back(NPC_LIVING_VINE);
// Kresh (F27): the Shell Slide's baiter stands on the cave's longest free line from him.
Mechanic::Line(me, me, baiter, 6.f, 2500ms).Damage(30.f).DropSpot(DropSpotRule().LongestRay(0.f).MaxRange(45.f));
```

- **Phase mask** (`ActiveMechanic::phaseMask`; F18): a marker is a creature, so it is created in a phase mask; before
  BM-W1 always its owner's (`MechanicTelegraph.cpp` `SummonMarker`), so a waking boss's dream-only circle was drawn
  for the waking world. `PhaseMask(mask)` creates every marker of the mechanic (outlines, fills, carrier rings, pool
  markers, zone-set rings) and the hidden resolve caster in `mask` (`Judge::MarkerPhase`), and the ground probe of its
  markers reads that mask too. The resolve's area search is the caster's phase, and `Registry::IsEligible` adds
  `Judge::InPhase(mask, unit->GetPhaseMask())` (the unit's own mask: a pet follows its owner's), so the resolve, every
  pick (Bait, a Count, a Soak's claimers) and the bots' view and tasks all leave a unit in another world out. Set it
  in the registering statement (the markers spawn at the commit); 0 is refused with a warning. A player sees a marker
  only when their phase shares a bit with it, so mask 3 is seen by both worlds. Unset: as before (the owner's phase
  for markers, no phase filter; an awake-only shape still needs `excludeAuras` there).
- **Frontal aims** (`Descriptor::frontalAims`; F25): the `frontalProtects` scorer with the sign turned. With the
  descriptor active and the list non-empty, the bot tank's re-facing walk (between warnings, never while a
  `HoldTankFacing` names the source) scores each ring point by the aimed units' weight its remembered frontal holds
  (`FrontalAimWeight`: inside at the facing and at ±`FacingSlackDeg`, no margin: a protect counts when it might be
  hit, an aim only when it surely is). `RefaceOrder`: a point whose frontal holds a group member never; protected
  weight first (least), aim weight second (most), nearest among equals; it walks only for a strict gain (`now` + 1e-3).
  `RefaceWanted(now, aimTotal)` also wakes the walk while aimed weight in reach is not in the frontal. With aims, the
  victim's own victim-facing cones and lines are remembered whether or not they spare the tank (Verdan's Slam hits
  it too); the first cast teaches the shape, so the first Slam is never aimed, and a cone that grows (10 + stacks yd)
  is remembered once per size. `.mech desc` prints `frontal aim` lines.
- **Longest ray** (`DropSpotRule::longestRayYd`; F27): the carrier's view casts 24 rays from the owner (bearing 0,
  15, ... 345 degrees), each the owner's own `GetFirstCollisionPosition(rayYd, bearing - orientation)` (the same
  collision test a charge to the first collision uses), picks the longest (`PickLongestRay`: within 0.5 yd, the
  bearing nearest the carrier's own from the owner) and adds a preferred spot of `radiusYd` on it at `standYd` from
  the owner (0: as far as it goes), always 2 yd short of the ray's end and within `MaxRange` (`LongestRayStandYd`).
  It is one more `Prefer` circle (the 40 point bonus), so the rule's other terms still apply. The rays are cached per
  map instance and mechanic on the map thread and recast when the owner moves 1 yd. A Bait is not a carried shape:
  pair the pick with a carried Line (or circle) on the baiter that carries the rule until it locks.

**Donut ladder**: the Swallowed Whole safe circle (30 to 8 yd) cannot be a donut (the ladder stops at 0.75); no
change here: a larger ratio needs a new client marker model. Mutanus draws it as a get-in disc.
**Limits**: the aim never leads the first Slam; a vine standing exactly on the cone's edge at the slack facing does
not count; the longest ray ignores ledges the collision test does not see (a drop is open floor to it).

### Razorfen Kraul additions (BM-R1)

Three opt-in pieces and two recipes for the Razorfen Kraul build (core plan `.agents/plans/razorfen-kraul-build/`,
HANDOFF §3.11, §7 #9 A; gaps F17, F38, F46, F47, F52, F59). Off by default, so no other encounter changes: a pass
without `RankByStacks` ranks as before (every stack key is 0), an `Ordering` without `mostHealthBandPct` claims as
before (every health key is 0), and a HoldStill without `Strict()` judges movement only (the spell hook's gate stays
shut, the bots' Quiet windows and pets are untouched). Pure rules `src/MechanicPass.h` (`StackKey`, `RankedLess`,
`Pick`), `src/MechanicAssign.h` (`HealthKey`, `SoakClaimers`) and `src/MechanicQuiet.h` (`StrictHoldSpec`,
`StopPets`, `StrictActed`, `CastIsNoise`, `InWindow`, `NotePetHeld`); host tests
`tests/razorfen_kraul_bmr1_test.cpp` and the `.mech` keys in `tests/drill_parse_test.cpp`.

| Piece | Where | What |
| --- | --- | --- |
| `PassEntry::RankByStacks(aura, fewest = true)` | descriptor | catchers by their stacks, after `Prefer` (F38) |
| `Ordering::mostHealthBandPct` | `Order(...)`, Soak | the most health first, after the stacks, before the eta (F46) |
| `MechanicRef::Strict()` | HoldStill | moving, attacking and casting all fail it; bots go silent, pets stop (F52) |
| per-cast interrupt switch | recipe | `EditDescriptor` flips one entry's priority before each cast (F17) |
| human-only Soak | recipe | a carriers set of the humans; bots never claim or count (F59) |
| `.mech test soak ... health=<band>`, `holdstill ... strict=1` | `.mech` | the same on test shapes |
| `IgnoreEntry(...).KicksOk()` | descriptor | the bots it concerns still kick the unit's listed casts (F-1b, R-1-A M1) |

```cpp
// Ramtusk, heroic (F38): the banner goes to the catcher with the fewest Marks, ties to the FarFrom score.
d.passes.push_back(PassEntry::WithItem(SPELL_BANNER_HELD, ITEM_BANNER, 30.f).FarFrom(NPC_RAMTUSK)
    .RankByStacks(SPELL_MARK).When(PassTrigger::Casting(NPC_RAMTUSK, SPELL_RECLAIM)));
// Agathelos's Gore (F46; heroic F47 adds the stacks first): the eligible player with the most health takes it.
Mechanic::Soak(me, spot, 4.f, 1, 3000ms).Eligible({ .excludeAuras = { SPELL_LEFT_FOR_DEAD } })
    .Order(Ordering{ .auraSpell = heroic ? SPELL_LEFT_FOR_DEAD : 0u, .ascending = true, .mostHealthBandPct = 10 });
// The Blind Hunter's heroic Screech (F52): 2 s of silence after the 2 s cast; moving, attacking and casting all fail.
Mechanic::HoldStill(me, GuidSet(), 2000ms, 2000ms).Strict().Tag(TAG_SCREECH)
    .OnResolve([guid](ResolveResult const& r) { /* dive at every guid in r.hits */ });
// Jargba's Stolen Bodies (F-1b): DPS never attack, count or hit a body, but still kick its Borrowed Mending.
d.interrupts.emplace_back(NPC_BODY, SPELL_MENDING, uint8(heroic ? 2 : 1), 10000ms);
d.ignores.push_back(IgnoreEntry(NPC_BODY).For(Who::Dps).KicksOk());
```

- **KicksOk** (`IgnoreEntry::kicksOk`, `Desc::IsIgnored(d, u, ctx, bot, forKicks)`): the kick pass
  (`BotKick::Refresh`, `BotTargets::IsIgnoredForKicksNow`) skips the entry, so the unit's InterruptEntry casts are
  planned and kicked; the attackers value, the target filter, the kill order, the damage counters and the focus
  multiplier still read it. A kick is a hit, so the small kick damage lands on the unit. An Attacks hold, or a second
  entry on the unit without KicksOk, still keeps every kick off. Off by default: no other encounter changes.

- **Pass rank by stacks** (`PassEntry::rankAura`, `rankFewest`; F38): the bot glue reads each catcher's
  `GetAuraCount(rankAura)` (any caster) into `Pass::Candidate::stacks`; `RankThrow` and `RankReady` carry
  `Pass::StackKey` in `Ranked::stackKey` (the stacks, or minus them with `fewest` false), and `RankedLess` orders by
  preference, then the stack key, then the score, then the guid. The sticky pick (`Pick`, so `PickReady` and
  `ThrowTarget`) keeps a held catcher only against the best of the same preference and the same stack key: a catcher
  with fewer Marks takes the place at once, whatever the score. `.mech desc` prints `fewest stacks of <aura> next` on
  the pass line. A human holder throws by hand; the rank only steers the bots' ready spot and throw.
- **Soak health key** (`Ordering::mostHealthBandPct`, `Assign::SoakRule::mostHealthBandPct`, `Claimant::healthPct`;
  F46, F47): `Assign::HealthKey` is minus `floor(pct / band)` (pct clamped to 0-100), so the healthiest band claims
  first and players inside one band fall to the eta (band 10: 95% and 99% tie, 100% is its own band; band 1: whole
  percent). It sits after the stack key in `SoakClaimers`' inside-now step (humans too) and its bot steps 3 and 4;
  sticky claims (step 2) and the role tiers (`roleLater`, `roleLast`) come first as before, so a claimer is not
  dropped when a healthier player comes near. With no `auraSpell` the health is the first key (normal Gore). The bots'
  view fills `healthPct` from `GetHealthPct()`; the server's Soak judge is unchanged (any eligible body inside counts).
- **Strict HoldStill** (`ActiveMechanic::holdStrict`, `strictActs`; `Registry::StepStrictHold`, `HoldStillLists`,
  `NoteStrictCast`; F52): set in the registering statement (refused with a warning once the window opened). One
  mechanic, one ledger (`HoldStill/<tag>`), one failure per player: whichever comes first of `Moved` (the HoldStill's
  own judge) and `Acted`. `Acted` is posted for a listed player who, inside `[resolveAt, expireAt]`, (a) is casting a
  non-melee spell, swinging or shooting at a registry tick (`Quiet::StrictActed`, the Quiet NoAttack poll plus the
  pets), (b) has a pet or guardian (`m_Controlled`, never a totem) attacking or casting at a tick, or (c) completes any
  cast, instants included, by itself or a unit it controls (`AllSpellScript::OnSpellCast` ->
  `Registry::NoteStrictCast`; `Quiet::CastIsNoise`: not triggered, not a totem, a player or a unit a player controls;
  noted at once, posted by the next tick). The listed players are the HoldStill's (`HoldStillLists`: its targets, else
  every eligible candidate when the window opens). The spell hook costs one relaxed atomic load while no strict
  HoldStill is live (`StrictHoldGateOpen`; each strict HoldStill keeps the gate open to its end + 1 s). Bots: the
  usual Freeze, and `BotRaid::QuietWindows` lists the window as a Quiet with `Quiet::StrictHoldSpec()` (NoAttack, no
  stock movement, `stopPets`): no cast that would run into it, none inside it (instants and heals too), a cast in
  progress broken, the swing and wand stopped; while it is open every pet and guardian of the bot (not totems) goes
  `REACT_PASSIVE`, drops its target and stops casting each tick, and gets its own react state back once no such window
  is open (`Quiet::BotState::heldPets`). `.mech bots` counts it in the `zg quiet` line (`pets stopped`, `held now`). A
  plain Quiet never sets `stopPets` (Mandokir's Gaze still leaves pets alone).
- **Per-cast interrupt switch** (F17; no new code: `InterruptEntry`, `Mechanic::EditDescriptor`): keep ONE entry for
  the spell in the descriptor and flip its `priority` right before each cast, from the script's own count (Roogug's
  heroic Spark: kick only when the lit chain would be 2 or more slicks). Priority 0 is do-not-kick; the cast stays
  listed either way, so stock kicks leave it alone too. Do not switch with `when` alone: an entry whose `when` fails
  does not list the cast (`Desc::MatchInterrupt`), and an unlisted cast is fair game for stock kicks. Flip before the
  cast starts (bots read the descriptor on their next tick; `.mech desc` shows `priority N` or `DO NOT KICK`).

  ```cpp
  uint8 const kick = chain >= 2 ? 3 : 0;      // 0 = do not kick
  Mechanic::EditDescriptor(me, [kick](Descriptor& d)
  {
      for (InterruptEntry& e : d.interrupts)
          if (e.spellId == SPELL_SPARK)
              e.priority = kick;
  });
  me->CastSpell(target, SPELL_SPARK, false);
  ```

  A phase works too (two entries, `when = Phase(KICK)` at priority 3 and `when = Not(Phase(KICK))` at 0, flipped by
  `Mechanic::SetPhase`), but the descriptor has one phase, shared with every other `Phase` condition of the boss.
- **Human-only Soak** (F59; no new code: `Eligibility::carriers`): a Soak only humans may take (Charlga's tainted
  pools: bots skip them). Build the carriers from the humans on the map and register the Soak with them; bots are not
  eligible, so they never claim it and never count as its takers (the kit's held Soak polls `Registry::IsEligible`).
  An EMPTY carriers set means everyone: with no human present register nothing (or the pool has no Soak at all). The
  set is fixed at registration: build it anew per pool (a player joining mid-fight is not added to a live one). Add
  `KeepOutIneligible()` to send the bots around it (they get the keep-out hazard); without it a bot may stand in it by
  chance and still does not count. A bot here is a player with no session or a closed socket (the kit's `IsBot`, the
  Zul'Gurub altar rule).

  ```cpp
  GuidSet humans;
  for (auto const& ref : me->GetMap()->GetPlayers())
      if (Player* p = ref.GetSource(); p && p->IsAlive() && !p->IsGameMaster() && p->GetSession()
          && !p->GetSession()->IsSocketClosed())
          humans.insert(p->GetGUID());
  if (!humans.empty())                         // empty would mean everyone, bots included
  {
      DungeonKit::DwellSoakSpec spec{ .radius = poolR, .dwell = 3000ms, .life = poolLife };
      spec.who.carriers = humans;              // the kit uses a given set as it is (minus the anchors)
      spec.configure = [](MechanicRef& ref) { ref.KeepOutIneligible(); };
      _pools.Add(me, pool, spec);
  }
  ```

**`.mech` keys**: `soak ... health=<band %>` (1-100; with or without `order=`), `holdstill ... strict=1`. **Check**:
`.mech desc` prints the pass's stack rank; `.mech bots` prints the strict window's pets in the `zg quiet` line;
`.mech ledger <name>` lists the failures under the HoldStill's tag (`Moved` or `Acted`). **Limits**: a human's pet
attacking in a strict window fails its owner (the pet is the player's noise; set it to passive); a totem never counts;
a triggered spell (a proc, an on-hit, the module's riders) never counts; the health key reads health once per bot pass
(a heal landing mid-pass can move a player between bands on the next pass, sticky claims excepted); the strict judge's
poll sees a cast in progress only at a registry tick, the hook sees it only when it completes (a cast started and
broken between two ticks is not seen).

### Blackfathom Deeps additions (BM-B1)

Six opt-in pieces for the Blackfathom Deeps build (core plan `.agents/plans/blackfathom-deeps-build/`, HANDOFF §3.4,
rules 101-104; gaps F17, F25, F33, F47, F63, F70). Off by default, so no other encounter changes: no map but 48 has
links, an entry or Soak without a bot condition, a rank or a `NoClaimDuring` claims and holds as before, a line
without `LiveLength` keeps its first length. Pure rules `src/MechanicLinks.h` (the link tables, `Route`,
`PathThrough`, `HopLegs`, `OnRunUp`, `SpeedOk`, `SpeedsFor`, `RefuseProbe`), `src/MechanicBotCondition.h`
(`BotCondition`, `BotConditionHolds`), `src/MechanicDescriptor.h` (`ForBotsAt`, `BotHolds`, `Context::bot*`),
`src/MechanicAssign.h` (`Claimant::barred`, `ClaimOrder`), `src/MechanicGeometry.h` (`LiveLineLength`) and
`src/MechanicMath.h` (`Rules::SparedFrontArcDeg`); host test `tests/blackfathom_deeps_bmb1_test.cpp` and the `.mech`
keys in `tests/drill_parse_test.cpp`.

| Piece | Where | What |
| --- | --- | --- |
| hop links | `Links::ForMap(48)`, every bot | a bot crosses between Baron's rocks only by a captured jump (F17) |
| `ForBotsAt(BotCondition)` | hold, target, ignore entries | judged on the asking bot: its role, own stacks (F47) |
| `MechanicRef::ClaimAt(cond)` | Soak | a bot claims only while the condition holds for it (F70) |
| `ClaimRank(n)`, `Mechanic::SetClaimRank` | Soak | a OneClaimPerBot group's best rank first; <= 0 closed (F70) |
| `MechanicRef::NoClaimDuring(tag)` | Soak | no claim while a mechanic of the tag is live, unless inside (F70) |
| `MechanicRef::LiveLength()` | `Line(from, to)` | the length follows the live gap between the anchors (F33) |
| `SpotBounds::Donut(c, inner, outer)` | bounds | a ring band (with `Strict()`: the orbit band, F25) |
| `Shapes::CircleSparingFront(at, r, arc)` | Zone | a circle that spares the unit's front arc (F63) |

```cpp
// Lorgus (F47): at 2 Static a DPS or healer bot holds its damage and kicks on him and hits the totem; the tank never.
BotCondition const twoStatic = BotCondition::Stacks(SPELL_STATIC, 2).Tank(0);
Mechanic::EditDescriptor(me, [&](Descriptor& d)
{
    d.holds.push_back(HoldEntry::Damage(NPC_LORGUS, 0, kSchoolMaskAll).ForBotsAt(twoStatic));
    d.targets.push_back(TargetEntry(NPC_TOTEM, 2).ForBotsAt(twoStatic));
});
// Aku'mai's pools (F70): several washers, a bot at 4 Corrosion (the tank at 5) or 3 Seep, the pool with the most
// washes left first, a dark pool never, no new claim while the Corrosive Blast is out.
MechanicHandle pool = Mechanic::Soak(me, spot, 3.f, 2, 2000ms).OneClaimPerBot().Tag(TAG_POOL)
    .ClaimAt(BotCondition::Stacks(SPELL_CORROSION, 4).Tank(5).Or(SPELL_SEEP, 3))
    .ClaimRank(washesLeft).NoClaimDuring(TAG_BLAST).MissedSoak(MissedSoakMode::Never);
Mechanic::SetClaimRank(me, pool, --washesLeft);        // 0: dark
// Sarevess heroic (F33): a tornado link spans the live gap.
Mechanic::Zone(me, Shapes::Line(Anchor(tornadoA), Anchor(tornadoB), 2.f), 1500ms).LiveLength();
// Ghamoo-ra (F25): bots orbit 5 to 17.8 yd from him; the jet is Lethal and its next sector a Zone.
ref.Within(SpotBounds().Donut(me->GetPosition(), 5.f, 17.8f).Strict());
// Old Serra'kis's Thrash (F63): 8 yd round him but his front 60 degrees (the tank stays at his head).
Mechanic::Zone(me, Shapes::CircleSparingFront(Anchor(me), 8.f, 60.f), 2000ms).Persistent(6s, 1s);
```

- **Hop links** (F17, rule 101). `src/MechanicLinks.h` holds a table per map: islands (an x/y box and a z band) and
  one-way links, each a take-off, a landing, the take-off's heading and a run-up (3 yd behind the take-off). Baron's
  three rocks (map 48; NAVMESH-REPORT 5.1 components 44, 45, 51) have four links from the user's 2026-12-11 captures
  (ridge to small and back, small to big and back; ridge to big has none: 9.4 yd, the route goes through the small
  island). A solve's path oracle (`NavOracle`, the solves only: routes, walk-ins and the other oracles never hop)
  answers a spot on another island with one path: walk to the approach, the run-up, the jump, walk on
  (`Links::Route` fewest hops, `PathThrough`), so the solver plans and checks the whole way; on a rock a probe
  snapped to the water is refused (the path check it saves would fail). The brain finds the jumps in its plan's path
  (`HopLegs`) and walks the escape to each approach, then the take-off, and jumps there (`MoveJump` to the landing at
  the bot's run speed, apex 1.6 yd); its non-totem pets and guardians on the same rock jump with it. Every link needs
  full run speed (a standing jump falls short): a bot slowed below 95% of its run speed, rooted, stunned, feared,
  swimming (`BotSwims`, the engine's liquid read), falling or frozen is refused (no link offered to its solve, or at
  the take-off the jump is dropped and the bot solves again); a bot that ends its jump off the landing rock solves
  again from where it is. While a jump flies the brain step ends (`BotBrain::Hopping`, like a Jump's hop).
  `BossMechanics.Bots.Links.Enable = 0` turns every link off (HANDOFF §7 #11 fallback B: the bots stay on the rock
  they reach).
- **Bot conditions** (F47, rule 104). A `BotCondition` is judged on the bot that asks, never on the unit: any of its
  terms holds when the bot has at least the term's threshold for its role of the term's aura (any caster; a threshold
  of 0 is never for that role; a tank that heals reads as a tank). `ForBotsAt` on a hold, a target entry or an ignore
  entry limits it to those bots; the view fills `Desc::Context` with the asking player's role (the role provider, as
  Soak eligibility reads it) and stacks only when an entry has one (`References::botRules`). With no player asking (a
  server read) a bot-conditioned entry never applies.
- **Soak claim rules** (F70). `ClaimAt` bars a bot the condition fails for from the Soak's claims (it keeps out like
  any non-claimer); `NoClaimDuring(tag)` bars every bot not already inside while any live mechanic of that tag is on
  the map (a washer on its way turns back when the Blast is cast; one inside finishes). Several washers: the Soak's
  count (`Mechanic::Soak(..., count, ...)` with `MissedSoak(Never)` when a short pass costs nothing). `ClaimRank`
  orders a OneClaimPerBot group (best rank, then resolve, then id; `Assign::ClaimOrder`) and a rank <= 0 gives no
  claims at all, grouped or not; `Mechanic::SetClaimRank` changes it live (a revision bump re-plans the bots). Humans
  are never barred: inside, they count as bodies.
- **Live line length** (F33). `LiveLength()` on a `Shapes::Line(from, to)` (Zone, Stack or Soak; not a projectile or
  a front) makes `Registry::EffectiveShape` measure the gap every time it is read (judge, bots, markers), at least
  `Geo::kMinLiveLineYd` (0.5). The markers re-pick their pieces on the follow interval.
- **Orbit band** (F25, F28). `SpotBounds::Donut` is `Circle(c, outer)` plus `KeepOut(c, inner)`; with `Strict()` a bot
  outside walks in and every spot stays in the band. With the turning jet `Lethal()` and the sector it sweeps next
  registered as a Zone (the kit's line light), the solver steps bots ahead of the sweep inside the band, never across
  the jet (`TestOrbit`: a full turn at 22.5 degrees a second). A carrier's drop (F28) composes: `RunOut` with
  `DropSpot(DropSpotRule().Within(band))` and the same bounds (not host-tested on its own).
- **Front-arc exemption** (F63). `Shapes::CircleSparingFront` is a rear cone of 360 - arc on the anchor (turning with a
  unit anchor), so the tank in front is never inside it and the bots plan against the exact hitbox. Arcs 30, 45 and 60
  draw exactly (the wide cone markers 330, 315, 300); an arc between them draws the next wider marker (the drawn safe
  arc is the smaller one); outside [30, 60] it is clamped with a WARN.

**`.mech` keys**: `orbit=<inner>:<outer>` on any shape (strict ring bounds round the selected unit), `line ... to=<unit>
livelen=1`, `circle ... spare=<deg>` (30-60), and on a soak `claimat=<aura>:<n>[:<tank n>]`, `rank=<n>`,
`noclaim=<tag>`. **Check**: `.mech bots` prints a `bm-b1 links` line (jumps, landed, refused; "jumping" while one
flies) and, with `Debug = 1`, `link routes` and refused water probes in the nav counts; `Debug = 1` logs every jump,
landing and refusal. **Limits**: the islands' boxes and the approach points come from the navmesh report and the
captures, not from a navmesh query (an approach off the mesh makes the walk to it fail, and the bot re-solves);
a human's pets never hop (D1's script, §7 #27); the run-up is walked by the escape's own move (a bot that stops at
the take-off jumps from a standstill on the server: the server's jump does not need the momentum the client's does);
a jump cut by a knockback or a fear counts as missed (the bot swims, Spat Back's job).

### Blackfathom Deeps additions (BM-B2)

Old Serra'kis fights on the floor of the Forgotten Pool, 4 to 27 yd under the surface (HANDOFF §7 #12 A, rule 102).
The user's depth probe (2026-12-11) settled what that floor is: the surface is at -31.774, the floor 6.1 to 15.1 yd
under it at the probed points, and a player cannot stand or walk there: players swim at every point. Bots are moved by the
server, which never makes them float, and neither the core nor playerbots sets a bot's swim flag, so a bot that walks
a navmesh path along the floor (component 67, ground polygons) stays at floor z: bots are floor dwellers by
construction. What broke was a bot above the floor (a dive, a knockback, following a swimming human): the oracle's probe
looks 5 yd round the candidate's height, and PathGenerator gives a start more than 7 yd off the mesh a straight
shortcut the oracle refuses, so such a bot found no spot at all.

- **Depth volumes** (`src/MechanicDepth.h`, pure). A `Depth::Volume` is a body of water a fight is held under: an x/y
  box, the surface and the floor's z range (`Holds`: in the box, under the surface by more than 0.5 yd).
  `Depth::VolumeOf(mapId, pos)` / `VolumeOver(mapId, x, y)`; one today, map 48's Forgotten Pool (navmesh component 67's
  box, the user's surface). The walkway, the Kelris hall and the ramp top lie above it.
- **The bot side** (`NavOracle`, every oracle of the brain: solves, routes, re-facing, pass spots), while the bot is in
  the water of a volume (`Depth::SwimVolumeOf`: it swims by the engine's liquid read, `BotSwims`, the read `.gps`
  prints; never `Player::IsInWater`, the client's swim flag, which no playerbot sets; `tests/run.sh` greps for it):
  `Walkable` snaps a candidate to the floor under it (a Detour probe from under the lowest floor
  up to just past the surface, so the nearest polygon is the floor, never the surface sheet), and refuses a snap at
  the surface, on the walkway or out of the box (no pick in the water column; leaving the pool is DC's event 8). `Find`
  and `Straight` also accept a straight swim leg `[from, to]` from a point more than `Depth::kFloorBandYd` (3) above
  the floor to a floor spot, at most 40 yd, inside the volume, with a clear vmap line (`Depth::JudgeSwimLeg`, at most
  32 rays an oracle): the settle. On the floor, paths are the navmesh's as before. Off the volume nothing changes.
- **Boss scripts**: `Mechanic::PoolFloorZ(unit, x, y)` reads the pool floor under a point (vmap, down from just under
  the surface; `Depth::kNoFloor` outside a volume). `Depth::Column(volume, floorZ)` gives a hitbox from the floor to the
  surface (a z and a `ZTolerance`), and `Depth::ColumnTolerance(volume, anchorZ, floorZ)` the tolerance a unit anchor
  needs to reach both: humans swim anywhere in the column, so a floor band of +-3 lets them rise out of a hitbox.
  `Depth::ArrivalSpot` is where a dive leg should end a bot (1.5 yd over the floor).

**Config**: `BossMechanics.Bots.Depth.Enable` (1). **Check**: with `Debug = 1`, the nav counts on `.mech bots` add
`depth probes` (refused) and `swim legs` (blocked). **Tests**: `tests/blackfathom_deeps_bmb2_test.cpp` (the volume
against the user's probe points, the snap verdicts, the swim leg rule, the column, and a solve at depth with an oracle
modeled on the depth branch: a bot 9.5 yd up finds a floor spot, the old oracle none). **Limits**: a bot's speed in the
plan is its run speed (bots have no swim flag; one that has it moves at swim speed, slower than planned); a human tank
swimming high pulls a swimming boss up and floor bots then fall out of melee reach (D7 keeps the boss near the floor);
the swim leg is a straight line checked by one ray (the bot's spline does not path round a rock in the water); markers
under water are V's smoke answer (§7 #14).

### Maraudon additions (BM-MA1)

Three opt-in pieces for the Maraudon build (core plan `.agents/plans/maraudon-build/`, HANDOFF §3.4, §7 #6 A,
§7 #7 B; gaps F39, F66, F87). Off by default, so no other encounter changes: a lane set without `Pattern`, a Soak
without `ClaimWindow` and a drop rule without `PreferUnit` behave as before. Pure rules `src/MechanicMath.h`
(`PatternLanes`, `PatternClosedFromOpen`, `TiledLane`), `src/MechanicViewRules.h` (`ClaimWindowOpenAt`,
`ClaimWindowEnd`) and `src/MechanicSolver.h` (`LiftForClaim`, `UnliftClaims`, `Hazard::unlifted`); host test
`tests/mara_bmma1_test.cpp` (alias `mara`).

| Piece | Where | What |
| --- | --- | --- |
| `LaneBuilder::Pattern(pattern, warn)` | lane set | k of n tiled lanes: `closed` real, the rest free lanes (F66) |
| `LaneBuilder::PatternLane(axis, i)` | lane set | lane `i` of the last `Pattern` on the axis (id 0: open, dropped) |
| `PatternClosedFromOpen(n, open)` | pure | a pattern given by its open lanes ("open 1+4") as its closed list |
| `MechanicRef::ClaimWindow(lead, stay)` | Soak | a claimer in for the last `lead`, out at resolve + `stay` (F39) |
| `MechanicRef::LiftForClaimer(zone)` | Soak, a window | that Zone is not hot for the claimer in its window |
| `DropSpotRule::PreferUnit(guid, r)` | drop rule | a preferred landing round a live unit, followed as it moves (F87) |

```cpp
// Landslide (F66): five 14.0 yd lanes from the west edge, open lanes 1+4 of the design, Debris closing one more.
std::vector<uint32> closed = PatternClosedFromOpen(5, { 0, 3 });
closed.push_back(3);                                    // 3 Shardlings alive: a fourth lane
LaneBuilder lanes = Mechanic::RoomFrame(me, kFrame);
lanes.Pattern({ .count = 5, .width = 14.f, .closed = closed }, 3000ms)
    .Each([](MechanicRef& l) { l.Damage(40.f).Weakened().Tag(LS1); });
// Vyletongue (F39): one Soak per smoke cloud, bots in for the last 1.5 s, the cloud lifted for its claimer.
Mechanic::Soak(me, Anchor(cloudPos), 6.f, perCloud, 4000ms).OneClaimPerBot().ClaimWindow(1500ms, 100ms)
    .LiftForClaimer(cloudZone).Tag(VY2);
// Theradras heroic (F87): the Boulder's carrier drops onto the crusted ally, wherever they now stand.
Mechanic::Circle(me, Anchor(marked), 6.f, 4000ms).AnchorOn(marked).Eligible({ .excludeAuras = { STONE_CRUST } })
    .DropSpot(DropSpotRule().PreferUnit(crusted->GetGUID(), 3.f).Within(platform));
```

- **Pattern lanes** (F66). Lane `i` covers `[start + i x width, start + (i + 1) x width]` across the axis in frame
  coordinates, clipped to the frame; a lane with less than `kPatternMinLaneYd` (0.5) left inside is dropped, an index
  `>= count` is ignored (a warning each). Tiles never overlap, so every lane draws whole. The floor past the last lane
  is plain floor (Landslide's heroic sixth row). Two calls on one builder make the heroic two-axis set (the second
  axis draws in `crossLanes`; the solver's gap cells and free-lane points cover both); `BurnCrossings` stays optional.
  Per-lane options (a boulder's `ProjectileUnit`) go through `PatternLane`.
- **Claim window** (F39). Who claims is the plain Soak's (count, `OneClaimPerBot`, `ClaimAt`, ranks); only the
  claimer's timing changes (`MechanicBotView.cpp`, `ClaimWindowed`). Before its window the claimer holds its claim and
  spot with no claim region and the Soak's shape as a keep-out; the window opens when its walk in must start
  (`ClaimWindowOpenAt`: resolve - lead - start delay - straight time to the shape's edge; the view is rebuilt then,
  `nextPerceptionAt`, and every 200 ms while it holds a task). From then on the region is live and the
  `LiftForClaimer` Zones are cut for it (`LiftForClaim`, undone at the start of every player pass). The window ends at
  resolve + `stay` (`< 0`: `PostResolveHoldMs`; never longer): the next pass gives nothing, the Zones are whole again
  and the claimer walks out. The solver checks a target over its whole horizon, so the lift has no "hot again later"
  part: the end is the view's. Time inside is about `lead` + `stay` + the walk out (host model: in at resolve - 1.7 s,
  out at + 0.4 s for 1,500 / 250); keep it under the heroic Ambush's 2 s with `stay` near 0. Lift single Zones:
  a `ZoneSet` id would lift every circle of the set.
- **Live Prefer** (F87). The view reads the unit's position into an ordinary preferred circle at every build (skipped
  while the unit is gone, dead or off the map; never enterable) and marks the view as having a moving anchor. The
  carried shape's own rule (no ally inside it) still holds, so the unit must not be eligible for that shape.

**Tests**: `tests/mara_bmma1_test.cpp` (the tiling, clipping and index rules; solves on a five-lane set for the three
patterns and every starting lane, and on the two-axis heroic set; the window's open and end times; the lift and its
undo; a 100 ms step model of one claimer through a Barrage against the plain claim; a drop onto preferred spots that
moved). **Limits**: `ProjectileUnit` on a pattern lane is untested in game (FF 5.4); `.mech test` has no pattern key
(the drills add one if they need it); a Debris closing a lane after the `Pattern` call needs a new lane set.

### Gate

Installed on every bot, master or not, by login, map change and a sweep every `GateSweepMs` (repairs
`ResetStrategies`): on an instance map `boss mechanics` (both engines) plus `avoid aoe` (combat, when
`AvoidAoeInInstances`); in the open world `boss mechanics` only, while the bot's group holds a GM who ran `.mech test`
on that map (`OpenWorldTestScope`); otherwise stripped. `avoid aoe` is stripped only when the gate added it and the
stock rule (`Playerbots.AutoAvoidAoe` with a real master) would not have. `Bots.Enable` is latched at the first world
tick, when the contexts are appended to the ten class lists.

### Waker and cast break

Right after each registry tick (full map updates) the waker sets `SetNextCheckDelay(0)` for a bot whose view is behind
the registry revision, for which a mechanic hidden by fallibility becomes visible, or that is not Idle and has not run
its brain for `FastTickMs` (bots without a real master otherwise tick every 0.5-3 s). The woken bot thinks some time
after the wake, so the fast-tick rule counts that lead in (WP-Q2): on a 100 ms update (the sim, a loaded map) it used
to wake one update late, a brain step every 200 ms. The lead is measured (WP-F2): the smallest delay seen from a wake
to the brain step after it, never more than the full-update gap. In the sim that is the step; live a bot also updates
on the partial updates, one world tick after the wake, and the full-update gap alone woke it up to 1.7x too often on a
loaded realm. An engaged bot so thinks every `FastTickMs` at the most, up to one full-update gap later. A bot
preparing a cast does not run its engine (`PlayerbotAI::UpdateAI` yields only in `SPELL_STATE_PREPARING`; a channel is
`SPELL_STATE_CASTING` and the brain keeps running through it), so the waker refreshes its `leaveBy` and interrupts a
cast or channel that would end after `leaveBy - SafetyMarginMs`, unless the bot is released. After a break the lock
holds back cast-time spells and item uses for 500 ms, so the cast is not restarted and broken again.

M3: a frozen bot is never broken for a hazard (it cannot leave). Under look-away, a cast with
`SPELL_FACING_FLAG_INFRONT` on a target outside the chosen arc is broken when a look-away window opens before it ends:
`PlayerbotAI::UpdateAI` turns a casting bot to its target every update, before any engine runs, so nothing else can
stop that turn.

`leaveBy` already holds `SafetyMarginMs` once (the window is widened by it); the cast rule subtracts it a second time
on purpose, for the AI tick between the cast's end and the escape's first step. Casts thus end 300 ms (default)
earlier than the bare margin would allow.

### Lock

- **Idle, Watch, released**: nothing is blocked, except: Watch with an unsafe spot whose solve is deferred locks as
  Escape, and for 500 ms after a cast break cast-time spells and item uses are blocked in every mode. M4 WP-Q2, Idle
  and Watch (not released): a gap closer whose landing fails the bot's hazards over the horizon is refused, since a
  leap or a charge cannot be stopped once cast (a Heroic Leap at the pull into the boss's warned front cone). Probed
  where it really stops (WP-F2, `MechanicLanding.h`): a charge (Charge, Intercept and the other
  `CastReachTargetSpellAction`s, a CHARGE effect, Blade Rush, Intervene) at the target's reach + 1 yd on the bot's
  side; a jump (a JUMP effect, Heroic Leap, Grappling Hook) on its center; Shadowstep and Ambush behind it by its
  facing; Death from Above and Killing Spree at both the center and the reach. A cast at a position is not judged
  (its point is the action's own). The spell-id part runs only for a bot in Watch or in combat.
- **The melee chase** (`reach melee`, WP-F2): refused only while no point of the melee ring round its target (16
  points at the bot's melee band, its own side first) is safe over the horizon, or while Watch found no way round the
  hazard the last chase ended in (a blocked band, below). A refused melee bot gets a role solve toward the band every
  0.5 s (2 s after one that found nothing closer), and its time out of reach goes to `msChaseRefused`. After
  `ChaseReleaseMs` of refusals out of reach (a tank half of it) the chase valve lets it walk in for as long, so it
  walks into melee and fights there; only while some ring point stays clear for that time + 2 s, so the valve never
  walks the melee into a zone about to resolve (alexei's Out of bounds at its Hold still). The walk-in (M5) is not a
  release: the bot stays in Watch with its horizon cut to that window, so a hazard registered meanwhile (a barrage
  donut on it, a mine on its chase line) is dodged at once, and the lasting hazard behind the refusal is seen again in
  time to leave. A melee bot out of melee range for `ChaseReleaseMs` while some ring point is clear and the chase is
  not refused is stranded (its chase line runs into a lasting hazard on its side): `msChaseStranded` counts it, and
  it routes round the hazard to the first ring point safe over the horizon (the route search; `strandRoutes`).
  Facing-only actions (`set facing`) are refused while the brain walks the bot (Escape). Tanks follow the same rules:
  they are exempt from a Frontal only while they are its source's current victim (not at the pull, nor after an aggro
  loss), and never from a Zone.
- **Watch** also stops a stock motion whose end fails TargetOk from its arrival, not only one whose path does (the
  chase back into alexei's Out of bounds). A melee bot or tank beyond its band re-routes toward the band; every other
  bot (a ranged bot too close to its target, a healer walking to its patient) toward the motion's end, which then
  need not be safe (WP-F2: the band re-route pulled a Hunter's flee back toward the boss, and a healer toward the
  tank). No re-route found: the band is blocked until the hazard ends (`HoldCapMs` when endless): the hold keeps the
  spot past `RoleSlackMs` and Watch holds again without a new solve.
- **Escape**: blocked: every movement action but ours, movement spells, any spell with a cast time or a channel.
  Allowed: instants (heals too), auto-attack and the stock target picks, `set facing`, ours.
- **Hold**: blocked: every movement action but ours, movement spells, a cast or channel that would end after
  `leaveBy - SafetyMarginMs`. Allowed: casts that end in time, instants, auto-attack, `set facing`, ours.
- **Freeze**: blocked: every movement action (ours too), movement spells, items whose spell moves the caster.
  Allowed: every cast, auto-attack, facing.
- **Any mode, tank facing** (a remembered Frontal source): stock `tank face` (`TankFaceAction`) is blocked.
- **Any mode, look-away window open** (a carried cone or line, or a gaze, SM-BM): blocked: `set facing`,
  `CastFacingUnitAction`, a cast with `SPELL_FACING_FLAG_INFRONT` or on a hostile target outside `CAST_ANGLE_IN_FRONT`
  of the chosen facing (rework actions such as `DkFacingCastAction` turn the bot themselves), attack-only actions on a
  target outside it. Heals on an ally behind the bot stay allowed.

Facing audit (M3): every playerbots and mod-dungeon-clear path that turns the bot without moving it, and what the
look-away lock does with it, is listed in the M3 WP-C report. In short: generic turners (`set facing`,
`CastFacingUnitAction`, facing casts, `AttackAction`) are blocked as above; the mid-cast re-facing is broken by the
waker; movers that turn (`TankFaceAction`, `set behind`, encounter positioning) are blocked by Hold; chat, quest,
trade, gossip and RPG turns are not combat actions and are left alone.

Movement spells: charge, leap, leap back, jump, jump dest and teleport effects, `CastReachTargetSpellAction`, and the
named rework movers (`heroic leap`, `cmbt grappling hook`, `cmbt blade rush`, `shadowstep`, `blink back`,
`disengage`); see `MechanicBotLock.cpp`. Order: our move (96) and hold (95) > `avoid aoe` (90) > encounter actions
(60s) > rotation.

### Config (`BossMechanics.Bots.*`)

| Key | Default | What |
| --- | --- | --- |
| `Enable` | 1 | 0: register nothing (latched at startup) |
| `AvoidAoeInInstances` | 1 | the gate adds `avoid aoe` to every instance bot |
| `OpenWorldTestScope` | 1 | outside instances: bots grouped with a GM who ran `.mech test` |
| `GateSweepMs` | 1000 | gate sweep interval |
| `FastTickMs` | 100 | waker: longest gap between an engaged bot's AI ticks (0 = every map update) |
| `StartDelayMs` | 150 | solver: assumed delay before a move starts |
| `SafetyMarginYd` / `SafetyMarginMs` | 0.75 / 300 | hazard edge distance (min 0.25) / widening of hot windows |
| `PostResolveHoldMs` | 500 | a plain Zone stays live this long past its resolve |
| `GraceMarginMs` | 250 | armed-mine crossing budget = grace - this |
| `HorizonMs` | 10000 | windows starting later are ignored |
| `HoldCapMs` | 3000 | longest hold for persistent and endless hazards |
| `MaxCandidates` / `MaxPathChecks` | 400 / 8 | per solve / path calls per pass (3 passes + 1 fallback at most) |
| `GridStepYd` | 2.0 | lane-frame grid |
| `MinSolveIntervalMs` | 150 | per bot, except the first solve after a registry change |
| `MovingAnchorRecheckMs` | 250 | re-view cadence while a hazard is unit-anchored |
| `RoleSlackMs` | 1000 | out of the role band this long while holding -> release the hold |
| `ChaseReleaseMs` | 3000 | chase valve: refused this long, a melee bot walks in as long (a tank: half); strand wait |
| `RangedDistanceYd` | 22 | ranged and healer band [8, this + 6] (melee: melee range - 0.5) |
| `FacingSlackDeg` | 15 | turning cones and lines are checked at +-this |
| `Debug` | 0 | one log line per solve with why it failed, the view self-check (`module.bossmechanics.bots`) |
| `Fallibility.Enable` | 0 | D1 human-like mistakes, deterministic under `Fallibility.Seed` (0 = random per load) |
| `HumanSlackYd` | 1.0 | uncertainty added to a human's current spot (M3) |
| `RegionComfortWeight` | 1.5 | score per yard short of 1 yd inside a get-in region |
| `SpacingWeight` | 1.5 | ranged and healers: score per yard closer than 6 yd to another member (0 = off; M5) |
| `TrackSlackYd` | 0.75 | re-solve a region on a moving unit this close to its inner edge |
| `LookAway.MarginDeg` | 10 | extra angle kept between a carried cone or line and an ally |
| `TankFacing.Enable` | 1 | the tank keeps a Frontal's source faced away from the group |
| `Park.Enable` / `Park.DepthYd` / `Park.HoldCapMs` | 1 / 1.0 / 8000 | tank parking and drag-out; stop depth; hold cap |
| `Park.ClipMaxMs` | 2000 | drag-out clip: most time the tank's way may spend in standing zones (0 = off) |
| `Freeze.SettleMs` | 250 | stop moving this long before a HoldStill window |
| `Jump.Enable` / `Jump.HopMs` | 1 / 800 | bots hop for a Jump (Stratholme X3); the hop's length (400-1200) |
| `Jump.LandAfterMs` | 250 | the hop lands this long after the resolve (100 to HopMs - 200) |
| `Jump.CountPlanned` | 0 | ruling 17's fallback: a hop the brain launched counts even if its spline was cut |
| `Links.Enable` | 1 | hop links between islands (Blackfathom Deeps BM-B1); 0: bots never hop between them |
| `Depth.Enable` | 1 | floor picks and the settle under water (Blackfathom Deeps BM-B2); 0: no depth rules |
| `Healer.SightWeight` / `Healer.MaxSightChecks` | 10.0 / 8 | per member out of sight (tank full, others half) / rays |
| `Ranged.SightWeight` / `Ranged.MaxSightChecks` | 10.0 / 6 | ranged DPS: current target out of sight / rays (CLEAR2) |
| `ZoneSetMaxCircles` | 24 | a ZoneSet's nearest circles in reach that a bot plans with (0: none, max 128; ZG BM-Z1) |
| `Route.Enable` / `Route.RetryMs` | 1 / 1000 | route search around hazard walls; at most once per this per bot |
| `Route.CrossLastingMs` | 2000 | region and melee-ring routes: most time in standing zones, no clean route (0 = off) |
| `Route.CrossStrandedMs` / `Route.CrossStrandedAfterMs` | 5000 / 4000 | raised crossing cap once job routes fail |
| `Route.CrossMinHealthPct` | 50 | every crossing leaves the bot at or above this % of max health (0-100) |
| `RangeStrandMs` | 3000 | ranged / healer out of cast range this long, held or blocked: route back in (0 = off) |
| `Route.PadYd` / `Route.CellYd` | 8 / 1.0 | search box padding / smallest grid cell |
| `Route.MaxCells` / `Route.MaxExpansions` / `Route.MaxLegs` | 4096 / 4096 / 8 | route search caps |

Fallibility keys (all off unless `Enable`): `ReactionMs` 350 + `JitterMs` 0-250 per bot before a mechanic is seen,
`LateChancePct` 5 for `LateExtraMs` 700 more, `WrongSideChancePct` 3 to ignore it until `RealiseMs` 700 before its
first window, `ScaleNormal` / `ScaleHeroic` 1.0. The out-of-combat role band is the follow distance + 2.

Rolls are keyed on (seed, bot guid, registry mechanic id). Mechanic ids keep counting per map, so the same seed
replays the same perception for the same mechanic id, not for a second run of `.mech barrage seed=1` on the same map
(its mechanics get new ids): two runs draw similar, not identical, mistakes.

### `.mech bots [all]`

Per bot in the GM's group (`all`: every bot on the map): the strategies installed, mode, target and distance, time
left before it must leave, its ledger failures, and its counters (solves by outcome, with the moves found only at the
reduced margin, path checks, late arrivals and how many of them followed a Fallback, stuck re-solves, released
escapes, motion stops and how many of them were re-routed, lock blocks by moves and casts, cast breaks, wakes, solve
time last / max / mean in microseconds). M3 adds a line with the solves made as a carrier, a soak claimer and the
Bait picker, role solves, plans that knowingly break a player kind for a Zone ("violated"), freezes, facings applied,
facing blocks and breaks, tank re-facings (and those a warning stopped), parks, routes found and failed with their
time, and sight rays; and a line with the bot's tasks, its live reservations, its look-away facing and its remembered
Frontal sources. The solve time includes the allies' refresh right before each solve.

M4 adds three lines (the same numbers reach the sim through `Sim::ReadBotStats`):

- `m4`: seconds in each mode (idle, watch, escape, hold, freeze, released; a released bot counts as released only),
  the lock leaks (moves, casts and turns the lock should have stopped, seen from the outcome, with the spell id x
  count of each leaked cast or movement spell; rules in `src/MechanicLeaks.h`), Fallback outcomes split by exposure
  (clear: the path spends no time inside an exact hitbox while it is hot; hot: it does), the Escape re-checks of a
  clear Fallback that walked on (kept), and route loops (a route search for about the same goal within 5 s of a
  route's handoff to stock follow);
- `cost`: navmesh path calls with their mean, p95 and max microseconds, probes and sight rays with their max, the
  lane-frame candidates and the path calls spent on them, path calls per mechanic (max and mean, plus those of plans
  that answer no mechanic);
- `cost us`: solve and route p50 / p95 / max, the bot's brain step mean and max, and the brain time of every bot on
  the map per map update (mean and max). p50 and p95 are log2 bucket bounds (`src/MechanicCost.h`).

A fourth M4 line, `m4 lock`, counts the actions run by name the lock's gate refused, the chat `do` orders it let
through, casts judged with no spell id (only casts that could run: spells the bot never learned reach the lock with id
0 and are not counted), `pull` requests refused while the bot's own encounter is live (in an instance any encounter
on the map; in the open world one whose scope holds the bot's group), pulls ended (a pull pending or running when the
brain left Idle: playerbots' pull would zero every other action for up to 15 s, so the brain runs its `pull end`),
and forced leak passes. A fifth, `m4 routes and bands`, counts the region routes (and those found) and the out-of-band
time (ms; and the part of it inside a task window). A sixth, `m4 landings` (WP-Q2), counts the gap closers and chases
refused for their landing (per candidate judged), the Watch motions stopped for their end, and (WP-F2) the time out
of reach with the chase refused (`msChaseRefused`; M5: a hold on a blocked band too), the chase valve's walk-ins, the
recovery solves and (M5) the stranded time and its strand routes.
`BossMechanics.Bots.ForceLeaks = N` (debug only, never on a live realm) proves the leak detectors fire: the lock lets
the blocks they can see through (a foreign mover, a cast-time spell or item in Escape or Hold, a look-away turn) until
each detector has counted N since the counters' last reset, and every leak is logged as `lock leak in ...`. Passes
are counted per candidate judged, so a kind with many passes and no leak over a whole run points at a blind detector.

With `Debug = 1`, each solve logs the pass that found the plan and why the rest failed: candidates kept, probes (off
the navmesh, snapped), path calls without a path, ends unsafe at arrival, paths crossing a hazard that holds the bot
or another one, passes cut short by `MaxPathChecks`; and for the navmesh calls the accepted ones (INCOMPLETE, end
moved) and the rejected ones by path type flag (NOPATH, NOT_USING_PATH, SHORT, SHORTCUT, FARFROMPOLY_START, other,
empty) and by end distance (more than 3 yd off). `.mech bots` then adds the same counts summed per bot ("debug solve",
"debug nav"). Nothing of this is counted or formatted with `Debug = 0`.

A late arrival is an escape whose bot still stood inside a hazard's exact hitbox (no margin) once one of that hazard's
windows there had started, counted once per escape. Reaching the target after the window opened is not late: the
target often lies well past the edge. Most late arrivals are Fallback escapes, late by construction (nothing on time
existed); a late clean Move points at reaction time (the view seen late, a solve deferred by the per-map budget, a
stuck re-solve).

### Limits

- No navmesh on a map: every path check fails, so the solver falls back to `Fallback` / `NoPath` (logged once per bot
  and mechanic; NoPath then stays put, no line can be proven). The probe cannot tell walls apart there and lets every
  candidate through to the path call.
- A reduced-margin path passes 0.25 yd from a hazard's edge (plus the anchor's drift). Grace crossings are still
  measured at the full margin, so a gap the reduced pass rejects (narrower than about 0.5 yd) stays closed: a bot
  boxed in by overlapping mines holds, or crosses under grace when the mines allow it.
- Fallibility hides a player kind as a whole (the bot does not notice the Spread or the Soak); tank and parking tasks
  are never hidden.
- Actions run through `PlayerbotAI::DoSpecificAction` (chat `do`, `move to loot` from item use, pull pre-actions) skip
  every multiplier, so the lock cannot stop them; engine reactions (knockback, teleport acks) are not actions.
- The lock knows a cast by `CastSpellAction` (and items by `UseItemAction`). A plain `Action` that calls `CastSpell`
  itself can still start a cast-time spell in Hold; the waker breaks it, at most once per 500 ms window (M4 class
  audit).
- Re-routing around a hazard is greedy, one hop at a time towards the end of the stock motion; when that finds
  nothing, the route search (M3) looks for a way around, including one that first leads away from the master (a
  U-shaped wall of mines). Its grid ignores walls until a leg fails on the navmesh (one retry), so a maze-like room
  may still hold a bot; a true enclosure holds it until the hazard ends or `HoldCapMs`, then it tries again.
- Tank facing and parking predict where a chasing unit stops (combat reaches + 0.5); the exact stop on a shortened
  path is not verified, `Park.DepthYd` absorbs it. A boss that turns on its own during a warning (not toward its
  victim) breaks the cone prediction (boss rule, STAGE-M3-HANDOFF §3.12).
- Look-away cannot stop a turn by a plain `Action` the audit did not list, or by `DoSpecificAction`; the face action
  turns the bot back on its next tick.
- Bots never steer their pets; Spread, RunOut and Bait no longer hit pets (decision §7.8), Zones still do. The lock
  does not hold pets either: a hunter's pet may teleport into a telegraph on Kill Command (34026) or charge or leap
  into one on Command I / II (201800 / 201801, its family's commanded spell). Mechanics target players only, so a pet
  in a hazard costs no failure (STAGE-M4-L-REPORT §8).
- Plain `Action`s that cast are not judged as casts (the lock sees `CastSpellAction`s): Paladin seals (20164, 20165,
  20166, 20375, 21084, 31801), auras and the aura swap (465, 7294, 19746, 19876, 32223); Shaman elemental summons
  (2062, 2894, 202272, 202273), imbues (8017, 8024, 8033, 8232, 51730) and attunements (202207-202210); Rogue poisons
  (203701-203706). Every one of them is instant today; a future cast-time one shows as `leakCasts` with its spell id.
- A bot released after a stuck escape stands where it is for up to 1.5 s, inside the hazard if that is where it got
  stuck (no navmesh way out); it heals and casts meanwhile.
- The barrage donut tests "stay in the hole" only while `SafetyMarginYd` < 1 (`MechanicBarrage.h`).

### Credits

The context registration and the strategy gate follow mod-dungeon-clear (Jared Wright, AGPL-3.0-or-later),
`DungeonClearModule` and `DcStrategyGate`; the solver's rule to validate path legs, not corners, and to validate a
target against the same band the trigger fires on is from its `DcHazard` (the route search validates its legs by the
same rule).

### Molten Core additions (BM-MC1)

Opt-in: `ClearBehind` and `healWeights`. With no such shape live and no such row, neither touches a bot. Host tests:
`tests/mcore_clear_behind_test.cpp`, `tests/mcore_heal_weight_test.cpp`.

Not opt-in: two rules of the same build changed for every fight that uses `Flee` or `Park`, the older dungeons too.

- **Flee**: a leg must end on walkable floor, and its way there may be at most 2 yd longer than the straight line.
  Before, a runner could be given a leg it had no spot for and stand still. Where no leg passes, the best remaining one
  is taken, as before.
- **Park**: only the bot the parked unit is on is let off the zone's other shapes and given the Parker task. Before, so
  was every bot that fought the unit. The exemption lapses for the moments the unit is on nobody or on somebody else.

| API | Kind | What |
| --- | --- | --- |
| `MechanicRef::ClearBehind(spec)` | option | bots stand where a flight away from the source crosses the fewest pools |
| `ClearBehind::Run(yd, lasts)`, `Throw(yd, lasts)` | spec | on the floor (the way counts), in the air (the landing) |
| `Mechanic::FlightEnd` | script | where a flight ends: yards, wall, and `Floor`, `Lava` or `None` |
| `Mechanic::DryFloorNear` | script | the dry floor nearest a point, clear of lava |
| `Mechanic::PoolsBehind` | script | how many pools a flight would meet now |
| `Mechanic::ClearBehindSpots` | script | the other plan: the script hands out one clean spot per player |
| `HealWeightEntry(aura, lossPct, weight, tankWeight)` | descriptor | `healWeights`: healers rank by what a heal lands |

```cpp
// Everyone runs 21 yd away from him in 6 s: the bots hold a spot with clean floor behind it.
Mechanic::Circle(me, Anchor(me), 60.f, 6000ms).NoTelegraph().ClearBehind(ClearBehind::Run(21.f, 3000ms));
// The carrier is thrown 20 yd at the hit: it picks its landing, the others dodge the circle as always.
Mechanic::Circle(me, target, 6.f, 2000ms).AnchorOn(target).Damage(40.f).ClearBehind(ClearBehind::Throw(20.f));
// Heals on a carrier lose 10% a stack: at 10 stacks healers pass it over.
d.healWeights.emplace_back(SPELL_CURSE, 10.f);
```

- **Order of the rule** (`ClearBehind::Cost`): the number of pools met first (60 each, depth at most 10 in all), then
  lava at the end (50) or no floor (90), then the walk. A wall ends a run, so a back to a wall is often best.
- **Task**: a shape nobody carries gives everyone it takes a `Thrown` task: hold the clean spot until the resolve. The
  spot is looked at again every 0.75 s and solved again only when its cost rose, the bot moved or 3 s passed.
- **What counts as a pool**: live `ZoneSet` circles, persistent zones and mines the bot has seen. A pool the script
  never registered is invisible to it.
- **Caps**: 96 circles (the nearest) and 16 other shapes a flight, 2 flights a bot, 12 ground reads a solve (13 with two
  flights). Solves stay inside the budget every bot shares.
- **Thrown bots stop at lava**: the core clips a bot's knockback to the dry navmesh, a client flies on into the lava.
  Judge a landing with `FlightEnd` at the throw, not by where the body ends.
- **Heal rank**: only the order `PartyMemberToHeal` picks in changes, never a health read. Whoever the owner is on
  keeps its rank unless `tankWeight` is set. So does the off tank: a player with a tank spec whom a tracked unit of the
  encounter is on, if the script tracks its adds (`Mechanic::TrackUnit`). A damage dealer with an add on it ranks by its
  stacks. Of two encounters that weigh one carrier the larger loss counts. Needs mod-playerbots with
  `ai::health::SetHealRankHook`.

## Config

`conf/mod_boss_mechanics.conf.dist`, read at startup and on `.reload config`:

| Key | Default | What |
| --- | --- | --- |
| `BossMechanics.Enable` | 1 | 0 refuses every registration |
| `BossMechanics.Debug` | 0 | logs every resolve, failure and the map tick diff |
| `BossMechanics.ReferenceHealth.Rows` | `20:1300:1290 60:3670:3710 60h:4120:4110` | keyed rows (E3 measurement) |
| `BossMechanics.ReferenceHealth.MapLevels` | `36:20 36h:60` | `mapId[h]:level` content level pins, per difficulty |
| `BossMechanics.ReferenceHealth.EntryKeys` | `6109:60h 12397:60h` | `entry:level[tier]` content keys by owner entry |
| `BossMechanics.ReferenceHealth.MapTiers` | `309:60h 309h:60h` | `mapId[h]:level[tier]` content keys per map |
| `BossMechanics.Telegraph.FollowMode` | 0 | 0 spline step, 1 MoveFollow, 2 teleport |
| `BossMechanics.Telegraph.FollowIntervalMs` | 200 | follow interval (min 50) |
| `BossMechanics.Telegraph.Lift` | 0.3 | height above the highest ground sample (yd; GroundSnap 0: above the anchor) |
| `BossMechanics.Telegraph.GroundSnap` | 0 | 1: each marker stands Lift above the highest floor under it |
| `BossMechanics.Telegraph.GroundSampleYd` | 2 | ground sample spacing under a marker (min 0.5) |
| `BossMechanics.Telegraph.MaxPieceSpreadYd` | 0.75 | a static line piece spanning more height than this is cut |
| `BossMechanics.Telegraph.ShrinkProjectileLines` | 1 | shorten projectile markers behind the projectile |
| `BossMechanics.Telegraph.Fill` | 1 | 0: no fill timer (the fill still shows a live zone; mines unchanged) |
| `BossMechanics.Telegraph.FillStepMs` | 150 | longest fill step (min 50) |
| `BossMechanics.Telegraph.FillStepYd` | 0.4 | fill edge moves at most this per step (>= 50 ms; 0 = fixed step) |
| `BossMechanics.Telegraph.FillLeadMs` | 150 | fill computed this far ahead (client scale blend; max 2000) |
| `BossMechanics.MaxActivePerMap` | 256 | registrations above it are refused with a warning |
| `BossMechanics.Telegraph.ZoneSetMarkerBudget` | 200 | ZoneSet rings per map; past it the oldest rings go (max 2000) |
| `BossMechanics.Telegraph.ZoneSetMarkerBudget.Maps` | "309:300" | per-map ring budgets, "map:budget" pairs (ZG GAP-1) |
| `BossMechanics.OpenWorld.CandidateRadius` | 100 | open world: farther from the owner never takes part (0 = map) |

## Ids

| Id | What |
| --- | --- |
| 205000 | Weakened (`spell_boss_mechanics_weakened`) |
| 205001-205007 | Mechanic Impact per school (205001 + school), `spell_boss_mechanics_resolve` |
| 205008 | Baited (drill): harmless dummy debuff, 10 stacks, 2 min; the drills' bait rotation aura (`rider=`, `aura=`) |
| 205009 | Marked (drill): harmless dummy debuff, 10 stacks, 2 min; the drills' selector (`marker` steps) |
| 205010-205023 | M5 descriptor stand-ins (`BossMechanicsIds.h`) |
| 205024 | Taunt Swap (drill): harmless tank swap debuff, 10 stacks, 15 s; the `taunt-swap` drill's debuff |
| 205025-205099 | spare (the module's block; `rider=` takes 205008-205099) |
| 300400 | Mechanic Marker (`npc_boss_mechanic_marker`) |
| 300401 | Mechanic Test Owner (`npc_boss_mechanic_marker`) |
| 300402 | Mechanics Training Dummy (`npc_boss_mechanics_dummy`, M4) |
| 91000-91895 | Marker displays: 91000 + 100c + offset + step (`Ids::MarkerDisplay`; c = color 0-8, `Color` order) |
| | offsets: disc 0, ring 1, timer ring 2, donut 3+j, donut outline 10+j, cone 17+j, cone outline 25+j, |
| | dashed ring 33, wide cones 34-39, arc band 40-93, 0.20 donut 94 (fill) and 95 (outline); +96..+99 spare |
| 92000-92856 | Line (fill) displays: 92000 + 100c + i, i = 0..56 (+57..+99 spare) |
| 93000-93856 | Line (outline) displays: 93000 + 100c + i |
| rest of 91000-93999 | spare (91990-91995: the asset script's opt-in diagnostics); the old slice 90500-90699 is free |

The spell and creature rows come from dbc-tools (`apps/dbc-tools/source/npcs/boss_mechanics.py`), the displays and
models from `apps/dbc-tools/patch_bossmechanics_markers.py`. A dungeon that wants its own combat-log name declares a
copy of the resolve spell bound to `spell_boss_mechanics_resolve` and passes it with `.Spell(id)`.

## Known limits (accepted for M1)

- Open world: player-picking kinds iterate the map's player list on each evaluation and keep those within
  `OpenWorld.CandidateRadius` of the owner. Correct, but on a continent with thousands of bots a long-lived mine still
  walks the whole list every map update (a grid search around the anchor would fix it if open-world bosses ever use
  mines).
- A line shorter than a quarter of its width draws a quarter of its width long (above).
- Combat link: a player hit while already in combat gets a combat reference to the marker that cast the hit and to
  the owner, until the marker despawns (encounter end despawns every marker; the owner is the boss anyway). The resolve
  spell has no initial aggro, so out-of-combat players are never put in combat. `.mech test` caveat: a tester already
  in combat (hitting a dummy) is linked to the test owner, which never evades, so they stay in combat until
  `.mech clear` (which drops it) or the test owner's 5-minute idle despawn.
- Hidden caster per pass: `NoTelegraph` mechanics and every Bait summon a hidden marker per resolve pass and despawn
  it right after the cast (a markerless projectile: one per tick while it passes; in dungeons each one also runs
  mod-autobalance's creature evaluation). Leak-free and fine for M1; the cheap upgrade (one hidden caster per mechanic,
  spawned at the commit and despawned with the markers) waits for the Pilot.
- AutoBalance: mod-autobalance scales damage by its **source**, the boss, and its never-modify list is hard-coded (no
  config key for spell ids), so adding 300400/300401 to `AutoBalance.DisabledID` does not help. Resolve hits inside
  dungeons stay AutoBalance-scaled until difficulties stage E0 turns AutoBalance off for 5-player maps (or a
  mod-autobalance fork edit adds 205001-205007 and the dungeon copies to its never-modify list). Check `dmg=`/`pct=`
  numbers in the open world only; the Pilot's damage percentages are not deterministic until E0.

## Spike checks (first in-game look, before the playtest)

| # | Check | If it fails |
| --- | --- | --- |
| S1 | A disc shows its texture through the display's skin | rerun the marker asset script with `--no-skins` |
| S2 | Blend 2 paints over the floor (not additive glow) | try blend 3 (alpha key) |
| S3 | Marker on the floor: no z-fighting, not hidden by bumps | `Telegraph.GroundSnap`, `GroundSampleYd`, `Lift` |
| S4 | `circle 2`, `circle 10`, `circle 40` match 2/10/40 yd (`.gps` at the edge) | fix the model radius |
| S8 | The outline appears at full size at once; the fill grows and meets it as the hit lands | `Telegraph.FillLeadMs` |
| S5 | `cone 20 3000` points where the GM faces | flip the texture orientation |
| S6 | No blob shadow, nameplate, name or selection circle on markers | CreatureModelData flags; unit flags |
| S7 | `circle 5 8000 anchor=target` on a moving bot is smooth; a cone turns with it | `FollowMode` 1, then 2 |
