#pragma once

#include "engine_client/engine_client_component.h"

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

/// A screen that lists entries beside the facts of the one under the cursor.
namespace detail_list {

struct details {
    std::string title = {};
    /// Shown after the title, such as a price.
    std::string subtitle = {};
    std::string text = {};
};

struct view {
    std::string title = {};
    std::vector<engine_client::panel_stat> stats = {};
    /// A row prints its mark before its label.
    std::vector<engine_client::row> rows = {};
};

struct options {
    /// Names the screen and its components for a client: `KIND:items`, `KIND:pick`, `KIND:info` and
    /// `KIND:text`.
    std::string kind;
    /// `screen` or `dialog`.
    std::string role = "dialog";
    /// The category of the key bindings.
    std::string keys;
    /// Reads the entries, at the start and after each pick.
    std::function<auto()->view> read;
    /// The facts of an entry, with the text folded to at most `width` characters.
    std::function<auto(std::size_t index, int width)->details> describe;
    /// Picks an entry. Returns whether the screen closes.
    std::function<auto(std::size_t index)->bool> pick;
};

/// Runs the screen until a pick closes it, the player leaves, or no entry is left.
auto show(const options& opts) -> void;

} // namespace detail_list
