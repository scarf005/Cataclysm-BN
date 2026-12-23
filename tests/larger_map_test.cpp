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

/// Checks that the largest map follows the avatar by one submap: what stood in the last corner
/// keeps its place in the world, and the new last corner is loaded and simulated.
TEST_CASE("the largest map follows the avatar", "[map][larger_map]") {
    const auto bubble = larger_bubble{REALITY_BUBBLE_SIZE_MAX};
    bubble.require_ready();
    const auto last_tile = bubble.last_tile();
    auto& here = get_map();
    here.furn_set(last_tile, furn_id("f_chair"));
    const auto chair = map_local_to_abs(here, last_tile);
    const auto origin = here.get_abs_sub();

    get_avatar().setpos(get_avatar().bub_pos() + point(SEEX, SEEY));
    g->update_map(get_avatar());

    REQUIRE(here.get_abs_sub() == origin + point(1, 1));
    CHECK(abs_to_map_local(here, chair) == last_tile + point(-SEEX, -SEEY));
    CHECK(here.furn(abs_to_map_local(here, chair)) == furn_id("f_chair"));
    CHECK(here.get_submap_at(last_tile) != nullptr);
    CHECK(submap_loader.is_simulated(
        here.get_bound_dimension(), project_to<coords::sm>(map_local_to_abs(here, last_tile))));
}

TEST_CASE(
    "the largest map has light and sight up to its border", "[map][light][vision][larger_map]") {
    check_light_and_sight(REALITY_BUBBLE_SIZE_MAX);
}

/// Checks that the map finds each part of a vehicle next to the border of a larger map, also
/// after a move of the vehicle and after the map moved away and back.
TEST_CASE("a larger map keeps a vehicle at its border", "[map][vehicle][larger_map]") {
    const auto bubble = larger_bubble{GENERATE(desktop_bubble_size, REALITY_BUBBLE_SIZE_MAX)};
    bubble.require_ready();
    const auto last_tile = bubble.last_tile();
    auto& here = get_map();
    auto& you = get_avatar();
    auto* const car = here.add_vehicle(
        vproto_id("car"), tripoint_bub_ms(last_tile.x() - 11, you.bub_pos().y(), 0), 0_degrees, 0,
        0);
    REQUIRE(car != nullptr);
    const auto check_parts = [&](vehicle& veh) {
        for (const auto& part : veh.get_all_parts()) {
            const auto p = part.pos();
            REQUIRE(here.inbounds(p));
            const auto found = here.veh_at(p);
            REQUIRE(found);
            CHECK(&found->vehicle() == &veh);
        }
    };
    check_parts(*car);

    car->precalc_mounts(1, 0_degrees, car->pivot_point());
    REQUIRE(here.displace_vehicle(*car, tripoint_rel_ms(3, 0, 0)));
    check_parts(*car);

    for (const auto step : {point(SEEX, 0), point(-SEEX, 0)}) {
        const auto origin = here.get_abs_sub();
        you.setpos(you.bub_pos() + step);
        g->update_map(you);
        REQUIRE(here.get_abs_sub() == origin + point(step.x / SEEX, 0));
        check_parts(*car);
    }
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
