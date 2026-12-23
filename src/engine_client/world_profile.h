#pragma once

#include <nlohmann/json_fwd.hpp>

namespace engine_client {

/// The options BN offers on the world defaults page, with their current defaults.
auto world_options() -> nlohmann::json;

/// Register the current profile before exp-server sends the greeting to the client.
auto define_worlds() -> void;

} // namespace engine_client
