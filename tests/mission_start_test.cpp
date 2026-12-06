#include "../src/map/map.h"
#include "../src/overmap/omdata.h"
#include "../src/overmap/overmapbuffer.h"
#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "computer.h"
#include "coordinates.h"
#include "debug.h"
#include "game/mission.h"
#include "map_helpers.h"
#include "monster.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>

namespace {

auto count_computers(map& m, const int z) -> int {
    auto count = 0;
    for (const tripoint_bub_ms& p : m.points_on_zlevel(z)) {
        if (m.computer_at(p) != nullptr) { count++; }
    }
    return count;
}

} // namespace

/// Checks that the "Download Workstation Data" mission puts its consoles on the lab's first
/// basement floor. The avatar stands on the surface, and one lab tile exists at z=-1, 4 overmap
/// tiles away, just outside the loaded map. The test removes every other lab within 8 tiles of it,
/// so no lab is closer to the avatar. The surface above the lab is a field, so any computer at z=0
/// is a misplaced mission console.
TEST_CASE("lab_console_mission_places_consoles_underground", "[mission]") {
    clear_all_state();
    const auto& u = get_avatar();
    REQUIRE(u.abs_omt_pos().z() == 0);

    const auto lab = tripoint_abs_omt(u.abs_omt_pos().xy() + point(4, 0), -1);
    auto find_params = omt_find_params{};
    find_params.types.emplace_back("lab", ot_match_type::type);
    find_params.search_range = {0, 8};
    find_params.search_layers = std::nullopt;
    for (const tripoint_abs_omt& p : ACTIVE_OVERMAP_BUFFER.find_all(lab, find_params)) {
        ACTIVE_OVERMAP_BUFFER.ter_set(p, oter_id("empty_rock"));
    }
    ACTIVE_OVERMAP_BUFFER.ter_set(lab, oter_id("lab"));
    ACTIVE_OVERMAP_BUFFER.ter_set(tripoint_abs_omt(lab.xy(), 0), oter_id("field"));

    auto* const miss =
        mission::reserve_new(mission_type_id("MISSION_SCIENCE_REP_2"), character_id());
    REQUIRE(miss != nullptr);
    mission_start::create_lab_console(miss);

    auto compmap = map(2);
    compmap.load(project_to<coords::sm>(lab.xy()), false);
    CHECK(count_computers(compmap, -1) > 0);
    CHECK(count_computers(compmap, 0) == 0);
}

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
