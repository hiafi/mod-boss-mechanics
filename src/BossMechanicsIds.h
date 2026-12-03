/*
 * mod-boss-mechanics: pinned ids (dungeon-mechanics STAGE-M1-HANDOFF §3.1).
 *
 * Pure header: no AzerothCore includes, so the standalone tests can use it. The asset script
 * (apps/dbc-tools/patch_bossmechanics_markers.py) quotes the same table; keep both in sync.
 *
 * | Id            | What                                                              |
 * | 205000        | Weakened (debuff, 7 stacks, 30 s)                                 |
 * | 205001-205007 | Resolve damage, one per school: 205001 + SpellSchools value       |
 * | 205008        | Baited (drill): dummy debuff, 10 stacks, 2 min (bait rotation)    |
 * | 205009        | Marked (drill): dummy debuff, 10 stacks, 2 min (drill selector)   |
 * | 205010-205012 | M5 interruptible casts: low / mid / high (2 / 2.5 / 3 s)          |
 * | 205013        | M5 do-not-kick cast                                               |
 * | 205014-205017 | M5 dispellable debuffs: Magic, Curse, Poison, Disease             |
 * | 205018        | M5 urgent loss of control (Magic stun)                            |
 * | 205019-205020 | M5 deadline debuff (Magic, 8 s) and its expiry burst              |
 * | 205021-205022 | M5 purgeable Magic buff, Enrage buff (soothe)                     |
 * | 205023        | M5 "Aiming" aura (raises an add's priority)                       |
 * | 205024        | Taunt Swap (drill): tank swap debuff, 10 stacks, 15 s (WP-TS)     |
 * | 205000-205099 | the reserved spell block (`rider=` takes 205008 and 205009 only)  |
 * | 300400        | Mechanic Marker: telegraph stalker and resolve caster             |
 * | 300401        | Mechanic Test Owner: hostile owner for `.mech test`               |
 * | 300402        | Mechanics Training Dummy: runs the drill program on itself (M4)   |
 * | 300403        | Descriptor Training Dummy: 300402's AI, kickable (M5)             |
 * | 300404-300407 | M5 Drill Caster, Drill Add, Drill Copy, Drill Prison              |
 *
 * Display ids (CreatureDisplayInfo id = CreatureModelData id), one block of 100 ids per color in each range:
 *
 *     id = 91000 + 100 * c + offset(shape) + step           discs, rings, the timer ring, donuts, cones
 *     id = 92000 + 100 * c + i                               line (F), i = 0..56
 *     id = 93000 + 100 * c + i                               line (O)                (MarkerDisplay below)
 *
 * c = color index (Color in MechanicRegistry.h: red 0, yellow 1, blue 2, purple 3, orange 4, green 5, teal 6,
 * white 7, black 8). Every shape exists in every color. Every telegraph draws two layers (MechanicTelegraph.h):
 * O = outline (rim + faint interior, static, the full hitbox), F = fill (rim + solid interior, the timer that grows
 * into the outline). Inside one color's 91000 block:
 *
 * | +0       | disc (F)                                                   |
 * | +1       | ring (O; also player get-out radii)                        |
 * | +2       | timer ring (rim only): a donut's timer                     |
 * | +3..+9   | donut (F), ratio rho_j in kDonutRatios                     |
 * | +10..+16 | donut (O)                                                  |
 * | +17..+24 | cone (F), angle_j in kConeAngles                           |
 * | +25..+32 | cone (O)                                                   |
 * | +33      | dashed ring (rim dashes only): an armed mine               |
 * | +34..+36 | wide cone (F), angle_j in kWideConeAngles (300 315 330)    |
 * | +37..+39 | wide cone (O)                                              |
 * | +40..+93 | arc band (a rolling cone front's band), kArcBandAngles x   |
 * |          | kArcBandRatios, step = angle_j * 9 + ratio_k               |
 * | +94      | donut (F), ratio kDonutSmallRatio 0.20 (donut step 7)      |
 * | +95      | donut (O), ratio 0.20 (donut outline step 7)               |
 * | +96..+99 | spare (+33..+98 were the lines before M1-FIX-LINE-FILL)    |
 *
 * Line ladder (M1-FIX-LINE-FILL): k_i = 2^((i - 8) / 4) for i 0..7 (1/4 up to 0.84) and 2^((i - 8) / 8) for i 8..56
 * (1 to 64), the same for both layers (LineAspect in MechanicMath.h); +57..+99 of each line block are spare. A line
 * model is one quad, symmetric about its origin (x in [-k, k]; the client draws a model centred on its bounds), with
 * the source quad's UVs: v grows with +X and the line texture is transparent on rows v < 1/2, so the line runs
 * x in [0, k] from the marker forward (model +X = the marker's facing). Its far end is the quad's edge; its start is
 * the texture's edge at v = 1/2, soft by half a texel of the active mip. Every aspect shares one texture. (The
 * two-quad model of M1-FIX-LINE-FILL drew only part of the line in game and was reverted in round 4b.)
 *
 * Blackrock Spire WP-RF (rolling fronts) added the wide cones and the arc band at +34..+93 of every color block: a cone
 * wider than 270 degrees draws a wide cone up to 330 (a full disc past it), and a rolling cone front's band (an
 * annular sector, its inner/outer ratio rounded down so the drawn band is never thinner than the hitbox's) moves out
 * by scale (MechanicFront.h).
 *
 * T1 world bosses BM-W (§7 #22) added the 0.20 donut step at +94 (F) and +95 (O) of every color block: Azuregos's
 * Arcane Implosion (safe within 10 yd, hit to 50) draws its hole instead of a full 50 yd disc. It is donut step 7
 * (kDonutSmallStep) of MarkerShape::Donut / DonutOutline, after the seven ladder steps, so every earlier id and step
 * keeps its value; DonutRatio(step) reads a step's ratio.
 *
 * 91000-91895 used, 91896-91999 spare (91990-91995: the asset script's opt-in diagnostic displays), 92000-92856 and
 * 93000-93856 used, the rest of 92000-93999 spare. The markers used 90500-90699 before the colors fix
 * (M1-FIX-COLORS-REPORT.md); those ids are free again.
 */

#ifndef MOD_BOSS_MECHANICS_IDS_H
#define MOD_BOSS_MECHANICS_IDS_H

#include <array>
#include <cstddef>
#include <cstdint>

namespace BossMechanics::Ids
{
    // Spells
    constexpr std::uint32_t SPELL_WEAKENED = 205000;
    constexpr std::uint32_t SPELL_RESOLVE_BASE = 205001;        // + school (0 physical .. 6 arcane)
    constexpr std::uint32_t SPELL_RESOLVE_LAST = 205007;
    constexpr std::uint8_t WEAKENED_MAX_STACKS = 7;
    // Baited (drill): a harmless stacking dummy debuff, the drills' stand-in for a boss's bait rotation debuff
    // (`.mech drill fenrus`: the Bait rider and the fewest-stacks rule's aura). Not Weakened: the baiter doing the job
    // gets no Weakened (user ruling 2026-11-04).
    constexpr std::uint32_t SPELL_BAITED_DRILL = 205008;
    // Marked (drill): a second harmless stacking dummy debuff, the drills' stand-in for an eligibility or order aura
    // (Ras's Chill, the ordered soak's stacks). The drill step `marker <stacks>` sets it; drill setup never hands out
    // Weakened (orchestrator ruling on STAGE-M4-R-REPORT M-2). Separate from 205008, so the fenrus Baited stacks never
    // leak into ras or soaks eligibility within one program slice.
    constexpr std::uint32_t SPELL_MARKED_DRILL = 205009;
    constexpr std::uint8_t MARKED_DRILL_MAX_STACKS = 10;
    // The module's reserved spell block (apps/dbc-tools source/ids.yaml `bossmechanics`).
    constexpr std::uint32_t SPELL_BLOCK_FIRST = 205000;
    constexpr std::uint32_t SPELL_BLOCK_LAST = 205099;

    constexpr bool InSpellBlock(std::uint32_t spellId)
    {
        return spellId >= SPELL_BLOCK_FIRST && spellId <= SPELL_BLOCK_LAST;
    }

    // M5 descriptor stand-ins (STAGE-M5-HANDOFF §3.6; declared in core apps/dbc-tools source/npcs/boss_mechanics.py).
    // The drills (MechanicDescriptorDrills.h) and their presets (MechanicDescriptorPresets.h) use them.
    constexpr std::uint32_t SPELL_DRILL_CAST_LOW = 205010;      // interruptible 2.0 s, priority low
    constexpr std::uint32_t SPELL_DRILL_CAST_MID = 205011;      // interruptible 2.5 s, priority mid
    constexpr std::uint32_t SPELL_DRILL_CAST_HIGH = 205012;     // interruptible 3.0 s, priority high
    constexpr std::uint32_t SPELL_DRILL_CAST_NO_KICK = 205013;  // do-not-kick (a kick is a violation)
    constexpr std::uint32_t SPELL_DRILL_DEBUFF_MAGIC = 205014;
    constexpr std::uint32_t SPELL_DRILL_DEBUFF_CURSE = 205015;
    constexpr std::uint32_t SPELL_DRILL_DEBUFF_POISON = 205016;
    constexpr std::uint32_t SPELL_DRILL_DEBUFF_DISEASE = 205017;
    constexpr std::uint32_t SPELL_DRILL_STUN = 205018;          // urgent loss of control (Magic)
    constexpr std::uint32_t SPELL_DRILL_DEADLINE = 205019;      // Magic, 8 s; expiring casts SPELL_DRILL_DEADLINE_BURST
    constexpr std::uint32_t SPELL_DRILL_DEADLINE_BURST = 205020;
    constexpr std::uint32_t SPELL_DRILL_PURGEABLE = 205021;     // Magic buff on an add
    constexpr std::uint32_t SPELL_DRILL_ENRAGE = 205022;        // Enrage buff (soothe)
    constexpr std::uint32_t SPELL_DRILL_AIMING = 205023;        // raises an add's target priority
    constexpr std::uint32_t SPELL_M5_FIRST = SPELL_DRILL_CAST_LOW;
    constexpr std::uint32_t SPELL_M5_LAST = SPELL_DRILL_AIMING;     // 205025-205029 reserved, undeclared
    // Taunt Swap (drill) (Blackrock Spire build WP-TS; declared in core apps/dbc-tools source/npcs/boss_mechanics.py):
    // the `taunt-swap` drill's tank swap debuff, harmless, 15 s refreshed on every stack, up to 10 stacks. A boss
    // debuff's shape, so the stacks fall off the tank that gave the boss away and the tanks trade again and again.
    constexpr std::uint32_t SPELL_DRILL_TAUNT_SWAP = 205024;
    constexpr std::uint8_t TAUNT_SWAP_DRILL_MAX_STACKS = 10;

    // `.mech test rider=`: the harmless drill auras only (Baited and Marked). Weakened would be handed out on a job hit
    // (around the user ruling) and outlive the encounter; a resolve spell would deal a second hit; the M5 stand-ins
    // deal damage, stun or buff enemies (STAGE-M5-HANDOFF §3.6).
    constexpr bool RiderAllowed(std::uint32_t spellId)
    {
        return spellId == SPELL_BAITED_DRILL || spellId == SPELL_MARKED_DRILL;
    }

    constexpr std::uint32_t ResolveSpellForSchool(std::uint8_t school)
    {
        return school <= 6 ? SPELL_RESOLVE_BASE + school : SPELL_RESOLVE_BASE;
    }

    // Creatures
    constexpr std::uint32_t NPC_MECHANIC_MARKER = 300400;
    constexpr std::uint32_t NPC_MECHANIC_TEST_OWNER = 300401;
    constexpr std::uint32_t NPC_MECHANIC_DUMMY = 300402;          // npc_boss_mechanics_dummy (MechanicDummyAI.cpp)
    // M5 (STAGE-M5-HANDOFF §3.6): the second dummy (same script, immunities -273: kickable) and the drill creatures.
    constexpr std::uint32_t NPC_DESCRIPTOR_DUMMY = 300403;
    constexpr std::uint32_t NPC_DRILL_CASTER = 300404;
    constexpr std::uint32_t NPC_DRILL_ADD = 300405;
    constexpr std::uint32_t NPC_DRILL_COPY = 300406;            // the ignore list's copy
    constexpr std::uint32_t NPC_DRILL_PRISON = 300407;          // holds a player (break-out)
    constexpr std::uint32_t NPC_BLOCK_FIRST = 300400;
    constexpr std::uint32_t NPC_BLOCK_LAST = 300419;
    // Game objects (Blackrock Depths WP-HK): `.mech test hide` summons the stock Fire Plume Ridge Hot Spot (type 8,
    // display 3711 Lavarock01, a collision model) as its blocker and sets the display from `display=` (MechanicHide.h
    // kDisplayLavaRock; fallback 5736). No module row: the stock template is enough for a test.
    constexpr std::uint32_t GO_HIDE_TEST_BLOCKER = 148503;

    // The reworked bosses' CreatureImmunitiesId (stun, fear, root, silence ...; not interrupt), as 300403 carries it.
    // M5 WP-F (R M-2): the sim's descriptor slice gives it to its owner, so stuns and silences stop no program cast.
    constexpr std::int32_t REWORKED_BOSS_IMMUNITIES = -273;

    constexpr bool IsTrainingDummy(std::uint32_t entry)
    {
        return entry == NPC_MECHANIC_DUMMY || entry == NPC_DESCRIPTOR_DUMMY;
    }

    constexpr bool InCreatureBlock(std::uint32_t entry)
    {
        return entry >= NPC_BLOCK_FIRST && entry <= NPC_BLOCK_LAST;
    }

    // Displays: a table of shape ladders inside one 100-id block per color (see the table above); the two line
    // ladders have their own ranges.
    enum class MarkerShape : std::uint8_t
    {
        Disc,           // F
        Ring,           // O
        TimerRing,      // a donut's timer, rim only
        Donut,          // F, step = kDonutRatios index
        DonutOutline,   // O
        Cone,           // F, step = kConeAngles index
        ConeOutline,    // O
        DashedRing,     // an armed mine: rim dashes, no interior
        Line,           // F, step = line ladder index
        LineOutline,    // O
        // Blackrock Spire WP-RF: after the M1 shapes, so every earlier id keeps its value.
        WideCone,       // F, step = kWideConeAngles index
        WideConeOutline,    // O
        ArcBand         // a rolling cone front's band, step = ArcBandStep(angle index, ratio index)
    };

    constexpr std::uint8_t COLOR_COUNT = 9;
    constexpr std::uint32_t DISPLAY_FIRST = 91000;
    constexpr std::uint32_t DISPLAY_COLOR_STRIDE = 100;
    constexpr std::uint32_t DISPLAY_LINE_FIRST = 92000;             // line (F); the outline ladder follows it
    constexpr std::uint32_t DISPLAY_LINE_OUTLINE_FIRST = 93000;
    constexpr std::uint32_t DISPLAY_SLICE_LAST = 93999;

    // The timer ring's band, as a fraction of its radius (patch_bossmechanics_markers.py TIMER_RIM_FRAC).
    constexpr float kTimerRingBandFrac = 0.04f;

    // Donut inner/outer ratio ladder (j = index).
    constexpr std::array<float, 7> kDonutRatios = { 0.25f, 0.33f, 0.40f, 0.50f, 0.60f, 0.67f, 0.75f };
    // T1 world bosses BM-W (§7 #22): the 0.20 step below the ladder, donut step 7 at +94 (F) and +95 (O) of each color
    // block (patch_bossmechanics_markers.py `donut_small`, `donut_small_outline`).
    constexpr float kDonutSmallRatio = 0.20f;
    constexpr std::uint32_t kDonutSmallStep = static_cast<std::uint32_t>(kDonutRatios.size());     // 7
    constexpr std::uint32_t kDonutSmallOffset = 94;
    constexpr std::uint32_t kDonutSmallOutlineOffset = 95;
    constexpr std::uint32_t DISPLAY_PER_COLOR_SMALL = kDonutSmallOutlineOffset + 1;                // 96

    // The inner/outer ratio of donut step `step` (the ladder, or the 0.20 step); a step past them reads the ladder's
    // last ratio, as MarkerDisplay clamps it.
    constexpr float DonutRatio(std::uint32_t step)
    {
        return step == kDonutSmallStep ? kDonutSmallRatio
            : kDonutRatios[step < kDonutRatios.size() ? step : kDonutRatios.size() - 1];
    }
    // Cone angle ladder in degrees (j = index).
    constexpr std::array<float, 8> kConeAngles = { 30.f, 45.f, 60.f, 90.f, 120.f, 150.f, 180.f, 270.f };
    // Line aspect ladder (LineAspect in MechanicMath.h): quarter-octave steps from 1/4 below aspect 1, eighth-octave
    // steps from 1 to 64 (step kLineUnitStep is aspect 1). Longer lines draw abutting pieces of aspect 64.
    constexpr std::uint32_t kLineSteps = 57;
    constexpr std::uint32_t kLineUnitStep = 8;
    constexpr float kLineMinAspect = 0.25f;
    constexpr float kLineMaxAspect = 64.f;

    // Steps per shape (MarkerShape order).
    constexpr std::array<std::uint32_t, 10> kMarkerShapeSteps = { 1, 1, 1,
        static_cast<std::uint32_t>(kDonutRatios.size()), static_cast<std::uint32_t>(kDonutRatios.size()),
        static_cast<std::uint32_t>(kConeAngles.size()), static_cast<std::uint32_t>(kConeAngles.size()), 1,
        kLineSteps, kLineSteps };

    constexpr bool IsLineShape(MarkerShape shape)
    {
        return shape == MarkerShape::Line || shape == MarkerShape::LineOutline;
    }

    // Blackrock Spire WP-RF (rolling fronts): the cones wider than 270 degrees, and the arc band, a cone front's band
    // (an annular sector of one of kArcBandAngles with its hole at inner/outer = one of kArcBandRatios; scale = the
    // outer radius). Ids at +34..+93 of each color block (patch_bossmechanics_markers.py QUAD_SHAPES).
    constexpr std::array<float, 3> kWideConeAngles = { 300.f, 315.f, 330.f };
    constexpr std::array<float, 6> kArcBandAngles = { 180.f, 270.f, 300.f, 315.f, 330.f, 360.f };
    constexpr std::array<float, 9> kArcBandRatios = { 0.5f, 0.6f, 0.7f, 0.75f, 0.8f, 0.85f, 0.875f, 0.9f, 0.925f };
    constexpr std::uint32_t kWideConeOffset = 34;
    constexpr std::uint32_t kWideConeOutlineOffset = kWideConeOffset + kWideConeAngles.size();
    constexpr std::uint32_t kArcBandOffset = kWideConeOutlineOffset + kWideConeAngles.size();
    constexpr std::uint32_t kArcBandSteps = kArcBandAngles.size() * kArcBandRatios.size();
    constexpr std::uint32_t DISPLAY_PER_COLOR_WIDE = kArcBandOffset + kArcBandSteps;   // 94

    constexpr std::uint32_t ArcBandStep(std::size_t angleIndex, std::size_t ratioIndex)
    {
        return static_cast<std::uint32_t>(angleIndex * kArcBandRatios.size() + ratioIndex);
    }

    constexpr bool IsWideShape(MarkerShape shape)
    {
        return shape == MarkerShape::WideCone || shape == MarkerShape::WideConeOutline || shape == MarkerShape::ArcBand;
    }

    constexpr std::uint32_t WideShapeSteps(MarkerShape shape)
    {
        return shape == MarkerShape::ArcBand ? kArcBandSteps : static_cast<std::uint32_t>(kWideConeAngles.size());
    }

    constexpr std::uint32_t WideShapeOffset(MarkerShape shape)
    {
        return shape == MarkerShape::WideCone ? kWideConeOffset
            : (shape == MarkerShape::WideConeOutline ? kWideConeOutlineOffset : kArcBandOffset);
    }

    // First offset of each non-line shape inside a 91000 color block: the running sum of the steps before it (the
    // line entries hold the block's end).
    constexpr std::array<std::uint32_t, 9> kMarkerShapeOffsets = []
    {
        std::array<std::uint32_t, 9> out{};
        for (std::size_t i = 0; i + 1 < out.size(); ++i)
            out[i + 1] = out[i] + kMarkerShapeSteps[i];
        return out;
    }();

    constexpr std::uint32_t DISPLAY_PER_COLOR = kMarkerShapeOffsets.back();    // 34
    constexpr std::uint32_t DISPLAY_SHAPES_LAST =
        DISPLAY_FIRST + DISPLAY_COLOR_STRIDE * (COLOR_COUNT - 1) + DISPLAY_PER_COLOR - 1;
    constexpr std::uint32_t DISPLAY_LAST =
        DISPLAY_LINE_OUTLINE_FIRST + DISPLAY_COLOR_STRIDE * (COLOR_COUNT - 1) + kLineSteps - 1;
    static_assert(DISPLAY_PER_COLOR <= DISPLAY_COLOR_STRIDE && kLineSteps <= DISPLAY_COLOR_STRIDE,
        "a color block overflows its 100 ids");
    static_assert(DISPLAY_SHAPES_LAST == 91833 && DISPLAY_SHAPES_LAST < DISPLAY_LINE_FIRST);
    static_assert(DISPLAY_LINE_FIRST + DISPLAY_COLOR_STRIDE * (COLOR_COUNT - 1) + kLineSteps - 1 == 92856
        && 92856 < DISPLAY_LINE_OUTLINE_FIRST);
    static_assert(DISPLAY_LAST == 93856 && DISPLAY_LAST <= DISPLAY_SLICE_LAST);
    // WP-RF: the wide shapes follow the dashed ring in each color block and stop short of the diagnostics (91990).
    static_assert(kWideConeOffset == DISPLAY_PER_COLOR && DISPLAY_PER_COLOR_WIDE == 94
        && DISPLAY_PER_COLOR_WIDE <= DISPLAY_COLOR_STRIDE);
    static_assert(DISPLAY_FIRST + DISPLAY_COLOR_STRIDE * (COLOR_COUNT - 1) + DISPLAY_PER_COLOR_WIDE - 1 == 91893
        && 91893 < 91990);
    // BM-W: the 0.20 donut step follows the arc band and stops short of the diagnostics too.
    static_assert(kDonutSmallOffset == DISPLAY_PER_COLOR_WIDE && kDonutSmallRatio < kDonutRatios.front()
        && DISPLAY_PER_COLOR_SMALL <= DISPLAY_COLOR_STRIDE);
    static_assert(DISPLAY_FIRST + DISPLAY_COLOR_STRIDE * (COLOR_COUNT - 1) + DISPLAY_PER_COLOR_SMALL - 1 == 91895
        && 91895 < 91990);

    // The armed-mine dashed ring of the red block (+33), pinned for the asset script's tests.
    static_assert(DISPLAY_FIRST + 33 == 91033 && kMarkerShapeSteps.size() == 10);

    // The display of one shape step in one color (patch_bossmechanics_markers.py display_id). color and step are
    // clamped into range, so every call names a shipped display. Donut step kDonutSmallStep is the 0.20 step (+94 /
    // +95; the script's donut_small and donut_small_outline).
    constexpr std::uint32_t MarkerDisplay(std::uint8_t color, MarkerShape shape, std::uint32_t step = 0)
    {
        std::size_t const s = static_cast<std::size_t>(shape);
        std::uint32_t const c = color < COLOR_COUNT ? color : COLOR_COUNT - 1;
        if ((shape == MarkerShape::Donut || shape == MarkerShape::DonutOutline) && step == kDonutSmallStep)
            return DISPLAY_FIRST + DISPLAY_COLOR_STRIDE * c
                + (shape == MarkerShape::Donut ? kDonutSmallOffset : kDonutSmallOutlineOffset);
        if (IsWideShape(shape))
        {
            std::uint32_t const steps = WideShapeSteps(shape);
            return DISPLAY_FIRST + DISPLAY_COLOR_STRIDE * c + WideShapeOffset(shape)
                + (step < steps ? step : steps - 1);
        }
        std::uint32_t const k = step < kMarkerShapeSteps[s] ? step : kMarkerShapeSteps[s] - 1;
        if (IsLineShape(shape))
            return (shape == MarkerShape::Line ? DISPLAY_LINE_FIRST : DISPLAY_LINE_OUTLINE_FIRST)
                + DISPLAY_COLOR_STRIDE * c + k;
        return DISPLAY_FIRST + DISPLAY_COLOR_STRIDE * c + kMarkerShapeOffsets[s] + k;
    }

    struct MarkerDisplayParts
    {
        bool valid = false;
        std::uint8_t color = 0;
        MarkerShape shape = MarkerShape::Disc;
        std::uint32_t step = 0;
    };

    // The inverse of MarkerDisplay; valid = false for any id that is not a shipped marker display.
    constexpr MarkerDisplayParts DecodeMarkerDisplay(std::uint32_t display)
    {
        MarkerDisplayParts out;
        std::uint32_t first = DISPLAY_FIRST;
        std::uint32_t perColor = DISPLAY_PER_COLOR;
        if (display >= DISPLAY_LINE_OUTLINE_FIRST)
        {
            first = DISPLAY_LINE_OUTLINE_FIRST;
            perColor = kLineSteps;
            out.shape = MarkerShape::LineOutline;
        }
        else if (display >= DISPLAY_LINE_FIRST)
        {
            first = DISPLAY_LINE_FIRST;
            perColor = kLineSteps;
            out.shape = MarkerShape::Line;
        }
        if (display < first || display >= first + DISPLAY_COLOR_STRIDE * COLOR_COUNT)
            return out;
        std::uint32_t const rel = display - first;
        std::uint32_t const offset = rel % DISPLAY_COLOR_STRIDE;
        if (first == DISPLAY_FIRST && offset >= kWideConeOffset && offset < DISPLAY_PER_COLOR_WIDE)
        {
            // WP-RF: the wide cones and the arc band.
            out.valid = true;
            out.color = static_cast<std::uint8_t>(rel / DISPLAY_COLOR_STRIDE);
            out.shape = offset >= kArcBandOffset ? MarkerShape::ArcBand
                : (offset >= kWideConeOutlineOffset ? MarkerShape::WideConeOutline : MarkerShape::WideCone);
            out.step = offset - WideShapeOffset(out.shape);
            return out;
        }
        if (first == DISPLAY_FIRST && (offset == kDonutSmallOffset || offset == kDonutSmallOutlineOffset))
        {
            // BM-W: the 0.20 donut step.
            out.valid = true;
            out.color = static_cast<std::uint8_t>(rel / DISPLAY_COLOR_STRIDE);
            out.shape = offset == kDonutSmallOffset ? MarkerShape::Donut : MarkerShape::DonutOutline;
            out.step = kDonutSmallStep;
            return out;
        }
        if (offset >= perColor)
            return out;
        out.valid = true;
        out.color = static_cast<std::uint8_t>(rel / DISPLAY_COLOR_STRIDE);
        if (first != DISPLAY_FIRST)
        {
            out.step = offset;
            return out;
        }
        std::size_t s = 0;
        while (offset >= kMarkerShapeOffsets[s + 1])
            ++s;
        out.shape = static_cast<MarkerShape>(s);
        out.step = offset - kMarkerShapeOffsets[s];
        return out;
    }
}

#endif
