#include "catch/catch.hpp"

#include "avatar.h"
#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "utils/path_info.h"
#include "utils/string_formatter.h"

#include <string>

TEST_CASE("survivor_radio_due_spawn_resolves_broadcast_position", "[pr_review_sr_local_pos]") {
    clear_all_state();
    auto state = cata::make_wrapped_state();
    cata::init_global_state_tables(*state, {mod_id("survivor_radio")});
    sol::state& lua = state->lua;
    lua["game"]["current_mod"] = "survivor_radio";
    lua["package"]["path"] = string_format(
        "%1$s/?.lua;%1$s/?/init.lua;%2$s/?.lua", PATH_INFO::datadir() + "/lua",
        PATH_INFO::datadir() + "/mods/survivor_radio");
    // Keep the avatar near the map center so the lowest-rng spawn cluster falls off the map
    // and no NPC template from the mod is needed.
    get_avatar().setpos(tripoint_bub_ms(60, 60, 0));

    const auto res = lua.safe_script(
        R"(
        local real_gapi = gapi
        gapi = setmetatable({ rng = function(lo, hi) return lo end }, { __index = real_gapi })
        local sr = require("survivor_radio")
        local mod = { survivor_radio = sr }
        sr.register(mod)
        local p = gapi.get_avatar():abs_pos()
        local storage = game.mod_storage[game.current_mod]
        storage.survivor_radio_pending_spawn = {
          signal_id = "distress",
          audience_index = 1,
          due_turn = 0,
          broadcast = { pos = { x = p.x, y = p.y, z = p.z }, range = 60, speech = 2 },
        }
        mod.on_survivor_radio_tick()
        )",
        sol::script_pass_on_error);
    std::string err;
    if (!res.valid()) { err = sol::error(res).what(); }
    INFO(err);
    CHECK(res.valid());
}
