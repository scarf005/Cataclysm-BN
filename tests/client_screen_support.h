#pragma once

#include "catch/catch.hpp"
#include "cursesdef.h"
#include "cursesport.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_contract.h"
#include "game_client/client_command.h"
#include "game_client/client_input.h"
#include "game_client/client_interaction.h"
#include "game_client/client_memory.h"
#include "game_client/client_memory_scope.h"
#include "game_constants.h"
#include "input.h"
#include "output.h"

#include <algorithm>
#include <functional>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

/// Drives a native screen through the client protocol: its input reads are answered with semantic
/// commands.
namespace client_screen_test {

using engine_client::invoke_args;
using engine_client::screen_view;

struct screen_guard {
    const game_client::memory::scoped_state memory;
    bool old_test_mode = test_mode;
    int old_termx = TERMX;
    int old_termy = TERMY;
    int old_full_screen_width = FULL_SCREEN_WIDTH;
    int old_full_screen_height = FULL_SCREEN_HEIGHT;

    screen_guard() {
        test_mode = false;
        TERMX = 100;
        TERMY = 40;
        FULL_SCREEN_WIDTH = 80;
        FULL_SCREEN_HEIGHT = 24;
        game_client::memory::resize(TERMX, TERMY);
        catacurses::stdscr = catacurses::newwin(TERMY, TERMX, point_zero);
        catacurses::newscr = catacurses::newwin(TERMY, TERMX, point_zero);
    }

    ~screen_guard() {
        TERMX = old_termx;
        TERMY = old_termy;
        FULL_SCREEN_WIDTH = old_full_screen_width;
        FULL_SCREEN_HEIGHT = old_full_screen_height;
        test_mode = old_test_mode;
    }
};

using snapshot_t = game_client::interaction_snapshot;

auto event_of(game_client::input_command input) -> input_event;

/// What a client does to the shown interaction: the operation, its target and its value.
struct operation_options {
    game_client::interaction_operation operation;
    std::string target;
    std::string value;
};

auto operate(const snapshot_t& snapshot, operation_options options) -> input_event;
auto choose(const snapshot_t& snapshot, const std::string& id) -> input_event;
auto cancel(const snapshot_t& snapshot) -> input_event;
auto row(const snapshot_t& snapshot, const std::string& id)
    -> std::vector<game_client::interaction_choice>::const_iterator;

/// The affordance that presses `key` on a uilist whose callback tests it.
auto key_id(int key) -> std::string;
auto has_key(const snapshot_t& snapshot, int key) -> bool;

/// The invoke of the affordance that presses `key`, as a client sends it.
auto press(int key) -> input_event;
auto rows_with(const snapshot_t& snapshot, const std::string& prefix) -> std::vector<std::string>;

/// The most input reads a screen script may be asked for; a screen that asks for more is stuck.
constexpr auto max_screen_reads = 1000;

/// Answers each input read of the screen `open` shows with `script`. A screen that keeps reading
/// input without ending (a script answering with no input at all) fails instead of spinning.
auto open_screen(
    const std::function<auto()->void>& open,
    const std::function<auto(const snapshot_t&)->input_event>& script) -> void;

/// The boundary a client reads now. With `game_ready` its stack starts at the map.
auto captured(bool game_ready = false) -> engine_client::boundary_state;

/// The screen on top of the 0.2 stack now, with the 0.1 snapshot of the same read.
auto top_screen_now() -> engine_client::screen_view;

/// Like `open_screen`, for a screen that publishes components: `script` gets the screen on top of
/// the stack, and the 0.1 snapshot, which a screen of components has none of.
auto open_stack(
    const std::function<auto()->void>& open,
    const std::function<auto(const snapshot_t&, const engine_client::screen_view&)->input_event>&
        script) -> void;

/// The screen on top as the wire carries it, less the serial that is new on every open.
auto top_json() -> nlohmann::json;

/// `value` with every string member emptied, as a client sees the shape of a screen without its
/// words.
auto without_words(nlohmann::json value) -> nlohmann::json;

/// The same screen at the sizes of a small and a large terminal: equal when it reads its model
/// only.
auto at_both_sizes() -> std::pair<nlohmann::json, nlohmann::json>;

/// The input a client sends to run `affordance` of `top` with `args`, validated as the lifecycle
/// does.
auto invoke_event(const screen_view& top, const std::string& affordance, invoke_args args = {})
    -> input_event;

/// The named action of the context the screen reads, as a client runs it.
auto run_action(const std::string& id) -> input_event;

} // namespace client_screen_test
