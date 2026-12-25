#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/submap.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units.h"
#include "vehicle/vehicle.h"

#include <memory>

namespace {

/// A vehicle with two parts on the map. Puts the map back to its place at the end.
struct listed_vehicle {
    explicit listed_vehicle(const int z = 0): place(60, 60, z) {
        veh = here.add_vehicle(vproto_id("none"), place, 0_degrees, 0, 0);
        REQUIRE(veh != nullptr);
        for (const auto x : {0, 1}) {
            REQUIRE(veh->install_part({x, 0, 0}, vpart_id("frame_vertical"), true) >= 0);
        }
        here.add_vehicle_to_cache(veh);
        REQUIRE(is_listed());
        REQUIRE(here.get_vehicles().size() == 1);
        REQUIRE(here.veh_at(place));
    }
    listed_vehicle(const listed_vehicle&) = delete;
    auto operator=(const listed_vehicle&) -> listed_vehicle& = delete;
    ~listed_vehicle() {
        here.bind_dimension(home);
        here.load(origin, true);
        clear_all_state();
    }

    /// Compares the pointer only, so the vehicle can be gone.
    auto is_listed() const -> bool { return cache().vehicle_list.contains(veh); }
    auto cache() const -> const level_cache& { return here.get_cache_ref(place.z()); }
    auto load_elsewhere() const -> void {
        here.load(origin + point_rel_sm(here.getmapsize() + 1, 0), true);
    }

    map& here = get_map();
    const dimension_id home = here.get_bound_dimension();
    const point_abs_sm origin = here.get_abs_sub();
    const tripoint_bub_ms place;
    vehicle* veh = nullptr;
};

} // namespace

/// The map lists the vehicles on its squares and asks each of them every turn. One stayed listed
/// when the map moved or all squares were dropped, and was read after it had left the memory.
TEST_CASE("the map forgets the vehicles that it has no longer", "[map][vehicle]") {
    clear_all_state();
    const auto on_map = listed_vehicle(GENERATE(0, 1));
    auto& here = on_map.here;
    here.dirty_vehicle_list.insert(on_map.veh);

    SECTION("all squares are dropped") { MAPBUFFER.clear(); }
    SECTION("the map is loaded at another place") { on_map.load_elsewhere(); }

    CHECK_FALSE(on_map.is_listed());
    CHECK(on_map.cache().veh_cached_parts.empty());
    CHECK(here.dirty_vehicle_list.empty());
    CHECK(here.get_vehicles().empty());
}

/// Its square can leave the memory as soon as the map is elsewhere.
TEST_CASE("the map does not ask a vehicle whose square was unloaded", "[map][vehicle]") {
    clear_all_state();
    const auto on_map = listed_vehicle();
    auto& here = on_map.here;
    const auto square = project_to<coords::sm>(map_local_to_abs(here, on_map.place));

    on_map.load_elsewhere();
    MAPBUFFER.unload_omt(project_to<coords::omt>(square), false);
    REQUIRE(MAPBUFFER.lookup_submap_in_memory(square) == nullptr);
    // Without a list to walk, the next steps would read the vehicle.
    REQUIRE_FALSE(on_map.is_listed());

    here.vehmove();
    here.load(on_map.origin, true);
    here.vehmove();
    CHECK(here.get_vehicles().empty());
}

TEST_CASE(
    "the map forgets the vehicles of its dimension when that is unloaded",
    "[map][vehicle][dimension]") {
    clear_all_state();
    auto& here = get_map();
    const auto home = here.get_bound_dimension();
    const auto other = dimension_id("vehicles_of_an_unloaded_dimension");
    const auto cleanup = on_out_of_scope([&] {
        here.bind_dimension(home);
        MAPBUFFER_REGISTRY.unload_dimension(other);
    });
    const auto place = tripoint_bub_ms(60, 60, 0);
    const auto square = project_to<coords::sm>(map_local_to_abs(here, place));
    auto made = std::make_unique<submap>(square, other);
    made->set_all_ter(ter_id("t_grass"));
    REQUIRE(MAPBUFFER_REGISTRY.get(other).add_submap(square, made));
    here.bind_dimension(other);
    auto* const veh = here.add_vehicle(vproto_id("none"), place, 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    REQUIRE(veh->install_part({0, 0, 0}, vpart_id("frame_vertical"), true) >= 0);
    here.add_vehicle_to_cache(veh);
    REQUIRE(here.get_cache_ref(0).vehicle_list.size() == 1);
    REQUIRE(here.get_vehicles().size() == 1);

    MAPBUFFER_REGISTRY.unload_dimension(other);

    CHECK(here.get_cache_ref(0).vehicle_list.empty());
    CHECK(here.get_cache_ref(0).veh_cached_parts.empty());
    CHECK(here.get_vehicles().empty());
}

/// The map editor makes its previews in a buffer of its own, which has the dimension of the map.
TEST_CASE("the map keeps its vehicles when another buffer is emptied", "[map][vehicle]") {
    clear_all_state();
    const auto on_map = listed_vehicle();
    {
        mapbuffer preview;
        preview.set_dimension_id(on_map.home);
        preview.clear();
    }

    CHECK(on_map.is_listed());
    const auto found = on_map.here.veh_at(on_map.place);
    REQUIRE(found);
    CHECK(&found->vehicle() == on_map.veh);
}

/// The vehicle itself stays where it is, so the map has it again as soon as it is back.
TEST_CASE("the map finds a vehicle again when it comes back", "[map][vehicle]") {
    clear_all_state();
    const auto on_map = listed_vehicle();

    on_map.load_elsewhere();
    on_map.here.load(on_map.origin, true);

    CHECK(on_map.is_listed());
    const auto found = on_map.here.veh_at(on_map.place);
    REQUIRE(found);
    CHECK(&found->vehicle() == on_map.veh);
}

/// A part that breaks is only marked until the vehicles have moved. The bubble can get another size
/// before that, for example when a fight begins.
TEST_CASE("a lost part is removed although the map was loaded again", "[map][vehicle]") {
    clear_all_state();
    const auto on_map = listed_vehicle();
    auto& here = on_map.here;
    on_map.veh->remove_part(1);
    REQUIRE(on_map.veh->part_count() == 2);
    REQUIRE(here.dirty_vehicle_list.contains(on_map.veh));

    here.load(on_map.origin, true);
    here.vehmove();

    CHECK(on_map.veh->part_count() == 1);
}
