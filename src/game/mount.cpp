#include "game/mount.h"

#include "calendar.h"
#include "character.h"
#include "game.h"
#include "monster.h"

namespace mount {

static const efftype_id effect_ridden("ridden");
static const efftype_id effect_riding("riding");

auto join(Character& rider, monster& ridden) -> void {
    if (!ridden.has_effect(effect_ridden)) {
        ridden.add_effect(effect_ridden, 1_turns, bodypart_str_id::NULL_ID());
    }
    ridden.mounted_player = &rider;
    ridden.mounted_player_id = rider.getID();
    rider.mounted_creature = g->shared_from(ridden);
}

auto part(Character* const rider, monster& ridden) -> void {
    ridden.remove_effect(effect_ridden);
    ridden.mounted_player = nullptr;
    ridden.mounted_player_id = character_id();
    // The rider may have taken another mount since, which it keeps.
    const auto* const other =
        rider && rider->mounted_creature
            ? g->critter_at<monster>(rider->mounted_creature->bub_pos())
            : nullptr;
    const auto rides_another = other && other != &ridden && other == rider->mounted_creature.get();
    if (rider && !rides_another) {
        rider->remove_effect(effect_riding);
        rider->mounted_creature = nullptr;
    }
}

} // namespace mount
