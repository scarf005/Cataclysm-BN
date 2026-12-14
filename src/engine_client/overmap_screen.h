#pragma once

#include "color.h"
#include "coordinates.h"
#include "engine_client/engine_client_component.h"
#include "overmap/overmap_ui.h"

#include <optional>
#include <string>

class input_context;

namespace overmap_ui {

struct grids_draw_data;

/// The affordance a client invokes to move the overmap cursor to a square.
inline constexpr auto cursor_id = "overmap:cursor";

/// What the overmap loop shows now, for `screen_of` to read.
struct screen_state {
    const tripoint_abs_omt& center;
    const tripoint_abs_omt& orig;
    bool show_explored = true;
    bool fast_scroll = false;
    const draw_data_t& data;
    grids_draw_data& grids;
    const input_context& ictxt;
};

/// The overmap screen of a client: the squares around the cursor, what is known of the cursor
/// square, the toggles and the actions of the context.
auto screen_of(const screen_state& state) -> engine_client::screen_view;

struct curses_indexes_pair {
    int foreground = 0;
    int background = 0;
};

/// The curses color indexes 0-15 that the overmap window draws `color` with.
auto curses_indexes(const nc_color& color) -> curses_indexes_pair;
/// The letter the distribution grid view draws on `omp`: for a grid that is `active`, or for one
/// that is not. None when `omp` has no such grid.
auto grid_glyph(grids_draw_data& grids, const tripoint_abs_omt& omp, bool active)
    -> std::optional<char>;
/// Sets `ter_color` and `ter_sym` to the scent mark of `pos`. Returns false when `pos` has no
/// scent.
auto get_scent_glyph(const tripoint_abs_omt& pos, nc_color& ter_color, std::string& ter_sym)
    -> bool;
/// Whether the player put a label on `pos`.
auto has_player_label(const tripoint_abs_omt& pos) -> bool;
/// The text of the map label on `pos`; none when it has no label.
auto get_map_label_text(const tripoint_abs_omt& pos) -> std::optional<std::string>;

} // namespace overmap_ui
