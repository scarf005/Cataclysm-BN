#pragma once

#include <optional>
#include <string>

namespace engine_client {

/// A game option offered even before the player opens a world.
struct autosave_option {
    bool enabled;
    bool editable;
    std::string title;
    std::string tooltip;
};

auto has_profile_server() -> bool;
auto autosave_setting() -> std::optional<autosave_option>;
/// Set the offered value at the same input boundary. Return a refusal without changing the option.
auto set_autosave(bool value) -> std::optional<std::string>;

} // namespace engine_client
