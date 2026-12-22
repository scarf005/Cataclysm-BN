#pragma once

#include "engine_client/engine_client_component.h"

#include <string>

class input_context;

/// The prompt for a direction, such as "Examine where?", which the map waits on.
namespace direction_screen {

/// A dialog over the map while `ctxt` reads a direction: `prompt` over a pad with one cell for each
/// direction `ctxt` accepts, this square and up and down included. A cell runs the registered
/// action of its direction. `ctxt` must outlive the scope.
auto scope_of(const input_context& ctxt, std::string prompt) -> engine_client::screen_scope;

} // namespace direction_screen
