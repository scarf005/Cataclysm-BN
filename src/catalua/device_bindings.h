#pragma once

#include "catalua_luna.h"
#include "catalua_sol_fwd.h"

/// What the item uses of remote controls, cables, cages, explosives and artifacts need.
namespace cata::device_bindings {

/// Adds the functions of `gapi`.
auto reg_game_api(luna::userlib& lib) -> void;

/// Adds methods to types that are registered already.
auto reg_methods(sol::state& lua) -> void;

} // namespace cata::device_bindings
