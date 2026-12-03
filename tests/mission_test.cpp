#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "map_helpers.h"
#include "mission.h"
#include "monster.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>

/// Checks the result when the monster of a find-monster mission dies.
/// The avatar starts TEST_MISSION_FIND_MONSTER, and the test links a mon_dog to it.
/// If the dog dies while the mission is in progress, the mission fails.
/// If the dog dies after the avatar completed the mission, the mission stays a success, and the
/// game shows no debug message.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/7441
TEST_CASE("fails_find_monster_mission_only_while_in_progress", "[mission]") {
    clear_all_state();
    auto& u = get_avatar();
    // Set a valid avatar id, so that the avatar can start the mission with mission::assign.
    const auto previous_id = u.getID();
    u.setID(character_id(1), true);
    const auto restore_id = on_out_of_scope([&]() { u.setID(previous_id, true); });
    auto* const miss =
        mission::reserve_new(mission_type_id("TEST_MISSION_FIND_MONSTER"), character_id());
    REQUIRE(miss != nullptr);
    miss->assign(u);
    auto& dog = spawn_test_monster("mon_dog", u.bub_pos() + tripoint_rel_ms(2, 0, 0));
    dog.mission_id = miss->get_id();

    SECTION("dog dies while the mission is in progress") {
        mission::on_creature_death(dog);
        CHECK(miss->has_failed());
        CHECK(std::ranges::count(u.get_failed_missions(), miss) == 1);
    }

    SECTION("dog dies after the mission is completed") {
        miss->wrap_up();
        REQUIRE(std::ranges::count(u.get_completed_missions(), miss) == 1);
        const auto debug = capture_debugmsg_during([&]() { mission::on_creature_death(dog); });
        CHECK(debug.empty());
        CHECK_FALSE(miss->has_failed());
        CHECK(std::ranges::count(u.get_failed_missions(), miss) == 0);
    }
}
