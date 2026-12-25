#include "avatar.h"
#include "cached_options.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "color.h"
#include "cursesdef.h"
#include "cursesport.h"
#include "game.h"
#include "game_client/minimap_color.h"
#include "map/map.h"
#include "map_helpers.h"
#include "output.h"
#include "state_helpers.h"
#include "type_id.h"
#include "weather/weather.h"

#include <array>

namespace {

auto background(const catacurses::window& w, const point at) -> int {
    return static_cast<int>(w.get<cata_cursesport::WINDOW>()->line[at.y].chars[at.x].BG);
}

} // namespace

TEST_CASE("minimap_fills_a_cell_with_the_colour_that_bn_tiles_gives_it", "[minimap]") {
    const auto w = catacurses::newwin(1, 1, point_zero);
    const auto filled = [&](const nc_color& color) {
        werase(w);
        mvwputch(w, point_zero, game_client::minimap_fill(color), " ");
        return background(w, point_zero);
    };
    // The 16 plain colours, in the order of their ids.
    const auto plain = std::array{0, 15, 7, 8, 1, 2, 4, 6, 5, 3, 9, 10, 12, 14, 13, 11};
    for (auto id = 0; id < static_cast<int>(plain.size()); ++id) {
        CAPTURE(id);
        CHECK(filled(all_colors.get(static_cast<color_id>(id))) == plain[id]);
    }
    // Every colour of the table: highlighted, inverted and on another background.
    for (auto id = 0; id < num_colors; ++id) {
        const auto color = all_colors.get(static_cast<color_id>(id));
        const auto pair = cata_cursesport::colorpairs[color.to_color_pair_index()];
        const auto base = pair.FG != catacurses::black ? pair.FG : pair.BG;
        CAPTURE(all_colors.get_name(color));
        CHECK(filled(color) == static_cast<int>(base) + (color.is_bold() ? 8 : 0));
    }
}

TEST_CASE("minimap_draws_pavement_dark_gray", "[minimap]") {
    const auto restore_turn = restore_on_out_of_scope<time_point>(calendar::turn);
    clear_all_state();
    build_test_map(ter_id("t_pavement"));
    calendar::turn = calendar::turn_zero + 12_hours;
    get_weather().weather_id = weather_type_id("clear");
    g->reset_light_level();
    auto& here = get_map();
    get_avatar().setpos(tripoint_bub_ms(60, 60, 0));
    here.build_map_cache(0);
    here.update_visibility_cache(0);
    const auto w = catacurses::newwin(16, 44, point_zero);
    g->draw_pixel_minimap(w);
    // The avatar is in the middle, at (22, 8).
    CHECK(background(w, point(20, 8)) == 8);
}
