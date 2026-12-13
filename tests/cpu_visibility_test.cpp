#include "../src/map/map.h"
#include "catch/catch.hpp"
#include "compute/compute_backend.h"
#include "coordinates.h"
#include "game.h"
#include "game_constants.h"
#include "state_helpers.h"
#include "type_id.h"

/// Check the CPU sight cache two levels up. Either a floor or opaque furniture in the
/// intervening open air must hide the tile that is visible through the empty sky.
TEST_CASE("intervening_obstacles_block_the_view_upward", "[vision][zlevel]") {
    if (!cata_compute::uses_cpu_compute()) { return; }
    clear_all_state();
    auto& here = get_map();
    const auto origin = tripoint_bub_ms(60, 60, 1);
    const auto above = origin + tripoint_above;
    g->place_player(origin);
    const auto seen = [&] {
        for (auto z = origin.z(); z <= OVERMAP_HEIGHT; ++z) { here.invalidate_map_cache(z); }
        here.build_map_cache(origin.z());
        const auto& cache = here.access_cache(above.z() + 1);
        return cache.seen_cache[cache.idx(origin.x(), origin.y())];
    };
    REQUIRE(seen() > 0.0f);
    SECTION("roof") { here.ter_set(above, ter_id("t_floor")); }
    SECTION("opaque furniture without a floor") {
        for (const auto& p : here.points_in_radius(above, 2)) {
            here.furn_set(p, furn_id("f_bookcase"));
        }
    }
    CHECK(seen() == 0.0f);
}
