#pragma once

#include "catalua_sol_fwd.h"
#include "coordinates.h"

#include <vector>

namespace cata {

/// Reads a list of tiles that a script made or that a binding returned. Fails on anything else.
auto read_tiles(const sol::object& list) -> std::vector<tripoint_bub_ms>;

} // namespace cata
