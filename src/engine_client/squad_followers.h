#pragma once

#include "coordinates.h"
#include "engine_client/engine_client_state.h"

#include <string>
#include <vector>

class npc;

namespace engine_client {

/// The live followers that the current map can simulate.
auto squad_followers() -> std::vector<npc*>;

/// Convert an absolute map square on the active map into a protocol position.
auto squad_position(const tripoint_abs_ms& at) -> position;

/// Short action label describing a follower's active route.
auto squad_route_label(const npc& member) -> std::string;

} // namespace engine_client
