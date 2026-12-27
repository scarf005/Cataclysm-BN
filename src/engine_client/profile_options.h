#pragma once

#include <expected>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <vector>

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

/// Keep the present values of these options in the player's profile. A server that owns the profile
/// changes only them, so that an option set for this session alone stays out of the file. Without
/// one the engine writes the whole file. Tells the player about a failure and returns false.
auto save_profile_options(const std::vector<std::string>& ids) -> bool;
/// Call it after the start has read the options. If a server owns the profile, this only adds the
/// options that the file does not have, as the server cannot do that. Without one the engine writes
/// the whole file. Either way preload.json gets the compute acceleration of the options.
auto settle_profile() -> void;
/// The server changed this option by a request of its own.
auto note_saved_option(const std::string& id, const std::string& value) -> void;

/// For tests: whether a server owns the profile. std::nullopt goes back to what it says itself.
auto assume_profile_server(std::optional<bool> owned) -> void;

} // namespace engine_client
