#pragma once

#include <expected>
#include <nlohmann/json_fwd.hpp>
#include <string>

namespace engine_client {

/// Settings shared by the player's worlds. An open prompt leaves the list read-only.
struct profile_view {
    std::string epoch;
    bool writable = false;
    bool title_screen = false;
    /// The change comes from a mode key. It can set an option whose parent option is off, and it
    /// needs no rebuild of the world.
    bool mode_key = false;
};

auto profile_options(const profile_view& view) -> nlohmann::json;
/// Commit the change through exp-server, then apply it to the running game.
auto set_profile_option(const profile_view& view, const nlohmann::json& change)
    -> std::expected<std::string, std::string>;

} // namespace engine_client
