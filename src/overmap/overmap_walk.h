#pragma once

#include "coordinates.h"

#include <optional>
#include <vector>

class overmapbuffer;

namespace overmap_walk {

struct choice {
    tripoint_abs_omt start;
    tripoint_abs_omt destination;
    /// The way that is selected now, destination first. Empty if there is none.
    const std::vector<tripoint_abs_omt>& previous;
};

/// The way that exp-server chooses for a survivor on foot, destination first and start last. Empty
/// for the cases that stay in overmapbuffer::get_travel_path().
auto ask(overmapbuffer& overmaps, const choice& walk)
    -> std::optional<std::vector<tripoint_abs_omt>>;

} // namespace overmap_walk
