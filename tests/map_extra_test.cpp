#include "../src/map/map.h"
#include "../src/overmap/overmap.h"
#include "../src/overmap/overmapbuffer.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "enums.h"
#include "map/mapbuffer_registry.h"
#include "mapgen/map_extras.h"
#include "mapgen/mapgen_constructor.h"
#include "math/point.h"
#include "overmap/omdata.h"
#include "state_helpers.h"
#include "trap.h"
#include "type_id.h"
#include "utils/string_id.h"

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

TEST_CASE("mx_minefield real spawn", "[.][map_extra][overmap]") {
    clear_all_state();
    // Pick a point in the middle of the overmap so we don't generate quite so
    // many overmaps when searching.
    const tripoint_abs_omt origin(90, 90, 0);

    // Find all of the bridges within a 180 OMT radius of this location.
    omt_find_params find_params;
    find_params.types = {{"bridgehead_ground", ot_match_type::type}};
    find_params.search_range = {0, 180};
    find_params.search_layers = std::nullopt;

    const std::vector<tripoint_abs_omt> bridges =
        ACTIVE_OVERMAP_BUFFER.find_all(origin, find_params);

    // The rest of this check is pointless if there are no bridges.
    REQUIRE(!bridges.empty());

    // For every single bridge we found, run mapgen (which will select and apply a map extra).
    for (const tripoint_abs_omt& p : bridges) {
        mapgen_constructor tm(MAPBUFFER_REGISTRY.get(mapbuffer_registry::primary_dimension_id()));
        tm.generate(p, calendar::turn);
    }

    // Get all of the map extras that have been generated.
    const std::vector<std::pair<point_abs_omt, string_id<map_extra>>> extras =
        ACTIVE_OVERMAP_BUFFER.get_all_extras(origin.z());

    // Count the number of mx_minefield map extras that have been generated.
    const string_id<map_extra> mx_minefield("mx_minefield");
    int successes = std::count_if(
        extras.begin(), extras.end(),
        [&mx_minefield](const std::pair<point_abs_omt, string_id<map_extra>>& e) {
            return e.second == mx_minefield;
        });

    // If at least one was generated, that's good enough.
    CHECK(successes > 0);
}

TEST_CASE("mx_minefield theoretical spawn", "[map_extra][overmap][!mayfail]") {
    clear_all_state();
    overmap& om = ACTIVE_OVERMAP_BUFFER.get(point_abs_om());

    const oter_id road("road_ns");
    const oter_id bridge("bridge_under_north");
    const oter_id bridgehead("bridgehead_ground_north");

    // The mx_minefield map extra expects to have a particular configuration with
    // three OMTs--a road, then a bridge, then a bridge once again.
    // It does this for four rotations, with the road on the north, south, east,
    // and west of the target point.
    const auto setup_terrain_and_generate =
        [&](const tripoint_om_omt& center, om_direction::type bridge_direction) {
            om.ter_set(center, bridgehead);
            om.ter_set(center + om_direction::displace(bridge_direction, 1), bridge);
            om.ter_set(center + om_direction::displace(om_direction::opposite(bridge_direction), 1),
                       road);

            mapgen_constructor tm(
                MAPBUFFER_REGISTRY.get(mapbuffer_registry::primary_dimension_id()));
            tm.load(project_combine(om.pos(), center));

            const string_id<map_extra> mx_minefield("mx_minefield");
            const map_extra_pointer mx_func = MapExtras::get_function(mx_minefield.str());

            return mx_func(tm, tm.get_abs_omt());
        };

    // Pick a point in the middle of the overmap so we don't go out of bounds when setting up
    // our terrains.
    const tripoint_om_omt target(90, 90, 0);

    // Check that for each direction (north, south, east, west) the map extra generates
    // successfully.
    for (om_direction::type dir : om_direction::all) {
        CHECK(setup_terrain_and_generate(target, dir));
    }
}

/// Checks the names that the debug menu lists for "Spawn map extra".
/// The debug menu spawns the chosen entry by its map extra id.
/// Some extras have a generator id that differs from the map extra id.
/// Spawning by a generator id fails with "invalid map extra id".
/// Every name that MapExtras::get_all_function_names returns must be a valid map extra id.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/2905
TEST_CASE("debug_menu_lists_valid_map_extra_ids", "[map_extra]") {
    const auto names = MapExtras::get_all_function_names();
    REQUIRE_FALSE(names.empty());
    for (const auto& name : names) {
        CAPTURE(name);
        CHECK(string_id<map_extra>(name).is_valid());
    }
}

/// Checks that mx_portal places its portal when every tile is a rebar cage. mx_portal bashes the
/// portal tile and its neighbours into rubble. A bashed rebar cage turns into a pit with its own
/// trap, and the portal was lost. The test fills the map with rebar cages and expects one
/// tr_portal on the map.
TEST_CASE("places_mx_portal_among_walls_that_collapse_into_pits", "[map_extra]") {
    clear_all_state();
    auto& buffer = MAPBUFFER_REGISTRY.get(mapbuffer_registry::primary_dimension_id());
    // Earlier tests can move the reality bubble. Load a tile one bubble width east of the bubble,
    // so that unload_omt can free its submaps.
    const auto bubble = project_to<coords::omt>(get_map().get_abs_sub());
    const auto omt = tripoint_abs_omt(bubble + point_rel_omt(get_map().getmapsize(), 0), 0);
    const auto cleanup = on_out_of_scope([&] { buffer.unload_omt(omt, false); });
    auto tm = mapgen_constructor(buffer);
    REQUIRE(tm.load(omt));
    const auto all_points = tm.points_in_rectangle({0, 0}, {SEEX * 2 - 1, SEEY * 2 - 1});
    for (const auto& p : all_points) { tm.ter_set(p, ter_id("t_reb_cage")); }

    const auto mx_func = MapExtras::get_function("mx_portal");
    CHECK(mx_func(tm, tm.get_abs_omt()));
    const auto portals = std::ranges::count_if(all_points, [&](const auto& p) {
        return tm.tr_at(p).id == trap_str_id("tr_portal");
    });
    CHECK(portals == 1);
    clear_all_state();
}
