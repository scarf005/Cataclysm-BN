#include "../src/overmap/overmap.h"
#include "../src/overmap/overmapbuffer.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "mapgen/mapgen_constructor.h"
#include "state_helpers.h"
#include "type_id.h"

#include <array>

/// A mapgen that spans several overmap tiles uses one coordinate grid for all of its tiles.
/// The TEST_DATA mapgen spans two tiles. It sets a marker terrain at x 3, in the west tile, and at
/// x 30, in the east tile. Generate both tiles. Expect the marker at x 3 only in the west tile, and
/// at local x 6 only in the east tile.
TEST_CASE("places_multi_tile_mapgen_set_points_on_their_own_tile", "[mapgen][regression]") {
    clear_all_state();
    const auto restore_mapgen = restore_on_out_of_scope<bool>(disable_mapgen);
    disable_mapgen = false;
    auto& om = ACTIVE_OVERMAP_BUFFER.get(point_abs_om());
    auto& buffer = MAPBUFFER_REGISTRY.get(mapbuffer_registry::primary_dimension_id());
    const auto west = tripoint_om_omt(150, 150, 0);
    const auto east = tripoint_om_omt(151, 150, 0);
    const auto old_west = om.ter(west);
    const auto old_east = om.ter(east);
    const auto cleanup = on_out_of_scope([&] {
        buffer.unload_omt(project_combine(om.pos(), west), false);
        buffer.unload_omt(project_combine(om.pos(), east), false);
        om.ter_set(west, old_west);
        om.ter_set(east, old_east);
    });
    om.ter_set(west, oter_id("test_set_offset_west"));
    om.ter_set(east, oter_id("test_set_offset_east"));
    const auto marker = ter_id("t_test_set_marker");
    const auto markers_at = [&](const tripoint_om_omt& omt) {
        auto tm = mapgen_constructor(buffer);
        tm.generate(project_combine(om.pos(), omt), calendar::turn);
        const auto marked = [&](const int x) { return tm.ter(point_omt_ms(x, 5)) == marker; };
        return std::array{marked(3), marked(6)};
    };

    CHECK(markers_at(west) == std::array{true, false});
    CHECK(markers_at(east) == std::array{false, true});
}
