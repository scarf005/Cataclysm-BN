#pragma once

#include "coordinates.h"
#include "type_id.h"

class grid_link_tile;

/// Links between two electric grids that are far apart, such as the ones of power portals.
/// Both ends keep the link in their active tile and in the grid tracker of their dimension.
namespace power_link {

struct link_end {
    dimension_id dim;
    tripoint_abs_ms pos;
};

/// The tile data of a loaded link end, or null if there is none.
auto find(const link_end& at) -> const grid_link_tile*;
/// Links two ends. Does nothing if `from` is no link end.
auto connect(const link_end& from, const link_end& to) -> void;
/// Stops or restarts the transfer at both ends.
auto set_paused(const link_end& at, bool paused) -> void;
/// Removes the link from both ends.
auto cut(const link_end& at) -> void;

} // namespace power_link
