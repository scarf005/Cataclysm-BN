#pragma once

#include "catalua_luna.h"

namespace cata::detail {

/// Hooks, groups of tiles and a list screen for the examine actions of machines.
auto reg_game_api_machines(luna::userlib& lib) -> void;

} // namespace cata::detail
