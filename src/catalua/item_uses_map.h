#pragma once

#include "catalua_luna.h"
#include "catalua_sol_fwd.h"

/// What the item uses for the overmap, genomes, spells and the tiles around need.
namespace cata::item_uses_map {

/// Adds functions to `gapi`.
auto reg_game_api(luna::userlib& lib) -> void;

/// Adds functions to `overmapbuffer`.
auto reg_overmapbuffer(luna::userlib& lib) -> void;

/// Portal travel and persistent pocket data on keys.
auto reg_dimension_methods(sol::state& lua) -> void;

/// Adds methods to types that are registered already.
auto reg_methods(sol::state& lua) -> void;

} // namespace cata::item_uses_map
