#include "avatar.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "debug_menu.h"
#include "engine_client/message_feed.h"
#include "map/map.h"
#include "map_helpers.h"
#include "messages.h"
#include "state_helpers.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"

namespace {

const auto pos = tripoint_bub_ms(60, 60, 0);

auto spawn_bicycle(const tripoint_bub_ms& at) -> vehicle& {
    auto* const veh = get_map().add_vehicle(vproto_id("bicycle_test"), at, 0_degrees, 100, 0);
    REQUIRE(veh != nullptr);
    return *veh;
}

auto break_seat(vehicle& veh) -> void {
    const auto seat = get_map().veh_at(pos).part_with_feature(VPFLAG_BOARDABLE, false);
    REQUIRE(seat);
    veh.mod_hp(seat->part(), -seat->part().hp(), DT_BASH);
    REQUIRE(seat->part().is_broken());
}

/// Boards the avatar, who stands at `pos`, and gives what the game said.
auto board_and_read(vehicle& veh) -> std::string {
    Messages::clear_messages();
    const auto error = capture_debugmsg_during([&]() {
        debug_menu::board_spawned_vehicle(veh, get_avatar());
    });
    CHECK(error.empty());
    auto said = std::string();
    for (const auto& line : Messages::feed_since(Messages::feed_cursor{})) { said += line.text; }
    return said;
}

auto stand_at_pos() -> avatar& {
    clear_all_state();
    get_avatar().setpos(pos);
    return get_avatar();
}

} // namespace

TEST_CASE("a spawned vehicle with a broken seat is not boarded", "[vehicle][debug_menu]") {
    auto& you = stand_at_pos();
    get_map().ter_set(pos + tripoint_rel_ms::east(), ter_id("t_wall"));
    auto& veh = spawn_bicycle(pos);
    // The smash at the wall breaks parts by chance.
    break_seat(veh);

    CHECK(board_and_read(veh) == "The Bicycle was damaged.  You stay standing.");
    CHECK_FALSE(you.in_vehicle);
}

TEST_CASE("a spawned vehicle with a whole seat is boarded", "[vehicle][debug_menu]") {
    auto& you = stand_at_pos();
    auto& veh = spawn_bicycle(pos);

    CHECK(board_and_read(veh).empty());
    CHECK(you.in_vehicle);
}

TEST_CASE("a whole seat is taken beside a broken one", "[vehicle][debug_menu]") {
    auto& you = stand_at_pos();
    auto& veh = spawn_bicycle(pos);
    const auto seat = get_map().veh_at(pos).part_with_feature(VPFLAG_BOARDABLE, false);
    REQUIRE(seat);
    const auto kind = seat->info().get_id();
    break_seat(veh);
    REQUIRE(veh.install_part(tripoint_mnt_veh::zero(), kind, true) >= 0);
    get_map().add_vehicle_to_cache(&veh);

    CHECK(board_and_read(veh).empty());
    CHECK(you.in_vehicle);
}

TEST_CASE("a spawned vehicle with no seat on the avatar says so", "[vehicle][debug_menu]") {
    auto& you = stand_at_pos();
    auto& veh = spawn_bicycle(pos + tripoint_rel_ms(0, 5, 0));

    CHECK(board_and_read(veh) == "The Bicycle has no seat where you are.  You stay standing.");
    CHECK_FALSE(you.in_vehicle);
}

TEST_CASE("the seat of another vehicle is not taken", "[vehicle][debug_menu]") {
    auto& you = stand_at_pos();
    spawn_bicycle(pos);
    auto& veh = spawn_bicycle(pos + tripoint_rel_ms(0, 5, 0));

    CHECK(board_and_read(veh) == "The Bicycle has no seat where you are.  You stay standing.");
    CHECK_FALSE(you.in_vehicle);
}
