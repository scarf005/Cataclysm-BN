#include "engine_client/known_square.h"

#include "avatar.h"
#include "engine_client/lua_attitude_record.h"
#include "game.h"
#include "map/map.h"
#include "monster.h"
#include "npc.h"

static const auto trait_INATTENTIVE = trait_id("INATTENTIVE");

namespace engine_client {

auto known_square::creature() const -> const Creature* {
    if (beast != nullptr) { return beast; }
    return person;
}

auto known_square_at(const tripoint_bub_ms& at) -> known_square {
    const auto& here = get_map();
    const auto& you = get_avatar();
    if (!here.inbounds(at)) { return {}; }
    const auto read_only = lua_attitude_scope(lua_attitude_scope::use::recorded);
    const auto& cache = here.get_visibility_variables_cache();
    auto result = known_square{
        .sight = here.get_visibility(here.apparent_light_at(at, cache), cache)};
    result.ground = result.sight == VIS_CLEAR || at == you.bub_pos();
    if (const auto* const beast = g->critter_at<monster>(at, true);
        beast != nullptr && you.sees(*beast)) {
        const auto attitude = beast->attitude_to(you);
        result.beast = beast;
        result.foe = attitude != Attitude::A_FRIENDLY;
        // The trait hides whether it means harm.
        result.hostile =
            you.has_trait(trait_INATTENTIVE) ? result.foe : attitude == Attitude::A_HOSTILE;
    }
    if (const auto* const person = g->critter_at<npc>(at); person != nullptr && you.sees(*person)) {
        result.person = person;
        result.foe |= person->is_enemy();
        result.hostile |= person->is_enemy();
    }
    return result;
}

} // namespace engine_client
