#include "../src/map/map.h"
#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "crafting.h"
#include "item.h"
#include "map_helpers.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "type_id.h"
#include "vehicle/vehicle.h"

/// Check that the player can disassemble items in vehicle cargo with "Disassemble everything".
/// The butcher menu lists the same items.
/// Put a TEST sheet metal in a cargo part under the player and give the player a saw.
/// disassemble_all must start a disassembly activity.
TEST_CASE("disassembles_items_in_vehicle_cargo_under_player", "[vehicle][cargo][crafting]") {
    clear_all_state();
    build_test_map(ter_id("t_pavement"));
    set_time(calendar::turn_zero + 12_hours);
    auto& here = get_map();
    auto& you = get_avatar();
    auto* veh = here.add_vehicle(vproto_id("none"), you.bub_pos(), 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    REQUIRE(veh->install_part(tripoint_mnt_veh::zero(), vpart_id("frame_vertical"), true) >= 0);
    const auto cargo =
        veh->install_part(tripoint_mnt_veh::zero(), vpart_id("test_small_cargo_space"), true);
    REQUIRE(cargo >= 0);
    here.add_vehicle_to_cache(veh);
    REQUIRE_FALSE(veh->add_item(cargo, item::spawn(itype_id("test_sheet_metal"))));
    you.i_add(item::spawn(itype_id("test_hacksaw")));

    CHECK(crafting::disassemble_all(you, false));
    REQUIRE(you.activity);
    CHECK(you.activity->id() == activity_id("ACT_DISASSEMBLE"));
}
