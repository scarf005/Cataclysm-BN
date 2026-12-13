#include "catch/catch.hpp"
#include "coordinates.h"
#include "flag.h"
#include "game.h"
#include "item.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/submap.h"
#include "state_helpers.h"
#include "type_id.h"

#include <memory>
#include <ranges>
#include <utility>
#include <vector>

namespace {

auto make_submap() -> std::unique_ptr<submap> {
    return std::make_unique<submap>(tripoint_abs_sm(0, 0, 0), get_map().get_bound_dimension());
}

/// Tiles visited by the luminous tile index.
auto indexed_tiles(const submap& sm) -> std::vector<point_sm_ms> {
    auto tiles = std::vector<point_sm_ms>{};
    sm.for_each_luminous_item_tile([&](const point_sm_ms p) { tiles.push_back(p); });
    return tiles;
}

/// Tiles with a non-zero lum count, found by the full 144 tile scan the index replaces.
auto scanned_tiles(const submap& sm) -> std::vector<point_sm_ms> {
    return submap_tiles() | std::views::filter([&](const auto p) { return sm.get_lum(p) != 0; })
         | std::ranges::to<std::vector>();
}

} // namespace

/// Checks that the luminous tile index matches a full scan of lum after each kind of lum write.
/// The lightmap signature reads only indexed tiles, so a missed tile would hide a light change.
/// The test writes lum with set_lum, update_lum_add and update_lum_rem and compares both lists.
TEST_CASE("submap_luminous_tiles_follow_lum_writes", "[lightmap][submap]") {
    auto sm = make_submap();
    CHECK_FALSE(sm->has_luminous_item_tiles());
    sm->set_lum(point_sm_ms(1, 2), 3);
    sm->set_lum(point_sm_ms(5, 0), 1);
    sm->set_lum(point_sm_ms(SEEX - 1, SEEY - 1), 1);
    const auto light = item::spawn("test_glowstick_lit");
    REQUIRE(light->is_emissive());
    sm->update_lum_add(point_sm_ms(3, 1), *light);
    CHECK(sm->has_luminous_item_tiles());
    CHECK(indexed_tiles(*sm) == scanned_tiles(*sm));
    CHECK(indexed_tiles(*sm).front() == point_sm_ms(5, 0));

    sm->update_lum_rem(point_sm_ms(3, 1), *light);
    sm->set_lum(point_sm_ms(5, 0), 0);
    CHECK(indexed_tiles(*sm) == scanned_tiles(*sm));
    sm->set_lum(point_sm_ms(1, 2), 0);
    sm->set_lum(point_sm_ms(SEEX - 1, SEEY - 1), 0);
    CHECK(indexed_tiles(*sm).empty());
    CHECK_FALSE(sm->has_luminous_item_tiles());
}

/// Checks that rotate and swap move the index with the lum array they move in place.
/// Mapgen rotates submaps and swaps them between positions without lum writes.
/// The test lights some tiles, rotates or swaps the submaps and compares the index with a scan.
TEST_CASE("submap_luminous_tiles_follow_rotate_and_swap", "[lightmap][submap]") {
    auto sm = make_submap();
    sm->set_lum(point_sm_ms(0, 0), 1);
    sm->set_lum(point_sm_ms(2, 7), 2);
    for (const auto turns : {1, 2, 3}) {
        sm->rotate(turns);
        CHECK(indexed_tiles(*sm) == scanned_tiles(*sm));
    }

    auto other = make_submap();
    submap::swap(*sm, *other);
    CHECK_FALSE(sm->has_luminous_item_tiles());
    CHECK(indexed_tiles(*other) == scanned_tiles(*other));
    CHECK(indexed_tiles(*other).size() == 2);
}

/// Checks that the lightmap follows a glowstick that dims in place. Only the lightmap signature
/// sees this change: the lum count stays and nothing invalidates the lightmap. The test puts a
/// dimming glowstick below ground, builds the caches, drains its charges, builds them again and
/// expects the light at the glowstick to equal the light of a forced rebuild.
TEST_CASE("indexed_item_that_dims_in_place_updates_the_lightmap", "[lightmap][submap]") {
    clear_all_state();
    auto& here = get_map();
    const auto player_pos = tripoint_bub_ms(60, 60, 0);
    const auto light_pos = tripoint_bub_ms(50, 50, -1);
    g->place_player(player_pos);
    here.ter_set(light_pos, ter_id("t_floor"));
    auto light = item::spawn("test_glowstick_lit");
    light->set_flag(flag_CHARGEDIM);
    auto* const placed = &*light;
    here.add_item(light_pos, std::move(light));
    here.build_map_cache(player_pos.z());
    const auto bright = here.ambient_light_at(light_pos);

    // CHARGEDIM scales the light by 5 * charges / capacity, so a tenth of the capacity halves it.
    placed->charges = placed->ammo_capacity() / 10;
    REQUIRE(here.get_mapbuffer().get_lum(bub_to_abs(light_pos)) == 1);
    here.build_map_cache(player_pos.z());
    const auto light_level = here.ambient_light_at(light_pos);
    here.invalidate_lightmap_caches();
    here.build_map_cache(player_pos.z());
    const auto fresh = here.ambient_light_at(light_pos);
    REQUIRE(fresh < bright);
    CHECK(light_level == fresh);
}
