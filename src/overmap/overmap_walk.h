#pragma once

#include "coordinates.h"
#include "type_id.h"

#include <optional>
#include <vector>

class overmapbuffer;
struct overmap_path_params;

namespace overmap_walk {

/// Water is available for the whole walk when leaving or approaching water.
auto params_for(const oter_id& destination, bool on_swimmable_ground) -> overmap_path_params;

struct choice {
    tripoint_abs_omt start;
    tripoint_abs_omt destination;
    /// The way that is selected now, destination first. Empty if there is none.
    const std::vector<tripoint_abs_omt>& previous;
    const overmap_path_params& params;
};

/// The way that exp-server chooses for a survivor on foot, destination first and start last. An
/// empty route clears the selection. Only nullopt asks the engine to search locally.
auto ask(overmapbuffer& overmaps, const choice& walk)
    -> std::optional<std::vector<tripoint_abs_omt>>;

} // namespace overmap_walk
