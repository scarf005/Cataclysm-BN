#include "avatar.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "debug_menu.h"
#include "map/map.h"
#include "map_helpers.h"
#include "state_helpers.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"

TEST_CASE("a spawned vehicle with a broken seat is not boarded", "[vehicle][debug_menu]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto pos = tripoint_bub_ms(60, 60, 0);
    you.setpos(pos);
    here.ter_set(pos + tripoint_rel_ms::east(), ter_id("t_wall"));
    auto* const veh = here.add_vehicle(vproto_id("bicycle_test"), pos, 0_degrees, 100, 0);
    REQUIRE(veh != nullptr);
    const auto seat = here.veh_at(pos).part_with_feature(VPFLAG_BOARDABLE, false);
    REQUIRE(seat);
    // The smash at the wall breaks parts by chance.
    veh->mod_hp(seat->part(), -seat->part().hp(), DT_BASH);
    REQUIRE(seat->part().is_broken());

    const auto error = capture_debugmsg_during([&]() {
        debug_menu::board_spawned_vehicle(*veh, you);
    });

    CHECK(error.empty());
    CHECK_FALSE(you.in_vehicle);
}

TEST_CASE("a spawned vehicle with a whole seat is boarded", "[vehicle][debug_menu]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto pos = tripoint_bub_ms(60, 60, 0);
    you.setpos(pos);
    auto* const veh = here.add_vehicle(vproto_id("bicycle_test"), pos, 0_degrees, 100, 0);
    REQUIRE(veh != nullptr);

    debug_menu::board_spawned_vehicle(*veh, you);

    CHECK(you.in_vehicle);
}
