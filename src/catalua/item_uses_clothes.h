#pragma once

#include "catalua_luna.h"
#include "catalua_sol_fwd.h"

/// Lua methods for uses that put mods on clothes.
namespace cata::item_uses_clothes {

/// Adds the methods to the types and libraries that exist already.
auto reg_methods(sol::state& lua) -> void;

/// Adds the functions of `gapi`.
auto reg_game_api(luna::userlib& lib) -> void;

} // namespace cata::item_uses_clothes
