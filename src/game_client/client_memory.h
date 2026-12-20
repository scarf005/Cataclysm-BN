#pragma once

#include "game_client/client_snapshot.h"
#include "input.h"

#include <functional>
#include <vector>

namespace catacurses {
class window;
}

namespace game_client::memory {

/// A callback invoked when the game needs the next logical input event.
using input_provider = std::function<auto(int timeout_ms)->input_event>;

/// The smallest terminal the drawn screens lay out well in: the main menu needs 190x50 for its logo
/// and its submenu not to overlap; a native 1080p window has 240x67.
inline constexpr auto minimum_terminal = point(190, 50);

/// Initializes the shared cell compositor and curses-compatible virtual screens.
auto initialize(int width, int height) -> void;
auto shutdown() -> void;

/// Installs an input source for a client which owns a composed terminal screen.
auto set_input_provider(input_provider provider) -> void;

/// Installs the callback invoked after the composed screen is flushed.
auto set_present_callback(std::function<auto(const screen_snapshot&)->void> callback) -> void;

/// Leaves a drawing the next input boundary does not show to a client, the text of the map, until
/// that boundary has been sent: the client need not wait for it. `draw` runs once, at the first
/// `draw_owed`, `snapshot` or end of an input wait. The game must not change before that, and
/// `cells_below` does not hold the drawing until then. Without an input source it runs at once.
auto owe_drawing(std::function<auto()->void> draw) -> void;
/// Draws what is owed; the cursor stays where it is.
auto draw_owed() -> void;

/// Returns the most recent complete composed screen.
auto snapshot() -> screen_snapshot;

/// The cells of the most recent screen as the game itself drew it, row-major: a cell a window above
/// the game drew over keeps what the game last drew there, also after the window closed. The
/// reference holds until the next draw or resize.
auto cells_below() -> const std::vector<screen_cell>&;

/// Returns the current logical terminal size in cells.
auto screen_size() -> point;

/// Changes the logical terminal size, preserving as much existing content as possible.
auto resize(int width, int height) -> void;
auto draw_window(const catacurses::window& window) -> void;
auto clear_window(const catacurses::window& window) -> void;
auto set_cursor(int visibility) -> void;
auto set_timeout(int timeout) -> void;
auto present() -> void;
auto read_input() -> input_event;

} // namespace game_client::memory
