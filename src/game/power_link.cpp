#include "game/power_link.h"

#include "active_tile_data_def.h"
#include "distribution_grid.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"

#include <utility>

namespace {

auto find_mut(const power_link::link_end& at) -> grid_link_tile* {
    return active_tiles::furn_at<grid_link_tile>(at.pos, MAPBUFFER_REGISTRY.get(at.dim));
}

/// The tracker of the end, or null if its dimension is not loaded.
auto tracker_of(const power_link::link_end& at) -> distribution_grid_tracker* {
    return at.dim == get_map().get_bound_dimension()
             ? &get_distribution_grid_tracker()
             : get_distribution_grid_tracker_for(at.dim);
}

auto other_end(const grid_link_tile& tile) -> power_link::link_end {
    return {.dim = tile.target_dim_id, .pos = tile.target_pos};
}

auto set_target(const power_link::link_end& at, const power_link::link_end& target) -> void {
    auto* const tile = find_mut(at);
    if (!tile) { return; }
    tile->linked = true;
    tile->paused = false;
    tile->target_dim_id = target.dim;
    tile->target_pos = target.pos;
}

auto clear_target(const power_link::link_end& at) -> void {
    // The tile can be loaded although its tracker is gone, and the other way around.
    if (auto* const tile = find_mut(at)) {
        tile->linked = false;
        tile->paused = false;
        tile->target_dim_id = dimension_id();
    }
    if (auto* const tracker = tracker_of(at)) { tracker->remove_export_node(at.pos); }
}

} // namespace

auto power_link::find(const link_end& at) -> const grid_link_tile* { return find_mut(at); }

auto power_link::connect(const link_end& from, const link_end& to) -> void {
    if (!find(from)) { return; }
    set_target(from, to);
    auto node = cross_dimension_export_node{};
    node.source_pos = from.pos;
    node.target_dim_id = to.dim;
    node.target_pos = to.pos;
    // Also registers the reverse node and requests to load the far end.
    get_distribution_grid_tracker().add_export_node(std::move(node));
    set_target(to, from);
}

auto power_link::set_paused(const link_end& at, const bool paused) -> void {
    auto* const tile = find_mut(at);
    if (!tile) { return; }
    tile->paused = paused;
    for (const auto& end : {at, other_end(*tile)}) {
        auto* const tracker = tracker_of(end);
        if (!tracker) { continue; }
        if (paused) {
            tracker->pause_export_node(end.pos);
        } else {
            tracker->resume_export_node(end.pos);
        }
    }
}

auto power_link::cut(const link_end& at) -> void {
    const auto* const tile = find(at);
    if (!tile) { return; }
    const auto far = other_end(*tile);
    clear_target(at);
    clear_target(far);
}
