#include "active_tile_data_def.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "data_vars.h"
#include "distribution_grid.h"
#include "init.h"
#include "map/map.h"
#include "map_helpers.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "recipe.h"
#include "state_helpers.h"
#include "type_id.h"

#include <string>

namespace {

const auto furn_battery = furn_str_id("f_battery");
const auto furn_multicooker = furn_str_id("f_multicooker");
const auto furn_multicooker_improved = furn_str_id("f_multicooker_improved");
// Cooks for 15 minutes, in a subcategory that the multicooker accepts.
const auto recipe_meat_cooked = recipe_id("meat_cooked");

struct cooker_setup {
    data_vars::data_set& vars;
    distribution_grid& grid;
    battery_tile& battery;
    tripoint_bub_ms pos;
};

/// The Lua module that keeps the jobs of multicookers. Scripts can load modules only while the mod
/// that holds them loads.
auto load_job_module() -> sol::table {
    auto& state = *DynamicDataLoader::get_instance().lua;
    const auto done = on_out_of_scope([&state]() { cata::clear_mod_being_loaded(state); });
    cata::set_mod_being_loaded(state, mod_id("bn"));
    return state.lua.safe_script("return require('lua/multicooker')").get<sol::table>();
}

/// Calls a function of that module.
auto call_job(const std::string& function, const tripoint_bub_ms& pos) -> sol::object {
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    lua["test_cooker"] = load_job_module();
    lua["test_cooker_pos"] = pos;
    auto result = lua.safe_script(
        "return test_cooker." + function + "({ pos = test_cooker_pos, recipe = RecipeId.new('"
        + recipe_meat_cooked.str() + "'), batch = 1 })");
    lua["test_cooker_pos"] = sol::lua_nil;
    lua["test_cooker"] = sol::lua_nil;
    return result.get<sol::object>();
}

auto start_job(const cooker_setup& setup) -> bool {
    return call_job("start_job", setup.pos).as<bool>();
}

auto end_job(const cooker_setup& setup) -> void {
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    lua["test_cooker_pos"] = setup.pos;
    lua["test_cooker"] = load_job_module();
    lua.safe_script("test_cooker.end_job(test_cooker_pos)");
    lua["test_cooker_pos"] = sol::lua_nil;
    lua["test_cooker"] = sol::lua_nil;
}

auto job_duration(const cooker_setup& setup) -> time_duration {
    return time_duration::from_seconds(
        call_job("job_cost", setup.pos).as<sol::table>().get<int>("seconds"));
}

/// Puts a multicooker and an empty battery on one electric grid.
auto set_up_cooker(const furn_str_id& cooker) -> cooker_setup {
    clear_all_state();
    move_player_out_of_the_way();
    auto& here = get_map();
    auto om = ACTIVE_OVERMAP_BUFFER.get_om_global(project_to<coords::omt>(here.get_abs_sub()));
    om.om->set_electric_grid_connections(om.local, {});

    const auto z = get_avatar().abs_pos().z();
    const auto cooker_pos = tripoint_bub_ms(13, 10, z);
    const auto battery_pos = tripoint_bub_ms(14, 10, z);
    here.furn_set(cooker_pos, cooker);
    here.furn_set(battery_pos, furn_battery);

    auto* battery = active_tiles::furn_at<battery_tile>(map_local_to_abs(here, battery_pos));
    REQUIRE(battery);
    auto* vars = here.furn_vars(cooker_pos);
    REQUIRE(vars);
    auto& grid = get_distribution_grid_tracker().grid_at(map_local_to_abs(here, cooker_pos));
    return {.vars = *vars, .grid = grid, .battery = *battery, .pos = cooker_pos};
}

} // namespace

/// Checks that a job uses grid energy. The furniture multicooker once added energy to the grid
/// instead. Starts a 15 minute recipe and compares the battery before and after. The expected cost
/// is 10 to start plus 10 for each minute, from the JSON of the furniture.
TEST_CASE("furniture_multicooker_job_uses_grid_energy", "[multicooker][grids]") {
    auto setup = set_up_cooker(furn_multicooker);
    setup.battery.mod_resource(1000);
    REQUIRE(setup.grid.get_resource() == 1000);
    REQUIRE(recipe_meat_cooked->batch_time(1, 1.0f, 0) == to_moves<int>(15_minutes));

    CHECK(start_job(setup));

    CHECK(setup.battery.get_resource() == 1000 - 160);
    CHECK(setup.grid.get_resource() == 1000 - 160);
    CHECK(setup.vars.get("ACTIVE", false));
    CHECK(setup.vars.get("COOKTIME", 0) == to_turns<int>(15_minutes));
}

/// Checks that a job does not start when the grid cannot pay for all of it. The check once ignored
/// the cost for each minute. Puts one charge less than the full cost in the battery.
TEST_CASE("furniture_multicooker_job_needs_energy_for_full_job", "[multicooker][grids]") {
    auto setup = set_up_cooker(furn_multicooker);
    setup.battery.mod_resource(159);

    CHECK_FALSE(start_job(setup));

    CHECK(setup.battery.get_resource() == 159);
    CHECK_FALSE(setup.vars.get("ACTIVE", false));
}

/// Checks that the improved multicooker is faster. Its JSON once used a variable name that the code
/// did not read. Compares the job time of the two furniture types for the same recipe.
TEST_CASE("improved_furniture_multicooker_is_faster", "[multicooker]") {
    const auto basic = job_duration(set_up_cooker(furn_multicooker));
    const auto improved = job_duration(set_up_cooker(furn_multicooker_improved));

    CHECK(basic == 15_minutes);
    CHECK(improved == basic * 0.75);
}

/// Checks that stopping a job refunds the minutes it did not cook, so the player loses only the
/// start cost. Stops a 15 minute job after 5 minutes. Expects 10 charges back for each of the 10
/// minutes left, and no refund of the 10 charges to start.
TEST_CASE("refunds_unused_minutes_when_furniture_multicooker_stops", "[multicooker][grids]") {
    auto setup = set_up_cooker(furn_multicooker);
    setup.battery.mod_resource(1000);
    REQUIRE(start_job(setup));
    REQUIRE(setup.battery.get_resource() == 1000 - 160);

    calendar::turn += 5_minutes;
    end_job(setup);

    CHECK(setup.battery.get_resource() == 1000 - 160 + 100);
    CHECK_FALSE(setup.vars.get("ACTIVE", false));
    CHECK_FALSE(setup.vars.contains("STARTTIME"));
}

/// Checks that taking out the dish refunds nothing. The player can take it out long after the job
/// is done. Ends a 15 minute job after 20 minutes and expects the battery to stay at 840.
TEST_CASE("refunds_nothing_when_finished_furniture_multicooker_job_ends", "[multicooker][grids]") {
    auto setup = set_up_cooker(furn_multicooker);
    setup.battery.mod_resource(1000);
    REQUIRE(start_job(setup));

    calendar::turn += 20_minutes;
    end_job(setup);

    CHECK(setup.battery.get_resource() == 1000 - 160);
    CHECK_FALSE(setup.vars.get("ACTIVE", false));
}

/// Checks that stopping a job from an older save refunds nothing. In older saves, the player paid
/// nothing for the minutes of a running job. Stores a 15 minute job in the variables as older saves
/// do, stops it after 5 minutes and expects the battery to stay at 1000.
TEST_CASE(
    "refunds_nothing_when_furniture_multicooker_job_from_old_save_stops", "[multicooker][grids]") {
    auto setup = set_up_cooker(furn_multicooker);
    setup.battery.mod_resource(1000);
    setup.vars.set("ACTIVE", true);
    setup.vars.set("STARTTIME", to_turn<int>(calendar::turn));
    setup.vars.set("COOKTIME", to_turns<int>(15_minutes));

    calendar::turn += 5_minutes;
    end_job(setup);

    CHECK(setup.battery.get_resource() == 1000);
    CHECK_FALSE(setup.vars.get("ACTIVE", false));
}
