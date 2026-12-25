#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "game.h"
#include "map/map.h"
#include "map_helpers.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "type_id.h"
#include "weather/weather.h"
#include "world.h"

namespace {

using client_screen_test::screen_guard;
using client_screen_test::screen_view;
using client_screen_test::snapshot_t;

/// The row a client sends to answer a question with "yes".
constexpr auto yes_row = "option:0";

} // namespace

/// Loading shows the weather at once. A question about it must wait for the first turn, as before.
TEST_CASE("a load asks nothing about dangerous weather until a turn", "[save][load][weather]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([]() {
        get_weather().weather_override = weather_type_id::NULL_ID();
        clear_all_state();
    });
    const auto map_size = keep_map_size();
    const auto wait = activity_id("ACT_WAIT");
    get_avatar().assign_activity(wait, to_moves<int>(10_minutes), 0);
    REQUIRE(g->save(false));
    get_weather().weather_id = weather_type_id::NULL_ID();
    get_weather().weather_override = weather_type_id("test_weather_dangerous");

    auto questions = 0;
    const auto screen = screen_guard{};
    client_screen_test::open_stack(
        [&] {
            REQUIRE(g->load(save_t::from_save_id(get_avatar().get_save_id())));
            CHECK(get_map().is_outside(get_avatar().bub_pos()));
            CHECK(get_weather().weather_id == weather_type_id("test_weather_dangerous"));
            CHECK(get_avatar().activity->id() == wait);
            CHECK(questions == 0);

            // What a turn does.
            get_weather().update_weather();
        },
        [&](const snapshot_t& snapshot, const screen_view&) {
            ++questions;
            return client_screen_test::choose(snapshot, yes_row);
        });

    CHECK(questions == 1);
    CHECK_FALSE(get_avatar().has_activity(wait));
}
