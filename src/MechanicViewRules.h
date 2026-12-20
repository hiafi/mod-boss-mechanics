/*
 * mod-boss-mechanics: the pure rules the bots' view (MechanicBotView) uses to turn the player kinds into solver input
 * (dungeon-mechanics STAGE-M3-HANDOFF §3.2, §3.4, §3.6, WP-V).
 *
 * No AzerothCore includes: the view resolves units into the plain values below, and tests/view_rules_test.cpp compiles
 * these with the host compiler (and runs them through the solver). Distances are yards, times absolute GameTime ms.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_VIEW_RULES_H
#define MOD_BOSS_MECHANICS_MECHANIC_VIEW_RULES_H

#include "MechanicSolver.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

namespace BossMechanics::ViewRules
{
    using Ms = std::chrono::milliseconds;

    // A bot with no plan yet: its current spot plus this (it is about to plan; others re-plan on its reservation).
    constexpr float kUnplannedBotSlackYd = 0.5f;
    // Bait: the picker stays this much beyond the farthest other player (§3.4).
    constexpr float kBaitLeadYd = 2.f;
    // A region's margin and drift never take more than this share of its inner radius, so it never vanishes.
    constexpr float kRegionShrinkShare = 0.5f;

    // Radius of the largest circle inside the shape (how deep "inside" can go).
    inline float InRadius(Shape const& s)
    {
        switch (s.type)
        {
            case ShapeType::Circle:
                return std::max(0.f, s.radius);
            case ShapeType::Donut:
                return std::max(0.f, (s.radius - s.inner) * 0.5f);
            case ShapeType::Cone:
            {
                if (s.angleDeg >= 360.f)
                    return std::max(0.f, s.length);
                float const half = Geo::DegToRad(std::max(0.f, s.angleDeg)) * 0.5f;
                if (half >= Geo::kPi * 0.5f)
                    return std::max(0.f, s.length * 0.5f);
                float const sn = std::sin(half);
                return std::max(0.f, s.length * sn / (1.f + sn));
            }
            case ShapeType::Line:
                return std::max(0.f, std::min(s.width * 0.5f, (s.length - s.excludeStart) * 0.5f));
        }
        return 0.f;
    }

    // A region's margin: the base safety margin, at most kRegionShrinkShare of its inner radius.
    inline float RegionMarginYd(Shape const& s, float baseYd)
    {
        return std::clamp(baseYd, 0.f, InRadius(s) * kRegionShrinkShare);
    }

    // How far a region may drift with its moving anchor (the second pose, below), capped the same way.
    inline float RegionDriftYd(Shape const& s, float driftYd)
    {
        return std::clamp(driftYd, 0.f, InRadius(s) * kRegionShrinkShare);
    }

    // A region on a moving anchor: the live pose and the pose `driftYd` along its heading. Regions intersect their
    // poses, so the bot stands where it stays inside while the anchor walks on (WP-A: drift as poses, not margin).
    inline std::vector<Geo::Pose> MovingPoses(Geo::Pose const& live, float headingRad, float driftYd)
    {
        std::vector<Geo::Pose> poses{ live };
        if (driftYd > 0.01f)
        {
            Geo::Pose ahead = live;
            ahead.x += std::cos(headingRad) * driftYd;
            ahead.y += std::sin(headingRad) * driftYd;
            poses.push_back(ahead);
        }
        return poses;
    }

    // Where another player will stand at a mechanic's judge time (§3.4 "planned spot").
    enum class SpotSource : std::uint8_t
    {
        Reservation,    // its live reservation on this mechanic
        Plan,           // a bot's plan target (Escape, Hold, Freeze), from the glue
        BotNow,         // a bot with no plan: its current spot, slack for its motion
        HumanNow        // a human: its current spot plus HumanSlackYd (decision §7.1)
    };

    struct SpotInputs
    {
        bool hasReservation = false;
        Geo::Vec3 reserved;
        float reservedFacing = 0.f;
        bool isBot = false;
        bool hasPlan = false;
        Geo::Vec3 plan;
        float planFacing = 0.f;
        Geo::Vec3 now;
        float nowFacing = 0.f;
        bool moving = false;
        float speed = 0.f;              // run speed (yd/s)
    };

    struct Spot
    {
        Geo::Vec3 p;
        float slackYd = 0.f;
        float facing = 0.f;
        SpotSource source = SpotSource::HumanNow;

        bool Planned() const { return source == SpotSource::Reservation || source == SpotSource::Plan; }
    };

    // Precedence: reservation, plan (bots), current spot. A moving bot without a plan gets its speed x `recheck`
    // on top of kUnplannedBotSlackYd (it is re-read that often).
    inline Spot PlannedSpot(SpotInputs const& s, float humanSlackYd, Ms recheck)
    {
        Spot out;
        if (s.hasReservation)
        {
            out.p = s.reserved;
            out.facing = s.reservedFacing;
            out.source = SpotSource::Reservation;
            return out;
        }
        if (s.isBot && s.hasPlan)
        {
            out.p = s.plan;
            out.facing = s.planFacing;
            out.source = SpotSource::Plan;
            return out;
        }
        out.p = s.now;
        out.facing = s.nowFacing;
        if (s.isBot)
        {
            out.source = SpotSource::BotNow;
            out.slackYd = kUnplannedBotSlackYd;
            if (s.moving)
                out.slackYd += std::max(0.f, s.speed) * std::chrono::duration<float>(recheck).count();
            return out;
        }
        out.source = SpotSource::HumanNow;
        out.slackYd = std::max(0.f, humanSlackYd);
        return out;
    }

    // Whose circle this bot plans against (M4 WP-Q, G3): another player's Spread/RunOut circle, and the Bait
    // picker's landing circle, go into the view only at a planned spot that is for this mechanic (the bot's
    // reservation on it: every solve with a task publishes one, and a claim role holding its spot does) or at a
    // human's spot. A group bot that has not planned for it yet stands at its current spot or walks a plan made for
    // something else; it is about to move for the mechanic itself, and its own side keeps everyone out meanwhile
    // (CarriedCircle and the picker's hazards see the others' planned spots). Placing it early made the others yield
    // first and the carrier then saw them clear and stayed: a RunOut carrier in the middle of the Ras stack pushed the
    // whole stack out of its region (MissedStack), and the picker's current spot blocked the way in of a member.
    inline bool PlaceOtherCircle(Spot const& s)
    {
        return s.source == SpotSource::Reservation || s.source == SpotSource::HumanNow;
    }

    // Stratholme F-1b (R-1-BM M-1): the window of another carrier's soft blocker (Input::softHazards, its live spot).
    // A carrier keyed on an aura (SelfTrigger: Barthilas's Contagion, re-registered every 2 s with a 4 s warning) is a
    // threat for as long as it carries the aura, not only in the RunOut's resolve window, which is always 2-4 s
    // ahead: the blocker is hot from now to the end of that window. Any other carrier keeps its own window (Ras's
    // rolling RunOut, Maleki's curse: the danger is the landing).
    inline Solver::Timing SoftCarrierTiming(Solver::Timing const& window, Ms now, bool continuous)
    {
        if (!continuous)
            return window;
        return Solver::MakeInterval(now, std::max(now, std::max(window.from, window.to)));
    }

    // Sunken Temple CLEAR2 (MechanicRef::Contagion; the Avatar of Hakkar's Corrupted Blood): an aura-keyed Spread or
    // RunOut that is re-registered while anyone carries, and that only jumps to clean players. Its carrier task does
    // not hold the bot's spot (TaskHoldUntil skips it as an Avoider's: Watch's TargetOk still keeps the carrier's
    // circle off clean allies), or a carrier holds for as long as it carries and never chases, strands or gives the
    // role band back. Any other carrier task holds to its window's end.
    inline bool CarrierTaskHolds(bool contagion)
    {
        return !contagion;
    }

    // Contagion: carriers are neither each other's allies (a carrier's circle keeps only the clean eligible players
    // out) nor each other's hazards (a carrier skips the other carriers' circles and soft blockers), so carriers can
    // stand together in a shared soak. A clean player still sees every carrier's circle.
    inline bool SeesOtherCarrier(bool meCarrier, bool contagion)
    {
        return !(meCarrier && contagion);
    }

    // The players a carrier's circle must keep out: every eligible player but `self` and, for a contagion, but the
    // other carriers too. Order kept.
    template <class Id>
    std::vector<Id> CarriedAllies(std::vector<Id> const& eligible, std::vector<Id> const& carriers, Id const& self,
        bool contagion)
    {
        std::vector<Id> out;
        out.reserve(eligible.size());
        for (Id const& g : eligible)
        {
            if (g == self)
                continue;

            if (contagion && std::find(carriers.begin(), carriers.end(), g) != carriers.end())
                continue;

            out.push_back(g);
        }
        return out;
    }

    // Stratholme X4 (MechanicRef::Lethal): a lethal wall is never crossed, not even in its warning. The kit arms its
    // walls 2 s after the pull grip (handoff §10): a bot that started across in that warning would stand in the wall
    // when it lights. Its window opens now (an Instant or Interval keeps its end); a mine or a projectile keeps its
    // own timing (Lethal does not fit a mine, and a projectile's per-point windows hang on its launch time).
    inline Solver::Timing LethalTiming(Solver::Timing const& t, Ms now)
    {
        if (t.type != Solver::TimingType::Instant && t.type != Solver::TimingType::Interval)
            return t;
        Solver::Timing out = t;
        out.from = std::min(t.from, now);
        return out;
    }

    // Stratholme F-2b (R-2-FW m-4): the kit's lethal walls strike pets too, and a follow pet stands PET_FOLLOW_DIST
    // (PetDefines.h, 2 yd) beside its owner at PET_FOLLOW_ANGLE (pi/2): a bot facing along a wall at the 0.75 yd
    // margin keeps its Imp up to 1.25 yd inside the strip. A bot with a pet or guardian keeps a lethal hazard this
    // much farther off: its margin reaches the follow distance + 1 yd. The extra counts as drift, so the reduced-margin
    // pass and the Fallback's lethal screen (Detail::LethalOnly: drift + tightMarginYd) keep it too.
    // A shape that turns with its unit (a Line, or a Cone narrower than a full circle, anchored on the unit with
    // followFacing and no `to`) is seen at the facing and at +-slack too: a frontal's facing jitters. BFD CLEAR2
    // (2026-12-13): an ExactFacing one keeps its one pose. A script-turned light's future is already its look-ahead
    // zones, and fanned, every way out of it read deeper in a side pose (Detail::WalkPath's start exemption), so no
    // path or NoPath exit was left.
    inline bool FansFacing(bool unitAnchor, bool followFacing, bool hasTo, bool exactFacing, float slackRad,
        Shape const& shape)
    {
        return unitAnchor && followFacing && !hasTo && !exactFacing && slackRad > 0.f
            && (shape.type == ShapeType::Line || (shape.type == ShapeType::Cone && shape.angleDeg < 360.f));
    }

    constexpr float kPetFollowYd = 2.f;         // PET_FOLLOW_DIST
    constexpr float kPetLethalSlackYd = 1.f;

    inline float LethalPetExtraYd(float safetyMarginYd, bool hasPet)
    {
        return hasPet ? std::max(0.f, kPetFollowYd + kPetLethalSlackYd - safetyMarginYd) : 0.f;
    }

    // Blackrock Spire F-3 (STAGE-SWEEP-DIAG Finding 2): the extra keeps the pet out of a wall that would kill it, so
    // only a lethal hazard that strikes pets gets it. `strikesPets` false: one eligible to players only
    // (Eligibility::playersOnly, the drill's only=member) or one whose owner spares pets (MechanicRef::SparesPets: the
    // kit's LethalRing with pets = false, Drakkisath's duel ring, which pushes a pet out). With the extra, a pet owner
    // challenged in the duel ring found no spot: the ring forbade 8.0 yd and out, the Thunderclap 8.75 yd and in.
    inline float LethalPetExtraYd(float safetyMarginYd, bool hasPet, bool strikesPets)
    {
        return strikesPets ? LethalPetExtraYd(safetyMarginYd, hasPet) : 0.f;
    }

    // Stratholme F-1b (R-1-KIT F2): a Spread/RunOut registered with no warning (resolveAt <= createdAt) and no
    // persistence cannot be dodged: it resolves on the registry's next tick (a script's hit routed through the
    // registry, DungeonKit's RegistryHit: a RunOut measured from the boss, reach + 10 yd, on the tank too). It stays
    // out of the bot view: a bot told to leave a 20-40 yd circle round the boss would walk the tank off it.
    inline bool Undodgeable(Ms createdAt, Ms resolveAt, bool persistent)
    {
        return !persistent && resolveAt <= createdAt;
    }

    // Soak, KeepOutIneligible (T1 world bosses F-1b, W2 request 4): a player who is a candidate of the Soak (alive, in
    // reach, in scope) but not eligible (another Brand's bearer, a Twisted Reflection or Mark carrier) keeps out of
    // it like a non-claimer. Never the Soak's own anchor (it carries the circle; a Brand bearer stands in its own
    // share) and never a decoy. Without the flag an ineligible player gets no task from a Soak.
    inline bool KeepsOutIneligible(bool flagged, bool decoy, bool candidate, bool anchorIsSelf)
    {
        return flagged && !decoy && candidate && !anchorIsSelf;
    }

    // Spread/RunOut separation, the avoider's side (§3.2): the carrier's circle at its planned spot, as a hazard.
    // The spot's slack widens the margin and counts as drift (the reduced-margin pass keeps it).
    inline Solver::Hazard CarrierHazard(std::uint32_t id, float radius, float zTolerance, Spot const& carrier,
        float marginYd, Solver::Timing const& timing)
    {
        Solver::Hazard h;
        h.id = id;
        h.shape = Shape::Circle(radius);
        h.shape.zTolerance = zTolerance;
        h.poses.push_back({ carrier.p.x, carrier.p.y, carrier.p.z, 0.f });
        h.marginYd = marginYd + carrier.slackYd;
        h.driftYd = carrier.slackYd;
        h.timing = timing;
        h.synthetic = true;
        return h;
    }

    // ...and the carrier's side: its own circle, no counted ally inside (indices into Input::allies).
    inline Solver::Carried CarriedCircle(std::uint32_t id, float radius, float zTolerance, float marginYd,
        Solver::Timing const& timing, std::vector<std::uint32_t> allies)
    {
        Solver::Carried c;
        c.id = id;
        c.shape = Shape::Circle(radius);
        c.shape.zTolerance = zTolerance;
        c.mode = Solver::Carried::Mode::OnBot;
        c.marginYd = marginYd;
        c.timing = timing;
        c.allies = std::move(allies);
        return c;
    }

    // Bait picker (§3.4): the radius of the hazard circle on the owner. Every other bot keeps inside othersRange (its
    // region), humans stand where they stand: `humanDistsYd` are their distances from the owner, slack included.
    inline float BaitPickerRadius(float othersRange, std::vector<float> const& humanDistsYd)
    {
        float far = std::max(0.f, othersRange);
        for (float d : humanDistsYd)
            far = std::max(far, d);
        return far + kBaitLeadYd;
    }

    // Stack Cluster(n): the members' region around the leader. Everyone within r/2 of the leader stands within r of
    // everyone else, so each has every other member (n <= members - 1) inside its circle.
    inline float ClusterMemberRadius(float r)
    {
        return std::max(0.f, r) * 0.5f;
    }

    // Soak eta (Assign::Claimant::etaMs): straight time to the region's margin edge, absolute.
    inline std::int64_t SoakEtaMs(Ms now, float distYd, float speed, Ms startDelay)
    {
        float const v = speed > 0.1f ? speed : 0.1f;
        return (now + startDelay).count() + static_cast<std::int64_t>(std::max(0.f, distYd) / v * 1000.f);
    }

    // Maraudon BM-MA1 (F39, MechanicRef::ClaimWindow): a claimer of a Soak with a claim window steps in for the last
    // `lead` before `resolveAt`. Its window opens (the claim region goes live, the lifted Zones stop being hot for it)
    // when its walk in must start: enterAt = resolveAt - lead, less the start delay and the straight time over `wayYd`
    // (to the shape's edge, so it crosses into the shape at about enterAt). Never before `registeredAt`.
    inline Ms ClaimWindowOpenAt(Ms resolveAt, Ms lead, float wayYd, float speed, Ms startDelay, Ms registeredAt)
    {
        Ms const travel(SoakEtaMs(Ms(0), wayYd, speed, startDelay));
        return std::max(registeredAt, resolveAt - lead - travel);
    }

    // BM-MA1 (F39): the end of a claim-window claimer's region and task: resolveAt + stay, or `to` (the plain window:
    // resolveAt + PostResolveHold, or a lasting Soak's end) when stay < 0 or the Soak lasts.
    inline Ms ClaimWindowEnd(Ms resolveAt, Ms to, Ms stay, bool lasting)
    {
        if (lasting || stay < Ms(0))
            return to;
        return std::min(to, resolveAt + stay);
    }

    // A cone or line another bot carries with a chosen facing (look-away): the others pose it at its planned facing
    // ± this. The carrier holds that facing itself (within the face action's 5° and the board's 5° republish step),
    // so its own LookAway.MarginDeg covers it, not the slack of a boss turning at will; and the carrier keeps every
    // ally just over that margin out (Solver::Detail::BlockedArcs), so the two sides agree on the edge
    // (STAGE-M3-R-REPORT m-8).
    inline float PlannedFacingSlackDeg(float turnSlackDeg, float lookAwayMarginDeg)
    {
        return std::max(0.f, std::min(turnSlackDeg, lookAwayMarginDeg));
    }

    // ---- Tank facing (§3.7, decision §7.5; STAGE-M3-R-REPORT M-1) ----

    // A Frontal shape needs the tank to turn its source only when it points at the victim: a cone or line whose
    // facing offset lies within this of straight ahead. A rear or side shape is aimed away from the tank by the
    // boss's own facing, so turning the boss cannot clear it (a tank chasing one would circle the boss forever after
    // the melee standing behind it).
    constexpr float kFrontArcDeg = 45.f;

    inline bool FacesVictim(Shape const& s)
    {
        if (s.type != ShapeType::Cone && s.type != ShapeType::Line)
            return false;
        return std::fabs(Geo::WrapPi(Geo::DegToRad(s.facingOffsetDeg))) <= Geo::DegToRad(kFrontArcDeg) + 1e-4f;
    }

    inline bool SameShape(Shape const& a, Shape const& b)
    {
        return a.type == b.type && a.radius == b.radius && a.inner == b.inner && a.length == b.length
            && a.angleDeg == b.angleDeg && a.width == b.width && a.excludeStart == b.excludeStart
            && a.facingOffsetDeg == b.facingOffsetDeg && a.zTolerance == b.zTolerance;
    }

    // Remembers a source's tank-exempt shape when it faces the victim, once per distinct shape (every front shape is
    // kept: a source with a cone and a line needs both clear). Returns true when it was added.
    inline bool RememberFrontShape(std::vector<Shape>& shapes, Shape const& s)
    {
        if (!FacesVictim(s))
            return false;
        for (Shape const& known : shapes)
            if (SameShape(known, s))
                return false;
        shapes.push_back(s);
        return true;
    }

    // Does any remembered shape, posed at the source facing the tank at `tankAt` (and ±slackDeg), hold one of
    // `members` (their planned spots) within `marginYd`?
    inline bool FrontalHits(std::vector<Shape> const& shapes, Geo::Vec3 const& source, Geo::Vec3 const& tankAt,
        std::vector<Geo::Vec3> const& members, float marginYd, float slackDeg)
    {
        float const o = std::atan2(tankAt.y - source.y, tankAt.x - source.x);
        float const slack = Geo::DegToRad(slackDeg);
        for (Shape const& shape : shapes)
            for (Geo::Vec3 const& p : members)
                for (float d : { -slack, 0.f, slack })
                    if (Solver::SignedDistance(shape, { source.x, source.y, source.z, o + d }, p) <= marginYd)
                        return true;
        return false;
    }

    // ---- Stormwind Stockade BM-S (F51): friendly units spared by the tank-facing walk ----

    // A protected friendly unit (Descriptor::frontalProtects, resolved by the view): where it stands and its weight.
    struct ProtectedUnit
    {
        Geo::Vec3 p;
        float weight = 1.f;
    };

    // What a remembered frontal holds with the tank at one spot: any group member (hard), and the total weight of the
    // protected units inside (soft). The members test is FrontalHits itself.
    struct FrontalScore
    {
        bool members = false;
        float weight = 0.f;
        float aim = 0.f;        // Wailing Caverns BM-W1 (F25): the aimed units' total weight inside (FrontalAimWeight)
    };

    // The total weight of `units` the remembered shapes, posed at the source facing the tank at `tankAt` (and
    // ±slackDeg), hold within `marginYd` (each unit counted once).
    inline float FrontalProtectedWeight(std::vector<Shape> const& shapes, Geo::Vec3 const& source,
        Geo::Vec3 const& tankAt, std::vector<ProtectedUnit> const& units, float marginYd, float slackDeg)
    {
        float total = 0.f;
        for (ProtectedUnit const& u : units)
            if (u.weight > 0.f && std::isfinite(u.weight)
                && FrontalHits(shapes, source, tankAt, { u.p }, marginYd, slackDeg))
                total += u.weight;
        return total;
    }

    // Wailing Caverns BM-W1 (F25, Descriptor::frontalAims): the total weight of aimed `units` a remembered shape,
    // posed at the source facing the tank at `tankAt`, holds at that facing AND at ±slackDeg, with no margin (the sign
    // of FrontalProtectedWeight turned: a protect counts when it might be hit, an aim only when it surely is). Each
    // unit counted once (any one remembered shape holding it).
    inline float FrontalAimWeight(std::vector<Shape> const& shapes, Geo::Vec3 const& source, Geo::Vec3 const& tankAt,
        std::vector<ProtectedUnit> const& units, float slackDeg)
    {
        float const o = std::atan2(tankAt.y - source.y, tankAt.x - source.x);
        float const slack = Geo::DegToRad(slackDeg);
        float total = 0.f;
        for (ProtectedUnit const& u : units)
        {
            if (!(u.weight > 0.f) || !std::isfinite(u.weight))
                continue;
            for (Shape const& shape : shapes)
            {
                bool held = true;
                for (float d : { -slack, 0.f, slack })
                    held = held && Solver::SignedDistance(shape, { source.x, source.y, source.z, o + d }, u.p) <= 0.f;
                if (held)
                {
                    total += u.weight;
                    break;
                }
            }
        }
        return total;
    }

    // Sunken Temple F-1b (D5 F75): one group member for the frontal tests (raw guid, planned spot).
    struct MemberSpot
    {
        std::uint64_t guid = 0;
        Geo::Vec3 p;
    };

    // The member spots a remembered frontal must not hold: every member except the ones the descriptor aims it at
    // (Descriptor::frontalAims by unit, `aimed` raw guids). The Avatar of Hakkar's carriers walk into Drain Blood to be
    // cured (the Frontal's eligibility leaves them out), so an aimed carrier is a gain, never a block.
    inline std::vector<Geo::Vec3> BlockingMembers(std::vector<MemberSpot> const& members,
        std::vector<std::uint64_t> const& aimed)
    {
        std::vector<Geo::Vec3> out;
        out.reserve(members.size());
        for (MemberSpot const& m : members)
            if (std::find(aimed.begin(), aimed.end(), m.guid) == aimed.end())
                out.push_back(m.p);
        return out;
    }

    inline FrontalScore ScoreFrontal(std::vector<Shape> const& shapes, Geo::Vec3 const& source, Geo::Vec3 const& tankAt,
        std::vector<Geo::Vec3> const& members, std::vector<ProtectedUnit> const& units, float marginYd, float slackDeg,
        std::vector<ProtectedUnit> const& aims = {})
    {
        FrontalScore s;
        s.members = FrontalHits(shapes, source, tankAt, members, marginYd, slackDeg);
        s.weight = FrontalProtectedWeight(shapes, source, tankAt, units, marginYd, slackDeg);
        if (!aims.empty())
            s.aim = FrontalAimWeight(shapes, source, tankAt, aims, slackDeg);
        return s;
    }

    // Does the tank want to walk round the source at all: the frontal holds a member, or a protected unit.
    inline bool RefaceWanted(FrontalScore const& now)
    {
        return now.members || now.weight > 0.f;
    }

    // Wailing Caverns BM-W1 (F25): ... or aimed units within reach (`aimTotal`, their whole weight) that the frontal
    // does not hold yet. aimTotal 0 (no aims): RefaceWanted(now).
    inline bool RefaceWanted(FrontalScore const& now, float aimTotal)
    {
        return RefaceWanted(now) || aimTotal > now.aim + 1e-3f;
    }

    // Weights closer than this are equal (sums of a few small weights).
    constexpr float kProtectWeightEps = 1e-3f;

    // The order the tank tries ring points in (indices into `candidates`, which come nearest first). Never a point
    // whose frontal holds a member. With the frontal holding a member now, every other point is a gain; else only a
    // point that holds less protected weight than now. Least weight first, nearest first among equals. With no
    // protected units every weight is 0, so this is exactly the M3 rule: every member-free point, nearest first.
    // Wailing Caverns BM-W1 (F25, frontalAims): a point holding the same protected weight as now (within eps) but more
    // aim weight is a gain too; among equal protected weights the most aim weight comes first. With no aims every aim
    // is 0, so the order is exactly the BM-S one.
    inline std::vector<std::size_t> RefaceOrder(std::vector<FrontalScore> const& candidates, FrontalScore const& now)
    {
        std::vector<std::size_t> out;
        for (std::size_t i = 0; i < candidates.size(); ++i)
        {
            FrontalScore const& c = candidates[i];
            if (c.members)
                continue;
            if (!now.members && c.weight >= now.weight - kProtectWeightEps)
            {
                bool const aimGain = c.weight <= now.weight + kProtectWeightEps && c.aim > now.aim + kProtectWeightEps;
                if (!aimGain)
                    continue;
            }
            out.push_back(i);
        }
        std::stable_sort(out.begin(), out.end(), [&candidates](std::size_t a, std::size_t b)
        {
            if (candidates[a].weight != candidates[b].weight)
                return candidates[a].weight < candidates[b].weight;
            return candidates[a].aim > candidates[b].aim;
        });
        return out;
    }

    // ---- Scarlet Monastery SM-BM ----

    // F6 (MechanicRef::HoldTankFacing, Mechanic::HoldTankFacing): the tank walks round a remembered Frontal source to
    // re-face it only between warnings (a warning holds it, decision §7.5) and while no hold names the source.
    inline bool RefaceAllowed(bool warning, bool held)
    {
        return !warning && !held;
    }

    // F2 (MechanicRef::EndBacksOff): the `to` end's bot holds a circle of this round its back-off spot.
    constexpr float kBackOffSpotRadiusYd = 1.5f;
    // F2: the claimers' region of a backed-off line stops this short of the end's spot (the end's own place) and is
    // never shorter than kMinBeamRegionYd.
    constexpr float kBeamEndClearYd = 1.f;
    constexpr float kMinBeamRegionYd = 2.f;

    // The spot the `to` end's bot holds: where it stands when that is at least backOffYd from the source on the plane,
    // else backOffYd from the source along the line (source to end; `lineFacing` when the end stands on the source).
    inline Geo::Vec3 BackOffSpot(Geo::Vec3 const& source, Geo::Vec3 const& end, float lineFacing, float backOffYd)
    {
        float const d = Geo::Dist2d(source.x, source.y, end.x, end.y);
        if (d >= backOffYd)
            return end;
        float const o = d > 0.01f ? std::atan2(end.y - source.y, end.x - source.x) : lineFacing;
        return { source.x + std::cos(o) * backOffYd, source.y + std::sin(o) * backOffYd, end.z };
    }

    // The claimers' region of a backed-off line: from the source toward the end's spot (its planned spot when it has
    // one), as long as the way there less kBeamEndClearYd (at least kMinBeamRegionYd, at most the hitbox's length);
    // for a tank claimer with tankNearYd > 0 only the first tankNearYd of it (TankNearSource: the tank at the boss's
    // end). `lineFacing` is used when the end stands on the source.
    struct BeamRegion
    {
        Shape shape;
        Geo::Pose pose;
    };

    inline BeamRegion BeamRegionOf(Shape const& line, Geo::Vec3 const& source, Geo::Vec3 const& endSpot,
        float lineFacing, bool tank, float tankNearYd)
    {
        BeamRegion r;
        float const d = Geo::Dist2d(source.x, source.y, endSpot.x, endSpot.y);
        float const o = d > 0.01f ? std::atan2(endSpot.y - source.y, endSpot.x - source.x) : lineFacing;
        float len = std::clamp(d - kBeamEndClearYd, kMinBeamRegionYd, std::max(kMinBeamRegionYd, line.length));
        if (tank && tankNearYd > 0.f)
            len = std::min(len, std::max(kMinBeamRegionYd, tankNearYd));
        r.shape = line;
        r.shape.length = len;
        r.shape.excludeStart = std::min(line.excludeStart, std::max(0.f, len - 0.5f));
        r.pose = { source.x, source.y, source.z, o };
        return r;
    }

    // bot-pool-crossing A: what the view reads of a registered mechanic to decide Solver::Hazard::crossable.
    struct CrossFacts
    {
        // Structural: a lasting zone (persistent, or a ZoneSet) of a shape kind, on a point (no unit anchor at either
        // end), never a mine, a projectile, a lethal wall, a front or a decoy.
        bool persist = false;
        bool unitAnchored = false;
        bool mine = false;
        bool projectile = false;
        bool lethal = false;
        bool front = false;
        bool decoy = false;
        // The registry deals it damage (DamageSpec::HasDamage). A zone without is telegraph-only: its cost is the
        // script's (a kit puddle's onTick, a light's touch, a mine's blast), unknown to the health gate, so it is
        // not crossed by default.
        bool damage = false;
        // Costs past the damage: Weakened, a rider spell (DamageSpec::riderSpell: a slow, a debuff).
        bool weakened = false;
        bool rider = false;
        // The script's verdicts: MechanicRef::Crossable (an explicit yes past no registry damage, Weakened or a
        // rider; review R M-1) and MechanicRef::NoCross (never crossed).
        bool optIn = false;
        bool noCross = false;
    };

    // A standing ground zone whose only cost is damage is crossable by default (bot-pool-crossing A, user ruling
    // 2026-12-18: melee bots stranded with no uptime because every pool was a solid wall to them). The structural
    // rule and NoCross always win; Crossable() may only lift the cost refusals (no registry damage, Weakened, a
    // rider: Tuten'kash's 0 damage strands, Viscous Fallout's slow). onHit does not refuse
    // on its own (most scripts only count stats there): scripts whose hit does more mark it NoCross (the audit in
    // .agents/plans/bot-pool-crossing). Solver::Detail::CrossableKind adds the solver's own guards (never synthetic,
    // an Interval timing).
    inline bool CrossableByDefault(CrossFacts const& f)
    {
        if (f.noCross || !f.persist || f.unitAnchored || f.mine || f.projectile || f.lethal || f.front || f.decoy)
            return false;

        return f.optIn || (f.damage && !f.weakened && !f.rider);
    }

    // HoldStill (§3.4): Freeze{resolveAt − marginMs, expireAt}. Several windows: the earliest one not over yet, merged
    // with any that overlaps it.
    inline void MergeFreeze(Solver::Freeze& f, Ms from, Ms to, Ms settle, Ms now)
    {
        if (to < now)
            return;
        if (!f.present || from > f.to || to < f.from)
        {
            if (f.present && f.to >= now && f.from <= from)
                return;     // an earlier window that does not overlap: keep it
            f.present = true;
            f.from = from;
            f.to = to;
            f.settle = settle;
            return;
        }
        f.from = std::min(f.from, from);
        f.to = std::max(f.to, to);
    }
}

#endif
