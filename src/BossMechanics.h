/*
 * mod-boss-mechanics: public API for boss scripts and bots (STAGE-M1-HANDOFF §3.5, PLAN §3.1).
 *
 * Boss scripts register mechanics with the Mechanic:: free functions; each returns a MechanicRef, a short-lived
 * builder valid in the calling statement, whose options chain configures the mechanic. At the end of the statement
 * the ref commits (timing, random targets, mine cap, markers). Store the MechanicHandle it converts to, never the ref:
 *
 *     using namespace BossMechanics;
 *     MechanicHandle h = Mechanic::Cone(me, me, 60.f, 20.f, 2500ms, TankExempt::Yes).Damage(35.f).Weakened();
 *     Mechanic::Line(me, me, target, 3.f, 2000ms).Projectile(20.f).OutAndBack().ExcludeSourceEnd(5.f).Damage(30.f);
 *     Mechanic::Mine(me, pos, 4.f, 3000ms, 500ms).Cap(1, 3).Damage(40.f).Weakened();
 *     Mechanic::RoomFrame(me, frame).Lanes(Axis::X, { 3, 6.f, 6.f }, 2000ms)
 *         .Lanes(Axis::Y, { 2, 6.f, 6.f }, 2000ms).BurnCrossings(6000ms, 1000ms, 5.f)
 *         .Each([](MechanicRef& lane) { lane.Damage(25.f); });
 *
 * Boss scripts that call this must be compiled in the `modules` target (handoff §2.9).
 * Bots read the registry: Mechanic::Read(map) -> Registry const* (nullptr: nothing registered on this map).
 *
 * Misuse never asserts: an option that does not fit the kind, a size <= 0, a ladder miss on a marker, or an option
 * after the commit logs `module.bossmechanics` at WARN and is ignored (the hitbox always stays exact).
 */

#ifndef MOD_BOSS_MECHANICS_BOSS_MECHANICS_H
#define MOD_BOSS_MECHANICS_BOSS_MECHANICS_H

#include "BossMechanicsIds.h"
#include "MechanicGeometry.h"
#include "MechanicMath.h"
#include "MechanicProviders.h"
#include "MechanicAimOff.h"
#include "MechanicDepth.h"
#include "MechanicPools.h"
#include "MechanicRegistry.h"
#include "MechanicScreen.h"
#include "MechanicSearch.h"
#include "MechanicTogether.h"
#include "MechanicZoneSet.h"
#include <array>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

class Map;
class Unit;

namespace BossMechanics
{
    // Storable reference to a registered mechanic (a script member). id 0 = none / refused.
    struct MechanicHandle
    {
        uint32 id = 0;

        bool IsValid() const { return id != 0; }
        explicit operator bool() const { return IsValid(); }
        bool operator==(MechanicHandle const& o) const { return id == o.id; }
    };

    // A Zone's anchor and shape: Mechanic::Zone(me, Shapes::Circle(pos, 8.f), 3000ms).
    struct ZoneSpec
    {
        Anchor anchor;
        Shape shape;
        std::optional<Anchor> to;       // Line(from, to)
    };

    namespace Shapes
    {
        ZoneSpec Circle(Anchor const& at, float radius);
        ZoneSpec Donut(Anchor const& at, float inner, float outer);
        // A unit anchor turns with the unit (FollowFacing); a point anchor uses its orientation.
        ZoneSpec Cone(Anchor const& at, float angleDeg, float length);
        // Direction follows to - from live; the length is fixed at registration (distance between them then).
        ZoneSpec Line(Anchor const& from, Anchor const& to, float width);
        // Fixed facing (radians); a unit `from` moves the line but does not turn it.
        ZoneSpec LineFacing(Anchor const& from, float facing, float length, float width);
        // Blackfathom Deeps BM-B1 (F63): a circle of `radius` on `at` that spares its front arc of `frontArcDeg`
        // (centered on the facing): a rear cone of 360 - frontArcDeg, turning with a unit anchor. The tank in front
        // is never inside it (Old Serra'kis's Thrash). 30, 45 and 60 draw exactly (the wide cone markers 330, 315,
        // 300); an arc between them draws the next wider marker's cone (the drawn safe arc is the smaller one), and an
        // arc outside [30, 60] is clamped into it with a WARN.
        ZoneSpec CircleSparingFront(Anchor const& at, float radius, float frontArcDeg);
    }

    // Room-frame lanes: `count` lanes of `width`, gaps between neighbours >= minGap (random placement, uniform over
    // the valid layouts; when they cannot fit, even spacing and a warning).
    struct LaneSpec
    {
        uint32 count = 1;
        float width = 6.f;
        float minGap = 6.f;
    };

    // Maraudon BM-MA1 (F66; LaneBuilder::Pattern): `count` lanes of `width` tiled across `axis` from `start` (frame
    // coordinates, the low edge of lane 0), the 0-based indices in `closed` real, the rest open. Landslide's Avalanche
    // (five 14.0 yd lanes from the west edge, open lanes 1+4 of the design = indices 0 and 3):
    //     LanePattern{ .count = 5, .width = 14.f, .closed = PatternClosedFromOpen(5, { 0, 3 }) }
    struct LanePattern
    {
        uint32 count = 0;
        float width = 0.f;
        std::vector<uint32> closed;     // 0-based; an index >= count is ignored with a warning
        Axis axis = Axis::X;
        float start = 0.f;
    };

    class MechanicRef
    {
    public:
        MechanicRef() = default;                        // invalid (refused registration)
        MechanicRef(Map* map, uint32 id, bool commitOnDestroy = true);
        ~MechanicRef();                                 // commits (Registry::Commit) unless built without it
        MechanicRef(MechanicRef&& other) noexcept;
        MechanicRef(MechanicRef const&) = delete;
        MechanicRef& operator=(MechanicRef const&) = delete;
        MechanicRef& operator=(MechanicRef&&) = delete;

        bool IsValid() const;
        uint32 Id() const { return _id; }
        MechanicHandle Handle() const { return { _id }; }
        operator MechanicHandle() const { return Handle(); }
        ActiveMechanic const* Get() const;

        // damage (Zone, Frontal, Spread, RunOut, Bait, Jump)
        MechanicRef& Damage(float pctNonTank);          // % of reference non-tank health
        MechanicRef& TankDamage(float pctTank);         // % of reference tank health, for the tank only
        MechanicRef& FlatDamage(int32 flat);            // overrides the provider (tests)
        MechanicRef& School(uint8 school);              // SpellSchools 0..6 -> resolve spell 205001 + school
        MechanicRef& Spell(uint32 spellId);             // a dungeon's own copy of the resolve spell
        MechanicRef& Rider(uint32 spellId);             // cast on every unit hit
        // Spread, RunOut: a player inside several carriers' circles is hit once (a tick), not once per circle.
        MechanicRef& HitOncePerTick();
        // penalty (any kind but Soak)
        MechanicRef& Weakened();
        MechanicRef& WeakenedOncePerPlayer();           // implies Weakened()
        // timing (shape kinds; Persistent also Stack and Soak: judged at every tick; and, Scarlet Monastery F15,
        // Spread and RunOut: every carrier's circle judged at every tick, the rings kept on their carriers)
        MechanicRef& Persistent(Milliseconds duration, Milliseconds tick);  // tick 0: one resolve, then lingers
        MechanicRef& Projectile(float speed);           // Line only: resolves as the body passes (yd/s)
        MechanicRef& ProjectileUnit(Unit const* unit);  // track this unit instead of the computed position
        MechanicRef& OutAndBack(Milliseconds pause = Milliseconds(0));
        MechanicRef& Lifetime(Milliseconds lifetime);   // Mine: fizzles after this long armed-or-not (0 = never)
        MechanicRef& Cap(uint32 group, uint8 n);        // Mine: at most n live per group; the oldest fizzles
        // shape
        MechanicRef& ExcludeSourceEnd(float yd);        // Line
        MechanicRef& FacingOffset(float deg);           // Cone/Line
        MechanicRef& Rear();                            // = FacingOffset(180)
        MechanicRef& AnchorOn(Unit const* unit);        // shape kinds, Stack, Soak
        MechanicRef& FollowFacing();                    // unit anchor turns the cone/line with it
        MechanicRef& ZTolerance(float yd);
        // bot-facing
        MechanicRef& Eligible(Eligibility const& eligibility);
        MechanicRef& Order(Ordering const& ordering);   // Soak, Bait (Ordering::roleLast: Soak, F7)
        // Scarlet Monastery F2 (a Line Stack/Soak whose `to` end is a unit, Shapes::Line(from, to): Torment). Bots
        // only, except that the line is made at least `yd` long (in the registering statement: the marker shows it):
        // EndBacksOff: the `to` player's bot walks back along the line to `yd` from the source (when nearer) and holds
        // there, so the claimers fit between them; it is never a claimer or avoider of the line itself. The claimers'
        // region runs from the source to that end's planned spot.
        MechanicRef& EndBacksOff(float yd);
        // TankNearSource: a tank claimer's region is the first `yd` of the line from its source (the tank soaks at the
        // boss's end; the role is the role provider's: the owner's victim).
        MechanicRef& TankNearSource(float yd);
        // Scarlet Monastery F6 (any kind but a decoy): while this is active the bot tank of `source` (nullptr: the
        // owner) never walks round it to re-face it, though a group member's planned spot (a Spot inside the boss's
        // Frontal: Thorne's Sow carriers in his Prune cone) stands in a remembered frontal. Escapes, parking and
        // drag-out still move the tank. Bots only. Mechanic::HoldTankFacing holds without a mechanic.
        MechanicRef& HoldTankFacing(Unit const* source = nullptr);
        // Soak: among the live Soaks of this tag that set it too, a bot claims at most one (many small pickups at once,
        // Malicia's souls); without it each Soak ranks its claimers alone and one bot can claim them all.
        MechanicRef& OneClaimPerBot();
        // Soak (T1 world bosses F-1b): a candidate who is not eligible (excludeAuras, roles) keeps out of it like a
        // non-claimer, so a Twisted Reflection bearer or another Brand's bearer stands clear of a Brand share. The
        // Soak's own anchor never does (it carries the circle). Without it an ineligible player gets no task from it.
        // Bots only.
        MechanicRef& KeepOutIneligible();
        // Soak (Zul'Farrak F14): a bot healer is not offered it (never a claimer, so it keeps out of it) while the
        // shape lies farther than healer reach (HealDistance - 2, 36.5 yd) from the healer's nearest live group tank;
        // a claim it holds is kept until that passes reach + Assign::kHealerSoakReachKeepYd. Humans and the other
        // roles are unaffected; so the healer leash never fights the soak (a soul 60 yd out). Bots only.
        MechanicRef& HealerWithinTankReach();
        // Soak (Blackfathom Deeps BM-B1, F70): a bot is given a claim only while `cond` holds for it, judged on the
        // bot (its role from the role provider, its own stacks; MechanicBotCondition.h): Aku'mai's pools, a bot washes
        // at 3 Corrosion (heroic 4, the tank 5). Humans count as bodies whatever. Bots only.
        MechanicRef& ClaimAt(BossMechanics::BotCondition const& cond);
        // Soak (BM-B1, F70): an exclusive group's (OneClaimPerBot) Soaks are claimed best rank first (then the earlier
        // resolve, then the lower id); a rank <= 0 closes it (a dark pool: nobody is given a claim, alone or in a
        // group). Default 1. Change it live with Mechanic::SetClaimRank (the washes a pool has left). Bots only.
        MechanicRef& ClaimRank(int32 rank);
        // Soak (BM-B1, F70): while any live mechanic tagged `tag` is registered on the map (Aku'mai's Corrosive Blast
        // cone), no bot is given a claim on it unless it already stands inside (it keeps that one). Bots only.
        MechanicRef& NoClaimDuring(uint32 tag);
        // Soak, Maraudon BM-MA1 (F39; Lord Vyletongue's Barrage get-in, §7 #6 A): a timed get-in. A bot claimer keeps
        // out of the shape until its walk in must start to arrive `lead` before the resolve (ViewRules::
        // ClaimWindowOpenAt), then steps in and holds to resolveAt + `stay` (< 0: PostResolveHold, the plain window;
        // never longer), then leaves. Who claims (count, OneClaimPerBot, ClaimAt...) is unchanged. lead > 0. Bots only.
        MechanicRef& ClaimWindow(Milliseconds lead, Milliseconds stay = Milliseconds(-1));
        // Soak with a ClaimWindow (F39): the Zone `zone` (the shelter's own: Vyletongue's smoke cloud, and a bots-only
        // keep-off ring round it) is not hot for this Soak's claimer while its window is open (Solver::LiftForClaim);
        // everyone else still sees it. Repeat for more Zones. A ZoneSet id lifts every circle of the set: lift a
        // single Zone. Bots only.
        //     auto cloud = Mechanic::Circle(me, Anchor(pos), 6.f, 0ms).Persistent(30s, 1000ms).Tag(VY1);
        //     Mechanic::Soak(me, Anchor(pos), 6.f, 1, 4000ms).OneClaimPerBot().ClaimWindow(1500ms, 250ms)
        //         .LiftForClaimer(cloud).Tag(VY2);
        MechanicRef& LiftForClaimer(MechanicHandle zone);
        // A Line(from, to) (Zone, Stack, Soak; BM-B1, F33): the length follows the live gap between its two anchors
        // (judge, bots and markers), not the gap at registration (Sarevess's heroic tornado links).
        MechanicRef& LiveLength();
        // Soak (Stratholme F-2b): when a pass with fewer bodies inside than the count posts the group MissedSoak.
        // Default EveryPass; a lasting Soak judged every pass wants OnChange (the first short pass, then again only
        // after a full one) or Never (the cost is elsewhere). Judge::PostMissedSoak.
        MechanicRef& MissedSoak(BossMechanics::MissedSoakMode mode);
        MechanicRef& Count(uint8 n);                    // Spread, RunOut, Quiet: n random eligible targets
        MechanicRef& Targets(GuidSet const& players);   // Spread, RunOut, HoldStill
        MechanicRef& SelfTrigger(uint32 auraSpell, uint8 minStacks);    // Spread, RunOut
        // Spread/RunOut, after SelfTrigger (Sunken Temple CLEAR2): a plague the aura carries, re-registered while
        // anyone carries, that only jumps to clean players (the Avatar of Hakkar's Corrupted Blood). A bot carrier does
        // not hold its spot for it (it chases, strands and keeps its role band; Watch still keeps its circle off clean
        // allies), and carriers ignore each other's circles, so they can soak together. Without it a carrier holds
        // its spot to the window's end and keeps every eligible player, carriers too, out of its circle. Bots only.
        //     Mechanic::Spread(me, 5.f, 2000ms).SelfTrigger(SPELL_PLAGUE, 1).Contagion().NoTelegraph().Tag(AV1);
        MechanicRef& Contagion();
        // Stormwind Stockade BM-S (F33; Spread only, auraSpell non-zero, in the registering statement): each player's
        // circle is the Spread's radius + perStackYd x the player's stacks of auraSpell (any caster), read whenever it
        // is judged, drawn or planned (maxYd > 0: never above it; never below SpreadRange::kMinRadiusYd). A pair of
        // players uses the larger of their two radii (§7 #22 A): the resolve, ContainsPoint, each carrier's ring and
        // the bots all use it. Hamhock's heroic Static, 8 yd + 1.2 yd per stack (§7 #19 A):
        //     _static = Mechanic::Spread(me, 8.f, 2000ms).Persistent(kFightLong, 500ms).RadiusPerStack(SPELL_STATIC,
        //         1.2f).NoFillTimer().Tag(HH3);
        // A script's own jump test: Mechanic::SpreadReaches(me, _static, struck, next).
        MechanicRef& RadiusPerStack(uint32 auraSpell, float perStackYd, float maxYd = 0.f);
        MechanicRef& From(MeasuredFrom from);           // RunOut
        MechanicRef& TankExempt();                      // shape kinds; a cone Zone becomes a Frontal
        // Stack: no anchor; each eligible player needs `minOthers` eligible players within the radius (Assembly).
        MechanicRef& Cluster(uint8 minOthers);
        MechanicRef& Radius(float yd);                  // Bait: the landing circle (default: the picked player only)
        MechanicRef& Tolerance(float yd);               // HoldStill: movement allowed in the window (default 0.3)
        // HoldStill, Razorfen Kraul BM-R1 (F52; the Blind Hunter's heroic silence): moving, attacking and casting all
        // fail it. The server also posts `Acted` (same ledger, one failure per player) for a listed player casting,
        // swinging or shooting, its pet or guardian attacking or casting, or completing any cast in the window
        // (instants too; not triggered ones, not totems'). Bots hold still and act as in a Quiet NoAttack window (no
        // cast, no swing; a cast running into it is broken) and stop their pets. Set it before the window opens.
        MechanicRef& Strict();
        // Shape kinds: the tank should hold `unit` (nullptr: the owner) inside this shape. Bots only.
        MechanicRef& Park(Unit const* unit = nullptr);
        // Park, with the tank standing inside the shape too (a safe zone the tank leads the unit into: a rolling
        // front's slice, Mechanic::FrontSafe) instead of outside it pulling the unit in. Bots only. Not on a front.
        MechanicRef& ParkTogether(Unit const* unit = nullptr);
        // Dire Maul BM-D1 (F18), after Park or ParkTogether: the parked unit's stop must also clear every lasting
        // hazard by Park.DepthYd, as a drag-out's does (pools, persistent walls; the parked zone itself aside), so
        // the tank parks it inside this shape and out of every pool at once. Bots only.
        MechanicRef& ParkClear();
        // Shape kinds anchored on a player (AnchorOn) or aimed at one (a line's `to` end): where that player's bot
        // carries the shape before it lands (DropSpotRule, MechanicRegistry.h; Stratholme X2). Bots only.
        MechanicRef& DropSpot(BossMechanics::DropSpotRule const& rule);
        // Any kind but a decoy: while this is in a bot's view and its owner fights the bot, the bot's planned spots
        // keep these hard bounds (a room's walls, its doors kept out; SpotBounds, MechanicRegistry.h; Stratholme
        // F-1b). A Park's boss stop keeps them too. Bots only.
        MechanicRef& Within(BossMechanics::SpotBounds const& bounds);
        // telegraph and bookkeeping
        MechanicRef& Color(BossMechanics::Color color);
        MechanicRef& Tag(uint32 tag);
        MechanicRef& NoTelegraph();
        MechanicRef& NoFillTimer();                     // outline only until the danger is live (no growing fill)
        // Zone/Frontal, not a mine, in the registering statement: drawn only as the warning; the markers go when it
        // resolves (a Projectile: when it sets off) and the hitbox goes on. For a danger its own body shows from then
        // on (Archaedas's marching statues). Bots are unchanged (they read the registry).
        MechanicRef& WarningOnly();
        // Any kind that draws, in the registering statement (Zul'Farrak F11, §7 #48): its markers carry invisibility
        // of `type` (InvisibilityType 0-11; Zum'rah's spirit world: 11), so only players with a detect aura
        // (SPELL_AURA_MOD_INVISIBILITY_DETECT) of that type see them. The hitbox, the resolve (cast from a hidden
        // caster) and the bots (they read the registry) are unchanged.
        MechanicRef& SeenOnlyWith(uint8 invisibilityType);
        // Wailing Caverns BM-W1 (F18, rule 78), any kind, in the registering statement, mask non-zero: its markers
        // (outlines, fills, carrier rings, pools, zone-set rings) and its hidden resolve caster are created in `mask`
        // instead of the owner's phase, and a unit in none of its phases is never eligible (the resolve, every pick,
        // the bot view and tasks). The Shared Dream: a dream-only shape PhaseMask(2) with Eligible{auraSpell DREAMING,
        // minStacks 1}; an awake-only one PhaseMask(1) with excludeAuras {DREAMING}; a both-world one PhaseMask(3).
        // Unset: the owner's phase, no phase filter (as before).
        MechanicRef& PhaseMask(uint32 mask);
        // Zone/Frontal, not a mine (Judge::DecoyFits), in the registering statement: drawn exactly like a real one,
        // but its resolve hits nobody (no damage, failure, Weakened, rider or onHit; onResolve fires with no hits)
        // and bots never see it, so they treat its ground as safe (Jandice's heroic fake sigil).
        MechanicRef& Decoy();
        // Zone/Frontal, not a mine or a decoy (Judge::LethalFits), in the registering statement: bots never plan a way
        // across it, not in the reduced-margin pass, not under a grace, not as a Fallback, and see it from the moment
        // it registers (hot through its warning too). For the kit's LethalWall (Stratholme X4). Bots only.
        MechanicRef& Lethal();
        // Crossing (Gnomeregan fallout fix E; crossable by default since bot-pool-crossing A): with no clean way, a
        // bot's route into a hard region or to the melee ring, and the tank's drag-out, may walk through a standing
        // ground zone for at most Route.CrossLastingMs / Park.ClipMaxMs (and only while the bot's health stays above
        // Route.CrossMinHealthPct after the ticks it would take), priced by the time inside. Bots only. By default a
        // zone is crossable when it is a persistent shape kind on a point (not on a unit), not lethal, a mine, a
        // projectile, a front or a decoy (the structural rule), and its only cost is the registry's damage: it deals
        // some (a telegraph-only zone's cost is the script's), no Weakened, no rider spell
        // (ViewRules::CrossableByDefault). Crossable() is an explicit yes for a zone the default refuses only for its
        // cost (no registry damage, Weakened or a rider: a script reviewed it, Viscous Fallout's slow, Tuten'kash's
        // strands); it never overrides the structural rule or NoCross().
        MechanicRef& Crossable();
        // Any shape kind, in the registering statement: bots never cross it (a zone whose hit does more than damage
        // through onHit or the script: a stun, a root, a knockback, a stacking debuff, an add hatched inside, a
        // ledger failure the design punishes, a "never stand here" design). Wins over Crossable(). Bots only.
        MechanicRef& NoCross();
        // A shape kind anchored on a unit with followFacing whose turn the script drives at a known rate (a kit light,
        // its future already registered as look-ahead zones): the bots see it at the unit's facing alone, not fanned
        // to +-FacingSlackDeg for a jittering frontal. BFD CLEAR2 (2026-12-13): the fan left Ghamoo-ra's jet no way
        // out (every exit read deeper in a side pose). Never set by default. Bots only.
        MechanicRef& ExactFacing();
        // Dire Maul BM-D2 (F60; a Zone circle anchored on a unit, no mine, decoy or lethal; MechanicFlee.h): its
        // eligible bot is a runner. It does not step out of the circle (a chaser faster than it closes any such spot);
        // it runs legs away from the anchor, round spec.blockers, toward spec's units, never standing while the chaser
        // closes. Every flee zone on one runner is one plan (each anchor a chaser: a squad's chase). Bots only.
        //     Mechanic::Circle(me, Anchor(me), 5.f, 2000ms).Persistent(30s, 500ms).Eligible({ .carriers = { mark } })
        //         .NoTelegraph().Flee(Flee::Spec().Blockers(kPillars).TowardRoles(Flee::kTowardRanged)).Tag(GF1);
        MechanicRef& Flee(BossMechanics::Flee::Spec spec);
        // Molten Core BM-MC1 (F17; MechanicClearBehind.h): at the resolve everyone it takes is sent spec.yards straight
        // away from the unit the shape sits on (carried: the owner; or spec.From): ClearBehind::Run along the floor
        // (Magmadar's Panic), ClearBehind::Throw through the air (Ragnaros's Hand and Wrath). The bots then stand where
        // the ground behind them is clean: the fewest pools and traps on the way (Run) or at the landing (Throw), then
        // no lava at its end, then the nearest; with their back to a wall when that is best. Any lasting circle,
        // ZoneSet, mine or patch the bot has seen counts. Two uses:
        //   - a Zone (any size) nobody carries: a hint for the eligible inside it. The bots do NOT dodge it; they hold
        //     their spot for it. Register it as early as the bots should start looking (Panic: 6 s), NoTelegraph when
        //     the script draws its own warning:
        //     Mechanic::Circle(me, Anchor(me), 60.f, 6000ms).NoTelegraph().ClearBehind(ClearBehind::Run(21.f, 3000ms));
        //   - a shape a player carries (AnchorOn a player, a line to one, Spread, RunOut): its carrier picks such a
        //     spot, the others dodge the shape as before:
        //     Mechanic::Circle(me, target, 6.f, 2000ms).AnchorOn(target).Damage(40.f).Tag(RG3)
        //         .ClearBehind(ClearBehind::Throw(20.f));
        // It moves nobody (the script throws at the resolve). Not on a mine, a decoy, a front, a lethal, a Flee zone,
        // a ZoneSet or a Persistent shape. Bots only. Without it no bot decision changes.
        MechanicRef& ClearBehind(BossMechanics::ClearBehind::Spec const& spec);
        // A lethal one whose owner's strike spares pets and guardians (the kit's LethalRing with pets = false): a bot
        // with a pet keeps no extra pet margin from it (ViewRules::LethalPetExtraYd; Blackrock Spire F-3). Bots only.
        // A players-only lethal one (Eligible playersOnly) is treated as sparing pets too: an owner whose own strike
        // hits pets must not set playersOnly.
        MechanicRef& SparesPets();
        // Uldaman BM-U (F34; any kind but a decoy, in the registering statement): the bots' region for this one is
        // taken in turn with the owner's other InTurn mechanics: while one of them whose window ends before this one's
        // opens is live, this one waits (Solver::Region::ordered), so bots serve the earliest window and then plan the
        // next from where they stand. Two to four Hides 3 s apart (the Ancient Stone Keeper's Veering Gale) each get a
        // spot behind their own pillar in turn, where without it every bot breaks one of them at once. An InTurn Hide
        // also costs each player's walk from their spot behind the owner's latest earlier InTurn Hide. Windows that
        // overlap still bind together. Only the same owner's InTurn mechanics order each other (Solver::Region
        // orderGroup): another encounter's never wait behind them. Bots only.
        MechanicRef& InTurn();
        // Gnomeregan HEROIC-12 fix A (a Stack or a Soak, in the registering statement): a Stack missed is worse than
        // any hazard on the way in (Thermaplugg's Big One: 100% to each player unshared). With no clean spot in it, the
        // bots' Fallback still goes inside, to the spot with the least time in the hazards' hitboxes, instead of
        // holding a hazard-free spot outside (Solver::Region::mustMeet). A walk that would set a mine off (more than
        // its grace in the trigger) ranks after every other spot, outside included: a mine in the disc hits the stack.
        // On a Soak (Wailing Caverns CLEAR1: Lady Anacondra's dream seeds and portal) it is the claimer's region that
        // must be met. Only for a bot whose sole live hard regions are MustMeet ones and that carries no live RunOut or
        // Spread: a claimer of a Soak without it keeps its claim and a carrier keeps away, as without it. A spot
        // outside the hard bounds always misses it. Never set by default. Bots only.
        MechanicRef& MustMeet();
        MechanicRef& OnHit(std::function<void(Unit* hit)> fn);
        MechanicRef& OnResolve(std::function<void(ResolveResult const&)> fn);
        // Zul'Gurub BM-Z1, Quiet only (MechanicQuiet.h): inside the window the listed bots do nothing aimed anywhere
        // (no spell, instants and heals included, no item, swing, shot, taunt, kick or pass throw) and stop their
        // swing; NoAttack's movement actions are refused too unless AllowMove (the Gaze: moving is safe). The server's
        // judge counts a swing or a shot as acting too. Settable until the window opens.
        MechanicRef& NoAttack();
        MechanicRef& AllowMove();

    private:
        // The mechanic if `fits` (warns otherwise); also warns when called after the commit and `visual`.
        ActiveMechanic* Edit(char const* option, bool fits, bool visual = false);

        Map* _map = nullptr;
        uint32 _id = 0;
        bool _commit = true;
    };

    // Zul'Gurub BM-Z1 (Mechanic::AddKillTogether): the units that must die together and how the bots hold them.
    struct KillTogetherSpec
    {
        std::vector<ObjectGuid> units;  // the group (2 to 8: Thekal, Lor'Khan and Zath; a cycle's three Sons)
        int8 priority = 1;              // their kill order (the boss is 0)
        Who who = Who::Dps;             // the bots that pick them (tanks keep their own unless named)
        float levelPct = 10.f;          // a member more than this below the healthiest other is not picked
        float floorPct = 0.f;           // > 0: hold each at this floor until all are there (or one dies)
        // Zul'Gurub BR-TK (both 0: off, as before):
        float evenPct = 0.f;            // > 0: the healthier first once two are this far apart (TargetEntry::Even)
        float levelHoldPct = 0.f;       // > 0: `who` bots ignore a member more than this below the healthiest other
                                        // (Together::LevelHeld; the backstop for a bot whose pick cannot level it)
    };

    class LaneBuilder
    {
    public:
        LaneBuilder() = default;                        // invalid (no owner)
        LaneBuilder(Map* map, ObjectGuid owner, uint32 laneSetId);
        ~LaneBuilder();                                 // commits every lane and cell it made
        LaneBuilder(LaneBuilder&& other) noexcept;
        LaneBuilder(LaneBuilder const&) = delete;
        LaneBuilder& operator=(LaneBuilder const&) = delete;
        LaneBuilder& operator=(LaneBuilder&&) = delete;

        // `count` lanes running along `axis`, random offsets across the frame.
        LaneBuilder& Lanes(Axis axis, LaneSpec const& spec, Milliseconds warn);
        // Lanes of `width` covering the frame across `axis`, all but one random lane (Bloodlines).
        LaneBuilder& ExceptOne(float width, Milliseconds warn, Axis axis = Axis::X);
        // After ExceptOne: its free lane is marked too, as a Decoy() with that call's warning and lane color (heroic
        // Bloodlines: every lane marked, one harmless). It draws only the part of the free lane no real lane covers
        // (DecoyLaneStrip), so it tiles with its neighbors like a real lane. The lane set keeps the whole free lane
        // as free (the bots' safe lane); the decoy is in Handles() and Each() (harmless there). Once per ExceptOne;
        // without one before it, a warning and nothing.
        LaneBuilder& DecoyFree();
        // Maraudon BM-MA1 (F66): k of n tiled lanes (LanePattern above; pure rules PatternLanes, MechanicMath.h). Each
        // closed lane is a real lane (a Zone Line, as Lanes'); each open one goes into the set's freeLanes (the bots'
        // safe lanes, walked by the solver; nothing drawn). A lane past an edge of the frame is clipped to it, one left
        // with less than kPatternMinLaneYd inside is dropped (a warning either way); the part of the frame past the
        // last lane is plain floor (Landslide's heroic sixth row). Call it once per axis for two frames on one set
        // (heroic From Every Wall: the second axis draws in crossLanes; BurnCrossings is optional). Each() reaches
        // every lane made so far; PatternLane(axis, i) names one lane of the last Pattern on that axis.
        LaneBuilder& Pattern(LanePattern const& pattern, Milliseconds warn);
        // The lane of index `index` made by the last Pattern on `axis`: its handle, or an invalid one (id 0) when that
        // lane is open, dropped or no Pattern ran on the axis. For per-lane options after the call (a boulder per lane:
        //     MechanicRef lane(map, lanes.PatternLane(Axis::X, i).id, false); lane.ProjectileUnit(boulder);).
        MechanicHandle PatternLane(Axis axis, uint32 index) const;
        // A persistent cell at every crossing of an X lane and a Y lane of this set (L10). Cells draw in the
        // encounter's `cells` color and show only their outline until they burn (NoFillTimer). Lanes laid along the
        // set's second axis draw in its `crossLanes` color.
        LaneBuilder& BurnCrossings(Milliseconds duration, Milliseconds tick, float pct);
        // Options on every lane and cell made so far (damage, Weakened, tag, color...).
        LaneBuilder& Each(std::function<void(MechanicRef&)> const& fn);

        uint32 Id() const { return _laneSet; }
        std::vector<MechanicHandle> Handles() const;

    private:
        // `drawn`: the part the marker draws when it is narrower than the lane (ExceptOne's last lane).
        uint32 AddLine(LanePlacement const& place, Milliseconds warn, Milliseconds resolveAt,
            LanePlacement const* drawn = nullptr);
        // Lanes [firstNew, end) of this set run along `axis`: when the set already has lanes on the other axis, they
        // take the encounter's crossLanes color.
        void ColorSecondAxis(Axis axis, std::size_t firstNew);

        // The last ExceptOne's free lane, for DecoyFree: the strip to draw, its warning, and the index in the set's
        // lanes of that call's first real lane (its color is the decoy's).
        struct FreeLane
        {
            LanePlacement place;
            Milliseconds warn{ 0 };
            std::size_t firstLane = 0;
        };

        Map* _map = nullptr;
        ObjectGuid _owner;
        uint32 _laneSet = 0;
        std::vector<uint32> _created;
        std::optional<FreeLane> _free;
        // BM-MA1: the last Pattern per axis (X = 0, Y = 1), index -> mechanic id (0: open or dropped).
        std::array<std::vector<uint32>, 2> _pattern;
    };
}

// Script API (PLAN §3.1 sketch). `owner` is the encounter: usually the boss (`me`).
namespace Mechanic
{
    using BossMechanics::Anchor;
    using BossMechanics::MechanicHandle;
    using BossMechanics::MechanicRef;

    // encounter (implicit at the owner's first registration; ends on death, evade, despawn, boss state)
    void BeginEncounter(Unit* owner, BossMechanics::EncounterOptions const& opt = {});     // palette, bossStateId
    void EndEncounter(Unit* owner);

    // zones
    MechanicRef Zone(Unit* owner, BossMechanics::ZoneSpec const& spec, Milliseconds warn);
    MechanicRef Circle(Unit* owner, Anchor const& at, float r, Milliseconds warn);
    MechanicRef Donut(Unit* owner, Anchor const& at, float inner, float outer, Milliseconds warn);
    // Anchored on `source`, turning with it. TankExempt::Yes makes it a Frontal (the victim of `source` when it is a
    // creature, else the owner's victim, is never hit).
    MechanicRef Cone(Unit* owner, Unit* source, float angleDeg, float length, Milliseconds warn,
        BossMechanics::TankExempt exempt = BossMechanics::TankExempt::No);
    MechanicRef Line(Unit* owner, Anchor const& from, Anchor const& to, float width, Milliseconds warn);
    MechanicRef Line(Unit* owner, Anchor const& from, float facing, float length, float width, Milliseconds warn);
    // Arms after `arm` (outline + growing fill, then the dashed ring); armed, a player inside for `grace` (or anyone
    // inside at arming) detonates it.
    MechanicRef Mine(Unit* owner, Position const& pos, float r, Milliseconds arm, Milliseconds grace);
    BossMechanics::LaneBuilder RoomFrame(Unit* owner, BossMechanics::RoomFrame const& frame);

    // player kinds (server resolve in M1, bot handling in M3)
    MechanicRef Spread(Unit* owner, float r, Milliseconds warn);      // everyone, or .Count(n) / .Targets()
    MechanicRef RunOut(Unit* owner, Unit* target, float r, Milliseconds warn);
    MechanicRef Stack(Unit* owner, Anchor const& at, float r, Milliseconds warn);
    MechanicRef Soak(Unit* owner, Anchor const& at, float r, uint8 count, Milliseconds warn);
    // Any shape (a lane: Shapes::LineFacing); drawn like a Zone in the get-in color.
    MechanicRef Stack(Unit* owner, BossMechanics::ZoneSpec const& spec, Milliseconds warn);
    MechanicRef Soak(Unit* owner, BossMechanics::ZoneSpec const& spec, uint8 count, Milliseconds warn);
    MechanicRef Bait(Unit* owner, BossMechanics::BaitRule const& rule, float othersRange, Milliseconds warn);
    // The listed players (empty: every eligible player) must not move during [now + warn, now + warn + window].
    MechanicRef HoldStill(Unit* owner, GuidSet const& players, Milliseconds window,
        Milliseconds warn = Milliseconds(0));
    MechanicRef Spot(Unit* owner, std::unordered_map<ObjectGuid, Position> const& spots, Milliseconds warn,
        float r = BossMechanics::Rules::kDefaultSpotRadius);
    // Stratholme X3 (Timmy's Jump Rope): a sweep over the shape at now + warn that hits every eligible player inside
    // who is on the ground then (players only; damage, Weakened, rider and onHit as a Zone). A player in the air is
    // spared: a client's jump (MOVEMENTFLAG_FALLING) or a bot's hop, which the bots time to land just after the
    // resolve (BossMechanics.Bots.Jump.*). Drawn like a Zone; onResolve's `cleared` lists who was in the air.
    MechanicRef Jump(Unit* owner, BossMechanics::ZoneSpec const& spec, Milliseconds warn);
    MechanicRef Jump(Unit* owner, Anchor const& at, float r, Milliseconds warn);
    // Blackrock Depths BD1 (Bael'Gar's Molten Furnace; MechanicHide.h, README "Hide"): at now + warn everyone eligible
    // within spec.rangeYd of spec.source (the owner when none is given) whom the source can see is hit (players only;
    // damage, Weakened, rider and onHit as a Zone). The judge is real line of sight (IsWithinLOSInMap from the source's
    // centre at spec.eyeHeight), so a game object with a collision model blocks it. spec.blockers are for the bots:
    // each eligible player gets a spot behind one, spread across them. No marker (the blockers are the tell); the
    // height band is the shape's zTolerance (default Hide::kDefaultZToleranceYd, `.ZTolerance()`); onResolve's
    // `cleared` lists who was hidden. Contains / ContainsPoint answer "the source sees it now".
    MechanicRef Hide(Unit* owner, BossMechanics::HideSpec const& spec, Milliseconds warn);
    // Scarlet Monastery F13 (Ironspine's heroic Glare; MechanicGaze.h, README "Gaze"): at now + warn everyone eligible
    // within spec.rangeYd of spec.source (the owner when none is given) who faces it, the source inside the player's
    // front arc of spec.arcDeg (default 180: the front half), is hit (players only; damage, Weakened, rider and onHit
    // as a Zone). The judge reads each player's facing at the resolve. Bots turn away from the source over the look
    // window ([resolve - spec.lead, resolve]; lead 0 = the whole warning), to the facing nearest their victim that
    // clears the arc, and hold their spot meanwhile. No marker (the cast and the emote are the tell). onResolve's
    // `cleared` lists who looked away. Contains: in range and (for a unit) facing the source now.
    MechanicRef Gaze(Unit* owner, BossMechanics::GazeSpec const& spec, Milliseconds warn);

    // Blackrock Spire WP-RF (rolling fronts, MechanicFront.h; README "Rolling fronts"). A Zone whose band rolls over
    // the floor from now + warn: everyone eligible it passes over is hit once (Damage, Weakened, School, Rider, OnHit
    // as any Zone; onResolve once, after the band has passed everything). The drawn front: the cone's outline (a wide
    // cone), the safe slice in the get-in color from the registration, and the band from the launch; a line front: the
    // lanes it sweeps, its gaps in the get-in color, and the wall. Not with Persistent, Projectile, OutAndBack,
    // FacingOffset, Rear, ExcludeSourceEnd, AnchorOn, Park or DropSpot.
    //
    //     ConeFrontSpec ring{ sliceBearing, 60.f, novaRadius, 45.f, 4.f, 8.f };   // slice, start, end, band, speed
    //     MechanicHandle h = Mechanic::ConeFront(me, novaSpot, ring, 2500ms).Damage(30.f).School(SPELL_SCHOOL_FIRE)
    //         .Weakened().Tag(3);
    //     Mechanic::FrontSafe(me, h, me, novaRadius + 12.f);       // the tank leads him into the slice
    //
    // ConeFront: `apex` is a point (its orientation is ignored); the band starts with its inner edge on startYd and the
    // front is over once that edge passes endYd. A ring of a sequence with a next ring sets nextTurnDeg (that ring's
    // turn, clockwise degrees): the bots' ring orbit waits at the side of the slice it turns to (WP-SF). LineFront:
    // `start` is the middle of the wall's start line; the wall is widthYd across, travels along spec.facing, and is
    // over once its back edge passes travelYd.
    MechanicRef ConeFront(Unit* owner, Position const& apex, BossMechanics::ConeFrontSpec const& spec,
        Milliseconds warn);
    MechanicRef LineFront(Unit* owner, Position const& start, BossMechanics::LineFrontSpec const& spec,
        Milliseconds warn);
    // A live front's safe slot for the bots: a Zone nobody is eligible for and nothing draws (the cone front's slice,
    // or the line front's gap `gap`), with ParkTogether(parked): the bot tank of `parked` (nullptr: the owner) leads it
    // into the slot and stands there with it. Live from now until the band's back edge has passed `untilYd` from the
    // apex or start line (0: the whole front), so a later ring's FrontSafe takes over once this band is past the tank.
    MechanicRef FrontSafe(Unit* owner, MechanicHandle front, Unit const* parked = nullptr, float untilYd = 0.f,
        std::size_t gap = 0);

    // ---- Molten Core BM-MC1 (F17, F20; MechanicClearBehind.h, MechanicFlightGround.h) ----
    // Where a flight of `spec` from `from` (default: where `who` stands) ends, straight away from `source`: how far it
    // gets (a wall stops it), the point, and what is there: Floor, Lava (slime too) or None. A Run follows the navmesh
    // floor and ends at its border; a Throw flies over gaps. Ask at the throw: the core stops a thrown bot at the edge
    // of the lava, a client flies on, so a script that burns bad landings judges both by this.
    //     ClearBehind::Probe const p = Mechanic::FlightEnd(player, me->GetPosition(), ClearBehind::Throw(20.f));
    //     if (p.ground == ClearBehind::Ground::Lava) ...
    BossMechanics::ClearBehind::Probe FlightEnd(Unit const* who, Position const& source,
        BossMechanics::ClearBehind::Spec const& spec);
    BossMechanics::ClearBehind::Probe FlightEnd(Unit const* on, Position const& from, Position const& source,
        BossMechanics::ClearBehind::Spec const& spec);
    // The dry floor nearest `p` with no lava within `clearYd`, at most `maxYd` off (nullopt: none): a trap, a splash, a
    // seed or a pool that must not land in or beside the lava.
    std::optional<Position> DryFloorNear(Unit const* on, Position const& p, float clearYd = 2.f, float maxYd = 12.f);
    // How many of the owner's encounter-map lasting pools, traps and patches a flight from `from` would meet now (walls
    // read): a script's own "was their ground clean" test.
    uint32 PoolsBehind(Unit* owner, Position const& from, Position const& source,
        BossMechanics::ClearBehind::Spec const& spec);
    // The script hands out the spots itself instead of the ClearBehind option: one clean spot per player, each apart
    // from the others (ClearBehind::Pick with walls and lava read; a player with no spot in the rule's band is left
    // out). At most ClearBehind::kMaxFlightChecks ground reads a player: call it once per warning, not every tick.
    //     Mechanic::Spot(me, Mechanic::ClearBehindSpots(me, players, me->GetPosition(), ClearBehind::Run(21.f)),
    //         6000ms, 2.f).NoTelegraph();
    std::unordered_map<ObjectGuid, Position> ClearBehindSpots(Unit* owner, std::vector<Player*> const& players,
        Position const& source, BossMechanics::ClearBehind::Spec const& spec,
        BossMechanics::ClearBehind::PickRule const& rule = {});

    // handles
    void Cancel(Unit* owner, MechanicHandle h);
    // Blackfathom Deeps BM-B1 (F70): a live Soak's claim rank (MechanicRef::ClaimRank; <= 0 closes it). False: no
    // such live Soak of this owner.
    bool SetClaimRank(Unit* owner, MechanicHandle soak, int32 rank);
    // Blackfathom Deeps BM-B2 (F60, rule 102): the pool floor under (x, y) in the depth volume over it on `on`'s map
    // (MechanicDepth.h: the Forgotten Pool), read from the vmap down from just under the surface, so the hall and the
    // walkway above are never seen. Depth::kNoFloor: no volume over (x, y), or no floor in its z range. A shape at
    // depth takes its z from it; Depth::Column(*Depth::VolumeOver(mapId, x, y), floorZ) gives a floor-to-surface
    // hitbox.
    float PoolFloorZ(Unit const* on, float x, float y);
    void Detonate(Unit* owner, MechanicHandle h);
    bool Contains(Unit* owner, MechanicHandle h, Unit const* who);                 // now
    bool ContainsPoint(Unit* owner, MechanicHandle h, Position const& p);
    // Stormwind Stockade BM-S (F33): a live Spread's radius for `player` (its RadiusPerStack rule on the player's
    // stacks now, else the Spread's radius; 0: no such live Spread of this owner), the range of a jump between two
    // players (the larger of their radii, §7 #22 A; 0: none), and whether a jump between them reaches now (2D within
    // the pair range and within the Spread's height tolerance; false: no such Spread or a unit missing). The same rule
    // the registry and the bots use; SpreadRange::Reaches (MechanicSpreadRange.h) is the pure form on plain numbers.
    float SpreadRadius(Unit* owner, MechanicHandle spread, Unit const* player);
    float SpreadPairRange(Unit* owner, MechanicHandle spread, Unit const* a, Unit const* b);
    bool SpreadReaches(Unit* owner, MechanicHandle spread, Unit const* a, Unit const* b);
    BossMechanics::PlayerLedger const* Failures(Unit* owner, ObjectGuid player);
    void OnFailure(Unit* owner, std::function<void(BossMechanics::FailureEvent const&)> fn);
    BossMechanics::Registry const* Read(Map const* map);                          // bots (M2)

    // boss descriptor (M5, STAGE-M5-HANDOFF §3.2; the model is MechanicDescriptor.h): what bots kick, dispel, purge,
    // focus and ignore. It lives on the owner's encounter (begun when needed) and goes with it; bots see a change on
    // their next tick (Registry::DescriptorRevision).
    //
    //     BossMechanics::Descriptor d;
    //     d.interrupts.push_back({ NPC_SNEED, SPELL_REPAIRS, 2 });
    //     d.interrupts.push_back({ 0, SPELL_TAZER, 1, 8000ms });
    //     d.targets.push_back({ NPC_SHREDDER, 0, 1 });
    //     Mechanic::Describe(me, std::move(d));
    //     Mechanic::NoteNextCast(me, SPELL_REPAIRS, GameTime::GetGameTimeMS() + 12s);   // from the script's scheduler
    void Describe(Unit* owner, BossMechanics::Descriptor descriptor);       // set or replace (a phase change too)
    void EditDescriptor(Unit* owner, std::function<void(BossMechanics::Descriptor&)> const& fn);    // in place
    void SetPhase(Unit* owner, uint32 phase);
    // `caster`'s next cast of `spellId` starts at `at` (absolute GameTime ms): the overload hold reads it before the
    // entry's `every` cadence. NoteNextCastIn takes the delay from now.
    void NoteNextCast(Unit* caster, uint32 spellId, Milliseconds at);
    void NoteNextCastIn(Unit* caster, uint32 spellId, Milliseconds in);
    // A script's own summon counts as a unit of the owner's encounter (casterEntry 0 interrupt entries); not despawned
    // at the encounter's end (the script's summon list owns it).
    void TrackUnit(Unit* owner, Unit* unit);

    // ---- Zul'Gurub BM-Z1 (HANDOFF §3.2.4) ----
    // Quiet (MechanicQuiet.h, README "Zul'Gurub additions"): the listed players (empty: every eligible player when the
    // window opens) must not cast during [now + warn, now + warn + window]. Bots start no cast that would run into it
    // and break one that would; NoAttack / AllowMove widen it to "do nothing but move" (the Gaze). The server posts
    // `Acted` for a listed player casting (NoAttack: or swinging) in it; onResolve fires once at its end, `hits` = who
    // acted. No marker (the cast bar and the emote are the tell).
    //     Mechanic::Quiet(me, GuidSet(), 0ms, 2500ms).Tag(JK2);                                  // the Shriek
    //     Mechanic::Quiet(me, watched, 6000ms, 3000ms).NoAttack().AllowMove().Tag(MK5);           // the Gaze
    MechanicRef Quiet(Unit* owner, GuidSet const& players, Milliseconds window, Milliseconds warn);
    // ZoneSet (MechanicZoneSet.h): one registry mechanic (a Zone) holding many lasting circles, ticking every
    // `spec.tick` over its live circles with the options of a Zone (Damage, School, Weakened, Eligible, Color, Tag,
    // OnHit, OnResolve). It lives until Cancel or its encounter ends. Bots see each circle near them as a hazard; each
    // circle draws one ring within BossMechanics.Telegraph.ZoneSetMarkerBudget rings per map (the oldest lose theirs).
    MechanicRef ZoneSet(Unit* owner, BossMechanics::ZoneSets::Spec const& spec = {});
    // Adds a circle of `radius` at `at` to the set: live from now + `warn` for `duration` (0: until removed). Returns
    // its id for ZoneSetRemove (0: refused: no such set, or a radius below ZoneSets::kMinRadiusYd).
    uint32 ZoneSetAdd(Unit* owner, MechanicHandle set, Position const& at, float radius, Milliseconds warn,
        Milliseconds duration = Milliseconds(0));
    bool ZoneSetRemove(Unit* owner, MechanicHandle set, uint32 circleId);
    // The set's circles (nullptr: no such live set). Read only; valid until the next registry change.
    BossMechanics::ZoneSets::State const* ZoneSetRead(Unit* owner, MechanicHandle set);
    // A taunt swap on a script event (F49: Mar'li's form change, Hakkar's drink, a watched tank under the Gaze): within
    // `within`, while `boss` (nullptr: the owner) is still on its victim now, another tank of a TauntSwapEntry naming
    // the boss taunts it off whatever the stacks (TauntSwap::Why::Event). Needs the entry (swapAtStacks 0: events
    // only).
    // False: no victim now, or the owner has no encounter map.
    bool TauntSwapNow(Unit* owner, Unit* boss = nullptr, Milliseconds within = Milliseconds(5000));
    // The three-way kill together (MechanicTogether.h; F23): a TargetEntry per unit (priority, who) leveled within
    // `levelPct` against the others, and with `floorPct` > 0 an Attacks hold per unit at that floor until every member
    // is there (or one dies). Writes into `d` (call it inside Describe / EditDescriptor).
    void AddKillTogether(BossMechanics::Descriptor& d, BossMechanics::KillTogetherSpec const& spec);

    // ---- Zul'Gurub BM-Z2 (HANDOFF §3.2.4; README "Zul'Gurub additions (BM-Z2)") ----
    // Search (MechanicSearch.h; Arlokk's hunt AR2): during [now + warn, + window] the searchers (spec.searchers, else
    // every eligible candidate) split spec.points into walking routes and sweep them; any player within findYd of a
    // hidden unit or point finds it (spec.onFound, once each). Bots read only their route, never the hidden thing.
    // It ends when everything is found (onResolve: `hits` = the finders) or at the window's end (onResolve, and a
    // group NotFound per thing still hidden). Options: Eligible, Within, Tag, OnResolve. No marker. Cancel ends it.
    //     Mechanic::Search(me, Searches::Spec().Points(points).HideUnit(me->GetGUID().GetRawValue())
    //         .OnFound([this](uint64, uint32, uint64 finder) { _foundBy = ObjectGuid(finder); }), 15s)
    //         .Eligible(notTheMark).Tag(AR2);
    MechanicRef Search(Unit* owner, BossMechanics::Searches::Spec const& spec, Milliseconds window,
        Milliseconds warn = Milliseconds(0));
    // The search's state (nullptr: no such live search of this owner). Read only; valid until the next registry tick.
    BossMechanics::Searches::State const* SearchRead(Unit* owner, MechanicHandle search);
    // Screen (MechanicScreen.h; Arlokk's pack AR6): during [now + warn, + window] the holders (spec.players, else the
    // eligible candidates but `mark`; the spec.slots nearest the Mark) stand evenly on a ring of spec.radiusYd round
    // `mark` and follow it. Bots only (no damage, no failure; ScreenRead's coverage measures it). Options: Eligible,
    // Within, Tag, OnResolve (at its end: `hits` = the holders, `count` = the coverage percent). It ends early when
    // the Mark dies or leaves the map.
    MechanicRef Screen(Unit* owner, Unit* mark, BossMechanics::Screens::Spec const& spec, Milliseconds window,
        Milliseconds warn = Milliseconds(0));
    BossMechanics::Screens::State const* ScreenRead(Unit* owner, MechanicHandle screen);
    // AR10: a Line aimed at a unit (its `to` end) stops following it: the far end stays where the unit stands now (the
    // spec's lock 2 s before the strike). The carrier's bot stops carrying it and dodges it like any lane. False: no
    // such live mechanic of this owner, or it has no unit `to` end.
    bool LockAim(Unit* owner, MechanicHandle lane);

    // ---- Zul'Gurub BM-Z3 (HANDOFF §3.2.4, §7 #22 A; README "Zul'Gurub additions (BM-Z3)") ----
    // The pool ledger (MechanicPools.h; Hakkar's pools HK1-HK4, HK10-HK12, HK18): one registry mechanic holding every
    // pool and its state (poisoned, spoiled, grown). A drink's Soak window sends every eligible bot into its assigned
    // poisoned pool and out again at the close; outside it the pools are hazards (a player in one is a Hit once per
    // entry; a holder of spec.holderAura holds its pool but for the drink). The ledger deals no damage: the script's
    // pool spell reads PoolAt or a pool's occupants. Options: Eligible (who soaks; the others only keep out), Color
    // (the poisoned ring; purple per VISUALS), Tag, OnResolve (each window's close: `hits` soaked, `cleared` missed,
    // `pass` the drink id), SeenOnlyWith. Lives until Cancel or its encounter ends.
    //     MechanicHandle pools = Mechanic::PoolLedger(me, Pools::Spec().CorruptAura(SPELL_CB, heroic)
    //         .OnDeck(deck)).Color(Color::Purple).Tag(HK3);
    MechanicRef PoolLedger(Unit* owner, BossMechanics::Pools::Spec const& spec = {});
    // A pool of `radius` at `at`, live (judged, a hazard) from now + warn. Its id (0: refused: no such ledger, a radius
    // below Pools::kMinRadiusYd, or Pools::kMaxPools pools). `source`: the unit that left it (the Son), for reading.
    uint32 PoolAdd(Unit* owner, MechanicHandle pools, Position const& at,
        float radius = BossMechanics::Pools::kDefaultRadiusYd, Milliseconds warn = Milliseconds(0),
        Unit const* source = nullptr);
    bool PoolRemove(Unit* owner, MechanicHandle pools, uint32 pool);       // boiled away (HK10)
    bool PoolSpoil(Unit* owner, MechanicHandle pools, uint32 pool, Unit const* by = nullptr);  // black (HK4)
    float PoolGrow(Unit* owner, MechanicHandle pools, uint32 pool, float yd);   // HK12; the new radius (0: no pool)
    bool PoolForCorrupted(Unit* owner, MechanicHandle pools, uint32 pool, bool on = true);     // normal HK4
    // A drink (HK1) drink.in from now: the window [at - lead, at - outBy], the drink [at, at + duration]. Its id.
    uint32 PoolsDrink(Unit* owner, MechanicHandle pools, BossMechanics::Pools::DrinkSpec const& drink);
    // The ledger (nullptr: no such live ledger of this owner). Read only; valid until the next registry tick.
    BossMechanics::Pools::State const* PoolsRead(Unit* owner, MechanicHandle pools);
    // The live pool holding `p` (a spoiled one first; nullptr: none): the Son drinking a pool, Venom, a hidden Mark.
    BossMechanics::Pools::Pool const* PoolAt(Unit* owner, MechanicHandle pools, Position const& p);
    // Kill spots on clean floor first (Pools::KillSpots on the spec's deck; z on the ground near the focus's).
    std::vector<Position> PoolKillSpots(Unit* owner, MechanicHandle pools, Position const& focus,
        BossMechanics::Pools::KillSpotRule const& rule);
    // The off tank's kill spot for `unit` (HK2): a Park circle of hold.radiusYd at `spot` for the unit's bot tank (as
    // the Venoxis and Thekal parks: NoTelegraph, tanks only, `bounds` as Within), the bots' attack hold on the unit at
    // or below hold.floorPct while it stands off the spot, and the ledger's watch: where it died (OffSpot, or a Hit
    // when it died in a pool: group failures). Returns the park (0: refused).
    MechanicHandle PoolKillSpot(Unit* owner, MechanicHandle pools, Unit* unit, Position const& spot,
        BossMechanics::Pools::KillSpotHold const& hold = {}, BossMechanics::SpotBounds const* bounds = nullptr);
    // The dives' aims (HK10, Pools::AimLanes; the aim points' z on the ground). The script sends each lane's target
    // there (Mechanic::Spot), aims the Line at it and LockAim's it before the dive.
    std::vector<BossMechanics::Pools::LaneAim> PoolLaneAims(Unit* owner, MechanicHandle pools, Position const& origin,
        BossMechanics::Pools::LaneAimRule const& rule);

    // Scarlet Monastery F6: the bot tank of `source` (nullptr: the owner) holds its facing (no tank-facing walk round
    // it) for `duration` (0: until ReleaseTankFacing or the owner's encounter ends). A later call replaces the time.
    // The per-mechanic form is MechanicRef::HoldTankFacing. Bots only.
    void HoldTankFacing(Unit* owner, Unit const* source = nullptr, Milliseconds duration = Milliseconds(0));
    void ReleaseTankFacing(Unit* owner, Unit const* source = nullptr);

    // reference health for a script's own spell (a SpellScript's damage, a custom DoT): `pct` percent of the row the
    // registry would pick for `owner` (its content key on its current map: difficulty, MapLevels pin, else its
    // level), non-tank health, or tank health with `tank`. Rounded and clamped exactly as Damage(pct) /
    // TankDamage(pct) (RefFlatFor, MechanicMath.h), so the same percent deals the same number. Call it while the
    // owner is on its map (at cast or hit time; never cache it across a map change); a null owner or one not in the
    // world returns 0 (DEBUG log). Deadmines, 15%: 195 normal, 618 heroic.
    //
    //     SetHitDamage(Mechanic::RefFlat(GetCaster(), 15.f));
    uint32 RefFlat(Unit const* owner, float pct, bool tank = false);
}

#endif
