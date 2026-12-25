#pragma once

#include "engine_client/look.h"

class vehicle;

namespace engine_client::world {

/// The part shown at the mount of part `index` of `veh`, as the map shows it but turned as the
/// vehicle screen turns the vehicle: its front up, whichever way it faces on the map.
auto front_up_part_look(const vehicle& veh, int index) -> look;

} // namespace engine_client::world
