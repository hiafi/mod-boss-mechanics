/*
 * mod-boss-mechanics: role constraints v2 and the tank tasks' inputs (STAGE-M3-HANDOFF §3.7, §3.8, WP-C).
 *
 * - Role band (soft, decision §7.11): melee [0, reach - 0.5] around the victim (the solver adds the slot ring for
 *   Spread carriers); ranged [8, RangedDistanceYd + 6]; healers the same band around the nearest group tank, plus
 *   Sight (the tank at Healer.SightWeight, every other member at half) and Reach (members within HealDistance - 2);
 *   ranged DPS Sight on their current target at Ranged.SightWeight (Maraudon CLEAR2);
 *   out of combat the follow band around the master.
 * - Tank facing: a ring point around a remembered Frontal source whose front shapes (the tank-exempt cones and lines
 *   that face the victim; rear and side shapes need no facing), posed at the source facing the tank, hold no group
 *   member's planned spot (decision §7.5). Stormwind Stockade BM-S (F51): and spares the descriptor's protected
 *   friendly units (Descriptor::frontalProtects) where it can, by ViewRules::RefaceOrder (members first, then the
 *   least protected weight).
 * - Tank parking: Solver::Park for a Park zone whose parked unit is the bot's victim, or the drag-out of the victim
 *   from a lasting hazard.
 *
 * Every unit is resolved per call; nothing here keeps a pointer.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_BOT_ROLE_H
#define MOD_BOSS_MECHANICS_MECHANIC_BOT_ROLE_H

#include "MechanicBotGuard.h"

#if BOSS_MECHANICS_WITH_BOTS

#include "Duration.h"
#include "MechanicBotState.h"
#include "MechanicSolver.h"
#include "MechanicViewRules.h"
#include <vector>

class Creature;
class Player;
class PlayerbotAI;
class Unit;

namespace BossMechanics
{
    class Registry;
    struct BotConfig;

    namespace BotRole
    {
        // The nearest alive group tank on the bot's map (healers anchor on it), or nullptr.
        Player* NearestGroupTank(Player* bot);

        // Healer reach: HealDistance - 2 (Solver::Reach maxYd, FillSightReach).
        float HealerReachYd();

        // A healer in combat: its 2-D distance to NearestGroupTank. -1 for anyone else, out of combat, or with no
        // live tank on its map (STAGE-HEALER-RANGE: LockRules::HealerReachRelevant).
        float HealerTankYd(Player* bot);

        // The role band (§3.8 role band v2). Empty out of combat without a master or group leader on the map.
        Solver::RoleBand RoleBandOf(PlayerbotAI* botAI, Player* bot, BotConfig const& cfg);

        // A ranged DPS in combat (not a healer or tank): its live victim, else its "current target", on its map.
        // nullptr for anyone else (Maraudon CLEAR2: the ranged sight term and walk).
        Unit* RangedSightTargetOf(Player* bot);

        // Healers in combat: Sight (tank weight Healer.SightWeight, other members half) and Reach (members within
        // HealDistance - 2). Ranged DPS in combat (CLEAR2): Sight on RangedSightTargetOf at Ranged.SightWeight, no
        // Reach. Everyone else: both cleared.
        void FillSightReach(Player* bot, BotConfig const& cfg, Solver::Input& in);

        // A group member's planned spot as the other bots plan against it: a bot's plan.target while it escapes,
        // holds or freezes (or its position while it owes a look-away facing); `facing` = the look-away facing it will
        // hold, else the plan's, else its orientation. false when the member is not a bot with boss-mechanics state
        // or has no plan (the caller keeps its current position).
        bool PlannedSpotOf(Player const* member, Geo::Vec3& spot, float& facing);

        // Chase geometry of a creature on the bot: where it stops (sum of combat reaches + CONTACT_DISTANCE) and when
        // it starts to chase (its melee range), §2.3.
        float ChaseStopYd(Unit const* chaser, Unit const* target);

        // Tank facing: the remembered Frontal sources this bot still tanks, pruned (gone, dead, another victim, the
        // bot out of combat) and refreshed from the view's tank frontals (front shapes only, every one kept).
        // Wailing Caverns BM-W1 (F25): with the active descriptor's frontalAims, also every live victim-facing cone
        // or line anchored on the bot's victim, tank-exempt or not (Verdan's Slam hits the tank too).
        void UpdateFrontalSources(Player* bot, Registry const& reg, MechanicBotState& st, BotConfig const& cfg,
            Milliseconds now);

        // Does any of `source`'s remembered front shapes, posed at its position facing the bot standing at `tankAt`,
        // hold a group member's planned spot (margin + FacingSlackDeg)?
        bool FrontalHitsGroup(Player* bot, Unit const* source, MechanicBotState::FrontalSource const& f,
            Geo::Vec3 const& tankAt, float facingSlackDeg);

        // Stormwind Stockade BM-S (F51): the descriptor's protected friendly units near `source` (live, `when`
        // holding, each with its entry's weight; a unit listed twice counts its largest weight once). Empty with no
        // active descriptor or no entries.
        std::vector<ViewRules::ProtectedUnit> ProtectedUnits(Player* bot, Registry const& reg, MechanicBotState& st,
            Unit const* source, MechanicBotState::FrontalSource const& f, Milliseconds now);

        // Wailing Caverns BM-W1 (F25): the descriptor's aimed units near `source` (Descriptor::frontalAims; the same
        // reading as ProtectedUnits).
        std::vector<ViewRules::ProtectedUnit> AimedUnits(Player* bot, Registry const& reg, MechanicBotState& st,
            Unit const* source, MechanicBotState::FrontalSource const& f, Milliseconds now);

        // What `source`'s remembered front shapes hold with the tank at `tankAt`: a group member's planned spot
        // (FrontalHitsGroup), the protected units' total weight and (BM-W1) the aimed units' total weight.
        ViewRules::FrontalScore FrontalScoreAt(Player* bot, Unit const* source,
            MechanicBotState::FrontalSource const& f, Geo::Vec3 const& tankAt, float facingSlackDeg,
            std::vector<ViewRules::ProtectedUnit> const& protects,
            std::vector<ViewRules::ProtectedUnit> const& aims = {});

        // A ring point around `source` (radius clamped to [stop + 0.5, melee - 0.5], bearings every 15 degrees,
        // nearest to the bot first) whose cone holds no member, that passes TargetOk and a validated path. false =
        // none. BM-S (F51): points that also hold no protected unit first, in bearing order; then (only with
        // protected units) the member-free points that hold less weight than `now`, least first
        // (ViewRules::RefaceOrder). With no protected units this is the M3 search unchanged. BM-W1 (F25): with aimed
        // units every member-free point is ranked by RefaceOrder (least protected, then most aimed), none taken in
        // bearing order.
        bool TankRefacePlan(Player* bot, Unit const* source, MechanicBotState::FrontalSource const& f,
            Solver::Input const& in, float facingSlackDeg, Solver::PathOracle& oracle, Solver::Plan& out,
            std::vector<ViewRules::ProtectedUnit> const& protects = {}, ViewRules::FrontalScore const& now = {},
            std::vector<ViewRules::ProtectedUnit> const& aims = {});

        // Fills in.park (§3.7) for a live Park zone whose parked unit is the bot's victim (Park.HoldCapMs per zone), or
        // a drag-out of the bot's victim from a lasting hazard (the bot's own, or a lasting zone other group members
        // are eligible for); clears it otherwise. Returns in.park.present.
        bool FillPark(Player* bot, Registry const& reg, MechanicBotState& st, BotConfig const& cfg,
            Milliseconds now, Solver::Input& in);
    }
}

#endif

#endif
