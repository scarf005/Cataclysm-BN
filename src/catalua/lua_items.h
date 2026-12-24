#pragma once

#include "catalua_sol_fwd.h"
#include "utils/detached_ptr.h"

#include <vector>

class item;

namespace cata {

/// A Lua array that owns these items. Scripts cannot take single items out of a bound vector.
auto to_lua_items(sol::this_state lua, std::vector<detached_ptr<item>> items) -> sol::table;

} // namespace cata
