#include "avatar.h"
#include "calendar.h"
#include "catalua.h"
#include "catch/catch.hpp"
#include "game.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "monster.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units.h"
#include "vehicle/vehicle.h"

#include <algorithm>
#include <string>
#include <vector>

namespace {

namespace ec = engine_client;
using namespace client_screen_test;

auto fresh_avatar() -> avatar& {
    clear_all_state();
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    you.set_moves(100);
    return you;
}

auto items_at(const tripoint_bub_ms& pos, const std::string& id) -> int {
    return static_cast<
        int>(std::ranges::count(get_map().i_at(pos), itype_id(id), [](const item* const it) {
        return it->typeId();
    }));
}

/// A row of elevator tiles on the level of the avatar and on the one above it.
auto put_elevator(const tripoint_bub_ms& pos, const int width = 2) -> void {
    for (const auto level : {0, 1}) {
        for (auto x = 0; x < width; ++x) {
            get_map().ter_set(pos + tripoint(x, 0, level), ter_id("test_elevator"));
        }
    }
}

/// Examines the controls beside the elevator. Presses the button whose label contains `button`, or
/// leaves the menu if it is empty. Returns the text of the last prompt.
auto ride(const std::string& button) -> std::string {
    auto& you = get_avatar();
    const auto screen = screen_guard{};
    auto text = std::string{};
    auto pressed = button.empty();
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto shown = game_client::current_interaction();
        REQUIRE(++reads < 5);
        text = shown.message;
        const auto found = std::ranges::find_if(shown.choices, [&](const auto& choice) {
            return choice.enabled && choice.label.contains(button);
        });
        if (pressed || found == shown.choices.end()) { return cancel(shown); }
        pressed = true;
        return choose(shown, found->id);
    });
    cata::run_lua_examine("elevator", you, you.bub_pos() + point_west);
    game_client::memory::set_input_provider({});
    return text;
}

} // namespace

TEST_CASE("an elevator takes creatures and items to another level", "[examine][lua][elevator]") {
    auto& you = fresh_avatar();
    const auto start = you.abs_pos();
    const auto cabin = you.bub_pos();
    put_elevator(cabin);
    get_map().add_item(cabin, item::spawn(itype_id("test_rock"), calendar::turn));
    const auto& rider = spawn_test_monster("mon_test_bash", cabin + point_east);
    const auto rider_start = rider.abs_pos();

    SECTION("a button moves everything") {
        ride(" 1F");
        CHECK(you.abs_pos() == start + tripoint_above);
        CHECK(rider.abs_pos() == rider_start + tripoint_above);
        CHECK(items_at(abs_to_bub(start), "test_rock") == 0);
        CHECK(items_at(abs_to_bub(start) + tripoint_above, "test_rock") == 1);
    }
    SECTION("leaving the menu moves nothing") {
        ride("");
        CHECK(you.abs_pos() == start);
        CHECK(rider.abs_pos() == rider_start);
        CHECK(items_at(cabin, "test_rock") == 1);
    }
}

TEST_CASE("an elevator takes a full cabin up and down again", "[examine][lua][elevator]") {
    auto& you = fresh_avatar();
    const auto start = you.abs_pos();
    const auto cabin = you.bub_pos();
    put_elevator(cabin, 3);
    get_map().add_item(cabin, item::spawn(itype_id("test_rock"), calendar::turn));
    const auto& rider = spawn_test_monster("mon_test_bash", cabin + point_east);
    const auto rider_start = rider.abs_pos();
    const auto parked = start + tripoint(2, 0, 0);
    REQUIRE(get_map().add_vehicle(vproto_id("unicycle_test"), abs_to_bub(parked), 0_degrees, 0, 0));
    const auto has_vehicle = [](const tripoint_abs_ms& pos) {
        return get_map().veh_at(abs_to_bub(pos)).has_value();
    };
    REQUIRE(has_vehicle(parked));

    const auto check_level = [&](const tripoint& up, const tripoint& other) {
        CHECK(you.abs_pos() == start + up);
        CHECK(rider.abs_pos() == rider_start + up);
        CHECK(items_at(abs_to_bub(start + up), "test_rock") == 1);
        CHECK(items_at(abs_to_bub(start + other), "test_rock") == 0);
        CHECK(has_vehicle(parked + up));
        CHECK_FALSE(has_vehicle(parked + other));
    };
    ride(" 1F");
    check_level(tripoint_above, tripoint_zero);
    ride(" 0F");
    check_level(tripoint_zero, tripoint_above);
}

TEST_CASE("a vehicle that is partly in the elevator blocks it", "[examine][lua][elevator]") {
    auto& you = fresh_avatar();
    const auto start = you.abs_pos();
    put_elevator(you.bub_pos());
    auto* const veh = get_map().add_vehicle(
        vproto_id("bicycle_test"), you.bub_pos() + point_east, 90_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    CHECK(ride(" 1F").contains("is blocking the elevator"));
    CHECK(you.abs_pos() == start);
}

TEST_CASE("a creature at the landing steps out of the elevator", "[examine][lua][elevator]") {
    auto& you = fresh_avatar();
    const auto cabin = you.bub_pos();
    put_elevator(cabin);
    // There is a floor beside the shaft to step on.
    for (const auto& pos : get_map().points_in_radius(cabin + tripoint_above, 3)) {
        if (get_map().ter(pos) != ter_id("test_elevator")) {
            get_map().ter_set(pos, ter_id("t_strong_roof"));
        }
    }
    const auto& waiting = spawn_test_monster("mon_test_bash", cabin + tripoint_above);
    const auto landing = waiting.abs_pos();

    ride(" 1F");
    CHECK(you.abs_pos() == landing);
    CHECK(waiting.abs_pos() != landing);
    CHECK(get_map().ter(waiting.bub_pos()) == ter_id("t_strong_roof"));
}

TEST_CASE("a vending machine takes the time and the money once", "[examine][lua][vending]") {
    auto& you = fresh_avatar();
    auto& card = you.i_add(item::spawn(itype_id("cash_card"), calendar::turn));
    const auto spot = you.bub_pos() + point_east;
    get_map().add_item(spot, item::spawn(itype_id("test_longshirt"), calendar::turn));
    get_map().add_item(spot, item::spawn(itype_id("test_pants_fur"), calendar::turn));
    const auto price_of = [&](const std::string& id) {
        return item::spawn(itype_id(id), calendar::turn)->price(false);
    };
    const auto shirt = price_of("test_longshirt");
    const auto pants = price_of("test_pants_fur");
    REQUIRE(shirt > 0);
    REQUIRE(pants > 0);
    const auto guard = screen_guard{};

    SECTION("a machine without items closes") {
        card.charges = shirt + pants + 1;
        auto left = std::vector<std::string>{"item:test_longshirt", "item:test_pants_fur"};
        open_stack([&] { cata::run_lua_examine("vending", you, spot); },
                   [&](const snapshot_t&, const ec::screen_view& screen) {
                       REQUIRE_FALSE(left.empty());
                       const auto next = left.back();
                       left.pop_back();
                       return invoke_event(screen, "bn:activate:vending:pick", {.row = next});
                   });
        CHECK(left.empty());
        CHECK(card.charges == 1);
        CHECK(you.get_moves() == 95);
        CHECK(get_map().i_at(spot).empty());
    }
    SECTION("an item that costs too much stays") {
        card.charges = shirt - 1;
        auto stage = 0;
        open_stack([&] { cata::run_lua_examine("vending", you, spot); },
                   [&](const snapshot_t& shown, const ec::screen_view& screen) {
                       ++stage;
                       if (stage == 1) {
                           return invoke_event(
                               screen, "bn:activate:vending:pick", {.row = "item:test_longshirt"});
                       }
                       if (stage == 2) {
                           CHECK(shown.message.contains("can't afford"));
                           return cancel(shown);
                       }
                       CHECK(screen.kind == "vending");
                       return run_action("QUIT");
                   });
        CHECK(stage == 3);
        CHECK(card.charges == shirt - 1);
        CHECK(you.get_moves() == 100);
        CHECK(items_at(spot, "test_longshirt") == 1);
    }
}
