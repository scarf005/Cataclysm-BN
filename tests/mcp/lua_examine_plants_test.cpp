#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "game_client/client_memory.h"
#include "iexamine.h"
#include "input.h"
#include "item.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "options_helpers.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "trap.h"
#include "type_id.h"
#include "units_temperature.h"
#include "weather/weather.h"

#include <functional>
#include <string>

namespace {

auto east_of_avatar() -> tripoint_bub_ms { return get_avatar().bub_pos() + point_east; }

/// Runs `action`, pressing `keys` at its prompts and then refusing.
auto with_keys(const std::string& keys, const std::function<auto()->void>& action) -> void {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto key = reads < keys.size() ? keys[reads] : 'N';
        REQUIRE(++reads < keys.size() + 3);
        return input_event(key, input_event_t::keyboard);
    });
    action();
    game_client::memory::set_input_provider({});
}

auto examine(const std::string& keys) -> void {
    with_keys(keys, [] { get_map().examine(get_avatar(), east_of_avatar()); });
}

auto count_of(const itype_id& id) -> int {
    auto count = static_cast<int>(
        get_avatar().items_with([&](const item& it) { return it.typeId() == id; }).size());
    for (const auto& p : get_map().points_in_radius(get_avatar().bub_pos(), 2)) {
        for (const auto* const it : get_map().i_at(p)) { count += it->typeId() == id; }
    }
    return count;
}

auto plant(const std::string& seed) -> void {
    auto& here = get_map();
    here.i_clear(east_of_avatar());
    here.furn_set(east_of_avatar(), f_null);
    here.add_item(east_of_avatar(), item::spawn(itype_id(seed), calendar::turn));
    here.furn_set(east_of_avatar(), furn_id("f_test_crop"));
}

} // namespace

/// A tree gives its fruit once and only in its season. The answer to the question and the season
/// vary here, because each of them alone must leave the tree as it is.
TEST_CASE("a tree is harvested in its season", "[examine][lua]") {
    clear_all_state();
    const auto auto_features = override_option("AUTO_FEATURES", "false");
    const auto autumn = GENERATE(true, false);
    const auto agrees = GENERATE(true, false);
    CAPTURE(autumn, agrees);
    calendar::turn = calendar::turn_zero + calendar::season_length() * (autumn ? 2.5 : 0.5);
    get_map().ter_set(east_of_avatar(), ter_id("t_test_legacy_forage"));

    examine(agrees ? "Y" : "N");

    const auto harvested = autumn && agrees;
    CHECK((get_map().ter(east_of_avatar()) == ter_id("t_dirt")) == harvested);
    const auto fruits = count_of(itype_id("apple"));
    CHECK(fruits >= (harvested ? 1 : 0));
    CHECK(fruits <= (harvested ? 2 : 0));
}

/// A tile that only borrows the name of a harvest action must keep the class that the C++ function
/// gave it. Auto-foraging ignored such trees if the class came from the function pointer.
TEST_CASE("a harvest action in Lua keeps its forage class", "[examine][lua]") {
    const auto& tree = ter_id("t_test_legacy_forage").obj();
    CHECK(tree.examine == &iexamine::lua_examine);
    CHECK(iexamine::has_action(tree, "harvest_ter"));
    CHECK_FALSE(iexamine::has_action(tree, "harvest_furn"));
    CHECK(tree.forage_classes == forage_class::trees);
}

/// Two equal crops stand side by side here, and only the examined one may be harvested.
TEST_CASE("examining a grown crop harvests that crop", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    plant("test_harvest_default");
    const auto other = east_of_avatar() + point_south;
    here.add_item(other, item::spawn(itype_id("test_harvest_default"), calendar::turn));
    here.furn_set(other, furn_id("f_test_crop"));

    examine("N");
    CHECK(here.furn(east_of_avatar()) == furn_id("f_test_crop"));
    examine("Y");
    CHECK(here.furn(east_of_avatar()) == f_null);
    CHECK(here.furn(other) == furn_id("f_test_crop"));
    CHECK(count_of(itype_id("test_rock")) >= 1);
}

/// A crop whose seed is gone reports the error and clears the tile, instead of failing in Lua.
TEST_CASE("a crop without a seed is removed", "[examine][lua]") {
    clear_all_state();
    get_map().furn_set(east_of_avatar(), furn_id("f_test_crop"));
    const auto message = capture_debugmsg_during([] { examine(""); });
    CHECK(message.find("Missing seed") != std::string::npos);
    CHECK(get_map().furn(east_of_avatar()) == f_null);
}

/// The seed names the harvest. Its result depends on the traits of who harvests, also when a farm
/// activity does it, and the seed must be gone afterwards.
TEST_CASE("a Marloss crop becomes what the Mycus wants", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto from_activity = GENERATE(true, false);
    plant("test_harvest_marloss");
    you.set_mutation(trait_id("THRESH_MYCUS"));

    SECTION("a flower for a full member") {
        iexamine::harvest_plant(you, east_of_avatar(), from_activity);
        CHECK(here.furn(east_of_avatar()) == furn_id("f_flower_marloss"));
    }
    SECTION("food for a hungry dependent one") {
        you.set_mutation(trait_id("M_DEPENDENT"));
        you.set_stored_kcal(you.max_stored_kcal() / 2);
        iexamine::harvest_plant(you, east_of_avatar(), from_activity);
        CHECK(here.ter(east_of_avatar()) == ter_id("t_marloss"));
        CHECK(here.furn(east_of_avatar()) == f_null);
    }
    CHECK(count_of(itype_id("test_harvest_marloss")) == 0);
}

/// Two stacks of one seed make one menu entry, so that the first key plants it. Leaving the menu
/// plants nothing.
TEST_CASE("a field asks for the seed to plant", "[examine][lua]") {
    clear_all_state();
    calendar::turn = calendar::turn_zero + calendar::season_length() * 1.5 + 12_hours;
    // The weather keeps its temperature until the game refreshes it.
    const auto restore = restore_on_out_of_scope<units::temperature>(get_weather().temperature);
    get_weather().temperature = 18_c;
    get_weather().clear_temp_cache();
    auto& you = get_avatar();
    get_map().ter_set(east_of_avatar(), ter_id("t_test_field"));
    REQUIRE(warm_enough_to_plant(you.abs_pos()));
    you.i_add(item::spawn("test_harvest_default"));
    you.i_add(item::spawn("test_harvest_default"));

    examine("\x1b");
    CHECK_FALSE(you.activity);
    examine("1");
    REQUIRE(you.activity);
    CHECK(you.activity->id() == activity_id("ACT_PLANT_SEED"));
    REQUIRE(you.activity->str_values.size() == 1);
    CHECK(you.activity->str_values.front() == "test_harvest_default");
}

/// The menu of a ledge runs an action by its place, so a rope below must not shift the others.
TEST_CASE("a ledge is climbed down or left", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto start = tripoint_bub_ms(60, 60, 1);
    for (const auto& p : here.points_in_radius(start, 2)) {
        here.ter_set(p, ter_id("t_floor"));
        here.ter_set(p + tripoint_rel_ms::below(), ter_id("t_floor"));
    }
    you.setpos(start);
    here.ter_set(start + point_east, ter_id("t_open_air"));
    const auto examine_ledge = [&](const std::string& keys) {
        with_keys(keys, [&] { cata::run_lua_examine("ledge", you, start + point_east); });
    };

    SECTION("leaving the menu") {
        examine_ledge("\x1b");
        CHECK(you.bub_pos() == start);
    }
    SECTION("refusing a way without return") {
        examine_ledge("cN");
        CHECK(you.bub_pos() == start);
    }
    SECTION("climbing down") {
        examine_ledge("cY");
        CHECK(you.bub_pos() == start + point_east + tripoint_rel_ms::below());
    }
}

/// Two equal harmless traps lie side by side here, and only the examined one may be taken down.
TEST_CASE("examining a harmless trap takes it down", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    const auto cot = trap_str_id("tr_cot").id();
    const auto other = east_of_avatar() + point_south;
    here.trap_set(east_of_avatar(), cot);
    here.trap_set(other, cot);
    const auto examine_trap = [](const std::string& keys) {
        with_keys(keys, [] { cata::run_lua_examine("trap", get_avatar(), east_of_avatar()); });
    };

    examine_trap("N");
    CHECK(here.tr_at(east_of_avatar()).loadid == cot);
    examine_trap("Y");
    CHECK(here.tr_at(east_of_avatar()).is_null());
    CHECK(here.tr_at(other).loadid == cot);
    examine_trap("");
    CHECK(here.tr_at(other).loadid == cot);
}

/// One switch changes all lights that are in the same state, and leaves the others.
TEST_CASE("a light switch works for the whole place", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    const auto off = furn_id("f_test_light_off");
    const auto on = furn_id("f_test_light_on");
    here.furn_set(east_of_avatar(), off);
    here.furn_set(east_of_avatar() + point_east, off);

    examine("");
    CHECK(here.furn(east_of_avatar()) == on);
    CHECK(here.furn(east_of_avatar() + point_east) == on);
    examine("");
    CHECK(here.furn(east_of_avatar()) == off);
}

/// The jump key asks this for each tile. Without a check of that name no tile qualifies.
TEST_CASE("an examine check answers without acting", "[examine][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto start = you.bub_pos();
    CHECK(cata::can_run_lua_examine("jump_over_tile", you, east_of_avatar()));
    CHECK_FALSE(cata::can_run_lua_examine("jump_over_tile", you, start));
    CHECK_FALSE(cata::can_run_lua_examine("test_no_such_check", you, east_of_avatar()));
    CHECK(you.bub_pos() == start);
}
