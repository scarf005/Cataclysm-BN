#include "../src/map/map.h"
#include "avatar.h"
#include "cached_options.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "cursesdef.h"
#include "engine_client/engine_client_contract.h"
#include "game.h"
#include "game_client/client_memory.h"
#include "game_client/shown_map.h"
#include "game_ui.h"
#include "input.h"
#include "map_helpers.h"
#include "options_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units.h"
#include "vehicle/vehicle.h"

#include <algorithm>
#include <string>

namespace {

/// The terrain window of the headless engine: a terminal of 190x50 without the sidebar.
constexpr auto engine_window = point(146, 50);

/// A player on a motorcycle at noon, on pavement without end, who sees farther than the window.
struct driver {
    const client_screen_test::screen_guard screen{190, 50};
    const override_option shift_view{"DRIVING_VIEW_OFFSET", "true"};
    const restore_on_out_of_scope<catacurses::window> terrain{g->w_terrain};
    const restore_on_out_of_scope<time_point> turn{calendar::turn};
    vehicle* bike = nullptr;

    explicit driver(const units::angle facing) {
        clear();
        build_test_map(ter_id("t_pavement"));
        g->w_terrain = catacurses::newwin(engine_window.y, engine_window.x, point_zero);
        const auto at = tripoint_bub_ms(60, 60, 0);
        auto& you = get_avatar();
        you.setpos(at);
        set_time(calendar::turn_zero + 12_hours);
        bike = get_map().add_vehicle(vproto_id("motorcycle_test"), at, facing, 100, 0);
        REQUIRE(bike != nullptr);
        get_map().board_vehicle(at, &you);
        you.controlling_vehicle = true;
        REQUIRE(bike->player_in_control(you));
    }
    ~driver() {
        g->set_driving_view_offset(point_zero);
        clear();
    }
    /// The screen guard lets screens open, which clearing the state must not do.
    static auto clear() -> void {
        const auto mode = restore_on_out_of_scope(test_mode);
        test_mode = true;
        clear_all_state();
    }

    /// Drives at `tiles` a turn until the view has come to rest.
    auto drive(const int tiles) const -> void {
        bike->velocity = static_cast<int>(tiles * vehicles::cmps_per_tile);
        bike->cruise_velocity = bike->velocity;
        for (auto step = 0; step < 100; ++step) { g->calc_driving_offset(bike); }
    }
};

/// The least number of squares between the player and an edge of a map of `shown` squares, whose
/// middle is the middle of the engine's view. Below zero the player is not on it.
auto squares_to_edge(const point shown) -> int {
    const auto player = shown / 2 - g->driving_view_offset;
    return std::min({player.x, player.y, shown.x - 1 - player.x, shown.y - 1 - player.y});
}

/// The client changes the size of its map while the game reads a key under `category`.
auto declare_while_reading(const point squares, const std::string& category) -> void {
    auto ctxt = input_context(category);
    ctxt.register_action("inventory");
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        CHECK(engine_client::map_reads_input() == (category == "DEFAULTMODE"));
        game_ui::resize_terrain_window(squares);
        return input_event(0, input_event_t::timeout);
    });
    ctxt.handle_input(0);
}

constexpr auto fast = 30;

} // namespace

TEST_CASE("fast_driver_stays_on_the_map_that_the_client_shows", "[driving_view]") {
    const auto facing = GENERATE(0_degrees, 90_degrees, 45_degrees, 180_degrees, 270_degrees);
    // What the client shows in a window of 800x600, 1280x720 and 1920x1080.
    const auto shown = GENERATE(point(15, 19), point(29, 23), point(49, 33));
    CAPTURE(units::to_degrees(facing), shown);
    const auto on_road = driver(facing);
    game_ui::resize_terrain_window(shown);
    on_road.drive(fast);
    // The view still moves ahead, and as far as it may.
    CHECK(g->driving_view_offset != point_zero);
    CHECK(squares_to_edge(shown) >= 2);
    CHECK(squares_to_edge(shown) <= 3);
}

TEST_CASE("driver_stays_on_the_map_when_the_client_zooms_in", "[driving_view]") {
    const auto on_road = driver(0_degrees);
    game_ui::resize_terrain_window({49, 33});
    on_road.drive(fast);
    REQUIRE(g->driving_view_offset.x > 15);
    const auto zoomed = point(15, 19);

    SECTION("the view moves back at once while the map reads input") {
        declare_while_reading(zoomed, "DEFAULTMODE");
        CHECK(squares_to_edge(zoomed) == 2);
        CHECK(get_avatar().view_offset.xy().raw() == g->driving_view_offset);
    }
    SECTION("a menu keeps the view, and the next step of the vehicle moves it back") {
        const auto before = g->driving_view_offset;
        declare_while_reading(zoomed, "LOOK");
        CHECK(g->driving_view_offset == before);
        g->calc_driving_offset(on_road.bike);
        CHECK(squares_to_edge(zoomed) == 2);
    }
    SECTION("zooming out again gives the room back") {
        declare_while_reading(zoomed, "DEFAULTMODE");
        declare_while_reading({49, 33}, "DEFAULTMODE");
        on_road.drive(fast);
        CHECK(g->driving_view_offset.x > 15);
    }
}

TEST_CASE(
    "view_ahead_of_a_driver_fits_the_window_before_a_client_says_its_size", "[driving_view]") {
    const auto on_road = driver(90_degrees);
    REQUIRE_FALSE(game_client::shown_map::declared());
    on_road.drive(fast);
    CHECK(squares_to_edge(engine_window) >= 2);
    CHECK(squares_to_edge(engine_window) <= 3);
}

TEST_CASE("client_map_larger_than_the_window_counts_as_the_window", "[driving_view]") {
    const auto on_road = driver(90_degrees);
    game_client::shown_map::declare({301, 301});
    on_road.drive(fast);
    CHECK(squares_to_edge(engine_window) >= 2);
    CHECK(squares_to_edge(engine_window) <= 3);
}

TEST_CASE("map_of_a_few_squares_keeps_the_driver_in_the_middle", "[driving_view]") {
    const auto on_road = driver(0_degrees);
    game_ui::resize_terrain_window({1, 3});
    on_road.drive(fast);
    CHECK(g->driving_view_offset == point_zero);
}
