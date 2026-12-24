#pragma once

#include "catalua_sol_fwd.h"

/// Lua methods for uses of items that change another item or a tile.
namespace cata::item_uses_work {

/// Adds the methods to the types that exist already.
auto reg_methods(sol::state& lua) -> void;

} // namespace cata::item_uses_work
