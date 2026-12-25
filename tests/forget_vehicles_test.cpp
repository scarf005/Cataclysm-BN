#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units.h"
#include "vehicle/vehicle.h"

/// The map lists the vehicles on its squares and asks each of them every turn. One stayed listed
/// when the map moved or all squares were dropped, and was read after it had left the memory.
TEST_CASE("the map forgets the vehicles that it has no longer", "[map][vehicle]") {
    clear_all_state();
    auto& here = get_map();
    const auto origin = here.get_abs_sub();
    const auto cleanup = on_out_of_scope([&] {
        here.load(origin, true);
        clear_all_state();
    });
    const auto place = tripoint_bub_ms(60, 60, 0);
    REQUIRE(here.add_vehicle(vproto_id("test_start_boat"), place, 0_degrees, 0, 0) != nullptr);
    REQUIRE(here.get_vehicles().size() == 1);
    REQUIRE(here.veh_at(place));

    SECTION("all squares are dropped") { MAPBUFFER.clear(); }
    SECTION("the map is loaded at another place") {
        here.load(origin + point_rel_sm(here.getmapsize() + 1, 0), true);
    }

    const auto& cache = here.access_cache(place.z());
    CHECK(cache.vehicle_list.empty());
    CHECK(cache.veh_cached_parts.empty());
    CHECK(here.get_vehicles().empty());
}

/// The vehicle itself stays where it is, so the map has it again as soon as it is back.
TEST_CASE("the map finds a vehicle again when it comes back", "[map][vehicle]") {
    clear_all_state();
    auto& here = get_map();
    const auto origin = here.get_abs_sub();
    const auto place = tripoint_bub_ms(60, 60, 0);
    const auto* const boat = here.add_vehicle(vproto_id("test_start_boat"), place, 0_degrees, 0, 0);
    REQUIRE(boat != nullptr);

    here.load(origin + point_rel_sm(here.getmapsize() + 1, 0), true);
    here.load(origin, true);

    CHECK(here.access_cache(place.z()).vehicle_list.size() == 1);
    const auto found = here.veh_at(place);
    REQUIRE(found);
    CHECK(&found->vehicle() == boat);
}
