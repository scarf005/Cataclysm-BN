#include "avatar.h"
#include "catch/catch.hpp"
#include "game/bodypart.h"
#include "item.h"
#include "mcp/lua_use_support.h"
#include "player_activity.h"
#include "type_id.h"

/// Use the real log to distinguish cancellation, successful immediate care and an
/// underwater refusal. Neither cancellation nor refusal may start an activity.
TEST_CASE("treatment messages follow the chosen action", "[iuse][lua][lua_treatment]") {
    auto& you = lua_use_test::start_state();
    auto& salve = lua_use_test::give(you, "test_salve");
    const auto part = bodypart_str_id("torso");
    you.set_part_hp_cur(part, 10);
    const auto moves = you.get_moves();
    CHECK(lua_use_test::use({.who = you, .it = salve, .name = "heal"}) == 0);
    CHECK(lua_use_test::said("Never mind."));
    CHECK(you.get_part_hp_cur(part) == 10);
    CHECK(you.get_moves() == moves);
    CHECK(you.activity->is_null());
    const auto pick = lua_use_test::pick(part->name_as_heading.translated());
    CHECK(lua_use_test::use({.who = you, .it = salve, .name = "heal", .answers = {pick}}) == 1);
    CHECK(lua_use_test::said("You use your " + salve.tname() + "."));
    CHECK(you.get_part_hp_cur(part) == 25);
    CHECK(you.get_moves() == moves - 100);

    auto& iron = lua_use_test::give(you, "test_patch_tool");
    you.set_underwater(true);
    CHECK(lua_use_test::use({.who = you, .it = iron, .name = "test_patch"}) == 0);
    you.set_underwater(false);
    CHECK(lua_use_test::said("You can't do that while underwater."));
    CHECK(you.activity->is_null());
}
