/*
 * mod-boss-mechanics: data model and the per-map registry (STAGE-M1-HANDOFF §3.3, §3.5, §3.6).
 *
 * Threading (§2.1): one registry per map, stored in Map::CustomData and touched only on that map's update thread
 * (boss scripts, creature AI, bots, spells, map hooks) or on the world thread while no map updates (`.mech`). No locks.
 * Units are stored as ObjectGuid and resolved at use time; nothing here keeps a Unit/Player/Creature pointer.
 *
 * Writers: scripts through the Mechanic:: API (BossMechanics.h), the C2 hooks and `.mech`.
 * Readers: bots (M2/M3) through Registry const& and the evaluation helpers, which are the same code the resolve
 * filter runs.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_REGISTRY_H
#define MOD_BOSS_MECHANICS_MECHANIC_REGISTRY_H

#include "DataMap.h"
#include "Define.h"
#include "Duration.h"
#include "MechanicAimOff.h"
#include "MechanicClearBehind.h"
#include "MechanicClearLine.h"
#include "MechanicDescriptor.h"
#include "MechanicDropSpot.h"
#include "MechanicFlee.h"
#include "MechanicFront.h"
#include "MechanicGaze.h"
#include "MechanicGeometry.h"
#include "MechanicHide.h"
#include "MechanicHpTrace.h"
#include "MechanicJudge.h"
#include "MechanicJump.h"
#include "MechanicMath.h"
#include "MechanicPools.h"
#include "MechanicQuiet.h"
#include "MechanicRoleRules.h"
#include "MechanicScreen.h"
#include "MechanicSearch.h"
#include "MechanicSpreadRange.h"
#include "MechanicZoneSet.h"
#include "ObjectGuid.h"
#include "Position.h"
#include <functional>
#include <limits>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class Creature;
class Map;
class Player;
class Unit;
class WorldObject;

namespace BossMechanics
{
    // ----------------------------------------------------------------------------------------------------------------
    // Enums
    // ----------------------------------------------------------------------------------------------------------------
    // Kind lives in MechanicJudge.h (the pure judging rules the host tests compile).

    // Telegraph colors: the index is the marker display's color block (Ids::MarkerDisplay), so the order is the asset
    // script's COLORS. Every marker shape exists in every color.
    enum class Color : uint8
    {
        Red,
        Yellow,
        Blue,
        Purple,
        Orange,
        Green,
        Teal,
        White,      // reads poorly on snow
        Black       // darkens the floor: reads poorly on dark floors
    };
    static_assert(static_cast<uint8>(Color::Black) + 1 == Ids::COLOR_COUNT, "Color must match the marker palette");

    enum class Family : uint8
    {
        GetOut,     // Zone, Frontal, Spread, RunOut, Bait, HoldStill
        GetIn       // Stack, Soak, Spot
    };

    enum class MeasuredFrom : uint8
    {
        Group,      // a RunOut keeps its distance from the other players
        Owner       // a RunOut keeps its distance from the owner (L15)
    };

    // The role provider answers Tank, Healer or Damage. Melee and Ranged (Uldaman BM-U, F41: Grimlok's Windfury, a
    // Stack for the ranged and the healer) are eligibility-only halves of Damage: an Eligibility naming one takes the
    // damage dealers of that kind (IsMeleeDamageDealer, MechanicProviders.h; playerbots' IsMelee for bots), and a
    // set naming Damage takes them all. `Healer | Ranged`: the healer and the ranged damage dealers. Any (Tank,
    // Healer, Damage) is everyone.
    enum class Role : uint8
    {
        None = 0,
        Tank = 1,
        Healer = 2,
        Damage = 4,
        Any = 7,
        Melee = 8,
        Ranged = 16
    };

    constexpr Role operator|(Role a, Role b)
    {
        return static_cast<Role>(static_cast<uint8>(a) | static_cast<uint8>(b));
    }

    constexpr bool HasRole(Role set, Role r)
    {
        return (static_cast<uint8>(set) & static_cast<uint8>(r)) != 0;
    }
    static_assert(static_cast<uint8>(Role::Tank) == RoleRules::kRoleTank
        && static_cast<uint8>(Role::Healer) == RoleRules::kRoleHealer
        && static_cast<uint8>(Role::Damage) == RoleRules::kRoleDamage
        && static_cast<uint8>(Role::Melee) == RoleRules::kRoleMelee
        && static_cast<uint8>(Role::Ranged) == RoleRules::kRoleRanged, "Role must match MechanicRoleRules.h");

    enum class TankExempt : uint8
    {
        No,
        Yes
    };

    Family FamilyOf(Kind kind);
    char const* KindName(Kind kind);
    char const* ShapeName(ShapeType type);
    char const* ColorName(Color color);

    // ----------------------------------------------------------------------------------------------------------------
    // Anchors and per-kind state
    // ----------------------------------------------------------------------------------------------------------------

    // A point, or any unit (moving ones included). The live pose is re-read on every evaluation.
    struct Anchor
    {
        enum class Type : uint8
        {
            Point,
            Unit
        };

        Type type = Type::Point;
        Position point;                 // Point: x, y, z, o. Unit: the last known pose; o = the fixed facing
        ObjectGuid unit;                // Unit
        bool followFacing = false;      // Unit: cones/lines turn with the unit; otherwise point.o is used

        Anchor() = default;
        Anchor(Position const& p);      // implicit by design: Mechanic::Circle(me, pos, ...)
        Anchor(::Unit const* u);        // implicit by design: Mechanic::Circle(me, target, ...); stores the guid

        bool IsUnit() const { return type == Type::Unit; }
    };

    struct Projectile
    {
        float speed = 0.f;              // yd/s
        Milliseconds returnPause{ 0 };
        bool outAndBack = false;
        float halfLength = 0.f;         // 0 = width / 2
        ObjectGuid unit;                // set: track this unit's projected position instead of the computed one
        float start = 0.f;              // single pass: the body's centre at launch (ProjectileParams::start; fronts)

        // runtime (registry)
        Milliseconds lastElapsed{ 0 };
        float lastTrackedS = 0.f;
        bool trackedStarted = false;
        uint32 trackedPass = 0;
        uint32 passesReported = 0;      // onResolve calls made (one per finished pass)
    };

    struct MineState : MineTimer<ObjectGuid>     // armAt, grace, armed, spent, insideSince
    {
        uint32 capGroup = 0;
        uint8 cap = 0;                  // 0 = no cap
        Milliseconds lifetime{ 0 };     // 0 = until detonated, fizzled or the encounter ends
    };

    struct Persist
    {
        Milliseconds until{ 0 };        // absolute
        Milliseconds tick{ 0 };         // 0 = one resolve, then the zone just lingers until `until`
        Milliseconds nextTick{ 0 };     // absolute
        Milliseconds duration{ 0 };     // as given (until = resolveAt + duration)
        uint32 ticks = 0;               // resolves done; also the pass id of the next one
    };

    struct Eligibility
    {
        Role roles = Role::Any;
        GuidSet carriers;               // empty = everyone
        uint32 auraSpell = 0;           // 0 = no stack threshold
        uint8 minStacks = 0;
        uint8 maxStacks = 255;
        // T1 world bosses BM-W (§7 #10): a player bearing any of these auras (any stack count) is not eligible
        // (Judge::ExcludedByAura). Empty = no exclusion. Kazzak's Brand: Twisted Reflection, Mark of Kazzak and
        // Legion's Scar. Composes with the stack band above (both must pass); pets follow their owner.
        std::vector<uint32> excludeAuras;
        // Players only, on any kind (Judge::Candidate::playersOnly): an eligible player's pets and guardians are not
        // eligible with their owner. A hunt's catch circle (Odo's Hunt, the `hunt` drill): only the hunted player is
        // the catch, a pet standing in it is not (Stratholme SWEEP-2 D5).
        bool playersOnly = false;
    };

    struct Ordering
    {
        uint32 auraSpell = 0;
        bool ascending = true;
        uint8 capStacks = 0;            // players at or above this many stacks never claim (0 = no cap)
        // Scarlet Monastery F7 (Soak): players of these roles claim only the slots nobody else can fill (the Vigil
        // Flame: the tank last). Role::None = no role key. The role is the module's role provider's (the owner's
        // victim is the tank). Bots only (Assign::SoakClaimers).
        Role roleLast = Role::None;
        // Gnomeregan BM-G (F41, the hard mode plates): players below this many stacks of auraSpell never claim (0 =
        // no floor). Claim only: they stay eligible (a human below it who touches the plate still counts, and a bot
        // below it keeps out of the soak as an eligible player with no claim). Soak only (Assign::SoakClaimers).
        uint8 minStacks = 0;
        // Dire Maul BM-D1 (F58, Kreeg's mugs: DPS first, then the tank, the healer last): a second role tier, between
        // everyone else and roleLast. Players of these roles claim only the slots the others leave, before any
        // roleLast player does (a player of both is roleLast). Role::None = no middle tier. Soak only, bots only.
        Role roleLater = Role::None;
        // Razorfen Kraul BM-R1 (F46, F47; Agathelos's Gore): the most health first. Players are compared by their
        // health percent in bands of this many percent (Assign::HealthKey: 10 puts 95% and 99% together, so the nearer
        // one claims), after the stack key (auraSpell; none: health is the first key) and before the eta. 0 = off (the
        // order is as before). Soak only (Assign::SoakClaimers): the inside-now step and the bots' step 3 and 4.
        uint8 mostHealthBandPct = 0;
    };

    struct SelfTrigger
    {
        uint32 auraSpell = 0;           // 0 = off
        uint8 minStacks = 0;
    };

    struct BaitRule
    {
        enum class Type : uint8
        {
            FewestStacks,   // the non-tank with the fewest stacks of auraSpell, ties to the lowest guid
            Farthest        // whoever is farthest from the owner
        };

        Type type = Type::Farthest;
        uint32 auraSpell = 0;

        static BaitRule FewestStacks(uint32 spell) { return { Type::FewestStacks, spell }; }
        static BaitRule Farthest() { return { Type::Farthest, 0 }; }
    };

    // Hard spot bounds (Stratholme F-1b, R-1-B B-1): where a bot may plan to stand while a mechanic carrying them is in
    // its view (MechanicRef::Within; DropSpotRule::Within for a carrier's drop). The union of `areas` (none =
    // anywhere; like the kit's arena regions: polygons, circles, boxes, each with a z band), minus the keep-out
    // circles (doors: the navmesh walks through a closed door). PathInside(): the walked path stays inside too, once
    // it is in. The bot's own spot is never refused (a bot already outside may stay) unless Strict(), and a parked
    // boss's stop keeps the bounds as well; For(bits) binds some roles only (WP-DS). Bots only (Solver::Bounds,
    // MechanicDropSpot.h). For a room with a door on its east wall:
    //
    //     SpotBounds room = SpotBounds().Polygon({ ... the walls ... }, floorZ - 3.f, floorZ + 5.f)
    //         .KeepOut(doorCenter, 6.f).PathInside();
    //     Mechanic::Circle(me, spot, 4.f, 6s).Park(me).Within(room);
    //     ref.DropSpot(DropSpotRule().Edge().Away().Within(room));    // the room doubles as the drop's edge room
    struct SpotBounds
    {
        struct Area
        {
            std::vector<Position> polygon;  // 3+ points, or
            Position center;                // ...a circle (radius > 0)
            float radius = 0.f;
            float zMin = -100000.f;
            float zMax = 100000.f;
        };

        struct KeepOutCircle
        {
            Position center;
            float radius = 0.f;
        };

        std::vector<Area> areas;
        std::vector<KeepOutCircle> keepOut;
        bool pathInside = false;

        static constexpr float kAnyZ = 100000.f;

        SpotBounds& Polygon(std::vector<Position> points, float zMin = -kAnyZ, float zMax = kAnyZ)
        {
            Area a;
            a.polygon = std::move(points);
            a.zMin = zMin;
            a.zMax = zMax;
            areas.push_back(std::move(a));
            return *this;
        }
        SpotBounds& Circle(Position const& center, float radius, float zMin = -kAnyZ, float zMax = kAnyZ)
        {
            Area a;
            a.center = center;
            a.radius = radius;
            a.zMin = zMin;
            a.zMax = zMax;
            areas.push_back(std::move(a));
            return *this;
        }
        // A room frame's box: origin = a corner, X along `angle` for sizeX, Y along angle + 90 degrees for sizeY.
        SpotBounds& Box(Position const& origin, float angle, float sizeX, float sizeY, float zMin = -kAnyZ,
            float zMax = kAnyZ)
        {
            float const c = std::cos(angle);
            float const s = std::sin(angle);
            float const x = origin.GetPositionX();
            float const y = origin.GetPositionY();
            float const z = origin.GetPositionZ();
            return Polygon({ Position(x, y, z), Position(x + c * sizeX, y + s * sizeX, z),
                Position(x + c * sizeX - s * sizeY, y + s * sizeX + c * sizeY, z),
                Position(x - s * sizeY, y + c * sizeY, z) }, zMin, zMax);
        }
        // An axis-aligned box [minX, maxX] x [minY, maxY].
        SpotBounds& Rect(float minX, float minY, float maxX, float maxY, float zMin = -kAnyZ, float zMax = kAnyZ)
        {
            return Polygon({ Position(minX, minY, 0.f), Position(maxX, minY, 0.f), Position(maxX, maxY, 0.f),
                Position(minX, maxY, 0.f) }, zMin, zMax);
        }
        SpotBounds& KeepOut(Position const& center, float radius)
        {
            keepOut.push_back({ center, radius });
            return *this;
        }
        // Blackfathom Deeps BM-B1 (F25): a ring band round `center`, `inner` to `outer`: Circle(center, outer) with
        // KeepOut(center, inner). Add Strict() for an orbit band (Ghamoo-ra's 5 to 17.8 yd ring).
        SpotBounds& Donut(Position const& center, float inner, float outer, float zMin = -kAnyZ, float zMax = kAnyZ)
        {
            Circle(center, outer, zMin, zMax);
            return KeepOut(center, inner);
        }
        SpotBounds& PathInside() { pathInside = true; return *this; }

        // Blackrock Depths WP-DS (Lord of the Lake): who the bounds bind (default: everyone). The bot's role is the
        // module's role provider's (the owner's victim is the tank); Melee and Ranged split the damage dealers by
        // playerbots' IsMelee. `For(BoundsFor::Melee | BoundsFor::Tank)`: the melee and the tank stay on the causeway.
        SpotBounds& For(uint8 who_) { who = who_; return *this; }
        // Strict: the bot's own spot outside the bounds breaks them too (Solver::TargetOk), so a bot outside walks in,
        // a stock motion that ends outside is re-routed (Watch) and the bot stays in Watch while they bind it. Without
        // it a bot already outside may stay where it is (the F-1b rule).
        SpotBounds& Strict() { strict = true; return *this; }
        // Gnomeregan GN2 fix C (opt-in): with nothing clean, the bot's Fallback takes a spot inside the bounds before
        // any outside them (the bot's own spot outside included), and never walks to a probe snapped out of them while
        // one inside is ranked. For bounds whose outside is no ground (glass, air, past a wall) or filtered: Crowd
        // Pummeler's pocket floor. Without it an outside spot only ranks like one more broken rule.
        SpotBounds& InsideFirst() { insideFirst = true; return *this; }

        uint8 who = 0x0F;           // BoundsFor bits
        bool strict = false;
        bool insideFirst = false;
    };

    // SpotBounds::For bits (Blackrock Depths WP-DS).
    namespace BoundsFor
    {
        constexpr uint8 Tank = 0x01;
        constexpr uint8 Healer = 0x02;
        constexpr uint8 Melee = 0x04;      // a melee damage dealer
        constexpr uint8 Ranged = 0x08;     // a ranged damage dealer
        constexpr uint8 All = 0x0F;
    }

    // The drop spot rule (Stratholme build X2): where the carrier of a shape anchored on itself (a Zone with
    // AnchorOn(player): a circle that follows a player and lands where they stand) or of a line aimed at it (a Line
    // whose `to` end is the player: a lane from the boss) takes it before it lands. Bots only: the hitbox, the marker
    // and the resolve are unchanged, and a human carrier sees nothing. Soft, in this order: onto a preferred spot (an
    // old web), else next to an enterable one until it opens, else the room's edge and away from the group; behind
    // the travel direction, off the avoid points, inside the room and within maxRangeYd of the owner always. The
    // carried shape's hard rule (no ally inside it) stays. Built in place and passed to MechanicRef::DropSpot:
    //
    //     Mechanic::Circle(me, target, 5.f, 3000ms).AnchorOn(target).Damage(25.f).Weakened()
    //         .DropSpot(DropSpotRule().Room(plazaCenter, 30.f).Edge().Away().Prefer(web.pos, 5.f, web.handle.id));
    struct DropSpotRule
    {
        struct Circle
        {
            Position center;
            float radius = 0.f;
            uint32 enterable = 0;       // Prefer: a Zone on this spot (its mechanic id) the carrier may step into
            // Maraudon BM-MA1 (F87, PreferUnit): the spot follows this unit (its live position at every view build;
            // `center` unused); while the unit is gone, dead or on another map the entry is skipped. Empty: a point.
            ObjectGuid unit{};
        };

        std::vector<Position> roomPolygon;  // the room's outline (3+ points), or
        Position roomCenter;                // ...a circle room (roomRadius > 0)
        float roomRadius = 0.f;
        bool edge = false;
        bool away = false;
        bool behind = false;
        float travelFacing = 0.f;           // radians: the way the group moves (behind = the other way)
        float maxRangeYd = 0.f;             // from the owner; 0 = no limit
        std::vector<Circle> prefer;
        std::vector<Circle> avoid;
        // An enterable preferred spot opens this long before the landing (the carrier waits next to it until then,
        // so it stands in the old web for about this long plus its way out, DropSpot::kEnterableExitMs; a script
        // that punishes a long stay checks DropSpot::DwellFits).
        Milliseconds maxDwell{ 800 };
        // Within(bounds) (Stratholme F-1b): hard bounds for the carrier's spot (SpotBounds above). With no Room, a
        // single-area bounds is the room too (the edge follows its walls).
        std::optional<SpotBounds> bounds;

        DropSpotRule& Room(std::vector<Position> polygon) { roomPolygon = std::move(polygon); return *this; }
        DropSpotRule& Room(Position const& center, float radius)
        {
            roomCenter = center;
            roomRadius = radius;
            return *this;
        }
        // A room frame's box: origin = a corner, X along `angle` for sizeX, Y along angle + 90 degrees for sizeY.
        DropSpotRule& Room(Position const& origin, float angle, float sizeX, float sizeY)
        {
            float const c = std::cos(angle);
            float const s = std::sin(angle);
            float const x = origin.GetPositionX();
            float const y = origin.GetPositionY();
            float const z = origin.GetPositionZ();
            roomPolygon = { Position(x, y, z), Position(x + c * sizeX, y + s * sizeX, z),
                Position(x + c * sizeX - s * sizeY, y + s * sizeX + c * sizeY, z),
                Position(x - s * sizeY, y + c * sizeY, z) };
            return *this;
        }
        DropSpotRule& Edge() { edge = true; return *this; }
        // A tie-breaker among the spots another term moves the carrier to (Edge, Prefer, the hard rule): its reward
        // per yard is below a yard of walking, so Away alone never moves a carrier whose spot is clear.
        DropSpotRule& Away() { away = true; return *this; }
        DropSpotRule& Behind(float facing)
        {
            behind = true;
            travelFacing = facing;
            return *this;
        }
        DropSpotRule& MaxRange(float yd) { maxRangeYd = yd; return *this; }
        // `enterable`: the mechanic id of the spot's own Zone (MechanicHandle::id), which the carrier may step into
        // from maxDwell before the landing; 0 = a spot to land on from outside (old fire: radius = puddle + reach).
        DropSpotRule& Prefer(Position const& center, float radius, uint32 enterable = 0)
        {
            prefer.push_back({ center, radius, enterable });
            return *this;
        }
        // Maraudon BM-MA1 (F87; Theradras's heroic Stone Crust): a preferred spot that follows a live unit (a crusted
        // ally the Boulder frees): `radius` yd round its live position, re-read at every view build (a moving unit
        // re-views the carrier on the moving-anchor recheck). Never enterable. The carried shape's hard rule (no ally
        // inside it) still holds, so the unit must not be eligible for the shape it should take, or the rule keeps
        // the carrier off it: Eligible({ .excludeAuras = { STONE_CRUST } }) on the carried circle (FF flag 9).
        //     .DropSpot(DropSpotRule().Prefer(bondFoot, 3.f).PreferUnit(crusted->GetGUID(), 3.f).Within(platform))
        DropSpotRule& PreferUnit(ObjectGuid unit, float radius)
        {
            Circle c;
            c.radius = radius;
            c.unit = unit;
            prefer.push_back(c);
            return *this;
        }
        DropSpotRule& Avoid(Position const& center, float radius)
        {
            avoid.push_back({ center, radius, 0 });
            return *this;
        }
        DropSpotRule& MaxDwell(Milliseconds ms) { maxDwell = ms; return *this; }
        DropSpotRule& Within(SpotBounds b) { bounds = std::move(b); return *this; }
        // Zul'Gurub BM-Z2 (AR10, MechanicAimOff.h): every lane the carrier carries aimed at it (a Line whose `to` is
        // the carrier) is scored at each candidate spot: each counted ally within `padYd` of it costs; spots that turn
        // the lanes away from the group are offered. 0 = off.
        float aimPadYd = 0.f;
        DropSpotRule& AimOff(float padYd = BossMechanics::AimOff::kDefaultPadYd) { aimPadYd = padYd; return *this; }
        // Dire Maul BM-D3 (F65, MechanicClearLine.h; Slip'kik's Yank): every lane the carrier carries aimed at it is
        // scored by the lasting hazards (mines, persistent zones) its straight line from the source to the candidate
        // spot crosses, its half width + `padYd` included; spots round the source are offered. The carrier re-solves
        // while its own line is crossed (a trap thrown on it). KeepFarthest(lead): it also stands `lead` yd beyond
        // the farthest other group member from the source, so it stays the one a farthest pick hooks. Bots only.
        bool clearLine = false;
        float clearPadYd = BossMechanics::ClearLine::kDefaultPadYd;
        float farLeadYd = 0.f;
        DropSpotRule& ClearLine(float padYd = BossMechanics::ClearLine::kDefaultPadYd)
        {
            clearLine = true;
            clearPadYd = padYd;
            return *this;
        }
        DropSpotRule& KeepFarthest(float leadYd = BossMechanics::ClearLine::kDefaultLeadYd)
        {
            farLeadYd = leadYd;
            return *this;
        }
        // Wailing Caverns BM-W1 (F27; Kresh's Shell Slide): a preferred spot (radiusYd, the Prefer bonus) on the
        // bearing from the owner whose free ray is longest: 24 bearings, each ray the owner's own
        // GetFirstCollisionPosition out to rayYd (the charge's collision test), standYd from the owner (0: as far as
        // the ray goes), always kLongestRayWallPadYd short of its end and within MaxRange. Ties within 0.5 yd go to the
        // bearing nearest the carrier's (DropSpot::PickLongestRay). The rays are recast when the owner moves 1 yd.
        // Off: longestRayYd 0. Bots only.
        float longestRayYd = 0.f;
        float longestRayStandYd = 0.f;
        float longestRayRadiusYd = 0.f;
        DropSpotRule& LongestRay(float standYd, float rayYd = BossMechanics::DropSpot::kLongestRayDefaultYd,
            float radiusYd = BossMechanics::DropSpot::kLongestRayDefaultRadiusYd)
        {
            longestRayStandYd = std::max(0.f, standYd);
            longestRayYd = std::max(0.f, rayYd);
            longestRayRadiusYd = std::max(0.5f, radiusYd);
            return *this;
        }
    };

    // The Hide kind (Blackrock Depths BD1, Mechanic::Hide; pure rules in MechanicHide.h). At the end of the warning
    // everyone eligible within rangeYd of the source whom the source can see (real line of sight, from its centre at
    // eyeHeight) is hit. The blockers are for the bots: each eligible player gets a spot behindYd past one of them on
    // the far side from the source, at most `share` per blocker while there are enough, and the bots walk round the
    // blockers. A blocker is a game object (its live position; dropped once it is gone: a melted Boulder) or a fixed
    // point, with its footprint radius. Built in place and passed to Mechanic::Hide:
    //
    //     HideSpec furnace(me);                                   // the source: Bael'Gar
    //     for (ObjectGuid const& g : boulders)
    //         if (GameObject* go = me->GetMap()->GetGameObject(g))
    //             furnace.Blocker(go->GetGUID(), go->GetPosition(), 2.5f);
    //     Mechanic::Hide(me, furnace, 5000ms).Damage(80.f).School(SPELL_SCHOOL_FIRE).Tag(BG4);
    struct HideBlocker
    {
        ObjectGuid go;                  // a game object (its live position), or empty for a fixed point
        Position point;                 // the fixed point, or the object's position when it was listed
        float radius = Hide::kDefaultBlockerRadiusYd;
    };

    struct HideSpec
    {
        Anchor source;                  // whose sight counts (a unit: its live position; a point)
        std::vector<HideBlocker> blockers;
        float rangeYd = Hide::kDefaultRangeYd;          // players farther (3D) are not judged (at most kMaxRangeYd)
        // The source's eye above its feet; unset: its collision height (a point source: kTargetHeightYd).
        std::optional<float> eyeHeight;
        float reachYd = Hide::kDefaultReachYd;          // the ray starts this far toward the target (0: the centre)
        float behindYd = Hide::kDefaultBehindYd;        // bots: the spot this far past the blocker's far edge
        float spotRadiusYd = Hide::kDefaultSpotRadiusYd;    // bots: the region round the spot
        uint8 share = Hide::kDefaultShare;              // bots: players per blocker while there are enough blockers
        bool watchZones = false;                        // bots: WatchZones (BM-U, F33)
        bool geometric = false;                         // Geometric() (Dire Maul BM-D3, F56)

        HideSpec() = default;
        explicit HideSpec(Anchor const& src) : source(src) { }

        HideSpec& Blocker(ObjectGuid go, Position const& at, float radius = Hide::kDefaultBlockerRadiusYd)
        {
            blockers.push_back({ go, at, radius });
            return *this;
        }
        HideSpec& Blocker(Position const& at, float radius = Hide::kDefaultBlockerRadiusYd)
        {
            blockers.push_back({ ObjectGuid::Empty, at, radius });
            return *this;
        }
        HideSpec& Range(float yd) { rangeYd = yd; return *this; }
        HideSpec& Eye(float yd) { eyeHeight = yd; return *this; }
        HideSpec& Reach(float yd) { reachYd = yd; return *this; }
        HideSpec& Behind(float yd) { behindYd = yd; return *this; }
        HideSpec& SpotRadius(float yd) { spotRadiusYd = yd; return *this; }
        HideSpec& Share(uint8 n) { share = n; return *this; }
        // Uldaman BM-U (F33, the Ancient Stone Keeper's storms drifting into a lee): before the resolve, a spot that
        // was good when placed is placed again once a lasting zone (a mine, or a persistent zone that outlasts the
        // resolve: a storm on a moving unit) covers it or comes within spotRadiusYd of it; and every candidate spot
        // within spotRadiusYd of one counts as on it. Without it a spot is judged only when placed (BD1 as built).
        HideSpec& WatchZones() { watchZones = true; return *this; }
        // Dire Maul BM-D3 (F56, Mol'dar's bait; HANDOFF section 7 #21 A): the judge is the plane shadow of the live
        // blockers (Hide::InAnyShadow2d: the source's ray to the player passes within a blocker's radius of its center,
        // the player beyond it), not line of sight: blockers with no collision model (new displays) still hide, and
        // nobody's sight is blocked. The placement, the resolve and ContainsPoint all read it; no collision warning.
        HideSpec& Geometric() { geometric = true; return *this; }
    };

    // A Hide's runtime (Registry::PlaceHide, StepHide): the blockers alive at the last placement, where each eligible
    // player should stand, and what the resolve judged.
    struct HideState
    {
        struct LiveBlocker
        {
            Position at;
            float radius = 0.f;
        };

        HideSpec spec;
        std::vector<LiveBlocker> live;                          // at the last placement
        std::unordered_map<ObjectGuid, Position> spots;         // player -> spot (bots read; .mech list counts)
        std::unordered_map<ObjectGuid, uint32> blockerOf;       // player -> index into `live`
        GuidSet placedFor;                                      // the players the last placement saw
        Position placedFrom;                                    // the source's position then
        bool placed = false;
        uint32 placements = 0;                                  // how many times the spots were placed
        uint32 badSpots = 0;                                    // spots of the last placement that are not Good
        GuidSet hidden;                                         // at the resolve: in range, out of sight
        bool warnedNoModel = false;                             // the one-time "blocker has no collision" warning
        bool warnedAllBad = false;                              // the one-time "no spot is good" warning
        // Uldaman BM-U: the players whose spot was good at the last placement (WatchZones re-places one a zone
        // reaches), and, for an InTurn Hide, where each placed player's walk was costed from (the spot of the
        // latest earlier InTurn Hide of the owner; a change there places this one again).
        GuidSet goodSpots;
        std::unordered_map<ObjectGuid, Position> chainedFrom;
    };

    // The Gaze kind (Scarlet Monastery F13, Mechanic::Gaze; pure rules in MechanicGaze.h). At the end of the warning
    // everyone eligible within rangeYd of the source (on the plane; the shape's zTolerance in height) whose front arc
    // (arcDeg wide, centered on the player's facing) holds the source is hit. Bots turn away over the look window
    // ([resolve - lead, resolve]; lead 0 = the whole warning). Built in place and passed to Mechanic::Gaze:
    //
    //     GazeSpec glare(eye);                                    // the source: the Eye
    //     Mechanic::Gaze(me, glare.Range(40.f), 2000ms).Rider(SPELL_GLARE_STUN).Tag(IR6);
    struct GazeSpec
    {
        Anchor source;                  // whose gaze (a unit: its live position; a point); unset: the owner
        float rangeYd = Gaze::kDefaultRangeYd;          // players farther are not judged (at most kMaxRangeYd)
        float arcDeg = Gaze::kDefaultArcDeg;            // the front arc that counts as facing (180: the front half)
        Milliseconds lead{ 0 };                         // bots: look away this long before the resolve (0: all of it)

        GazeSpec() = default;
        explicit GazeSpec(Anchor const& src) : source(src) { }

        GazeSpec& Range(float yd) { rangeYd = yd; return *this; }
        GazeSpec& Arc(float deg) { arcDeg = deg; return *this; }
        GazeSpec& Lead(Milliseconds ms) { lead = ms; return *this; }
    };

    // A Gaze's runtime (Registry::StepGaze): the spec and who looked away at the resolve.
    struct GazeState
    {
        GazeSpec spec;
        GuidSet away;                   // at the resolve: in range, facing away (spared)
    };

    // Zul'Gurub BM-Z1: a Quiet's runtime (Mechanic::Quiet, Registry::StepQuiet; pure rules in MechanicQuiet.h). The
    // window is [resolveAt, expireAt] (holdWindow long); `failedPlayers` holds who acted in it.
    struct QuietState
    {
        Quiet::Spec spec;
        GuidSet listed;                 // fixed when the window opens: the targets, else every eligible candidate then
        bool opened = false;
    };

    // A bot's planned spot on one mechanic (M3 handoff §3.6). Registry::Reserve replaces the bot's earlier entry and
    // keeps its `since`; Tick drops it at `until`.
    struct Reservation
    {
        ObjectGuid bot;
        Position point;
        Milliseconds until{ 0 };
        Milliseconds since{ 0 };        // when the bot's current claim (claim, slot) began on this mechanic (0: now)
        float facing = 0.f;             // the facing the bot will hold there (look-away, carried cones)
        uint8 slot = 0;                 // Spread slot ring index; Stack Cluster: slot 0 = the leader
        bool claim = false;             // Soak claimer, Bait picker, Cluster leader
    };

    // What one resolve pass is testing. Set by the registry right before EngineBridge::CastResolve and read by the
    // resolve spell's target filter (Registry::FilterResolveTargets); inactive otherwise.
    struct ResolveContext
    {
        bool active = false;
        uint32 pass = 0;
        Geo::Pose pose;                 // the shape's pose for this pass
        Shape shape;                    // the shape for this pass (Spread/RunOut: a circle on the carrier)
        bool swept = false;             // projectile: also require lo <= s <= hi
        float sweepLo = 0.f;
        float sweepHi = 0.f;
        ObjectGuid exclude;             // Spread/RunOut: the carrier itself is not hit by its own circle
        ObjectGuid only;                // Bait / RunOut from owner: only this unit
        ObjectGuid carrier;             // Spread/RunOut: whose circle this is (C2 casts from that carrier's marker)
        // Spread with RadiusPerStack (BM-S, F33): the carrier's own radius; each unit is judged at the pair range
        // (the larger of this and its own), while `shape` is the widest such circle (the search radius). 0: off.
        float pairCarrierYd = 0.f;
        std::vector<ObjectGuid> selected;   // filled by FilterResolveTargets: the units kept this pass

        // Search radius (3D, as the area search measures) for a caster at (x, y, z): ResolveSearchRadius
        // (MechanicMath.h), covering a trailing or off-anchor marker and the shape's zTolerance.
        float SearchRadius(float casterX, float casterY, float casterZ) const;
    };

    struct ResolveResult
    {
        uint32 mechanicId = 0;
        uint32 tag = 0;
        Kind kind = Kind::Zone;
        uint32 pass = 0;
        // Damage kinds: the units the resolve filter kept (recorded at filter time, so an immune target, e.g. Divine
        // Shield, is listed although it took nothing). Stack/Soak: the players inside.
        std::vector<ObjectGuid> hits;
        uint32 count = 0;               // Soak/Stack: eligible players inside; others: hits.size()
        bool fizzled = false;           // mine removed by its cap or lifetime: no damage
        ObjectGuid picked;              // Bait: who took it
        // Jump (Stratholme X3): the eligible players inside who were in the air (spared); `hits` are the tripped.
        // Hide (Blackrock Depths BD1): the eligible players in range who were out of the source's sight (spared).
        std::vector<ObjectGuid> cleared;
    };

    // Jump (Stratholme X3): a hop a bot's brain launched for one Jump (Registry::NoteHop). splineId 0: the launch was
    // refused (no spline); it counts only under BossMechanics.Bots.Jump.CountPlanned.
    struct HopNote
    {
        uint32 splineId = 0;
        Milliseconds from{ 0 };         // launch
        Milliseconds to{ 0 };           // planned landing
        Jump::HopTrack track;           // F-2b (R-2-FW m-1): what the registry saw of it (Registry::SampleHops)
    };

    // ----------------------------------------------------------------------------------------------------------------
    // One registered mechanic. Field names and meanings are the contract M2/M3 build on (handoff §3.3).
    // Named ActiveMechanic (not Mechanic) so `using namespace BossMechanics;` never makes the Mechanic:: API
    // namespace ambiguous.
    // ----------------------------------------------------------------------------------------------------------------
    struct ActiveMechanic
    {
        uint32 id = 0;
        ObjectGuid owner;
        Kind kind = Kind::Zone;
        uint32 tag = 0;                 // the script's own mechanic id (RZ1 -> 1, ...)

        Anchor anchor;
        std::optional<Anchor> to;       // Line(from, to): direction and length follow to - from
        Shape shape;
        Family family = Family::GetOut;
        Color color = Color::Red;

        Milliseconds createdAt{ 0 };
        Milliseconds resolveAt{ 0 };    // mines: armAt; HoldStill: window start
        Milliseconds expireAt{ 0 };

        std::optional<Projectile> projectile;
        std::optional<MineState> mine;
        std::optional<Persist> persist;
        // Blackrock Spire WP-RF: a rolling front (Mechanic::ConeFront / LineFront; MechanicFront.h). Its timing is the
        // projectile's (a single pass launched at `start`); a cone front's s is the radial distance from the apex, a
        // line front's gaps are carved out of the hitbox (ContainsPoint, the resolve, the bot view's wall segments).
        std::optional<FrontInfo> front;

        // bot-facing (PLAN §3.1)
        Eligibility eligibility;
        Ordering ordering;
        SelfTrigger selfTrigger;
        // Spread/RunOut with a SelfTrigger, Contagion (Sunken Temple CLEAR2): no carrier hold, and carriers are
        // neither each other's allies nor hazards (ViewRules::CarrierTaskHolds, SeesOtherCarrier, CarriedAllies).
        bool contagion = false;
        // Spread, RadiusPerStack (Stormwind Stockade BM-S, F33): each player's circle is shape.radius + perStackYd x
        // its stacks of auraSpell, read when evaluated; a pair uses the larger of its two (§7 #22 A). Off:
        // shape.radius for everyone.
        SpreadRange::ByAura radiusByAura;
        MeasuredFrom measuredFrom = MeasuredFrom::Group;
        uint8 count = 0;                // Spread/RunOut: how many random targets when none are given
        uint8 soakCount = 0;            // Soak: bodies needed (at least; extra bodies never fail)
        // Soak, OneClaimPerBot: a player claims at most one live Soak of this tag (the flagged ones only).
        bool oneClaimPerBot = false;
        // Soak, KeepOutIneligible (T1 world bosses F-1b): a candidate who is not eligible gets the keep-out task.
        bool keepOutIneligible = false;
        // Soak, HealerWithinTankReach (Zul'Farrak F14): a bot healer is no claimant while the shape lies past healer
        // reach of its nearest live group tank (Assign::HealerSoakOutOfReach).
        bool healerTankReach = false;
        // Soak, Blackfathom Deeps BM-B1 (F70; MechanicRef::ClaimAt, ClaimRank, NoClaimDuring): a bot claims only while
        // claimAt holds for it (its role, its own stacks; empty: always); an exclusive group's Soaks are claimed
        // best claimRank first and one at claimRank <= 0 is closed (nobody is given a claim; Mechanic::SetClaimRank
        // changes it live); while a live mechanic of noClaimDuringTag is registered only a bot already inside keeps
        // its claim. Bots only: humans count as bodies whatever.
        BotCondition claimAt;
        int32 claimRank = 1;
        uint32 noClaimDuringTag = 0;
        // Soak, Maraudon BM-MA1 (F39; MechanicRef::ClaimWindow, LiftForClaimer): a bot claimer steps in for the last
        // claimLead before the resolve and keeps out until then; its region and task end at resolveAt + claimStay
        // (< 0: the plain window); the Zones in claimLifts are not hot for it from its window's opening to that end.
        // Off (claimLead 0): the claim as before. Bots only.
        Milliseconds claimLead{ 0 };
        Milliseconds claimStay{ -1 };
        std::vector<uint32> claimLifts;
        // Line(from, to), LiveLength (BM-B1, F33): the length follows the live gap between the two anchors
        // (Registry::EffectiveShape, Geo::LiveLineLength) instead of the one at registration.
        bool liveLength = false;
        // Soak, MissedSoak(mode) (Stratholme F-2b): when a short pass posts the group MissedSoak; soakWasShort is the
        // previous pass (Judge::PostMissedSoak).
        MissedSoakMode missedSoak = MissedSoakMode::EveryPass;
        bool soakWasShort = false;
        uint8 clusterMinOthers = 0;     // Stack Cluster(n): each eligible player needs n others within the radius
        // Frontal/Zone: one player is never hit: the victim of the anchor when the anchor is a creature, else the
        // owner's victim (ExemptVictim).
        bool tankExempt = false;
        float othersRange = 0.f;        // Bait: everyone else stays within this of the owner
        float holdTolerance = Rules::kHoldStillToleranceYd;    // HoldStill: allowed movement in the window (yd)
        // HoldStill, Razorfen Kraul BM-R1 (F52, MechanicRef::Strict): acting counts as moving does (a cast, a swing or
        // shot, a pet or guardian acting, any completed cast in the window, instants included). `strictActs`: the
        // players the spell hook saw cast in the window (Registry::NoteStrictCast), posted by the next StepHoldStill.
        bool holdStrict = false;
        GuidSet strictActs;
        // Shape kinds, Park(unit): the tank should hold `parkUnit` (empty: the owner) inside this shape. Read by the
        // bots only; no server effect.
        bool park = false;
        ObjectGuid parkUnit;
        // ParkTogether (WP-RF, Mechanic::FrontSafe): the tank stands inside the zone with the parked unit (a front's
        // safe slice), instead of outside it pulling the unit in (a Park on a danger zone).
        bool parkTogether = false;
        // ParkClear (Dire Maul BM-D1, F18): the parked unit's stop must also lie Park.DepthYd outside every lasting
        // hazard (the drag-out's rule), besides inside this zone (BotRole::FillPark fills Solver::Park::avoid).
        bool parkClear = false;
        BaitRule bait;
        // DropSpot(rule) (Stratholme X2): where the carrier bot takes this shape before it lands. Bots only.
        std::optional<DropSpotRule> dropSpot;
        // Within(bounds) (Stratholme F-1b): while this is in a bot's view and its owner fights that bot, the bot's
        // planned spots keep these bounds. Bots only.
        std::optional<SpotBounds> bounds;
        GuidSet targets;                // Spread/RunOut/HoldStill: the players (Spread: empty = everyone eligible)
        std::unordered_map<ObjectGuid, Position> spots;     // Spot
        std::vector<Reservation> reservations;

        // penalty and damage
        DamageSpec damage;
        bool weakened = false;
        bool weakenedOncePerPlayer = false;
        GuidSet weakenedApplied;
        std::unordered_map<uint32, GuidSet> hitPerPass;
        bool hitOncePerTick = false;    // Spread, RunOut: the carriers' circles of a tick share one pass

        // telegraph
        std::vector<ObjectGuid> markers;                            // C2 fills (SpawnMarkers)
        std::unordered_map<ObjectGuid, ObjectGuid> carrierMarkers;  // C2: carrier guid -> its marker
        bool telegraph = true;
        bool fillTimer = true;          // false: outline only until the danger is live (crossing cells)
        // Line markers only (ExceptOne's last lane): draw a strip drawWidth wide whose centreline is drawLateral yd
        // to the left of the hitbox's, instead of the hitbox (ApplyDrawStrip). drawWidth 0 = draw the hitbox.
        float drawLateral = 0.f;
        float drawWidth = 0.f;
        // Decoy() (shape kinds, no mine; Judge::DecoyFits): drawn like a real one, hits nobody, never in the bot view.
        bool decoy = false;
        // WarningOnly() (Judge::WarningOnlyFits): Telegraph::Update takes the markers off at resolveAt (warningHidden)
        // and leaves one invisible marker in `markers`, the resolve caster for the rest of its life.
        bool warningOnly = false;
        bool warningHidden = false;
        // SeenOnlyWith(type) (Zul'Farrak F11): every marker carries invisibility of this type
        // (Rules::kMarkerInvisibilityValue), so only players with a detect aura of the type see it; the resolve casts
        // from a hidden caster. -1: seen by everyone.
        int8 markerInvisibility = -1;
        // PhaseMask(mask) (Wailing Caverns BM-W1, F18): its markers and hidden resolve caster are created in this mask
        // (Judge::MarkerPhase) and a unit in none of its phases is never eligible (Judge::InPhase, IsEligible). 0: the
        // owner's phase and no phase filter (as before).
        uint32 phaseMask = 0;
        // Lethal() (Stratholme X4; Judge::LethalFits): bots never plan a way across it (Solver::Hazard::lethal). Bots
        // only.
        bool lethal = false;
        // SparesPets() (Blackrock Spire F-3): the owner's own strike spares pets and guardians (the kit's LethalRing
        // with pets = false): a pet owner's view adds no pet margin to it (ViewRules::LethalPetExtraYd). Bots only.
        bool sparesPets = false;
        // Crossable() (Gnomeregan fallout fix E, review R M-1) and NoCross() (bot-pool-crossing A): the bots'
        // crossing routes and the tank's drag-out clip may walk through a standing ground zone when no clean way
        // exists (Solver::Hazard::crossable). Since bot-pool-crossing A a zone whose only cost is damage is crossable
        // by default; `crossable` is the script's explicit yes past its cost (no registry damage, Weakened, a rider),
        // `noCross` its explicit no (ViewRules::CrossableByDefault). Bots only. On a ZoneSet (Zul'Gurub BR-VJ) the
        // verdict holds for every circle of the set (ZoneSets::Hazards).
        bool crossable = false;
        bool noCross = false;
        // ExactFacing() (BFD CLEAR2 (2026-12-13)): a Line or narrow Cone that turns with its unit keeps its one pose
        // in the bot view, not the +-FacingSlackDeg fan (ViewRules::FansFacing). Bots only.
        bool exactFacing = false;
        // InTurn() (Uldaman BM-U, F34): the bots' region for this one is taken in turn with the owner's other InTurn
        // mechanics (Solver::Region::ordered): it waits while one whose window ends before this one's opens is live.
        // An InTurn Hide also places each player from their spot behind the earlier one. Bots only.
        bool inTurn = false;
        // MustMeet() (Gnomeregan HEROIC-12 fix A; a Stack, or a Soak's claim region since Wailing Caverns CLEAR1): with
        // nothing clean, the bots' Fallback ranks a spot inside its region ahead of hazard exposure
        // (Solver::Region::mustMeet). Bots only.
        bool mustMeet = false;

        // callbacks (owner scripts; dropped when the encounter ends, never called once the owner left the map)
        std::function<void(Unit* hit)> onHit;
        std::function<void(ResolveResult const&)> onResolve;

        uint32 laneSet = 0;
        bool cancelled = false;

        // runtime (registry; read-only for everyone else)
        bool committed = false;         // timing finalised, targets picked, markers spawned
        bool resolved = false;          // first resolve done
        bool finished = false;          // all resolves done: pruned at the end of this tick
        bool fizzled = false;           // removed without damage (mine cap or lifetime)
        bool detonateRequested = false;
        ObjectGuid baitTarget;          // Bait: the player its landing is aimed at (Judge::HitIsJob)
        Milliseconds holdWindow{ 0 };   // HoldStill
        Geo::Pose lastPose;             // last known anchor pose (used when a unit anchor is gone)
        ResolveContext ctx;
        std::unordered_map<ObjectGuid, Position> holdStart;     // HoldStill: positions at the window start
        GuidSet failedPlayers;          // HoldStill/Spot, lasting Stack: one failure per player
        // Jump (Stratholme X3): the bots' hops for it (NoteHop), and who was in the air at its resolve (StepJump sets
        // it right before the cast; the resolve filter reads it).
        std::unordered_map<ObjectGuid, HopNote> hops;
        GuidSet jumpCleared;
        // Hide (Blackrock Depths BD1): the spec, the bots' spots and the resolve's verdict (Registry::StepHide).
        std::optional<HideState> hide;
        // Gaze (Scarlet Monastery F13): the spec and the resolve's verdict (Registry::StepGaze).
        std::optional<GazeState> gaze;
        // ---- Zul'Gurub BM-Z1 ----
        // Quiet (Mechanic::Quiet): the options and the listed players (Registry::StepQuiet).
        std::optional<QuietState> quiet;
        // ZoneSet (Mechanic::ZoneSet, a Zone): many lasting circles in one mechanic (MechanicZoneSet.h). Its shape is
        // a zero circle; ContainsPoint, HotWindows, the resolve pass, the bot view and the rings read the circles.
        std::optional<ZoneSets::State> zoneSet;
        // ---- Zul'Gurub BM-Z2 ----
        // Search (Mechanic::Search): the points, the routes, what was searched and found (Registry::StepSearch).
        std::optional<Searches::State> search;
        // Screen (Mechanic::Screen): the ring round the anchor unit and its holders (Registry::StepScreen).
        std::optional<Screens::State> screen;
        // Dire Maul BM-D2 (F60): Flee(spec) on a Zone circle anchored on a unit: its eligible bot runs legs from the
        // anchor (MechanicFlee.h) instead of stepping out of the circle. Bots only.
        std::optional<Flee::Spec> flee;
        // Molten Core BM-MC1 (F17): ClearBehind(spec): at the resolve everyone it takes is sent straight away from the
        // source (MechanicClearBehind.h), so the bots stand with clean ground behind them. Bots only.
        // ClearBehindStands: nobody carries it, so the bots do not leave the shape for it (it is no hazard to them).
        std::optional<ClearBehind::Spec> clearBehind;
        bool ClearBehindStands() const
        {
            return clearBehind && IsShapeKind() && !(anchor.IsUnit() && anchor.unit.IsPlayer())
                && !(to && to->IsUnit() && to->unit.IsPlayer());
        }
        // ---- Zul'Gurub BM-Z3 ----
        // Pools (Mechanic::PoolLedger): every pool and its state, the drinks, the assignments, the kill spots it
        // watches (Registry::StepPools; MechanicPools.h). ContainsPoint: inside a live pool.
        std::optional<Pools::State> pools;
        // ---- Scarlet Monastery SM-BM (bots only unless noted) ----
        // EndBacksOff(yd) (F2, a Line Stack/Soak whose `to` end is a unit: Torment): the `to` player's bot walks back
        // along the line until it stands endBackOffYd from the source, opening the line for the claimers, and holds
        // there; the claimers' region runs from the source to that end. The hitbox is at least this long
        // (MechanicRef::EndBacksOff sets the length).
        float endBackOffYd = 0.f;
        // TankNearSource(yd) (F2): a tank claimer's region is the first tankNearYd of the line from its source (the
        // tank soaks at the boss's end, the others fill the rest).
        float tankNearYd = 0.f;
        // HoldTankFacing(unit) (F6, any kind): while this is active the bot tank of `holdFacingSource` (empty: the
        // owner) never walks round it to re-face it (Thorne's Sow carriers stand in his Prune cone on purpose).
        bool holdTankFacing = false;
        ObjectGuid holdFacingSource;

        bool IsShapeKind() const { return Judge::IsShapeKind(kind); }
        bool IsCluster() const { return kind == Kind::Stack && clusterMinOthers > 0; }
        // Park: the unit the tank should hold inside the shape.
        ObjectGuid ParkedUnit() const { return parkUnit.IsEmpty() ? owner : parkUnit; }
        bool IsActive(Milliseconds now) const { return !cancelled && !finished && now < expireAt; }
    };

    // A computed projectile's timing parameters (default params when m has no projectile). The registry's sweep and
    // hot windows and the bots' view (M2) all use this, so they agree.
    ProjectileParams ProjectileParamsOf(ActiveMechanic const& m);

    // ----------------------------------------------------------------------------------------------------------------
    // Failures and encounters
    // ----------------------------------------------------------------------------------------------------------------
    struct FailureEvent
    {
        enum class Type : uint8
        {
            Hit,
            MissedSoak,     // group failure: player is empty
            MissedStack,
            MissedBait,
            Moved,
            OffSpot,
            Acted,          // Zul'Gurub BM-Z1: a listed player cast (or, NoAttack, swung) in a Quiet window
            NotFound        // Zul'Gurub BM-Z2: a Search ended with this hidden thing unfound (group: player empty)
        };

        ObjectGuid encounter;           // the owner
        uint32 mechanicId = 0;
        uint32 tag = 0;
        Kind kind = Kind::Zone;
        ObjectGuid player;
        Type type = Type::Hit;
        uint32 damage = 0;
        Milliseconds at{ 0 };
    };

    char const* FailureTypeName(FailureEvent::Type type);

    struct PlayerLedger
    {
        uint32 total = 0;
        std::unordered_map<uint32, uint32> byTag;
    };

    // origin = a corner; X runs along `angle` for sizeX, Y along angle + 90 degrees for sizeY.
    struct RoomFrame
    {
        Position origin;
        float angle = 0.f;
        float sizeX = 0.f;
        float sizeY = 0.f;

        Frame ToFrame() const;
    };

    struct LaneSet
    {
        uint32 id = 0;
        ObjectGuid owner;
        RoomFrame frame;
        std::vector<uint32> lanes;      // mechanic ids, parallel to `rects`
        std::vector<LaneRect> rects;
        std::vector<LaneRect> freeLanes;    // ExceptOne: the lane left open, per call
        std::vector<uint32> cells;      // crossing cells (mechanic ids)
    };

    struct EncounterOptions
    {
        Color getOut = Color::Red;    // D5 palette
        Color getIn = Color::Blue;
        std::optional<uint32> bossStateId;
        // Lane sets (M1-FIX-LINES): lanes laid along the second axis of a set, and the crossing cells, draw in their
        // own colors so a crossing does not stack six layers of one color.
        Color crossLanes = Color::Yellow;
        Color cells = Color::Purple;
    };

    // Program entry errors kept per encounter (Encounter::programErrors); the count goes on past it.
    constexpr std::size_t kMaxProgramErrors = 16;

    // M5 (STAGE-M5-HANDOFF §3.2, WP-D): a unit of the encounter besides its owner. Program `add` and `hold` entries
    // track theirs with despawnAtEnd (the encounter's end despawns them); Mechanic::TrackUnit tracks a script's own
    // summon without it. Units that leave the world are dropped at the next Tick.
    struct EncounterUnit
    {
        ObjectGuid guid;
        uint32 entry = 0;
        bool despawnAtEnd = false;
    };

    // A prison unit holding a player (program `hold`): `aura` (0: none) is removed from the player when the prison
    // dies or leaves the world, and at the encounter's end.
    struct HeldPlayer
    {
        ObjectGuid prison;
        ObjectGuid player;
        uint32 aura = 0;
    };

    struct Encounter
    {
        ObjectGuid owner;
        uint32 bossStateId = 0;
        bool hasBossStateId = false;
        Color getOut = Color::Red;
        Color getIn = Color::Blue;
        Color crossLanes = Color::Yellow;
        Color cells = Color::Purple;
        std::unordered_map<ObjectGuid, PlayerLedger> ledger;
        std::vector<FailureEvent> events;   // capped at Rules::kMaxEventsPerEncounter (oldest dropped)
        uint32 groupFailures = 0;           // MissedSoak count
        std::function<void(FailureEvent const&)> onFailure;
        bool ending = false;                // EndEncounter was called during Tick; finished at the end of it
        // Players this encounter stacked Weakened on. Its end removes Weakened from them only, and not from a player
        // another encounter still on the map has also stacked.
        GuidSet weakenedPlayers;
        // Players a drill `marker` step put Marked (drill) on (M4 WP-F, 205009); the end removes it the same way.
        GuidSet markedPlayers;
        // M4 WP-F (STAGE-M4-R-REPORT M-1): program entries that failed (RunProgramEntry), oldest first, capped at
        // kMaxProgramErrors; programErrorCount counts every one. The sim takes them per iteration
        // (Sim::TakeProgramErrors) into its report; the dummy whispers each to its scope player.
        std::vector<std::string> programErrors;
        uint32 programErrorCount = 0;
        // The encounter's scope players (M4: the field keeps its M1 name). `.mech test` (owner = Mechanic Test
        // Owner): the GMs who ran it; only they and their group (raid) members are eligible for the test owner's
        // mechanics, and empty on a test owner = nobody (IsInTestScope). The training dummy (300402) is limited the
        // same way: its scope set is the player it runs for plus the players fighting it (MechanicDummyAI::Check
        // replaces it every second). The sim adds its actor. On a non-instanceable map a non-empty scope set limits
        // any owner the same way, and its summons too (T1 world bosses rule 27: the world-boss frame feeds the
        // threat list every second; Registry::ResolveScope). In an instance any other owner reaches every candidate.
        GuidSet testGms;
        // R-1 FW m4: testGms held a player at some point of this encounter (AddScopePlayer / SetScopePlayers). On a
        // non-instanceable map such a set that is empty again reaches nobody (Judge::FindScopeSource).
        bool scopeFed = false;
        // M4: the scope players' groups want the boss-mechanics bot strategy in the open world (the bot gate reads
        // it; set with AddScopePlayer by `.mech test`, the drill runner, the training dummy and the sim).
        bool wantsBots = false;
        // M4: steps scheduled on the encounter (Registry::Schedule), run at the start of a Tick at or after `at`,
        // in (at, seq) order. They go with the encounter.
        struct Task
        {
            Milliseconds at{ 0 };
            uint64 seq = 0;
            std::function<void(Creature* owner)> fn;
        };
        std::vector<Task> tasks;
        // ---- M5 (STAGE-M5-HANDOFF §3.2, WP-D): the boss descriptor ----
        // Set by Mechanic::Describe / EditDescriptor / SetPhase and the program entry `describe`; bots read a copy
        // through their DescriptorView (MechanicDescriptorView.h). It goes with the encounter.
        Descriptor descriptor;
        bool described = false;             // a descriptor was set: bots look only at encounters that have one
        uint32 descriptorStamp = 0;         // the DescriptorRevision of its last change (the view re-copies when it
                                            // moves; unique across the map's encounters, an owner's new one too)
        std::vector<EncounterUnit> units;   // adds and tracked units (not the owner)
        std::vector<HeldPlayer> held;       // prisons and the players they hold
        // Scarlet Monastery F6 (Mechanic::HoldTankFacing): sources whose bot tank holds its facing until the time
        // given (Registry::kForever: until released or the encounter ends). Bots only.
        std::unordered_map<ObjectGuid, Milliseconds> facingHolds;
        // The boss health trace (MechanicHpTrace.h): when the encounter began and its next tick (GameTime ms).
        int64 traceBeginMs = 0;
        int64 traceNextMs = 0;
        // The trace's begin line is out: the owner showed up as a traceable creature (TraceableOwner). Until then the
        // encounter logs nothing, so stalkers, triggers and despawned owners stay out of the trace (CLEAR5).
        mutable bool traceBegun = false;
    };

    // ----------------------------------------------------------------------------------------------------------------
    // The registry
    // ----------------------------------------------------------------------------------------------------------------
    class Registry : public DataMap::Base
    {
    public:
        static constexpr char const* kKey = "mod-boss-mechanics";
        // "Never": a mine without a lifetime expires at this time; a persistent zone without ticks schedules its next
        // tick here. Bots map it to Solver::kForever.
        static constexpr Milliseconds kForever{ std::numeric_limits<int64>::max() / 4 };

        explicit Registry(Map* map) : _map(map) { }

        static Registry* Get(Map const* map);   // nullptr when the map has none (bots: early-out)
        static Registry& GetOrCreate(Map* map);

        Map* GetMap() const { return _map; }

        // Changes whenever what bots see may have changed: Add, Commit, a timing change, Cancel, Detonate, a mine
        // arming, any prune or fizzle, encounter start and end, a lane set added. Bots compare it with the revision
        // they last planned for (M2 handoff §3.4, §3.6). Never 0, so a fresh bot state (seenRevision 0) always
        // differs.
        uint32 Revision() const { return _revision; }

        // ---- writes (scripts, command, hooks) ----
        // Registers a mechanic (assigns id and createdAt, applies the encounter palette). nullptr when refused
        // (BossMechanics.MaxActivePerMap reached, or the module is disabled).
        ActiveMechanic* Add(ActiveMechanic m);
        // Finalises timing, picks random targets, enforces the mine cap and spawns markers. Idempotent for the
        // markers; timing is recomputed on every call. Called by MechanicRef at the end of the statement, by
        // LaneBuilder, and by Tick for anything still uncommitted.
        void Commit(uint32 id);
        void FinalizeTiming(ActiveMechanic& m);    // also bumps the revision
        void Cancel(uint32 id);         // no damage; pruned (markers despawned) on the next Tick
        void Detonate(uint32 id);       // resolve on the next Tick (mines: then spent)
        Encounter& BeginEncounter(ObjectGuid owner, EncounterOptions const* opt = nullptr);
        // markers, mechanics, ledger; Weakened on the players this encounter stacked (unless another encounter on the
        // map stacked them too)
        void EndEncounter(ObjectGuid owner);
        void EndEncountersForBossState(uint32 bossStateId);
        // The boss-state hook's path: ends the encounters bound to bossStateId at the start of the next Tick, so the
        // boss script's JustDied (and anything else in the same call chain) can still read the ledger. At that tick
        // the state is re-read; a change the instance refused (still IN_PROGRESS / SPECIAL) keeps the encounter.
        void DeferEndEncountersForBossState(uint32 bossStateId);
        // Ends the owner's encounter at the start of the next Tick instead of now. For hooks that can run while the
        // map unloads a grid (AllCreatureScript::OnCreatureRemoveWorld): despawning markers there would queue objects
        // for removal mid-unload (Map::UnloadGrid asserts the remove list is empty). No-op without an encounter.
        void DeferEndEncounter(ObjectGuid owner);
        void ClearAll();                // every encounter (`.mech clear all`)
        // M4: begins the owner's encounter (when needed), adds `player` to its scope set and marks it as wanting bots.
        Encounter& AddScopePlayer(ObjectGuid owner, ObjectGuid player);
        // M4 WP-F (STAGE-M4-R-REPORT m-5): replaces the owner's scope set (begins the encounter when needed, marks it
        // as wanting bots). The training dummy prunes the players who left its fight this way.
        Encounter& SetScopePlayers(ObjectGuid owner, GuidSet players);
        // M4 WP-F (M-1): records a failed program entry on the owner's encounter (no-op without one).
        void NoteProgramError(ObjectGuid owner, std::string error);
        // M4: runs `fn(owner)` at the first Tick at or after `at` (GameTime ms), while the owner's encounter lives and
        // the owner is an alive creature on this map (else the task is dropped). Begins the encounter when needed.
        // Tasks run before the mechanics step, outside the tick's iteration: they may Add, Schedule and end
        // encounters. The closure must capture guids, never unit pointers.
        void Schedule(ObjectGuid owner, Milliseconds at, std::function<void(Creature* owner)> fn);
        void CancelScheduled(ObjectGuid owner);     // drops the owner's pending tasks
        std::size_t ScheduledCount(ObjectGuid owner) const;
        void Tick(Milliseconds now);    // from AllMapScript::OnMapUpdate (C2), full map updates only
        void PostFailure(FailureEvent const& e);
        // Replaces the bot's earlier reservation on that mechanic (keeping its `since`; a new one with since 0 starts
        // now). Bumps ReservationRevision when the entry is new or its point, facing, slot or claim changed; a
        // re-reserve that only moves `until` does not.
        void Reserve(uint32 id, Reservation r);
        void Unreserve(uint32 id, ObjectGuid bot);  // bumps ReservationRevision when the bot had an entry
        // Jump (Stratholme X3): a bot's brain launched (or tried to launch) a hop for Jump `id`: splineId is the hop's
        // spline (0: refused), [from, to] its planned air time. Replaces the bot's earlier note on that Jump; never
        // bumps a revision (bots do not plan on each other's hops).
        void NoteHop(uint32 id, ObjectGuid bot, HopNote note);
        // Changes whenever another bot's reservations may have changed (Reserve, Unreserve, pruning at `until`, a
        // mechanic holding reservations removed). Separate from Revision() so a reservation never re-plans the bots
        // that only follow hazards. Never 0.
        uint32 ReservationRevision() const { return _reservationRevision; }
        LaneSet& AddLaneSet(ObjectGuid owner, RoomFrame const& frame);
        LaneSet* FindLaneSetMutable(uint32 id);

        // ---- M5 descriptor (STAGE-M5-HANDOFF §3.2, WP-D) ----
        // Changes whenever what a bot's DescriptorView copies may have changed: a descriptor set or edited, a phase, a
        // cast note, an encounter unit or prison added or gone, an encounter ended. Separate from Revision() (like
        // ReservationRevision) so a cast note never re-plans the bots that only dodge. Claims do not bump it: bots
        // read them live. Never 0.
        uint32 DescriptorRevision() const { return _descriptorRevision; }
        // Sets (replaces) the owner's descriptor; begins the encounter when needed.
        void Describe(ObjectGuid owner, Descriptor d);
        // Edits the owner's descriptor in place (begins the encounter when needed; a first edit starts from an empty
        // descriptor).
        void EditDescriptor(ObjectGuid owner, std::function<void(Descriptor&)> const& fn);
        void SetPhase(ObjectGuid owner, uint32 phase);
        // The script's scheduler: `caster`'s cast of `spellId` is next due at `at` (GameTime ms).
        void NoteNextCast(ObjectGuid caster, uint32 casterEntry, uint32 spellId, Milliseconds at);
        // A cast seen starting (the `every` cadence counts from it); WP-I calls it when it sees a listed cast.
        void NoteCastStarted(ObjectGuid caster, uint32 casterEntry, uint32 spellId, Milliseconds start);
        Desc::CastNoteBook const& CastNotes() const { return _castNotes; }
        // Kick claims (§3.3, WP-I): one bot per cast (caster + spell + cast start); a claim lasts until `expires`
        // (pass the cast end) or a release, and expired ones are pruned every Tick. ClaimCast: true when `bot` holds
        // the cast now (taken, or already its own); false while another bot holds it.
        bool ClaimCast(Desc::CastKey const& cast, ObjectGuid bot, Milliseconds expires);
        ObjectGuid CastClaimHolder(Desc::CastKey const& cast) const;      // empty: nobody (or expired)
        void ReleaseCast(Desc::CastKey const& cast, ObjectGuid bot);
        // SM HEROIC-1 fix 4: the bot's kick did not stop the cast; the claim goes back once per cast
        // (Desc::ClaimBook::ReleaseResisted). false: already released once, the claim stays.
        bool ReleaseResistedCast(Desc::CastKey const& cast, ObjectGuid bot, Milliseconds expires);
        Desc::ClaimBook const& Claims() const { return _claims; }
        // Adds `unit` to the owner's encounter units (begins the encounter when needed; once per guid).
        void TrackUnit(ObjectGuid owner, ObjectGuid unit, uint32 entry, bool despawnAtEnd);
        // `prison` holds `player` (the prison is tracked too, despawned at the end).
        void NoteHeld(ObjectGuid owner, ObjectGuid prison, ObjectGuid player, uint32 aura);
        // The live encounter `unit` belongs to: as its owner, else as a tracked unit. nullptr: none.
        Encounter const* FindEncounterOfUnit(ObjectGuid unit) const;

        // ---- Scarlet Monastery F6 (tank facing holds; bots only) ----
        // The bot tank of `source` holds its facing until `until` (Registry::kForever: until released); a later call
        // replaces the time. Begins the owner's encounter when needed; goes with it.
        void HoldTankFacing(ObjectGuid owner, ObjectGuid source, Milliseconds until);
        void ReleaseTankFacing(ObjectGuid owner, ObjectGuid source);
        // `source`'s tank must not re-face it now: an encounter hold not yet over, or an active mechanic with
        // HoldTankFacing naming it (or owned by it, when it names none).
        bool TankFacingHeld(ObjectGuid source, Milliseconds now) const;

        // ---- resolve spell (C2's spell_boss_mechanics_resolve calls these) ----
        // OnObjectAreaTargetSelect: keeps the units inside ctx (shape, sweep band, only/exclude), eligible, not
        // tank-exempt, player-controlled, and not yet hit this pass; records them in hitPerPass. A mechanic that is
        // gone or has no active ctx empties the list.
        void FilterResolveTargets(uint32 id, std::list<WorldObject*>& targets);
        // OnEffectLaunchTarget: the flat damage for this target (tank number for the tank when pctTank >= 0).
        int32 ResolveDamageFor(uint32 id, Unit const* target) const;
        // AfterHit: posts Hit for players, applies Weakened when flagged, calls onHit. Ignores units that are not
        // player-controlled (a reflected or otherwise stray hit never reaches the ledger). C2 casts the rider itself.
        void OnResolveHit(uint32 id, Unit* target, uint32 damage);

        // ---- reads (bots, scripts, command): filter by `now`; only Tick() prunes ----
        template <class F>
        void ForEachActive(Milliseconds now, F&& f) const
        {
            for (auto const& [id, m] : _mechanics)
                if (m.IsActive(now))
                    f(m);
        }

        template <class F>
        void ForEachEncounter(F&& f) const
        {
            for (auto const& [owner, e] : _encounters)
                f(e);
        }

        template <class F>
        void ForEachLaneSet(F&& f) const
        {
            for (auto const& [id, ls] : _laneSets)
                f(ls);
        }

        ActiveMechanic const* Find(uint32 id) const;
        ActiveMechanic* FindMutable(uint32 id);
        LaneSet const* FindLaneSet(uint32 id) const;
        Encounter const* FindEncounter(ObjectGuid owner) const;
        Encounter* FindEncounterMutable(ObjectGuid owner);
        std::size_t Size() const { return _mechanics.size(); }

        // ---- evaluation (one code path for the resolve filter, scripts and the M2 solver) ----
        // Live pose of the anchor (unit anchors read the unit now; falls back to the last known pose when it is
        // gone) and the effective shape (Line(from, to): direction and length from the two anchors).
        Geo::Pose AnchorPose(ActiveMechanic const& m) const;
        Shape EffectiveShape(ActiveMechanic const& m, Geo::Pose& pose) const;
        // Shape kinds: inside the hitbox now (false for `who` when the shape is anchored on `who`, decision §7.7).
        // Spread/RunOut: within the radius of a carrier other than `who`. Stack/Soak: inside the shape. Stack
        // Cluster(n): at least n eligible players other than `who` within the radius of the point. Spot: within the
        // radius of who's own spot. Jump: inside the shape, in the air or not. Hide: in range and in the source's sight
        // now (real line of sight to the point at kTargetHeightYd; `who` alive in the map: to that unit). Other
        // kinds: false.
        bool ContainsPoint(ActiveMechanic const& m, Position const& p, ObjectGuid who = ObjectGuid::Empty) const;
        bool ContainsUnit(ActiveMechanic const& m, Unit const* who) const;
        // When the point is dangerous (empty when it is outside the shape). Times are absolute.
        std::vector<HotWindow> HotWindows(ActiveMechanic const& m, Position const& p) const;
        bool IsEligible(ActiveMechanic const& m, Unit const* who) const;
        bool IsTankExempted(ActiveMechanic const& m, Unit const* who) const;
        // Tank-exempt shapes: the player never hit (B7: the anchor creature's victim, else the owner's victim);
        // empty when not tank-exempt or nobody is the victim.
        ObjectGuid ExemptVictim(ActiveMechanic const& m) const;
        Role RoleOf(ActiveMechanic const& m, Player const* player) const;
        // Bait: who the rule picks now (empty guid when nobody qualifies).
        ObjectGuid BaitPick(ActiveMechanic const& m) const;
        // Spread/RunOut: the carriers right now (targets, all eligible, or self-trigger stacks).
        std::vector<ObjectGuid> Carriers(ActiveMechanic const& m) const;
        // Stormwind Stockade BM-S (F33): a Spread's radius for one player (shape.radius unless RadiusPerStack: then
        // SpreadRange::RadiusFor on the player's stacks now; a null unit has none), and the range between two players
        // (SpreadRange::PairRange: the larger of the two). Other kinds: shape.radius.
        float SpreadRadiusOf(ActiveMechanic const& m, Unit const* player) const;
        float SpreadPairRange(ActiveMechanic const& m, Unit const* a, Unit const* b) const;
        bool PerPlayerRadius(ActiveMechanic const& m) const
        {
            return m.kind == Kind::Spread && m.radiusByAura.Active();
        }
        // The eligible players of the mechanic right now (candidates: alive, in world, not GM, in test scope and
        // range). Stack Cluster(n): the players who each need n others around them.
        std::vector<ObjectGuid> EligiblePlayers(ActiveMechanic const& m) const;
        // One of the mechanic's candidates right now (alive, in world, not GM, in scope and reach), eligible or not
        // (T1 world bosses F-1b: KeepOutIneligible).
        bool IsCandidate(ActiveMechanic const& m, Player const* player) const;
        // Razorfen Kraul BM-R1 (F52): does this HoldStill bind `player`: once its window opened the players it fixed
        // then, before that its targets, else a candidate who is eligible now. False for every other kind.
        bool HoldStillLists(ActiveMechanic const& m, Player const* player) const;
        // Razorfen Kraul BM-R1 (F52), from the spell hook: `caster` completed a cast now. When it is a player or a
        // unit a player controls (Quiet::CastIsNoise), every strict HoldStill whose window is open and lists that
        // player notes it (posted as `Acted` by the next StepHoldStill). Cheap when nothing strict is live
        // (StrictHoldGateOpen).
        void NoteStrictCast(Unit const* caster, bool triggered, Milliseconds now);
        // Every candidate of the mechanic right now, in one pass over the map (Gnomeregan HEROIC-13 G's claim log:
        // read once per Soak rather than IsCandidate per player).
        std::vector<Player*> Candidates(ActiveMechanic const& m) const { return CandidatePlayers(m); }
        // Jump (Stratholme X3): how `who` counts at the Jump's resolve now (Jump::Clear: falling, a noted hop still in
        // flight, or with countPlanned a noted hop whose planned air time covers now).
        Jump::ClearBy JumpClearBy(ActiveMechanic const& m, Unit const* who, Milliseconds at, bool countPlanned) const;
        void SampleHops(ActiveMechanic& m, Milliseconds now);
        // Hide (Blackrock Depths BD1): the source's position now (its unit, else the last known pose), and whether the
        // source sees `p` (or `who`, when it is a unit in the map) from there. Range is not checked here.
        Position HideSource(ActiveMechanic const& m) const;
        bool HideSees(ActiveMechanic const& m, Position const& p, Unit const* who = nullptr) const;
        // Dire Maul BM-D3 (F56): the spec's blockers alive now (a game object while spawned in this map, a point
        // always), for a Geometric() Hide's plane judge.
        std::vector<Hide::Blocker> HideLiveBlockers(ActiveMechanic const& m) const;
        // Gaze (Scarlet Monastery F13): the source's position now (its unit, else the last known pose), and whether a
        // player at `p` facing `facing` faces it (Gaze::Faces; range is not checked here).
        Position GazeSource(ActiveMechanic const& m) const;
        bool GazeFaces(ActiveMechanic const& m, Position const& p, float facing) const;

        // ---- Zul'Gurub BM-Z1: ZoneSet (MechanicZoneSet.h; Mechanic::ZoneSetAdd / ZoneSetRemove) ----
        // Adds a circle to the set `id` (live over [from, until]; until Registry::kForever: until removed) and draws
        // its ring within the map's budget. Bumps the revision. Returns the circle's id (0: refused: no such live set,
        // or a radius below ZoneSets::kMinRadiusYd).
        uint32 AddZoneSetCircle(uint32 id, Position const& at, float radius, Milliseconds from, Milliseconds until);
        // Removes one circle (its ring despawns). Bumps the revision. False: no such set or circle.
        bool RemoveZoneSetCircle(uint32 id, uint32 circleId);
        // The map's ZoneSet rings drawn now, over every live set (`.mech list`).
        std::size_t ZoneSetRingCount() const;

        // ---- Zul'Gurub BM-Z2 (MechanicHunt.cpp; Mechanic::LockAim) ----
        // A live mechanic's unit `to` end becomes the point `at` (the lane stops following). Bumps the revision.
        // False: no such live mechanic, or no unit `to` end.
        bool LockAimAt(uint32 id, Position const& at);

        // ---- Blackfathom Deeps BM-B1 (F70; Mechanic::SetClaimRank) ----
        // A live Soak's claim rank (MechanicRef::ClaimRank); bumps the revision when it changes. False: no such live
        // Soak.
        bool SetClaimRank(uint32 id, int32 rank);

        // ---- Zul'Gurub BM-Z3 (MechanicPools.cpp; Mechanic::PoolAdd, PoolSpoil, PoolsDrink ...) ----
        // Runs `fn` on the live pool ledger `id`; when it returns true the revision is bumped and the pools' markers
        // are redrawn. False: no such live ledger.
        bool EditPools(uint32 id, std::function<bool(Pools::State&)> const& fn);

    private:
        Unit* FindUnit(ObjectGuid guid) const;
        bool OwnerPresent(ActiveMechanic const& m) const;
        // Alive, in world, not GM, eligible by IsInTestScope; on a non-instance map also within
        // BossMechanics.OpenWorld.CandidateRadius of the owner (the anchor's last pose when the owner is gone).
        std::vector<Player*> CandidatePlayers(ActiveMechanic const& m) const;
        // Whose scope set limits a mechanic (Judge::FindScopeSource): `.mech test` and the training dummy, and on a
        // non-instanceable map any owner (or its summoner) whose encounter has a scope set (T1 world bosses rule 27).
        // nobody: a test owner without an encounter; encounter null and not nobody: everyone in reach.
        struct ScopeView
        {
            bool nobody = false;
            Encounter const* encounter = nullptr;
        };
        ScopeView ResolveScope(ActiveMechanic const& m) const;
        // In the view's scope set or the same raid as one of its players (Judge::InScopeSet).
        bool InScope(ScopeView const& scope, Player const* player) const;
        // ResolveScope + InScope for one player.
        bool IsInTestScope(ActiveMechanic const& m, Player const* player) const;
        Color DefaultColor(Encounter const& e, Family f) const;

        void Step(ActiveMechanic& m, Milliseconds now);
        void StepShape(ActiveMechanic& m, Milliseconds now);
        void StepProjectile(ActiveMechanic& m, Milliseconds now);
        void StepMine(ActiveMechanic& m, Milliseconds now);
        void StepPersistent(ActiveMechanic& m, Milliseconds now);
        void StepCarriers(ActiveMechanic& m, Milliseconds now);
        void StepStackSoak(ActiveMechanic& m, Milliseconds now);
        void StepBait(ActiveMechanic& m, Milliseconds now);
        void StepHoldStill(ActiveMechanic& m, Milliseconds now);
        void StepStrictHold(ActiveMechanic& m);     // Razorfen Kraul BM-R1 (F52)
        void StepSpot(ActiveMechanic& m, Milliseconds now);
        void StepJump(ActiveMechanic& m, Milliseconds now);
        void StepHide(ActiveMechanic& m, Milliseconds now);
        void StepGaze(ActiveMechanic& m, Milliseconds now);
        // Zul'Gurub BM-Z1 (MechanicRaid.cpp): the Quiet judge; a ZoneSet's expiries and resolve passes; its rings.
        void StepQuiet(ActiveMechanic& m, Milliseconds now);
        void StepZoneSet(ActiveMechanic& m, Milliseconds now);
        void DespawnZoneSetRings(ActiveMechanic& m, std::vector<uint64> const& rings);
        // Draws the rings of `m`'s circles that have none (and never lost one), dropping the map's oldest rings first
        // so the budget holds.
        void DrawZoneSetRings(ActiveMechanic& m);
        // Zul'Gurub BM-Z2 (MechanicHunt.cpp): a Search's roster, sweep, plan and finds; a Screen's holders and
        // coverage.
        void StepSearch(ActiveMechanic& m, Milliseconds now);
        void StepScreen(ActiveMechanic& m, Milliseconds now);
        // Zul'Gurub BM-Z3 (MechanicPools.cpp): the ledger's check (assignments, the judge, the kill spots) and its
        // markers (a ring per poisoned pool, a disc per spoiled one; redrawn when one grows or spoils).
        void StepPools(ActiveMechanic& m, Milliseconds now);
        void DrawPoolMarkers(ActiveMechanic& m);
        // Hide: places every eligible player in range on a spot behind a live blocker (MechanicHide.h Assign, each
        // candidate spot judged by a real ray, the floor and the encounter's lasting zones). `force`: even when
        // nothing changed (Hide::NeedsReplace). Bumps the revision when the spots change.
        void PlaceHide(ActiveMechanic& m, bool force);
        // One Stack/Soak judgement (a single resolve, or one pass of a lasting one).
        void JudgeStackSoak(ActiveMechanic& m, uint32 pass, Milliseconds now);
        // Shape kinds anchored on a player: that player (never hit by its own shape, decision §7.7); else empty.
        ObjectGuid ShapeExclude(ActiveMechanic const& m) const;

        // One resolve pass: sets ctx, casts through the bridge (or, with no damage, rider or Weakened, only collects
        // who is inside), clears ctx. Returns the units hit this pass.
        std::vector<ObjectGuid> ResolvePass(ActiveMechanic& m, uint32 pass, Geo::Pose const& pose,
            Shape const& shape, ObjectGuid exclude = ObjectGuid::Empty, ObjectGuid only = ObjectGuid::Empty,
            std::optional<SweepBand> band = std::nullopt, float pairCarrierYd = 0.f);
        bool CastsSpell(ActiveMechanic const& m) const;
        bool InsideCtx(ActiveMechanic const& m, Unit const* u) const;
        void Report(ActiveMechanic& m, ResolveResult const& r);
        void PlayerFailure(ActiveMechanic& m, ObjectGuid player, FailureEvent::Type type, uint32 damage = 0);
        void ApplyWeakened(ActiveMechanic& m, Player* player);
        void EnforceCap(ActiveMechanic& m);
        void PickTargets(ActiveMechanic& m);
        void Remove(ActiveMechanic& m);     // despawn markers + fizzle callback; caller erases
        void FinishEncounter(ObjectGuid owner);
        // One boss health trace line for `e` (MechanicHpTrace.h); the caller checks the trace is on.
        void TraceHealth(Encounter const& e, HpTrace::Event event, int64 nowMs) const;
        // Logs the encounters due at `nowMs` (end of Tick).
        void TraceHealthTick(int64 nowMs);
        static bool TraceableOwner(Unit const* unit);
        void RunTasks(Milliseconds now);    // M4: the due Schedule tasks (start of Tick)
        // M5: prunes claims, cast notes and units gone from the world; frees players whose prison died (Tick).
        void StepDescriptors(Milliseconds now);
        // M5: the encounter's descriptor side at its end: despawns its adds, frees its prisoners, drops their notes
        // and claims.
        void EndDescriptor(Encounter& e);
        void BumpDescriptorRevision()
        {
            if (++_descriptorRevision == 0)
                _descriptorRevision = 1;
        }

        void BumpRevision()
        {
            if (++_revision == 0)
                _revision = 1;
        }

        void BumpReservationRevision()
        {
            if (++_reservationRevision == 0)
                _reservationRevision = 1;
        }

        Map* _map;                      // the map that owns this registry (CustomData): always outlives it
        uint32 _nextId = 1;
        uint32 _nextLaneSetId = 1;
        uint32 _revision = 1;
        uint32 _reservationRevision = 1;
        uint32 _descriptorRevision = 1;
        uint64 _nextTaskSeq = 1;
        Desc::CastNoteBook _castNotes;      // M5: every caster's notes on this map
        Desc::ClaimBook _claims;            // M5: kick claims
        bool _ticking = false;
        std::map<uint32, ActiveMechanic> _mechanics;
        std::map<uint32, LaneSet> _laneSets;
        std::unordered_map<ObjectGuid, Encounter> _encounters;
        std::vector<ObjectGuid> _pendingEnds;
        std::vector<ObjectGuid> _deferredEnds;     // DeferEndEncounter: ended at the start of the next Tick
        std::vector<uint32> _deferredBossStates;    // DeferEndEncountersForBossState: checked at the next Tick
    };

    // M2 bot waker (handoff §3.6): called by OnMapUpdate right after `reg.Tick(now)`, on the map's update thread, for
    // every map with a registry. The playerbots glue installs it at startup; nullptr (the default) = no call.
    using BotAfterTickFn = void (*)(Map* map, Registry& reg, Milliseconds now);
    void SetBotAfterTick(BotAfterTickFn fn);

    // Wailing Caverns CLEAR6 (DIAG-SKUM bug 2): called by the death and evade hooks when a boss encounter's owner (one
    // with a bossStateId) dies or evades, before the encounter ends, on the map's update thread. The playerbots glue
    // installs a log-only dump of the bots' counters; nullptr (the default) = no call. `why`: "death" or "evade".
    using BotEncounterEndFn = void (*)(Map* map, Unit const* owner, char const* why);
    void SetBotEncounterEnd(BotEncounterEndFn fn);

    // Razorfen Kraul BM-R1 (F52): the spell hook's gate. A strict HoldStill keeps it open until its window's end (plus
    // a second); the hook runs Registry::NoteStrictCast only while it is open. One relaxed atomic load.
    void KeepStrictHoldGateOpen(Milliseconds until);
    bool StrictHoldGateOpen(Milliseconds now);

    // M4 global failure sink (STAGE-M4-HANDOFF §3.3; Sim::SetFailureSink): every FailureEvent of every encounter on
    // every map, after the encounter's own onFailure callback. One sink; nullptr (the default) = none. Called on the
    // map's update thread: the sink must be safe there (the sim runs MapUpdate.Threads 0).
    using FailureSinkFn = void (*)(Map const* map, FailureEvent const& e);
    void SetFailureSink(FailureSinkFn fn);
}

#endif
