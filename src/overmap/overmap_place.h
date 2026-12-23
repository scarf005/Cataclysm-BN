#pragma once

#include "coordinates.h"
#include "om_direction.h"
#include "omdata.h"
#include "type_id.h"

#include <functional>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

/// Specials that a mission, a portal, a pocket dimension or the start of a game needs. exp-server
/// places them on the overmaps in play. See overmapbuffer::place_special_near().

/// A dimension preload whose placement can fail. Existing void callbacks always succeed.
struct dimension_preload {
    std::function<auto()->bool> place;
    auto operator()() const -> bool;
};

/// Exact places for a special. All of them get it, whatever is there.
struct special_spot {
    overmap_special_id special;
    std::vector<tripoint_abs_omt> places;
    om_direction::type dir = om_direction::type::north;
};

/// A ring around a place for a special.
struct special_search {
    tripoint_abs_omt center;
    /// Of the longer side of a square, in overmap terrains. The whole special is inside.
    int min_radius = 0;
    int max_radius = 0;
    /// Without it, the first special that has the terrain and finds a place.
    std::optional<overmap_special_id> special = std::nullopt;
    /// What to find in the special.
    std::optional<std::pair<std::string, ot_match_type>> terrain = std::nullopt;
    /// The only level where to find it.
    std::optional<int> level = std::nullopt;
};

struct placed_special {
    overmap_special_id special;
    /// The closest tile with the terrain of the search, if the special has it.
    std::optional<tripoint_abs_omt> found = std::nullopt;
    /// All tiles, with those of nested specials.
    std::vector<tripoint_abs_omt> tiles = {};
};

namespace overmap_server {
/// The world options for a request about overmaps.
auto options() -> nlohmann::json;
} // namespace overmap_server
