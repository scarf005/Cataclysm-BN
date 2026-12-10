#include "../src/map/map.h"
#include "../src/map/submap.h"
#include "../src/overmap/omdata.h"
#include "../src/overmap/overmapbuffer.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "computer.h"
#include "coordinates.h"
#include "game/mission.h"
#include "npc.h"
#include "player_helpers.h"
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

/// Checks that the "Find Lost Dog" mission spawns its dog as a pet (#5695). A friendly dog without
/// pet status follows the player, but the player cannot put dog armor on it. The test runs
/// place_dog, loads the house map, and reads the dog spawn point. place_dog spawns mon_dog, so the
/// test uses core mission and monster ids.
TEST_CASE("lost_dog_mission_spawns_a_pet_dog", "[mission]") {
    clear_all_state();
    const auto& owner = spawn_npc(get_avatar().bub_pos() + point(2, 0), "test_talker");
    auto* const miss = mission::reserve_new(mission_type_id("MISSION_RESCUE_DOG"), owner.getID());
    REQUIRE(miss != nullptr);
    mission_start::place_dog(miss);

    const auto house = miss->get_target();
    auto doghouse = map(2);
    doghouse.load(project_to<coords::sm>(house.xy()), false);
    auto offset = point_sm_ms{};
    const auto* const sm = doghouse.get_submap_at(tripoint_bub_ms(SEEX, SEEY, house.z()), offset);
    REQUIRE(sm != nullptr);
    const auto dog = std::ranges::find(sm->spawns, mtype_id("mon_dog"), &spawn_point::type);
    REQUIRE(dog != sm->spawns.end());
    CHECK(dog->disposition == spawn_disposition::SpawnDisp_Pet);
}

/// Checks that a lab console mission places no console when no lab is in range (issue #9369). The
/// lab search fell back to the avatar's own overmap tile, so a workstation appeared in the refugee
/// center. The test removes every hidden lab the mission could pick.
TEST_CASE("lab_console_mission_without_a_lab_places_no_console", "[mission]") {
    clear_all_state();
    const auto& u = get_avatar();
    REQUIRE(u.abs_omt_pos().z() == 0);

    auto find_params = omt_find_params{};
    find_params.types.emplace_back("basement_hidden_lab_stairs", ot_match_type::type);
    find_params.search_range = {0, 0};
    find_params.search_layers = std::nullopt;
    const auto below = tripoint_abs_omt(u.abs_omt_pos().xy(), -1);
    for (const tripoint_abs_omt& p : ACTIVE_OVERMAP_BUFFER.find_all(below, find_params)) {
        ACTIVE_OVERMAP_BUFFER.ter_set(p, oter_id("empty_rock"));
    }

    auto* const miss =
        mission::reserve_new(mission_type_id("MISSION_TEST_LAB_CONSOLE"), character_id());
    REQUIRE(miss != nullptr);
    mission_start::create_hidden_lab_console(miss);

    auto compmap = map(2);
    compmap.load(project_to<coords::sm>(u.abs_omt_pos().xy()), false);
    CHECK(count_computers(compmap, 0) == 0);
}
