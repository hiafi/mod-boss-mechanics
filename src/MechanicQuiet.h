/*
 * mod-boss-mechanics: the Quiet kind (Zul'Gurub BM-Z1, HANDOFF §3.2.4; gaps F15, F16): a window in which the listed
 * players must not cast. Jeklik's Deafening Shriek (JK2) and Hir'eek's (HK9) silence whoever is casting when the
 * scream lands; Mandokir's Threatening Gaze (MK5) charges a watched player who attacks, casts or taunts, and moving is
 * safe. One kind carries the three:
 *
 *     Mechanic::Quiet(me, GuidSet(), 0ms, 2500ms).Tag(JK2);                      // the Shriek: the whole room
 *     Mechanic::Quiet(me, watched, 6000ms, 3000ms).NoAttack().AllowMove().Tag(MK5);  // the Gaze: do nothing but move
 *
 * The window is [resolveAt, resolveAt + window] (resolveAt = now + warn). Bots (MechanicBotRaid.cpp):
 * - start no spell or item use with a cast time or channel that would still run at the window's start (less the
 *   safety margin) and none inside it; a cast already running into it is broken (the waker's AfterTick);
 * - NoAttack: inside the window (from start - margin to end + margin) no action at all aimed anywhere: every spell,
 *   instants and heals included, item uses, swings, wand shots, taunts, kicks, the pass throw; the swing in progress
 *   stops. Movement actions are refused too unless AllowMove (the Gaze: moving is safe). The brain's own escapes and
 *   holds always run (a Quiet is not a HoldStill; register one beside it to freeze).
 * The server judges each tick of the window (Registry::StepQuiet): a listed player casting a non-melee spell, or with
 * NoAttack swinging or shooting, posts one `Acted` failure for that mechanic; onResolve fires once at the window's end
 * with `hits` = who acted. The script silences or charges them; instants cast in the window are not seen by the poll
 * (the script's own spell hooks catch those for the Gaze).
 *
 * No AzerothCore includes: tests/zg_bmz1_test.cpp compiles this with the host compiler.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_QUIET_H
#define MOD_BOSS_MECHANICS_MECHANIC_QUIET_H

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

namespace BossMechanics::Quiet
{
    using Ms = std::chrono::milliseconds;

    // A Quiet mechanic's options (MechanicRef::NoAttack, AllowMove).
    struct Spec
    {
        bool noAttack = false;      // inside the window: no spell (instants too), item, swing, shot or taunt
        bool allowMove = false;     // with noAttack: stock movement stays allowed (the Gaze: moving is safe)
    };

    // One window binding a bot (Registry: a live Quiet that lists it).
    struct Window
    {
        std::uint32_t mechanicId = 0;
        Ms from{ 0 };               // absolute GameTime ms: the window opens (the scream lands, the Gaze takes hold)
        Ms to{ 0 };                 // ...and closes (>= from)
        Spec spec;
    };

    // The window still binds the bot (it is ahead or open, the margin after it included).
    inline bool Binds(Window const& w, Ms now, Ms margin)
    {
        return now <= w.to + margin;
    }

    // The window is open now, the margin on both sides included.
    inline bool Open(Window const& w, Ms now, Ms margin)
    {
        return now + margin >= w.from && now <= w.to + margin;
    }

    // A cast of `busy` (cast time plus channel) started now would still run when the window opens, or starts inside
    // it: it ends after from - margin while the window still binds. An instant (busy 0) never does.
    inline bool RunsInto(Window const& w, Ms now, Ms busy, Ms margin)
    {
        return busy > Ms(0) && Binds(w, now, margin) && now + busy > w.from - margin;
    }

    // What a bot action is, for the verdict.
    enum class ActionKind : std::uint8_t
    {
        Ours,       // the brain's own move, hold and face: always allowed
        Move,       // a stock movement action (follow, reach, flee)
        Attack,     // a target pick with a swing, `boss focus`, a taunt, a kick, a pass throw, a dispel or a purge
        Cast,       // a spell (busy: its cast time plus channel; 0: instant)
        Item,       // an item use (busy: its on-use spell's)
        Other       // chat, loot, everything else
    };

    struct Action
    {
        ActionKind kind = ActionKind::Other;
        Ms busy{ 0 };
        bool busyKnown = true;      // false: a spell with no id the lock can read (allowed unless NoAttack forbids)
    };

    enum class Verdict : std::uint8_t
    {
        Allow,
        BlockCast,      // a cast or item use that would run into a window, or any one inside a NoAttack window
        BlockAttack,    // an attack inside a NoAttack window
        BlockMove       // a movement action inside a NoAttack window without AllowMove
    };

    inline Verdict Judge(std::vector<Window> const& windows, Ms now, Ms margin, Action const& a)
    {
        if (a.kind == ActionKind::Ours || a.kind == ActionKind::Other)
            return Verdict::Allow;
        bool const casts = a.kind == ActionKind::Cast || a.kind == ActionKind::Item;
        for (Window const& w : windows)
        {
            if (!Binds(w, now, margin))
                continue;
            if (w.spec.noAttack && Open(w, now, margin))
            {
                if (casts)
                    return Verdict::BlockCast;
                if (a.kind == ActionKind::Attack)
                    return Verdict::BlockAttack;
                if (a.kind == ActionKind::Move && !w.spec.allowMove)
                    return Verdict::BlockMove;
            }
            if (casts && a.busyKnown && RunsInto(w, now, a.busy, margin))
                return Verdict::BlockCast;
        }
        return Verdict::Allow;
    }

    // Break the cast in progress (`remaining`: until it ends, a channel's remaining duration included)? It runs into a
    // window, or any cast is under way inside an open NoAttack window.
    inline bool BreakCast(std::vector<Window> const& windows, Ms now, Ms remaining, Ms margin)
    {
        for (Window const& w : windows)
        {
            if (!Binds(w, now, margin))
                continue;
            if (w.spec.noAttack && Open(w, now, margin))
                return true;
            if (RunsInto(w, now, remaining, margin))
                return true;
        }
        return false;
    }

    // Stop the swing and the wand now: an open NoAttack window.
    inline bool StopSwing(std::vector<Window> const& windows, Ms now, Ms margin)
    {
        return std::any_of(windows.begin(), windows.end(), [&](Window const& w)
        {
            return w.spec.noAttack && Open(w, now, margin);
        });
    }

    // The server's judge at one tick of the window: a listed player acted (casting a non-melee spell; with NoAttack
    // also swinging or shooting).
    inline bool Acted(Spec const& spec, bool casting, bool swinging)
    {
        return casting || (spec.noAttack && swinging);
    }

    // Per-bot state (MechanicBotState::quiet): the windows binding the bot, refreshed once per game-time ms, and the
    // `.mech bots` counters (the pledge's cancels too: Zul'Gurub BM-Z1 shares one line).
    struct BotState
    {
        Ms refreshedAt{ -1 };
        std::vector<Window> windows;
        std::uint32_t lastMechanicId = 0;   // the newest window counted in `windows` seen
        // counters
        std::uint32_t windowsSeen = 0;      // Quiet windows that listed the bot
        std::uint32_t castsBlocked = 0;     // spells and item uses refused (would run into a window, or NoAttack)
        std::uint32_t attacksBlocked = 0;   // attacks refused inside a NoAttack window
        std::uint32_t movesBlocked = 0;     // movement refused inside a NoAttack window without AllowMove
        std::uint32_t castsBroken = 0;      // casts in progress broken for a window
        std::uint32_t swingsStopped = 0;    // swings and wand shots stopped inside a NoAttack window
        std::uint32_t buffsCancelled = 0;   // the pledge: KeepBuffEntry buffs cancelled
    };
}

#endif
