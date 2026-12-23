#pragma once

#include "coordinates.h"
#include "game/map_constants.h"
#include "item.h"
#include "type_id.h"
#include "units.h"

#include <bitset>
#include <cstddef>
#include <vector>

class submap;
class mapbuffer;

/// Starts loading the tile lists and turn counters of @p sm into the CPU cache. A pass over the
/// thousands of submaps of the bubble otherwise waits for the memory of each in turn.
auto prefetch_tile_lists(const submap& sm) -> void;
/// How many submaps ahead a pass over a list of them prefetches.
constexpr auto submap_prefetch_distance = std::size_t{12};

/// Calls @p fn once for each tile of @p field_cache, in list order. A tile gets one more entry each
/// time a field type that it does not have is added, and keeps its entries after its fields are
/// removed, until the next compaction. Use this for work that must happen once per tile, such as
/// field aging. Example: {(0,0), (1,0), (0,0)} calls (0,0), (1,0).
template <typename Fn>
auto for_each_field_tile(const std::vector<point_sm_ms>& field_cache, Fn&& fn) -> void {
    auto seen = std::bitset<SEEX * SEEY>{};
    for (const auto& local : field_cache) {
        const auto idx = static_cast<std::size_t>(local.x() + local.y() * SEEX);
        if (seen.test(idx)) { continue; }
        seen.set(idx);
        fn(local);
    }
}

/**
 * Create byproducts of item combustion.  Pure function — no map context needed.
 * Appends newly spawned items to @p out.
 */
void create_burnproducts(
    std::vector<detached_ptr<item>>& out, const item& fuel, const units::mass& burned_mass);

/**
 * Process one turn of the fields of the listed submaps of a mapbuffer, inside the reality bubble or
 * outside it. A simulated submap that had no fields takes part once a field reaches it. One that
 * has fields but is not listed only receives them: the caller ages it in another way.
 * game::world_tick() calls this once a turn for each simulated dimension, with all its submaps
 * that have fields.
 *
 * The rules are in rust/exp-grid/src/fields.rs: aging and decay, fire, gas, electricity, vents,
 * bees and radiation. C++ burns the items and changes the map.
 *
 * Not handled, as they need the map around the player: fire damage to vehicles, items that
 * explode in fire, wind, and monsters and fungus that come from fields.
 *
 * @return  the submaps that had fire, which world_tick() loads the neighbours of.
 */
auto process_fields(const dimension_id& dim, mapbuffer& mb, std::vector<tripoint_abs_sm> due)
    -> std::vector<tripoint_abs_sm>;

/// Drops what process_fields() keeps of the field types. Call it when they have been loaded.
auto forget_field_rules() -> void;
