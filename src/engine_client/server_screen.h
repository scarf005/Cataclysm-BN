#pragma once

#include <expected>
#include <nlohmann/json.hpp>
#include <string>

/// Screens whose contents and rules are in exp-server.
///
/// The engine publishes what the server describes as a screen of its own, so key bindings, clients
/// and recordings treat it like any other, and tells the server what the player runs on it.
namespace server_screen {

/// Ask for `<family>.start/1` with `input`, then for `<family>.act/1` with each act of the player,
/// until the server answers with a result. Returns the result, or why there is none.
auto run(const std::string& family, const nlohmann::json& input)
    -> std::expected<nlohmann::json, std::string>;

} // namespace server_screen
