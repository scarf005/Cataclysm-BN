#pragma once

#include "catalua_sol_fwd.h"

/// What the item uses for doses, implants, gun parts, inscriptions and sewing need.
namespace cata::item_uses_body {

/// Adds methods to types that are registered already.
auto reg_methods(sol::state& lua) -> void;

} // namespace cata::item_uses_body
