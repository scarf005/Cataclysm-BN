#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "game/map_constants.h"
#include "larger_map_helpers.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/submap_load_manager.h"
#include "type_id.h"
#include "units_angle.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_position.h"
#include "vehicle/vpart_range.h"
#include "world.h"

namespace {

/// Checks that the map follows the avatar by one submap: what stood in the last corner keeps its
/// place in the world, and the new last corner is loaded and simulated.
auto check_that_it_follows(const larger_bubble& bubble) -> void {
    const auto last_tile = bubble.last_tile();
    auto& here = get_map();
    here.furn_set(last_tile, furn_id("f_chair"));
    const auto chair = map_local_to_abs(here, last_tile);
    const auto origin = here.get_abs_sub();

    get_avatar().setpos(get_avatar().bub_pos() + point(SEEX, SEEY));
    g->update_map(get_avatar());

    CHECK(here.get_abs_sub() == origin + point(1, 1));
    CHECK(abs_to_map_local(here, chair) == last_tile + point(-SEEX, -SEEY));
    CHECK(here.furn(abs_to_map_local(here, chair)) == furn_id("f_chair"));
    CHECK(here.get_submap_at(last_tile) != nullptr);
    CHECK(submap_loader.is_simulated(
        here.get_bound_dimension(), project_to<coords::sm>(map_local_to_abs(here, last_tile))));
}

/// Checks that the map finds each part of a vehicle next to its border, also after a move of the
/// vehicle and after the map moved away and back. Takes the vehicle away again.
auto check_vehicle_at_border(const larger_bubble& bubble) -> void {
    const auto last_tile = bubble.last_tile();
    auto& here = get_map();
    auto& you = get_avatar();
    auto* const car = here.add_vehicle(
        vproto_id("car"), tripoint_bub_ms(last_tile.x() - 11, you.bub_pos().y(), 0), 0_degrees, 0,
        0);
    CHECK(car != nullptr);
    if (car == nullptr) { return; }
    const auto check_parts = [&](vehicle& veh) {
        for (const auto& part : veh.get_all_parts()) {
            const auto p = part.pos();
            CHECK(here.inbounds(p));
            const auto found = here.veh_at(p);
            CHECK((found && &found->vehicle() == &veh));
        }
    };
    check_parts(*car);

    car->precalc_mounts(1, 0_degrees, car->pivot_point());
    CHECK(here.displace_vehicle(*car, tripoint_rel_ms(3, 0, 0)));
    check_parts(*car);

    for (const auto step : {point(SEEX, 0), point(-SEEX, 0)}) {
        const auto origin = here.get_abs_sub();
        you.setpos(you.bub_pos() + step);
        g->update_map(you);
        CHECK(here.get_abs_sub() == origin + point(step.x / SEEX, 0));
        check_parts(*car);
    }
    here.destroy_vehicle(car);
}

} // namespace

/// The checks share one map, because it takes most of the time to make. The first two leave it as
/// they found it.
TEST_CASE("the largest map works up to its border", "[map][light][vision][vehicle][larger_map]") {
    const auto bubble = larger_bubble{REALITY_BUBBLE_SIZE_MAX};
    bubble.require_ready();
    {
        INFO("it has light and sight up to its border");
        check_light_and_sight(bubble);
    }
    {
        INFO("it keeps a vehicle at its border");
        check_vehicle_at_border(bubble);
    }
    {
        INFO("it follows the avatar");
        check_that_it_follows(bubble);
    }
}

TEST_CASE("the desktop map keeps a vehicle at its border", "[map][vehicle][larger_map]") {
    const auto bubble = larger_bubble{desktop_bubble_size};
    bubble.require_ready();
    check_vehicle_at_border(bubble);
}

/// Checks that the last corner of a larger map comes back from the disk with the save.
TEST_CASE("a larger map comes back with a save", "[map][save][load][larger_map]") {
    const auto bubble = larger_bubble{GENERATE(desktop_bubble_size, REALITY_BUBBLE_SIZE_MAX)};
    bubble.require_ready();
    const auto last_tile = bubble.last_tile();
    auto& here = get_map();
    here.furn_set(last_tile, furn_id("f_chair"));
    const auto chair = map_local_to_abs(here, last_tile);
    {
        // The switch also keeps the map out of a save.
        const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
        disable_mapgen = false;
        REQUIRE(g->save(false));
    }
    // Only what lies outside the map can leave the memory.
    here.load(here.get_abs_sub() + point_rel_sm(here.getmapsize() + 1, 0), false);
    MAPBUFFER.unload_omt(project_to<coords::omt>(chair), false);
    REQUIRE(MAPBUFFER.lookup_submap_in_memory(project_to<coords::sm>(chair)) == nullptr);

    REQUIRE(g->load(save_t::from_save_id(get_avatar().get_save_id())));

    bubble.require_ready();
    REQUIRE(here.inbounds(chair));
    CHECK(here.furn(abs_to_map_local(here, chair)) == furn_id("f_chair"));
}
