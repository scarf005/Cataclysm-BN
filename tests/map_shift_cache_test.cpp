#include "../src/map/map.h"
#include "../src/map/mapdata.h"
#include "../src/map/submap.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "game_constants.h"
#include "map_helpers.h"
#include "map_iterator.h"
#include "state_helpers.h"
#include "type_id.h"
#include "weather/weather.h"

#include <algorithm>
#include <ranges>
#include <vector>

namespace {

/// Flat caches of one z-level that a map shift moves and then rebuilds for the new submaps.
struct level_caches {
    std::vector<char> floor;
    std::vector<char> outside;
    std::vector<float> transparency;
    std::vector<short> absorption;
    std::vector<char> sound_wall;
};

auto all_level_caches(const map& here) -> std::vector<level_caches> {
    return std::views::iota(-OVERMAP_DEPTH, OVERMAP_HEIGHT + 1)
         | std::views::transform([&](const int z) {
               const auto& ch = here.get_cache_ref(z);
               return level_caches{
                   .floor = ch.floor_cache,
                   .outside = ch.outside_cache,
                   .transparency = ch.transparency_cache,
                   .absorption = ch.absorption_cache,
                   .sound_wall = ch.sound_wall_cache,
               };
           })
         | std::ranges::to<std::vector>();
}

auto loaded_submaps(map& here, const int z) -> std::vector<submap*> {
    const auto size = here.getmapsize();
    return std::views::iota(0, size * size) | std::views::transform([&](const int i) {
               return here.get_mapbuffer().lookup_submap_in_memory(
                   map_local_to_abs(here, tripoint_bub_sm(i / size, i % size, z)));
           })
         | std::views::filter([](const submap* sm) { return sm != nullptr; })
         | std::ranges::to<std::vector>();
}

} // namespace

/// Checks that the caches of every z-level after a map shift equal a full rebuild that checks
/// each tile. A shift rebuilds only the submaps near the new strip, and uniform submaps (open air,
/// solid rock) take shortcuts, but tiles of uniform open air under a roof are not outside. The
/// test builds a house on z=0 at the east edge with a roof on z=1 and a roof over part of it on
/// z=3, marks the other wiped air and rock levels uniform, and shifts the map one submap east.
/// Then it clears every uniform mark, rebuilds all levels and compares. It also checks the outside
/// cache against the 3x3 rule tile by tile.
TEST_CASE("map_shift_caches_match_a_full_rebuild", "[map][shift]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto old_abs_sub = here.get_abs_sub();
    const auto old_position = you.abs_pos();
    const auto cleanup = on_out_of_scope([&]() {
        you.setpos(old_position);
        here.load(old_abs_sub, false);
        clear_all_state();
    });
    // Sound absorption reads the land use at positions relative to the avatar, so put the avatar
    // where the game keeps it: in the middle of the map.
    const auto center_avatar = [&]() {
        you.setpos(project_to<coords::ms>(reality_bubble_center_from_origin(
            tripoint_abs_sm(here.get_abs_sub(), 0), g_reality_bubble_size)));
        REQUIRE(player_reality_bubble_origin().xy() == here.get_abs_sub());
    };
    center_avatar();
    // Snow in winter gives outside tiles some sound absorption everywhere, and rain makes them less
    // transparent.
    const auto restore_turn = restore_on_out_of_scope(calendar::turn);
    calendar::turn = calendar::turn_zero + calendar::season_length() * 3;
    get_weather().weather_id = weather_type_id("test_weather_rain");
    const auto roof = ter_str_id("t_strong_roof").id();
    const auto edge = here.getmapsize() * SEEX;
    for (auto x = edge - 18; x < edge; ++x) {
        for (auto y = 50; y < 60; ++y) {
            const auto wall = x == edge - 18 || y == 50 || y == 59;
            here.ter_set(tripoint_bub_ms(x, y, 0), wall ? t_wall : t_floor);
            here.ter_set(tripoint_bub_ms(x, y, 1), roof);
            // A roof two levels up leaves z=2 uniform open air with tiles both outside and not.
            if (y < 55) { here.ter_set(tripoint_bub_ms(x, y, 3), roof); }
        }
    }
    // Caches from earlier tests can come from another avatar position, so rebuild every level.
    const auto rebuild_all_levels = [&]() {
        for (const auto z : std::views::iota(-OVERMAP_DEPTH, OVERMAP_HEIGHT + 1)) {
            here.set_floor_cache_dirty(z);
            here.set_outside_cache_dirty(z);
            here.set_transparency_cache_dirty(z);
        }
        here.build_map_cache(0, true);
    };
    for (const auto z : std::views::iota(-2, OVERMAP_HEIGHT + 1)) {
        if (z == 0 || z == 1 || z == 3) { continue; }
        for (auto* sm : loaded_submaps(here, z)) { sm->is_uniform = true; }
    }
    rebuild_all_levels();

    here.shift(point_rel_sm::east());
    center_avatar();
    here.build_map_cache(0, true);
    const auto shifted = all_level_caches(here);

    for (const auto z : std::views::iota(-OVERMAP_DEPTH, OVERMAP_HEIGHT + 1)) {
        for (auto* sm : loaded_submaps(here, z)) { sm->is_uniform = false; }
    }
    rebuild_all_levels();
    const auto rebuilt = all_level_caches(here);

    for (const auto z : std::views::iota(-OVERMAP_DEPTH, OVERMAP_HEIGHT + 1)) {
        CAPTURE(z);
        const auto i = static_cast<size_t>(z + OVERMAP_DEPTH);
        CHECK(shifted[i].floor == rebuilt[i].floor);
        CHECK(shifted[i].outside == rebuilt[i].outside);
        CHECK(shifted[i].transparency == rebuilt[i].transparency);
        CHECK(shifted[i].absorption == rebuilt[i].absorption);
        CHECK(shifted[i].sound_wall == rebuilt[i].sound_wall);
    }
    // A tile is outside if a tile of the 3x3 above it is outside and has no floor.
    for (const auto z : std::views::iota(-OVERMAP_DEPTH, OVERMAP_HEIGHT)) {
        const auto& ch = here.get_cache_ref(z);
        const auto& above = here.get_cache_ref(z + 1);
        const auto open_above = [&](const point_bub_ms& p) {
            const auto idx = above.idx(p.x(), p.y());
            return above.inbounds(p) && above.outside_cache[idx] && !above.floor_cache[idx];
        };
        for (const auto p : point_range<point_bub_ms>({0, 0}, {ch.cache_x - 1, ch.cache_y - 1})) {
            const auto expected = std::ranges::any_of(
                point_range<point_bub_ms>(p + point_north_west, p + point_south_east), open_above);
            if (static_cast<bool>(ch.outside_cache[ch.idx(p.x(), p.y())]) != expected) {
                FAIL_CHECK("outside differs at " << p.to_string() << " z=" << z);
            }
        }
    }
}
