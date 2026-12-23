#pragma once
#ifndef CATA_SRC_ENGINE_CLIENT_PANELS_H
#    define CATA_SRC_ENGINE_CLIENT_PANELS_H

#    include "engine_client/engine_client_component.h"
#    include "engine_client/engine_client_contract.h"
#    include "engine_client/engine_client_wire.h"

#    include <expected>
#    include <optional>
#    include <string>
#    include <string_view>

class Character;

namespace engine_client {

/// A screen read without opening it, so that a client keeps it in a window of its own while the
/// game goes on.
struct panel_request {
    std::string epoch = {};
    /// Character, morale, scores or diary.
    std::string panel = {};
    /// The row the window's focus is on; empty for the row the screen opens on.
    std::string row = {};
    std::string screen_id = {};
    std::string action = {};
    std::optional<std::string> text = std::nullopt;
    bool done = false;
    bool activates = false;
};
auto decode_panel_request(std::string_view input) -> std::expected<panel_request, decode_error>;
/// Read a panel at the current turn without opening an engine screen.
auto panel_view(const panel_request& request) -> std::expected<screen_view, error>;
auto panel_wire(const panel_request& request) -> std::expected<std::string, error>;
auto show_panel(const std::string& panel) -> void;
auto diary_panel(const panel_request& request) -> std::expected<std::string, error>;
auto score_panel(const std::string& tab) -> std::expected<screen_view, error>;
auto serialize_screen_view(const screen_view& view) -> std::string;

} // namespace engine_client

namespace character_display {
/// The character sheet as it opens on `you`, with the tab of `row` in front and `row` focused when
/// it has it.
auto passive_sheet(const Character& you, const std::string& row) -> engine_client::screen_view;
} // namespace character_display

#endif // CATA_SRC_ENGINE_CLIENT_PANELS_H
