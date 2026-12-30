/*
 * mod-boss-mechanics: the registry's pure judging rules (STAGE-M3-HANDOFF §3.3, decisions §7.7 and §7.8).
 *
 * No AzerothCore includes: MechanicRegistry.cpp turns live units into the plain inputs below and calls these, and
 * tests/judge_test.cpp compiles them with the host compiler. Each rule here is the single place the registry decides
 * it, so the bots (M3 view) can read the same semantics from this header.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_JUDGE_H
#define MOD_BOSS_MECHANICS_MECHANIC_JUDGE_H

#include "MechanicGeometry.h"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace BossMechanics
{
    enum class Kind : std::uint8_t
    {
        Zone,
        Frontal,
        Spread,
        RunOut,
        Stack,
        Soak,
        Bait,
        HoldStill,
        Spot,
        Jump,       // Stratholme X3: a sweep at its resolve that spares whoever is in the air (MechanicJump.h)
        Hide,       // Blackrock Depths BD1: hits everyone in range the source can see at its resolve (MechanicHide.h)
        Gaze,       // Scarlet Monastery F13: hits everyone in range facing the source at its resolve (MechanicGaze.h)
        Quiet,      // Zul'Gurub BM-Z1: the listed players must not cast in a window (MechanicQuiet.h); no resolve
        Search,     // Zul'Gurub BM-Z2: searchers sweep published points until the hidden is found (MechanicSearch.h)
        Screen,     // Zul'Gurub BM-Z2: the listed bots ring a moving unit (MechanicScreen.h); bots only, no resolve
        Pools       // Zul'Gurub BM-Z3: the pool ledger, a soak window before each drink (MechanicPools.h); no resolve
    };

    // Stratholme F-2b (R-2-A A-2): when a Soak with fewer bodies inside than its count posts its group MissedSoak
    // (MechanicRef::MissedSoak). A lasting Soak judges every pass (UF4's firelight rings each second, TC4's thaw
    // Soaks every 250 ms), so the default floods the ledger with one failure per pass.
    enum class MissedSoakMode : std::uint8_t
    {
        EveryPass,  // the default: every short pass (a one-shot Soak has one pass)
        OnChange,   // the first short pass, then again only after a pass that was full (a lost soak re-posts)
        Never       // no MissedSoak at all (a telegraph-only Soak whose cost is elsewhere: TC4's Shatter)
    };

    namespace Judge
    {
        using Ms = std::chrono::milliseconds;

        constexpr bool IsShapeKind(Kind k)
        {
            return k == Kind::Zone || k == Kind::Frontal;
        }

        // Decision §7.8: the circles of Spread, RunOut and Bait hit players only (bots cannot place pets); Zones and
        // Frontals still hit pets and guardians. A Jump (Stratholme X3) trips players only: a pet cannot jump. A Hide
        // (Blackrock Depths BD1) judges players only: bots cannot hide their pets, and a melee pet on the boss would
        // take the wave every time. A Gaze (Scarlet Monastery F13) judges a player's facing: pets never turn away.
        constexpr bool PlayersOnly(Kind k)
        {
            return k == Kind::Spread || k == Kind::RunOut || k == Kind::Bait || k == Kind::Jump || k == Kind::Hide
                || k == Kind::Gaze;
        }

        // Decision §7.7: a shape kind anchored on a player never hits that player (Cookie's chowder cone; the apex
        // of a cone counts as inside). A unit given as `to` (a line aimed at a player) is still hit.
        constexpr bool SparesAnchor(Kind k, bool anchorIsPlayer)
        {
            return IsShapeKind(k) && anchorIsPlayer;
        }

        // What the resolve filter knows about one unit of the spell's area search.
        struct Candidate
        {
            bool alive = true;
            bool playerControlled = true;   // a player, or a pet / guardian a player owns
            bool player = true;             // the unit itself is a player
            bool gameMaster = false;
            bool inside = true;             // inside the pass's shape (sweep band, only / exclude applied)
            bool eligible = true;           // Registry::IsEligible (pets: their owner's eligibility)
            bool tankExempted = false;      // Registry::IsTankExempted
            bool hitThisPass = false;       // already kept by an earlier cast of the same pass
            bool decoy = false;             // the mechanic is a Decoy() (DecoyFits): it keeps nobody
            bool airborne = false;          // Jump: in the air at the resolve (Jump::Clear, MechanicJump.h)
            bool hidden = false;            // Hide: out of the source's line of sight at the resolve (MechanicHide.h)
            bool lookedAway = false;        // Gaze: facing away from the source at the resolve (MechanicGaze.h)
            bool playersOnly = false;       // the mechanic's Eligibility::playersOnly: players only, any kind
        };

        // Decoy() (Scholomance build WP-X: Jandice's heroic fake sigil and fake lane): a Zone or Frontal drawn exactly
        // like a real one that hits nobody. Its resolve keeps no target (KeepResolveTarget), so it deals no damage,
        // posts no failure, stacks no Weakened, casts no rider and calls no onHit; onResolve still fires, with no
        // hits (the script's pop visual). Bots never see it: the view skips it like an empty floor. A mine cannot be
        // one (its armed ring is a tell of its own, and a body sets it off).
        constexpr bool DecoyFits(Kind k, bool mine)
        {
            return IsShapeKind(k) && !mine;
        }

        // WarningOnly() (Archaedas's marching statues): drawn until it resolves, then no more; the hitbox goes on.
        // For a Zone or Frontal that draws (telegraph), set in the registering statement. Not a mine: its armed ring
        // is its tell.
        constexpr bool WarningOnlyFits(Kind k, bool mine, bool telegraph, bool committed)
        {
            return IsShapeKind(k) && !mine && telegraph && !committed;
        }

        // Lethal() (Stratholme X4: The Unforgiven's Cordon, Galford's Pyre and north wall, the kit's LethalWall): a
        // Zone or Frontal the bots never cross. Not a mine (its grace is a crossing rule of its own) and not a decoy
        // (bots never see one). Bots only: the resolve is unchanged (the kit's OnResolve kills whoever stands inside).
        constexpr bool LethalFits(Kind k, bool mine, bool decoy)
        {
            return IsShapeKind(k) && !mine && !decoy;
        }

        // MustMeet() (Gnomeregan HEROIC-12 fix A): a Stack that must be shared, or (Wailing Caverns CLEAR1, Lady
        // Anacondra's dream seeds) a Soak whose claimer must reach it through a hazard's rim. Never a decoy.
        constexpr bool MustMeetFits(Kind k, bool decoy)
        {
            return (k == Kind::Stack || k == Kind::Soak) && !decoy;
        }

        // SeenOnlyWith(type) (Zul'Farrak F11): a mechanic that draws (telegraph), set in the registering statement
        // (markers spawn at the commit), with an invisibility type the core has (0 to kMaxMarkerInvisibilityType).
        constexpr unsigned kMaxMarkerInvisibilityType = 11;     // InvisibilityType: TOTAL_INVISIBILITY_TYPES 12

        constexpr bool SeenOnlyWithFits(bool telegraph, bool committed, unsigned type)
        {
            return telegraph && !committed && type <= kMaxMarkerInvisibilityType;
        }

        // The resolve casts from a marker only while every player can see it: a marker SeenOnlyWith a type
        // (markerInvisibility >= 0) is invisible, and an invisible unit does not detect a player who cannot detect it
        // (WorldObject::CanDetectInvisibilityOf), so such a resolve casts from a hidden marker (MechanicResolve.cpp).
        constexpr bool ResolveFromMarker(int markerInvisibility)
        {
            return markerInvisibility < 0;
        }

        // Wailing Caverns BM-W1 (F18, rule 78; MechanicRef::PhaseMask): a mechanic drawn and judged in a phase mask.
        // Set in the registering statement (the markers spawn at the commit), with a non-zero mask.
        constexpr bool PhaseMaskFits(bool committed, std::uint32_t mask)
        {
            return !committed && mask != 0;
        }

        // The phase its markers and its hidden resolve caster are created in: the mechanic's own mask when set, else
        // the owner's (no owner: the normal phase 1), as before BM-W1.
        constexpr std::uint32_t MarkerPhase(std::uint32_t mechanicMask, bool hasOwner, std::uint32_t ownerMask)
        {
            return mechanicMask ? mechanicMask : hasOwner ? ownerMask : 1u;
        }

        // Registry::IsEligible: a unit in no phase of the mechanic's mask is never eligible (resolve, picks, the bot
        // view and tasks). An unset mask (0) filters nothing: the pre-BM-W1 rule.
        constexpr bool InPhase(std::uint32_t mechanicMask, std::uint32_t unitMask)
        {
            return mechanicMask == 0 || (mechanicMask & unitMask) != 0;
        }

        // Eligibility's stack window (Registry::IsEligible): a player with `stacks` of the eligibility aura is
        // eligible when minStacks <= stacks <= maxStacks. maxStacks 0 keeps out everyone carrying the aura at all
        // (Vosh'gajin's Needle, `Eligible({BOUND, maxStacks = 0})`: the Bound player is never the needle's target).
        constexpr bool StacksEligible(std::uint32_t stacks, std::uint8_t minStacks, std::uint8_t maxStacks)
        {
            return stacks >= minStacks && stacks <= maxStacks;
        }

        // Eligibility's exclusion list (T1 world bosses BM-W, §7 #10; Registry::IsEligible): a player bearing any of
        // `spells` (any stack count) is not eligible. Kazzak's Brand skips Twisted Reflection, Mark of Kazzak and
        // Legion's Scar bearers. `hasAura(spell)` reads the player; an empty list excludes nobody and asks nothing.
        template <typename HasAura>
        inline bool ExcludedByAura(std::vector<std::uint32_t> const& spells, HasAura&& hasAura)
        {
            for (std::uint32_t spell : spells)
                if (spell && hasAura(spell))
                    return true;
            return false;
        }

        // Whose scope set limits an owner's mechanics (Registry::ResolveScope; T1 world bosses BM-W2, HANDOFF s3.5
        // rule 27: open-world hazards never reach bystanders). Everyone: every candidate in reach. Scope: the scope
        // players of chain link `link` and their raids. Nobody: a test owner without an encounter, or an open-world
        // owner whose scope set emptied mid-fight (R-1 FW m4).
        enum class ScopeRule : std::uint8_t
        {
            Everyone,
            Scope,
            Nobody
        };

        struct ScopeSource
        {
            ScopeRule rule = ScopeRule::Everyone;
            std::size_t link = 0;
        };

        // One link of an owner's chain: [0] the owner, [i + 1] the creature that summoned [i] (TempSummon).
        struct ScopeLink
        {
            bool encounter = false;         // the link has a registry encounter
            std::size_t scopeSize = 0;      // its scope set's size (Encounter::testGms)
            bool scopeFed = false;          // its scope set held a player this fight (Encounter::scopeFed)
        };

        // The registry reads at most this many links (the owner and three summoners up).
        constexpr std::size_t kMaxScopeChain = 4;

        // testOwner: the owner is the Mechanic Test Owner (300401) or the training dummy (300402); their scope set
        // limits them on every map and an empty one means nobody (M1 / M4). Any other owner on an instanceable map
        // (dungeons, raids) reaches everyone. On a non-instanceable map the first link (owner first, then summoners)
        // whose encounter has a non-empty scope set limits it: a world boss (the frame feeds its threat list every
        // second) and a stalker it summoned use the boss's scope; an owner with no scope anywhere reaches everyone.
        // R-1 FW m4: a link whose scope set held a player this fight and is empty now (the wipe tail, the second
        // before a leash evade, only offline references) reaches nobody, never the bystanders in reach.
        inline ScopeSource FindScopeSource(bool testOwner, bool instanceable, std::vector<ScopeLink> const& chain)
        {
            if (testOwner)
                return (!chain.empty() && chain.front().encounter) ? ScopeSource{ ScopeRule::Scope, 0 }
                                                                    : ScopeSource{ ScopeRule::Nobody, 0 };
            if (instanceable)
                return {};
            std::size_t const links = chain.size() < kMaxScopeChain ? chain.size() : kMaxScopeChain;
            for (std::size_t i = 0; i < links; ++i)
            {
                if (!chain[i].encounter)
                    continue;
                if (chain[i].scopeSize > 0)
                    return { ScopeRule::Scope, i };
                if (chain[i].scopeFed)
                    return { ScopeRule::Nobody, i };
            }
            return {};
        }

        // A player is in a scope set when it is one of the scope players or in the same raid (group) as one.
        // `sameRaid(scopePlayer)` asks the second; an empty set holds nobody.
        template <typename Set, typename Guid, typename SameRaid>
        inline bool InScopeSet(Set const& scope, Guid const& player, SameRaid&& sameRaid)
        {
            for (auto const& g : scope)
                if (g == player || sameRaid(g))
                    return true;
            return false;
        }

        // The resolve filter's rule (Registry::FilterResolveTargets and the telegraph-only pass).
        constexpr bool KeepResolveTarget(Kind k, Candidate const& c)
        {
            if (c.decoy)
                return false;
            if (!c.alive || !c.playerControlled || c.gameMaster)
                return false;
            if ((PlayersOnly(k) || c.playersOnly) && !c.player)
                return false;
            if (k == Kind::Jump && c.airborne)
                return false;   // Stratholme X3: the sweep passes under a player in the air
            if (k == Kind::Hide && c.hidden)
                return false;   // Blackrock Depths BD1: out of the source's sight behind a blocker
            if (k == Kind::Gaze && c.lookedAway)
                return false;   // Scarlet Monastery F13: the source was outside the player's front arc
            return c.inside && c.eligible && !c.tankExempted && !c.hitThisPass;
        }

        // Sunken Temple F-1b (R-1 ruling #9 B, the Avatar of Hakkar's Cause Insanity): the resolve spell's area search
        // is TARGET_UNIT_SRC_AREA_ENEMY from a marker that copies the owner's faction, so a player whose faction a
        // SPELL_AURA_MOD_FACTION aura moved to the owner's side (friendly to the caster) never reaches the filter, and
        // the swap would be an immunity to every registry hit (circles, cones, zone sets, RegistryHit). The resolve
        // script adds such a player back before the filter, which then judges him like anyone else (shape,
        // eligibility, tank exemption, Weakened, the ledger, onHit). Players only (never a pet or a creature), alive,
        // in the caster's phase, not already listed. An enemy-only rider spell refuses him, so the resolve script
        // then adds the rider's aura directly (no data change needed in the boss).
        constexpr bool AddBackFactionSwapped(bool player, bool alive, bool factionAura, bool friendlyToCaster,
            bool samePhase, bool listed)
        {
            return player && alive && factionAura && friendlyToCaster && samePhase && !listed;
        }

        // B7: whose victim a tank-exempt cone or line spares. A cone sourced on a creature (the boss, an add, the
        // `.mech test` mob) spares that creature's victim; any other anchor (a point, a player, a creature that is
        // gone) falls back to the owner's victim.
        enum class ExemptFrom : std::uint8_t
        {
            Anchor,
            Owner
        };

        constexpr ExemptFrom TankExemptSource(bool anchorIsCreature, bool anchorFound)
        {
            return anchorIsCreature && anchorFound ? ExemptFrom::Anchor : ExemptFrom::Owner;
        }

        // Soak: fewer than `count` eligible bodies inside fails the group; extra bodies never fail (bots claim
        // exactly `count`, everyone else keeps out of it: decision §7.3).
        constexpr bool SoakShort(std::uint32_t inside, std::uint32_t count)
        {
            return inside < count;
        }

        // Stratholme F-2b (R-2-A A-2): does this pass post a MissedSoak? `wasShort` is the mechanic's memory of the
        // previous pass (false before the first); it is updated here.
        constexpr bool PostMissedSoak(MissedSoakMode mode, bool isShort, bool& wasShort)
        {
            bool const before = wasShort;
            wasShort = isShort;
            switch (mode)
            {
                case MissedSoakMode::EveryPass: return isShort;
                case MissedSoakMode::OnChange: return isShort && !before;
                case MissedSoakMode::Never: return false;
            }
            return isShort;
        }

        // HoldStill: moved farther than the mechanic's tolerance (B5) from the window-start position.
        constexpr bool HoldStillMoved(float movedYd, float toleranceYd)
        {
            return movedYd > toleranceYd;
        }

        // Bait (B4): the landing circle's radius (0 = the picked player only, measured as a 0.5 yd circle).
        constexpr float BaitHitRadius(float radius)
        {
            return radius > 0.5f ? radius : 0.5f;
        }

        constexpr bool BaitHitsPickOnly(float radius)
        {
            return radius <= 0.f;
        }

        // A resolve hit is the job, not a failure, when it is the Bait landing on the player it chose: the bait taken
        // (user ruling 2026-11-04). That player still takes the damage and any rider (the drill's Baited (drill)
        // 205008), but no ledger failure and no Weakened stack. Anyone else inside the landing circle, and every other
        // kind's hit, failed: a ledger Hit plus Weakened when the mechanic has it.
        constexpr bool HitIsJob(Kind k, bool isBaitTarget)
        {
            return k == Kind::Bait && isBaitTarget;
        }

        // Stack Cluster(n) (B3): how many of the other players stand within `circle` of `at`.
        inline std::uint32_t ClusterCount(Shape const& circle, Geo::Vec3 const& at,
            std::vector<Geo::Vec3> const& others)
        {
            Geo::Pose const pose{ at.x, at.y, at.z, 0.f };
            std::uint32_t n = 0;
            for (Geo::Vec3 const& o : others)
                if (Geo::Contains(circle, pose, o))
                    ++n;
            return n;
        }

        // Stack Cluster(n): the indices of the eligible players with fewer than `minOthers` other eligible players
        // within the circle (each posts MissedStack).
        inline std::vector<std::size_t> ClusterMisses(Shape const& circle, std::vector<Geo::Vec3> const& players,
            std::uint32_t minOthers)
        {
            std::vector<std::size_t> out;
            for (std::size_t i = 0; i < players.size(); ++i)
            {
                Geo::Pose const pose{ players[i].x, players[i].y, players[i].z, 0.f };
                std::uint32_t n = 0;
                for (std::size_t j = 0; j < players.size() && n < minOthers; ++j)
                    if (j != i && Geo::Contains(circle, pose, players[j]))
                        ++n;
                if (n < minOthers)
                    out.push_back(i);
            }
            return out;
        }

        // A lasting mechanic's pass clock (Persistent zones, and Persistent Stack/Soak from M3). Tick 0: one pass
        // at resolveAt, then the mechanic lingers until `until`. A Detonate before the first pass pulls it to now.
        struct PassClock
        {
            Ms nextTick{ 0 };
            Ms until{ 0 };
            Ms tick{ 0 };
            std::uint32_t ticks = 0;    // passes done; also the id of the next one
        };

        // True when a pass is due at `now` (sets `pass` and advances the clock). `forever` is the registry's "never".
        inline bool TakePass(PassClock& c, Ms now, bool& detonateRequested, bool resolved, Ms forever,
            std::uint32_t& pass)
        {
            if (detonateRequested)
            {
                detonateRequested = false;
                if (!resolved && now < c.nextTick)
                    c.nextTick = now;
            }
            if (now < c.nextTick || (c.nextTick >= c.until && c.ticks != 0))
                return false;
            pass = c.ticks++;
            c.nextTick = c.tick > Ms(0) ? c.nextTick + c.tick : forever;
            return true;
        }

        // Scarlet Monastery F15 (Persistent on a Spread or RunOut): every carrier's circle is its own resolve pass, and
        // a lasting one runs those passes again at every tick. A pass id per (tick, carrier) keeps each carrier's
        // circle hitting a player once per tick; a one-shot keeps its old ids (tick 0: the carrier's index).
        constexpr std::uint32_t kMaxCarrierPasses = 1024;

        constexpr std::uint32_t CarrierPass(std::uint32_t tick, std::uint32_t carrier)
        {
            return tick * kMaxCarrierPasses + (carrier % kMaxCarrierPasses);
        }

        // The pass id of a carrier's circle under HitOncePerTick(): every circle of a tick shares one pass, so a player
        // inside several of them is hit once. Without it, one hit per circle.
        constexpr std::uint32_t CarrierPass(std::uint32_t tick, std::uint32_t carrier, bool oncePerTick)
        {
            return CarrierPass(tick, oncePerTick ? 0 : carrier);
        }

        // The lasting mechanic is over (pruned at the end of the tick).
        inline bool PassesDone(PassClock const& c, Ms now, bool resolved)
        {
            return resolved && now >= c.until;
        }

        // Reservations (B10). `R` has `bot`, `since`, `claim` and `slot`; `same(a, b)` says whether what other bots
        // plan against (point, facing, slot, claim) is unchanged. Replaces the bot's earlier entry; `since` is when
        // the bot's current claim began: kept while the claim (and, for a claim, its slot) is unchanged, restarted at
        // `now` when it changes (an avoider turned claimer claims from now, not from its first reservation:
        // STAGE-M3-R-REPORT m-4). A new entry with since 0 starts at `now`. Returns true when other bots should
        // re-plan (a new entry or a change), false when only the expiry moved.
        template <class R, class Same>
        bool UpsertReservation(std::vector<R>& list, R r, Ms now, Same const& same)
        {
            for (R& existing : list)
            {
                if (existing.bot != r.bot)
                    continue;
                bool const changed = !same(existing, r);
                bool const sameClaim = existing.claim == r.claim && (!r.claim || existing.slot == r.slot);
                r.since = sameClaim ? existing.since : now;
                existing = r;
                return changed;
            }
            if (r.since == Ms(0))
                r.since = now;
            list.push_back(r);
            return true;
        }

        template <class R, class G>
        bool EraseReservation(std::vector<R>& list, G const& bot)
        {
            std::size_t const before = list.size();
            std::erase_if(list, [&bot](R const& r) { return r.bot == bot; });
            return list.size() != before;
        }

        // Drops the reservations whose `until` passed. Returns true when any was dropped.
        template <class R>
        bool PruneReservations(std::vector<R>& list, Ms now)
        {
            std::size_t const before = list.size();
            std::erase_if(list, [now](R const& r) { return r.until <= now; });
            return list.size() != before;
        }
    }
}

#endif
