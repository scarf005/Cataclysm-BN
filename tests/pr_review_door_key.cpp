#include "catch/catch.hpp"

#include "avatar.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "map/map.h"
#include "map_helpers.h"
#include "map/mapdata.h"
#include "visitable.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

#include <string>

namespace {

// Loads door_key.lua from disk with stubs for UI prompts. Calls to helpers that the
// script expects but that are not bound on this head are shimmed, so that each test
// only exercises the logic of set_lock itself.
constexpr auto harness = R"lua(
package.path = "data/lua/?.lua;data/json/?.lua;" .. package.path
local ui = require("lib.ui")
ui.query_yn = function() return test_data.confirm end
ui.popup = function() test_data.popup_shown = true end
ui.query_any_key = function() end

local f = io.open("data/json/lua/iuse/door_key.lua", "r")
local src = f:read("a")
f:close()
src = src:gsub("map:get_local_ms%(who:get_pos_ms%(%)%)", "who:get_pos_ms()")
src = src:gsub("map:get_abs_ms%(chosen%)", "Tripoint.new(0, 0, 0)")
test_src = src

test_env = setmetatable({
  get_requirement = function(id) return requirements.get(id) end,
  gapi = setmetatable({ choose_adjacent = function() return test_data.target end },
    { __index = function(_, k) return gapi[k] end }),
  PopupInputStr = {
    new = function()
      return { title = function() end, query_str = function() return "" end }
    end,
  },
}, { __index = _G })
)lua";

constexpr auto harness2 = R"lua(
local door_key = test_door_key
local who = gapi.get_avatar()
local lock = who:create_item(ItypeId.new("lock"), -1)
test_data.ok, test_data.err = pcall(function() return door_key.set_lock(who, lock, test_data.target) end)
)lua";

auto set_target(sol::table &test_data, const tripoint_bub_ms &p) -> void {
    test_data["tx"] = p.x();
    test_data["ty"] = p.y();
    test_data["tz"] = p.z();
}

auto run_set_lock(sol::state &lua, sol::table &test_data) -> void {
    lua.open_libraries(sol::lib::io);
    lua.globals()["test_data"] = test_data;
    lua.script("test_data.target = TripointBubMs.new(test_data.tx, test_data.ty, test_data.tz)");
    lua.script(harness);
    const std::string src = lua["test_src"];
    sol::load_result loaded = lua.load(src, "door_key");
    REQUIRE(loaded.valid());
    sol::protected_function chunk = loaded;
    sol::environment env = lua["test_env"];
    sol::set_environment(env, chunk);
    sol::protected_function_result res = chunk();
    REQUIRE(res.valid());
    lua["test_door_key"] = res.get<sol::table>();
    lua.script(harness2);
}

auto count_items(const avatar &u, const itype_id &id) -> int {
    int n = 0;
    u.visit_items([&](const item *it) {
        if (it->typeId() == id) { n++; }
        return VisitResponse::NEXT;
    });
    return n;
}

} // namespace

TEST_CASE("door_lock_declined_confirmation_does_not_lock", "[pr_review_door_key_confirm]") {
    clear_all_state();
    auto &u = get_avatar();
    auto &here = get_map();
    const auto door = u.bub_pos() + tripoint_east;
    here.ter_set(door, ter_id("t_door_c"));
    u.i_add(item::spawn("large_repairkit"));
    u.i_add(item::spawn("scrap", calendar::turn, 2));
    u.i_add(item::spawn("scrap", calendar::turn, 2));

    auto lua = make_lua_state();
    auto test_data = lua.create_table();
    set_target(test_data, door);
    test_data["confirm"] = false;
    run_set_lock(lua, test_data);

    INFO(test_data.get_or<std::string>("err", ""));
    REQUIRE(test_data.get<bool>("ok"));
    REQUIRE_FALSE(test_data.get_or("popup_shown", false));
    CHECK(here.ter(door) == ter_id("t_door_c"));
    CHECK(count_items(u, itype_id("door_key")) == 0);
}

TEST_CASE("door_lock_open_door_without_closed_variant_does_not_error", "[pr_review_door_key_open]") {
    clear_all_state();
    auto &u = get_avatar();
    auto &here = get_map();
    const auto door = u.bub_pos() + tripoint_east;
    REQUIRE(ter_id("t_door_metal_locked_o").id().is_valid());
    REQUIRE_FALSE(ter_str_id("t_door_metal_locked_c").is_valid());
    here.ter_set(door, ter_id("t_door_metal_locked_o"));

    auto lua = make_lua_state();
    auto test_data = lua.create_table();
    set_target(test_data, door);
    test_data["confirm"] = true;
    run_set_lock(lua, test_data);

    INFO(test_data.get_or<std::string>("err", ""));
    CHECK(test_data.get<bool>("ok"));
    CHECK(here.ter(door) == ter_id("t_door_metal_locked_o"));
}

TEST_CASE("safe_lock_requires_tools", "[pr_review_door_key_safe]") {
    clear_all_state();
    auto &u = get_avatar();
    auto &here = get_map();
    const auto safe = u.bub_pos() + tripoint_east;
    here.furn_set(safe, furn_id("f_safe_c"));

    auto lua = make_lua_state();
    auto test_data = lua.create_table();
    set_target(test_data, safe);
    test_data["confirm"] = true;
    run_set_lock(lua, test_data);

    INFO(test_data.get_or<std::string>("err", ""));
    REQUIRE(test_data.get<bool>("ok"));
    CHECK(here.furn(safe) == furn_id("f_safe_c"));
    CHECK(count_items(u, itype_id("door_key")) == 0);
}
