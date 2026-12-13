#include "../src/map/map.h"
#include "cached_options.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "compute/compute_backend.h"
#include "coordinates.h"
#include "game.h"
#include "map_helpers.h"
#include "monster.h"
#include "state_helpers.h"
#include "type_id.h"

#include <ranges>
#include <vector>

namespace {

const auto player_pos = tripoint_bub_ms(60, 60, 0);
const auto low_cell = tripoint_bub_ms(50, 50, -2);
const auto mid_cell = tripoint_bub_ms(50, 50, -1);

auto index_of(const int z) -> std::size_t { return static_cast<std::size_t>(z + OVERMAP_DEPTH); }

/// Counts lightmap invalidations and builds of each level.
auto generations() -> std::vector<uint64_t> {
    auto& here = get_map();
    const auto generation = [&](const int z) {
        return here.access_cache(z).lm_cpu_cache_generation;
    };
    return std::views::iota(-OVERMAP_DEPTH, OVERMAP_HEIGHT + 1) | std::views::transform(generation)
         | std::ranges::to<std::vector>();
}

/// Levels whose lightmap was invalidated or built since @p before.
auto changed_levels(const std::vector<uint64_t>& before) -> std::vector<int> {
    const auto after = generations();
    const auto changed = [&](const int z) { return before[index_of(z)] != after[index_of(z)]; };
    return std::views::iota(-OVERMAP_DEPTH, OVERMAP_HEIGHT + 1) | std::views::filter(changed)
         | std::ranges::to<std::vector>();
}

auto all_levels() -> std::vector<int> {
    return std::views::iota(-OVERMAP_DEPTH, OVERMAP_HEIGHT + 1) | std::ranges::to<std::vector>();
}

/// Opens two cells below ground for a glowing monster and builds the caches until a rebuild
/// changes no lightmap.
auto settle_map() -> void {
    clear_all_state();
    auto& here = get_map();
    g->place_player(player_pos);
    calendar::turn = calendar::turn_zero + 12_hours;
    g->reset_light_level();
    for (const auto& cell : {low_cell, mid_cell}) {
        here.ter_set(cell, ter_id("t_floor"));
        here.invalidate_map_cache(cell.z());
    }
    here.build_map_cache(player_pos.z());
    here.build_map_cache(player_pos.z());
}

/// Only the CPU lightmap without colored lighting keeps light on the level of its source.
auto narrows() -> bool { return cata_compute::uses_cpu_compute() && !colored_lighting; }

} // namespace

/// Checks that a glowing monster that appears, moves to another level and leaves invalidates
/// only the lightmaps of its levels. The other levels keep their lightmaps, which saves a rebuild
/// of every level on each light change. The test settles the map, then spawns, moves and removes
/// the monster below ground and compares the per-level lightmap generations after each build.
TEST_CASE("level_local_light_change_invalidates_only_its_levels", "[lightmap][zlevel]") {
    const auto restore_colored_lighting = restore_on_out_of_scope(colored_lighting);
    colored_lighting = false;
    settle_map();
    auto& here = get_map();
    auto before = generations();
    here.build_map_cache(player_pos.z());
    REQUIRE(changed_levels(before).empty());

    const auto expect = [&](const std::vector<int>& levels) {
        here.build_map_cache(player_pos.z());
        CHECK(changed_levels(before) == (narrows() ? levels : all_levels()));
        before = generations();
    };
    auto& glowing = spawn_test_monster("mon_test_glowing", low_cell);
    expect({low_cell.z()});
    glowing.setpos(mid_cell);
    expect({low_cell.z(), mid_cell.z()});
    clear_creatures();
    expect({mid_cell.z()});
}

/// Checks that a change of a global light input invalidates every lightmap. The hour sets the
/// natural light of all levels, and colored light reaches other levels than its source. The test
/// settles the map, changes the hour or spawns a glowing monster with colored lighting, builds the
/// caches and expects every level invalidated.
TEST_CASE("global_light_change_invalidates_every_level", "[lightmap][zlevel]") {
    const auto restore_colored_lighting = restore_on_out_of_scope(colored_lighting);
    colored_lighting = false;
    settle_map();
    auto& here = get_map();
    const auto before = generations();

    SECTION("the hour changes") { calendar::turn += 1_hours; }
    SECTION("a source appears with colored lighting") {
        colored_lighting = true;
        spawn_test_monster("mon_test_glowing", low_cell);
    }
    here.build_map_cache(player_pos.z());

    CHECK(changed_levels(before) == all_levels());
    clear_creatures();
}
