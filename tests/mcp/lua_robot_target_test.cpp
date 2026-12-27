#include "activity_type.h"
#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "game.h"
#include "item.h"
#include "itype.h"
#include "json.h"
#include "map_helpers.h"
#include "mcp/lua_use_support.h"
#include "monster.h"
#include "player_activity.h"
#include "type_id.h"

#include <format>
#include <memory>
#include <sstream>

namespace {

auto override_turn(avatar& you) -> void {
    calendar::turn += 1_turns;
    you.moves = you.get_speed();
    you.activity->do_turn(you);
}

} // namespace

/// Check the target on successive turns, before the random override roll can end the activity.
TEST_CASE("a robot override rechecks the target each turn", "[mcp][lua_iuse][robot_target]") {
    auto& you = lua_use_test::start_state();
    const auto pos = you.bub_pos() + point(10, 0);
    auto& robot = spawn_test_monster("mon_test_robot", pos);
    robot.friendly = 0;
    auto& controller = lua_use_test::give(you, "test_robot_controller");
    REQUIRE(controller.type->use_methods.size() == 1);
    you.int_cur = 20;
    you.set_skill_level(skill_id("computer"), 10);
    REQUIRE(
        lua_use_test::use(
            {.who = you,
             .it = controller,
             .name = controller.type->use_methods.begin()->first,
             .answers = {lua_use_test::pick("Prepare IFF protocol override"),
                         lua_use_test::pick(robot.name())}})
        == 1);
    REQUIRE_FALSE(you.activity->is_null());
    REQUIRE(you.activity->monsters.size() == 1);
    REQUIRE(you.activity->monsters.front().lock().get() == &robot);
    const auto robot_control = you.activity->id();
    override_turn(you);
    REQUIRE(you.has_activity(robot_control));

    SECTION("ten tiles are in range but eleven are not") { you.setpos(you.bub_pos() + point_west); }
    SECTION("the target loses ELECTRONIC") { robot.poly(mtype_id("debug_mon")); }
    SECTION("the robot is dying") { robot.set_hp(0); }
    SECTION("the robot died with hit points left") {
        robot.die(nullptr);
        REQUIRE_FALSE(robot.is_dead_state());
    }
    SECTION("the robot became a temporary or permanent ally") { robot.friendly = GENERATE(1, -1); }
    SECTION("the saved robot is gone when the activity resumes") {
        auto save = std::stringstream{};
        auto out = JsonOut(save);
        you.activity->serialize(out);
        g->remove_zombie(robot);
        g->cleanup_dead();

        you.activity = std::make_unique<player_activity>();
        auto in = JsonIn(save);
        const auto warning = capture_debugmsg_during([&] { you.activity->deserialize(in); });
        CHECK(warning == std::format("no monster found at {},{},{}", pos.x(), pos.y(), pos.z()));
        you.activity->init_all_moves(you);
        REQUIRE(you.has_activity(robot_control));
    }

    override_turn(you);
    CHECK_FALSE(you.has_activity(robot_control));
}
