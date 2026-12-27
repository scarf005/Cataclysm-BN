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

struct travel_step {
    tripoint_abs_ms position;
    std::vector<tripoint_abs_omt>& route;
    bool interrupted = false;
    bool leg_done = false;
};

struct travel_answer {
    std::optional<tripoint_abs_ms> target;
    bool arrived = false;
};

/// Advance an overmap walking route via exp-server (`overmap.travel/1`), updating `route` in place.
/// Returns nullopt only when no calculation server is configured or the route exceeds the limit.
auto advance_travel(const travel_step& step) -> std::optional<travel_answer>;

} // namespace overmap_walk
