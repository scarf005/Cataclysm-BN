#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "cursesdef.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_state.h"
#include "engine_client/engine_client_world.h"
#include "engine_client/game_session.h"
#include "engine_client/tile_description.h"
#include "game.h"
#include "init.h"
#include "map/map.h"
#include "map_helpers.h"
#include "monster.h"
#include "state_helpers.h"

#include <algorithm>
#include <string>

/// A Lua attitude function may change the game, so a client that describes the square under the
/// mouse must not run it again. The test counts its runs: the capture of what the avatar sees may
/// run it, a description may not and still tells what it said then.
TEST_CASE(
    "describing a monster takes the Lua attitude of the last capture",
    "[client][mcp][engine_client_contract][tile_action][lua]") {
    namespace ec = engine_client;
    clear_all_state();
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    auto attitudes = lua.globals()["game"]["monster_attitude_functions"].get<sol::table>();
    REQUIRE(attitudes.valid());
    const auto restore_terrain = restore_on_out_of_scope<catacurses::window>(g->w_terrain);
    const auto restore_view = restore_on_out_of_scope<tripoint_bub_ms>(g->ter_view_p);
    const auto running = game_session::running();
    const auto cleanup = on_out_of_scope([&] {
        attitudes["test_recursive_attitude"] = sol::lua_nil;
        lua.globals()["test_runs"] = sol::lua_nil;
        game_session::set_running(running);
        clear_all_state();
    });
    const auto script = lua.safe_script(
        R"(
        test_runs = 0
        game.monster_attitude_functions["test_recursive_attitude"] = function(mon, target)
            test_runs = test_runs + 1
            return MonsterAttitude.MATT_ATTACK
        end
    )",
        sol::script_pass_on_error);
    REQUIRE(script.valid());
    const auto runs = [&] { return lua.globals()["test_runs"].get<int>(); };

    build_test_map(ter_id("t_floor"));
    set_time(calendar::turn_zero + 12_hours);
    auto& here = get_map();
    auto& you = get_avatar();
    const auto start = tripoint_bub_ms(60, 60, 0);
    you.setpos(map_local_to_abs(here, start));
    g->w_terrain = catacurses::newwin(21, 21, point_zero);
    g->ter_view_p = start;
    const auto square = start + GENERATE(tripoint(1, 0, 0), tripoint(4, 0, 0));
    auto& beast = spawn_test_monster("mon_test_lua_attitude_recursion", square);
    beast.friendly = 0;
    beast.anger = 0;
    here.build_map_cache(0, true);
    here.update_visibility_cache(0);
    REQUIRE(you.sees(beast));
    game_session::set_running(true);
    const auto world = ec::world::capture_world();
    const auto entity = world.entities.find(ec::world::entity_id(beast));
    REQUIRE(entity != world.entities.end());
    REQUIRE(entity->second.attitude == "hostile");
    const auto captured = runs();
    REQUIRE(captured > 0);

    const auto epoch = std::string{"epoch:test"};
    const auto text = ec::describe_tile(
        {.epoch = epoch,
         .boundary_id = ec::live_boundary_of(epoch),
         .target = ec::world::position_at(square)},
        epoch);
    REQUIRE(text);
    CHECK(runs() == captured);
    CHECK(text->click_chooses);
    const auto shown = std::ranges::find(text->parts, "attitude", &ec::tile_part::kind);
    REQUIRE(shown != text->parts.end());
    CHECK(shown->text
          == ec::to_part({.text = beast.get_attitude().first, .color = beast.get_attitude().second})
                 .text);
}
