#pragma once

#include "coordinates.h"
#include "game/map_constants.h"

class overmapbuffer;
struct overmap_path_params;
namespace pf {
struct omt_score;
}

/// Score a square identically for the local search and the server's walking area.
struct travel_score {
    /// Maximum distance from the start in overmap terrain squares.
    static constexpr auto radius = 4 * OMAPX;

    overmapbuffer& overmaps;
    const overmap_path_params& params;
    tripoint_abs_omt start;
    tripoint_abs_omt destination;

    auto operator()(const tripoint_abs_omt& pos) const -> pf::omt_score;
};
