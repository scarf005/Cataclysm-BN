#include "avatar.h"
#include "calendar.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "init.h"
#include "item.h"
#include "map/map.h"
#include "morale_types.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "type_id.h"

#include <string>
#include <vector>

/// The options that only some activities need reach the activity, and a wrong key fails.
TEST_CASE("assign_lua_activity takes moves, tiles, texts and tools", "[lua][activity]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& tool = you.i_add(item::spawn(itype_id("test_halligan"), calendar::turn));
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    lua["test_tool"] = &tool;
    const auto assign = [&lua](const std::string& options) -> bool {
        const auto result = lua.safe_script(
            "gapi.get_avatar():assign_lua_activity({ type = ActivityTypeId.new('ACT_DIG'), "
                + options + " })",
            sol::script_pass_on_error);
        return result.valid();
    };

    CHECK_FALSE(assign("moves = 150, position = 3"));
    CHECK_FALSE(assign("moves = 150, duration = TimeDuration.from_turns(1)"));
    CHECK_FALSE(assign("name = 'no time'"));
    CHECK_FALSE(assign("moves = 150, coords = { 4 }"));
    CHECK_FALSE(you.has_activity(activity_id("ACT_DIG")));

    REQUIRE(assign(
        "moves = 150, index = 2, item_position = 7, name = 'dirt', tools = { test_tool }, "
        "str_values = { 'a', 'b' }, coords = { gapi.get_avatar():get_pos_ms(), "
        "gapi.get_avatar():get_pos_ms() + TripointRelMs.new(1, 0, 0) }"));
    const auto& act = *you.activity;
    CHECK(act.moves_total == 150);
    CHECK(act.index == 2);
    CHECK(act.position == 7);
    CHECK(act.str_values == std::vector<std::string>{"a", "b"});
    REQUIRE(act.coords.size() == 2);
    CHECK(act.coords[1] == bub_to_abs(you.bub_pos() + point_east));
    REQUIRE(act.get_tools().size() == 1);
    CHECK(&*act.get_tools().front() == &tool);
    lua["test_tool"] = sol::lua_nil;
}

/// The avatar has its own way to throw up, which also leaves bad morale.
TEST_CASE("throwing up from Lua spoils the morale of the avatar", "[lua][morale]") {
    clear_all_state();
    auto& you = get_avatar();
    you.stomach.mod_calories(500);
    DynamicDataLoader::get_instance().lua->lua.script("gapi.get_avatar():vomit()");
    CHECK(you.has_morale(MORALE_VOMITED));
}
