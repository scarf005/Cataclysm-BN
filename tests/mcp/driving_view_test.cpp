#include "../src/map/map.h"
#include "avatar.h"
#include "cached_options.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "cursesdef.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_state.h"
#include "engine_client/game_session.h"
#include "engine_client/engine_client_world.h"
#include "game.h"
#include "game_client/client_memory.h"
#include "game_client/shown_map.h"
#include "game_ui.h"
#include "input.h"
#include "map_helpers.h"
#include "options_helpers.h"
#include "replay/replay.h"
#include "replay_scope.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units.h"
#include "vehicle/vehicle.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <vector>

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

/// The map reads one input, for which the client does `act`.
auto read_map(const std::function<auto()->void>& act) -> void {
    auto ctxt = input_context("DEFAULTMODE");
    ctxt.register_action("inventory");
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        REQUIRE(engine_client::map_reads_input());
        act();
        return input_event(0, input_event_t::timeout);
    });
    ctxt.handle_input(0);
}

/// Looks from the middle of the view, one square to the right, and confirms. The client does `act`
/// while the look cursor is open.
auto look(const std::function<auto()->void>& act) -> std::optional<tripoint_bub_ms> {
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        if (reads++ == 0) {
            act();
            return client_screen_test::run_action("RIGHT");
        }
        return client_screen_test::run_action("CONFIRM");
    });
    auto center = get_avatar().bub_pos() + get_avatar().view_offset;
    return g->look_around(false, center, center, false, false, false).position;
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
        read_map([&] { game_ui::resize_terrain_window(zoomed); });
        CHECK(squares_to_edge(zoomed) == 2);
        CHECK(get_avatar().view_offset.xy().raw() == g->driving_view_offset);
    }
    SECTION("look keeps the view, and the map moves it back when it reads input again") {
        const auto before = g->driving_view_offset;
        look([&] { game_ui::resize_terrain_window(zoomed); });
        CHECK(g->driving_view_offset == before);
        CHECK(get_avatar().view_offset.xy().raw() == before);
        // What the client is shown with this read, before any turn.
        read_map([&] { CHECK(squares_to_edge(zoomed) == 2); });
        CHECK(get_avatar().view_offset.xy().raw() == g->driving_view_offset);
    }
    SECTION("zooming in and out again within look leaves the view where it was") {
        const auto before = g->driving_view_offset;
        look([&] {
            game_ui::resize_terrain_window(zoomed);
            game_ui::resize_terrain_window({49, 33});
        });
        read_map([&] { CHECK(g->driving_view_offset == before); });
    }
    SECTION("zooming out again gives the room back") {
        read_map([&] { game_ui::resize_terrain_window(zoomed); });
        read_map([&] { game_ui::resize_terrain_window({49, 33}); });
        on_road.drive(fast);
        CHECK(g->driving_view_offset.x > 15);
    }
}

TEST_CASE("a_smaller_map_keeps_the_shift_that_the_player_made", "[driving_view]") {
    const auto on_road = driver(0_degrees);
    game_ui::resize_terrain_window({49, 33});
    on_road.drive(fast);
    const auto shift = point(5, -3);
    get_avatar().view_offset += tripoint_rel_ms(shift.x, shift.y, 0);
    read_map([] { game_ui::resize_terrain_window({15, 19}); });
    CHECK(squares_to_edge({15, 19}) == 2);
    CHECK(get_avatar().view_offset.xy().raw() == shift + g->driving_view_offset);
}

TEST_CASE("a_smaller_map_moves_the_view_during_the_key_poll_of_an_activity", "[driving_view]") {
    const auto on_road = driver(0_degrees);
    game_ui::resize_terrain_window({49, 33});
    on_road.drive(fast);
    // The context and the timeout with which an activity polls for keys.
    auto ctxt = get_default_mode_input_context();
    game_client::memory::set_input_provider([](const int /*timeout*/) {
        game_ui::resize_terrain_window({15, 19});
        CHECK(squares_to_edge({15, 19}) == 2);
        return input_event(0, input_event_t::timeout);
    });
    ctxt.handle_input(0);
    CHECK(squares_to_edge({15, 19}) == 2);
}

TEST_CASE("published_view_follows_the_driver_after_look_closes", "[driving_view]") {
    const auto on_road = driver(0_degrees);
    game_ui::resize_terrain_window({49, 33});
    on_road.drive(fast);
    look([] { game_ui::resize_terrain_window({15, 19}); });
    // A world is captured only while a game runs.
    const auto running = game_session::running();
    game_session::set_running(true);
    const auto stop = on_out_of_scope([&] { game_session::set_running(running); });
    read_map([] {
        const auto state = engine_client::world::capture_world();
        REQUIRE(state.view);
        REQUIRE(state.avatar);
        // The client shows the middle of this view.
        const auto middle = point(
            state.view->min.x + engine_window.x / 2, state.view->min.y + engine_window.y / 2);
        const auto ahead = middle - point(state.avatar->at.x, state.avatar->at.y);
        CHECK(ahead == g->driving_view_offset);
        CHECK(squares_to_edge({15, 19}) == 2);
    });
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
    game_client::shown_map::declare(point(301, 301));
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

TEST_CASE("driver_stays_on_a_map_of_even_or_hardly_any_squares", "[driving_view]") {
    const auto facing = GENERATE(0_degrees, 90_degrees, 180_degrees, 270_degrees);
    // Even sizes have no middle square. The last ones leave the view one square to move, and two.
    const auto shown = GENERATE(
        point(16, 20), point(30, 24), point(7, 7), point(8, 8), point(9, 9), point(10, 10));
    // Backwards the view moves behind the vehicle.
    // Without the type, Catch keeps a reference to a named first value and gives zero.
    const auto speed = GENERATE(as<int>{}, fast, -fast);
    CAPTURE(units::to_degrees(facing), shown, speed);
    const auto on_road = driver(facing);
    game_ui::resize_terrain_window(shown);
    on_road.drive(speed);
    CHECK(g->driving_view_offset != point_zero);
    CHECK(squares_to_edge(shown) >= 2);
    CHECK(squares_to_edge(shown) <= 3);
}

TEST_CASE("new_client_without_a_size_gets_the_whole_window", "[driving_view]") {
    const auto on_road = driver(90_degrees);
    game_ui::resize_terrain_window({15, 19});
    on_road.drive(fast);
    REQUIRE(g->driving_view_offset.y == 7);
    replay::declare_squares(std::nullopt);
    CHECK_FALSE(game_client::shown_map::declared());
    on_road.drive(fast);
    CHECK(g->driving_view_offset.y == 22);
}

/// Look starts in the middle of the view, so the same keys choose another square when the view of
/// the playback is not where that of the recording was.
TEST_CASE("replays_a_drive_with_another_client_map_and_a_look", "[driving_view][replay]") {
    const auto scope = replay_scope{};
    const auto dir = scope.root / "replay";
    // Gives where the view was, and which square look chose, from the player.
    const auto play = [] {
        const auto on_road = driver(90_degrees);
        auto seen = std::vector<point>{};
        const auto note = [&] { seen.push_back(get_avatar().view_offset.xy().raw()); };
        const auto look_at = [&](const std::function<auto()->void>& act) {
            const auto chosen = look(act);
            REQUIRE(chosen);
            seen.push_back((*chosen - get_avatar().bub_pos()).xy().raw());
        };
        replay::start();
        on_road.drive(fast);
        note();
        read_map([] { game_ui::resize_terrain_window({29, 23}); });
        note();
        look_at([] { game_ui::resize_terrain_window({15, 19}); });
        note();
        read_map([] {});
        note();
        // Between two inputs, as during an activity.
        game_ui::resize_terrain_window({49, 33});
        on_road.drive(fast);
        note();
        read_map([] {});
        on_road.drive(fast);
        look_at([] {});
        replay::declare_squares(std::nullopt);
        read_map([] {});
        on_road.drive(fast);
        note();
        CHECK(replay::active());
        replay::stop();
        return seen;
    };
    REQUIRE(replay::record_to(dir, "w"));
    const auto recorded = play();
    CHECK(recorded
          == std::vector<point>{{0, 22}, {0, 9}, {1, 9}, {0, 9}, {0, 7}, {0, 7}, {1, 14}, {0, 22}});

    REQUIRE(replay::play_from(dir));
    CHECK(play() == recorded);
}
