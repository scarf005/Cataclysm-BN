#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "item.h"
#include "mcp/lua_use_support.h"
#include "state_helpers.h"
#include "type_id.h"

/// Refusal and activation messages use the actual item and the player's current state.
TEST_CASE("transform and firestarter feedback reaches the log", "[iuse][lua][lua_transform]") {
    auto& you = lua_use_test::start_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& lamp = lua_use_test::give(you, "test_lamp");
    CHECK(lua_use_test::use({.who = you, .it = lamp, .name = "transform"}) == 0);
    CHECK(lamp.typeId() == itype_id("test_lamp_on"));
    CHECK(lua_use_test::said("You turn the lamp on."));
    auto& waiting = lua_use_test::give(you, "test_delayed_lamp");
    CHECK(lua_use_test::use({.who = you, .it = waiting, .name = "delayed_transform"}) == 0);
    CHECK(lua_use_test::said("The lamp is still warming up."));
    auto& tool = lua_use_test::give(you, "test_igniter");
    you.set_underwater(true);
    CHECK(lua_use_test::use({.who = you, .it = tool, .name = "firestarter"}) == 0);
    you.set_underwater(false);
    CHECK(lua_use_test::said("You can't do that while underwater."));
}
