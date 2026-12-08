#include "catch/catch.hpp"

#include "avatar.h"
#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "npc.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "utils/path_info.h"
#include "utils/string_formatter.h"

#include <string>

TEST_CASE("survivor_radio_nearby_tracked_npc_departs_on_unload", "[pr_review_sr_departure]") {
    clear_all_state();
    auto state = cata::make_wrapped_state();
    cata::init_global_state_tables(*state, {mod_id("survivor_radio")});
    sol::state& lua = state->lua;
    lua["game"]["current_mod"] = "survivor_radio";
    lua["package"]["path"] = string_format(
        "%1$s/?.lua;%1$s/?/init.lua;%2$s/?.lua", PATH_INFO::datadir() + "/lua",
        PATH_INFO::datadir() + "/mods/survivor_radio");

    const auto pos = get_avatar().bub_pos() + tripoint(3, 0, 0);
    npc& guy = spawn_npc(pos, "test_talker");
    guy.set_attitude(NPCATT_KILL);
    lua["test_npc"] = &guy;

    const auto res = lua.safe_script(
        R"(
        local sr = require("survivor_radio")
        local mod = { survivor_radio = sr }
        sr.register(mod)
        local id = test_npc:getID():get_value()
        local storage = game.mod_storage[game.current_mod]
        storage.survivor_radio_spawned = { [id] = true }
        mod.on_npc_unload({ npc = test_npc })
        )",
        sol::script_pass_on_error);
    std::string err;
    if (!res.valid()) { err = sol::error(res).what(); }
    INFO(err);
    CHECK(res.valid());
    CHECK(guy.get_attitude() == NPCATT_FLEE_TEMP);
    clear_all_state();
}
