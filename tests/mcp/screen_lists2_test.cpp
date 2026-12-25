#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_contract.h"
#include "game.h"
#include "game_client/technique_reference.h"
#include "item.h"
#include "map/map.h"
#include "map_helpers.h"
#include "monster.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "vehicle/vehicle.h"
#include "weather/weather.h"

#include <algorithm>
#include <string>
#include <vector>

namespace {

using namespace client_screen_test;

/// Test-only member access reaches the item, monster and vehicle lists, which only the `V` action
/// of the main loop opens. Explicit instantiation permits the member pointer without changing the
/// game header.
struct nearby_lists_tag {
    friend auto nearby_lists_call(nearby_lists_tag) -> void;
};
template <auto Member> struct nearby_lists_access {
    friend auto nearby_lists_call(nearby_lists_tag) -> void { (g.get()->*Member)(); }
};
template struct nearby_lists_access<&game::list_items_monsters>;

/// The monster list registers `look` and `fire` by a flag that only `game::setup` and the look
/// screen set, and a test run need not have run either.
struct look_fire_tag {
    friend auto look_fire_of(look_fire_tag) -> bool game::*;
};
template <bool game::* Member> struct look_fire_access {
    friend auto look_fire_of(look_fire_tag) -> bool game::* { return Member; }
};
template struct look_fire_access<&game::bVMonsterLookFire>;

auto open_nearby_lists() -> void {
    g.get()->*look_fire_of(look_fire_tag{}) = true;
    nearby_lists_call(nearby_lists_tag{});
}

/// The open screen offers each action beside its rows, with its keys.
auto check_offered(const std::vector<std::string>& ids) -> void {
    const auto state = engine_client::capture_boundary(
        {.epoch = "epoch:test",
         .ready = {.phase = "waiting_for_input",
                   .accepts_interaction_commands = true,
                   .accepts_registered_actions = true}});
    REQUIRE(state.has_value());
    REQUIRE(state->stack != nullptr);
    const auto& offered = state->stack->back().affordances;
    for (const auto& id : ids) {
        CAPTURE(id);
        const auto action = std::ranges::find(offered, id, &engine_client::affordance::id);
        REQUIRE(action != offered.end());
        CHECK_FALSE(action->keys.empty());
    }
}

} // namespace

TEST_CASE(
    "the monster list lists the visible monsters and moves its cursor to a chosen one",
    "[client][interaction][mcp][screens]") {
    clear_all_state();
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    spawn_test_monster("mon_zombie", you.bub_pos() + tripoint_east);
    spawn_test_monster("mon_zombie", you.bub_pos() + tripoint_east * 3);
    // Sight needs daylight and the main loop refreshes the lighting and visibility caches before
    // it reads the `V` key; clear_all_state leaves midnight and stale caches.
    calendar::turn = calendar::turn_zero + 12_hours;
    get_weather().weather_id = weather_type_id("clear");
    g->reset_light_level();
    g->m.invalidate_map_cache(0);
    g->m.build_map_cache(0);
    g->refresh_player_visibility_cache_if_needed();
    const auto guard = screen_guard{};
    auto stage = 0;
    open_screen(open_nearby_lists, [&](const auto& snapshot) {
        switch (stage++) {
            case 0: {
                CHECK(snapshot.context == "LIST_MONSTERS");
                const auto monsters = rows_with(snapshot, "monster:");
                REQUIRE(monsters.size() == 2);
                const auto nearest = row(snapshot, monsters.front());
                CHECK(nearest->highlighted);
                CHECK_FALSE(nearest->description.empty());
                CHECK(nearest->columns.size() == 6);
                // The bar of an unhurt zombie is green, as native draws it.
                CHECK(nearest->columns[1].color == "c_green");
                CHECK_FALSE(row(snapshot, monsters.back())->highlighted);
                CHECK(rows_with(snapshot, "action:").empty());
                check_offered(
                    {"NEXT_TAB", "SAFEMODE_BLACKLIST_ADD", "SAFEMODE_BLACKLIST_REMOVE", "look",
                     "fire"});
                return choose(snapshot, monsters.back());
            }
            case 1: {
                const auto monsters = rows_with(snapshot, "monster:");
                CHECK(row(snapshot, monsters.back())->highlighted);
                CHECK_FALSE(row(snapshot, monsters.front())->highlighted);
                CHECK_FALSE(row(snapshot, monsters.back())->description.empty());
                return cancel(snapshot);
            }
            default:
                FAIL("unexpected extra screen " << snapshot.context);
        }
        return input_event{};
    });
    CHECK(stage == 2);
}

TEST_CASE(
    "the monster list tells an inattentive character nothing about health",
    "[client][interaction][mcp][screens]") {
    clear_all_state();
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    you.set_mutation(trait_id("INATTENTIVE"));
    spawn_test_monster("mon_zombie", you.bub_pos() + tripoint_east);
    calendar::turn = calendar::turn_zero + 12_hours;
    get_weather().weather_id = weather_type_id("clear");
    g->reset_light_level();
    g->m.invalidate_map_cache(0);
    g->m.build_map_cache(0);
    g->refresh_player_visibility_cache_if_needed();
    const auto guard = screen_guard{};
    auto stage = 0;
    open_screen(open_nearby_lists, [&](const auto& snapshot) {
        switch (stage++) {
            case 0: {
                CHECK(snapshot.context == "LIST_MONSTERS");
                const auto monsters = rows_with(snapshot, "monster:");
                REQUIRE(monsters.size() == 1);
                const auto& health = row(snapshot, monsters.front())->columns[1];
                CHECK(health.key == "health");
                CHECK(health.value.empty());
                CHECK(health.color.empty());
                return cancel(snapshot);
            }
            default:
                FAIL("unexpected extra screen " << snapshot.context);
        }
        return input_event{};
    });
    CHECK(stage == 1);
}

TEST_CASE(
    "the vehicle list lists the visible vehicles with their state",
    "[client][interaction][mcp][screens]") {
    clear_all_state();
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    auto* const cart = get_map().add_vehicle(
        vproto_id("shopping_cart"), you.bub_pos() + tripoint_east, 0_degrees, 0, 0);
    REQUIRE(cart != nullptr);
    const auto guard = screen_guard{};
    auto stage = 0;
    open_screen(open_nearby_lists, [&](const auto& snapshot) {
        switch (stage++) {
            case 0: {
                CHECK(snapshot.context == "LIST_VEHICLES");
                const auto vehicles = rows_with(snapshot, "vehicle:");
                REQUIRE(vehicles.size() == 1);
                const auto listed = row(snapshot, vehicles.front());
                CHECK(listed->label == cart->name);
                CHECK(listed->highlighted);
                CHECK(listed->description.find("Engine") != std::string::npos);
                CHECK(listed->columns.front().value == "1");
                CHECK(rows_with(snapshot, "action:").empty());
                check_offered({"NEXT_TAB"});
                return choose(snapshot, vehicles.front());
            }
            case 1: {
                CHECK(row(snapshot, "vehicle:0")->highlighted);
                return cancel(snapshot);
            }
            default:
                FAIL("unexpected extra screen " << snapshot.context);
        }
        return input_event{};
    });
    CHECK(stage == 2);
}

TEST_CASE(
    "the technique reference shows its text and closes on a cancel",
    "[client][interaction][mcp][screens]") {
    clear_all_state();
    clear_map();
    const auto guard = screen_guard{};
    auto stage = 0;
    open_screen(
        [] { show_technique_reference_popup("crit only: needs a critical hit"); },
        [&](const auto& snapshot) {
            switch (stage++) {
                case 0: {
                    CHECK(snapshot.context == "MARTIAL_ARTS");
                    CHECK(snapshot.title == "Technique Reference");
                    CHECK(snapshot.message == "crit only: needs a critical hit");
                    CHECK(snapshot.allow_cancel);
                    return cancel(snapshot);
                }
                default:
                    FAIL("unexpected extra screen " << snapshot.context);
            }
            return input_event{};
        });
    CHECK(stage == 1);
}
