/*
 * mod-boss-mechanics: a bot cast's live unit target (Uldaman DIAG-2, the Grimlok totem segfault).
 */

#ifndef MOD_BOSS_MECHANICS_BOT_CAST_TARGET_H
#define MOD_BOSS_MECHANICS_BOT_CAST_TARGET_H

#include "ObjectAccessor.h"
#include "Spell.h"
#include "Unit.h"

namespace BossMechanics
{
    // A bot's current cast's unit target, looked up by GUID. SpellCastTargets' pointer is refreshed only by
    // Spell::update and handle_delayed, so a missile in flight (SPELL_STATE_DELAYED, kept in the generic slot until
    // it lands or the next cast) holds a pointer to a target the map may already have deleted: Uldaman DIAG-2, a bot's
    // Fireball at a Grimlok totem the boss despawned mid-flight segfaulted in GetGUID(). A missile in flight cannot
    // be stopped anyway, so it reads as no target. Never read the raw SpellCastTargets unit pointer outside the cast's
    // own hooks (tests/run.sh guards it).
    inline Unit* LiveCastTarget(Unit const* caster, Spell const* spell)
    {
        if (!caster || !spell)
            return nullptr;
        SpellState const state = static_cast<SpellState>(spell->getState());
        if (state == SPELL_STATE_DELAYED || state == SPELL_STATE_FINISHED)
            return nullptr;
        ObjectGuid const guid = spell->m_targets.GetUnitTargetGUID();
        return guid ? ObjectAccessor::GetUnit(*caster, guid) : nullptr;
    }
}

#endif
