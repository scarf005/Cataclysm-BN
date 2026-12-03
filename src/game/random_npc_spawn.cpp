#include "game/random_npc_spawn.h"

#include "npc.h"
#include "overmap/overmap.h"
#include "rng.h"

auto npc_overmap::random_spawn_point(const tripoint_abs_omt& center, const terrain_at& ter_at)
    -> std::optional<tripoint_abs_omt> {
    for (auto tries = 0; tries < 100; tries++) {
        // Shouldn't be larger than search radius or it might get swarmy at the edges
        const auto spawn_point = tripoint_abs_omt(
            center.xy()
                + point(rng(-density_search_radius, density_search_radius),
                        rng(-density_search_radius, density_search_radius)),
            0);
        // Shouldn't spawn on lakes or rivers.
        // TODO: Prefer greater distance
        if (!is_river_or_lake(ter_at(spawn_point))) { return spawn_point; }
    }
    return std::nullopt;
}
