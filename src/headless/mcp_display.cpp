#include "color_loader.h"
#include "cursesdef.h"
#include "cursesport.h"
#include "engine_client/engine_client_patch.h"
#include "engine_client/engine_client_world.h"
#include "game.h"
#include "game_client/client_memory.h"
#include "game_constants.h"
#include "hsv_color.h"
#include "input.h"
#include "mcp/mcp_session.h"
#include "ncurses_def.h"
#include "options.h"
#include "output.h"
#include "replay/replay.h"

#if defined(_WIN32)
#    include "platform_win.h"
#endif

#include <algorithm>
#include <array>
#include <ranges>
#include <vector>

/// The display of the protocol engine: the curses windows land in a memory screen, and input comes
/// from the client.
namespace memory = game_client::memory;

auto protocol_engine() -> bool { return true; }

// The headless engine has no terminal to check, unlike ncurses_def.cpp.
auto check_encoding() -> void {}
auto ensure_term_size() -> void {}

auto catacurses::init_interface() -> void {
    replay::apply_terminal_size();
    const auto minimum =
        replay::is_playback_requested()
            ? point(FULL_SCREEN_WIDTH, FULL_SCREEN_HEIGHT)
            : memory::minimum_terminal;
    const auto width = std::max({FULL_SCREEN_WIDTH, minimum.x, get_option<int>("TERMINAL_X")});
    const auto height = std::max({FULL_SCREEN_HEIGHT, minimum.y, get_option<int>("TERMINAL_Y")});
    auto palette = std::array<RGBColor, color_loader<RGBColor>::COLOR_NAMES_COUNT>{};
    color_loader<RGBColor>().load(palette);
    memory::initialize(width, height);
    engine_client::process_session().set_world_capture(&engine_client::world::capture_world);
    engine_client::process_session().set_world_publisher(
        std::make_shared<engine_client::patch_publisher>(
            &engine_client::world::capture_world, &engine_client::world::capture_patch));
}

auto catacurses::endwin() -> void {
    bn::mcp::finish_session();
    memory::shutdown();
}

auto cata_cursesport::curses_drawwindow(const catacurses::window& win) -> void {
    memory::draw_window(win);
}
auto cata_cursesport::handle_additional_window_clear(WINDOW* /*win*/) -> void {}

auto clear_window_area(const catacurses::window& win) -> void { memory::clear_window(win); }
auto refresh_display() -> void { memory::present(); }
auto projected_window_width() -> int { return memory::screen_size().x; }
auto projected_window_height() -> int { return memory::screen_size().y; }
auto get_scaling_factor() -> int { return 1; }
auto handle_resize(const int /*w*/, const int /*h*/) -> bool { return false; }
auto resize_term(const int cell_w, const int cell_h) -> void { memory::resize(cell_w, cell_h); }

auto input_manager::read_input_event() -> input_event {
    // Playback waits by polling native clients. A protocol read would consume the next command.
    if (replay::is_playing()) {
        memory::draw_owed();
        return {};
    }
    memory::set_timeout(get_timeout());
    return memory::read_input();
}

auto input_manager::pump_events() -> void { previously_pressed_key = 0; }

auto input_manager::set_timeout(const int timeout) -> void {
    input_timeout = timeout;
    memory::set_timeout(timeout);
}

template <>
auto color_loader<RGBColor>::from_rgb(const int r, const int g, const int b) -> RGBColor {
    return RGBColor{static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b), 255};
}

#if !defined(_WIN32)
auto ncurses::color_to_RGB(const nc_color& color) -> RGBColor {
    static const auto palette = []() {
        auto colors = std::array<RGBColor, color_loader<RGBColor>::COLOR_NAMES_COUNT>{};
        color_loader<RGBColor>{}.load(colors);
        return colors;
    }();
    const auto pair_index = std::clamp(
        color.to_color_pair_index(), 0, static_cast<int>(cata_cursesport::colorpairs.size()) - 1);
    const auto& pair = cata_cursesport::colorpairs[pair_index];
    auto index = static_cast<int>(pair.FG != catacurses::black ? pair.FG : pair.BG);
    if (color.is_bold()) { index += palette.size() / 2; }
    return palette[std::clamp(index, 0, static_cast<int>(palette.size()) - 1)];
}

auto ncurses::color_pair(const nc_color& color) -> pairs {
    const auto& pair = cata_cursesport::colorpairs[color.to_color_pair_index()];
    return {.FG = pair.FG, .BG = pair.BG};
}
#endif

#if defined(_WIN32)
auto getWindowHandle() -> HWND { return nullptr; }
#endif
