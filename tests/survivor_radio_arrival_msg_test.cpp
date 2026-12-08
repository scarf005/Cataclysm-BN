#include "catch/catch.hpp"

#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "state_helpers.h"
#include "type_id.h"
#include "utils/path_info.h"
#include "utils/string_formatter.h"

#include <string>

TEST_CASE("survivor_radio_response_reports_scheduled_delay", "[pr_review_sr_arrival_msg]") {
    clear_all_state();
    auto state = cata::make_wrapped_state();
    cata::init_global_state_tables(*state, {mod_id("survivor_radio")});
    sol::state& lua = state->lua;
    lua["game"]["current_mod"] = "survivor_radio";
    lua["package"]["path"] = string_format(
        "%1$s/?.lua;%1$s/?/init.lua;%2$s/?.lua", PATH_INFO::datadir() + "/lua",
        PATH_INFO::datadir() + "/mods/survivor_radio");

    const auto res = lua.safe_script(
        R"(
        test_msgs = {}
        local real_gapi = gapi
        -- Lowest rolls: the first audience always responds and the spawn delay is 4 hours.
        gapi = setmetatable({
          rng = function(lo, hi) return lo end,
          add_msg = function(...)
            local args = { ... }
            table.insert(test_msgs, tostring(args[#args]))
          end,
        }, { __index = real_gapi })
        local sr = require("survivor_radio")
        local mod = { survivor_radio = sr }
        sr.register(mod)
        local storage = game.mod_storage[game.current_mod]
        local now = real_gapi.current_turn():to_turn()
        storage.survivor_radio = {
          signal_id = "distress",
          pos = { x = 0, y = 0, z = 0 },
          range = 60,
          speech = 2,
          frequency_hours = 0,
          next_tick = now,
        }
        mod.on_survivor_radio_tick()
        local pending = storage.survivor_radio_pending_spawn
        test_delay_hours = math.ceil((pending.due_turn - now) / TimeDuration.from_hours(1):to_turns())
        return table.concat(test_msgs, "\n")
        )",
        sol::script_pass_on_error);
    std::string err;
    if (!res.valid()) { err = sol::error(res).what(); }
    INFO(err);
    REQUIRE(res.valid());
    const std::string msgs = res.get<std::string>();
    const int delay = lua["test_delay_hours"];
    INFO(msgs);
    CHECK(delay == 4);
    CHECK(msgs.find(string_format("will arrive in %d hours", delay)) != std::string::npos);
}
