#pragma once

#include "coordinates.h"
#include "type_id.h"

#include <functional>
#include <optional>

namespace npc_overmap {

/// Function that returns the overmap terrain of a tile.
using terrain_at = std::function<auto(const tripoint_abs_omt&)->oter_id>;
/// Picks the tile where a new random NPC appears. Call it once for each random NPC spawn.
/// @p center is the overmap tile of the avatar. @p ter_at gives the terrain of a tile.
/// A test can give a fake terrain map as @p ter_at.
/// Returns a random tile at z=0, at most density_search_radius tiles from @p center on x and y,
/// that is not a river or lake. Returns nothing when all 100 random tiles are a river or lake.
/// Example: if every tile is lake_surface, the result is std::nullopt.
auto random_spawn_point(const tripoint_abs_omt& center, const terrain_at& ter_at)
    -> std::optional<tripoint_abs_omt>;

} // namespace npc_overmap
