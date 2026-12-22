#include "../src/compute/compute_backend.h"
#include "../src/map/map.h"
#include "../src/map/submap.h"
#include "../src/map/submap_load_manager.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "map/field_type.h"
#include "map/lightmap.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map_helpers.h"
#include "state_helpers.h"
#include "trap.h"
#include "type_id.h"

#include <algorithm>
#include <ranges>
#include <vector>

namespace {

const auto other_dimension = dimension_id("map_fast_path_test");

auto fill_level(const int z, const ter_id& terrain) -> void {
    auto& here = get_map();
    for (const auto& p : here.points_on_zlevel(z)) { here.ter_set(p, terrain); }
}

/// Rebuilds light and sight around the avatar as a new turn does.
auto rebuild() -> void {
    auto& here = get_map();
    const auto z = g->u.bub_pos().z();
    g->reset_light_level();
    here.invalidate_map_cache(z);
    here.build_map_cache(z);
    here.update_visibility_cache(z);
}

/// The number of tiles of all levels whose stored visibility is not what the tile alone gives.
auto count_wrong_visibility() -> int {
    auto& here = get_map();
    const auto& vars = here.get_visibility_variables_cache();
    auto wrong = 0;
    for (const auto z : std::views::iota(-OVERMAP_DEPTH, OVERMAP_HEIGHT + 1)) {
        auto& level = here.access_cache(z);
        const auto was_dirty = level.visibility_cache_dirty;
        // apparent_light_at() returns the stored value of a clean level.
        level.visibility_cache_dirty = true;
        for (const auto& p : here.points_on_zlevel(z)) {
            wrong +=
                level.visibility_cache[level.idx(p.x(), p.y())] != here.apparent_light_at(p, vars);
        }
        level.visibility_cache_dirty = was_dirty;
    }
    return wrong;
}

auto visibility_at(const tripoint_bub_ms& p) -> lit_level {
    const auto& level = get_map().access_cache(p.z());
    return level.visibility_cache[level.idx(p.x(), p.y())];
}

auto is_lit(const tripoint_bub_ms& p) -> bool {
    const auto level = visibility_at(p);
    return level == lit_level::LIT || level == lit_level::BRIGHT;
}

auto light_at(const tripoint_bub_ms& p) -> float {
    const auto& level = get_map().access_cache(p.z());
    return level.lm[level.idx(p.x(), p.y())];
}

auto visited_submaps(mapbuffer& buffer) -> std::vector<tripoint_abs_sm> {
    auto visited = std::vector<tripoint_abs_sm>{};
    buffer.for_each_simulated_submap([&](const tripoint_abs_sm& pos, submap& sm) {
        CHECK(&sm == buffer.lookup_submap_in_memory(pos));
        visited.push_back(pos);
    });
    std::ranges::sort(visited);
    return visited;
}

} // namespace

/// The map stores the visibility of whole columns at once. Checks each tile of each level against
/// the visibility of the tile alone: by day, by night, after the map moved, and with clairvoyance.
TEST_CASE("stored_visibility_is_the_visibility_of_each_tile", "[map][vision]") {
    if (cata_compute::uses_sdl_gpu_compute()) {
        WARN("Compares the results of CPU compute only");
        return;
    }
    clear_all_state();
    auto& here = get_map();
    calendar::turn = calendar::turn_zero + GENERATE(12_hours, 0_hours);
    fill_level(1, ter_id("t_floor"));
    g->place_player(tripoint_bub_ms(60, 60, 1));
    here.ter_set(g->u.bub_pos() + point(3, 1), ter_id("t_open_air"));

    rebuild();
    CHECK(count_wrong_visibility() == 0);

    here.shift(point_rel_sm(1, -1));
    rebuild();
    CHECK(count_wrong_visibility() == 0);

    g->u.add_effect(efftype_id("test_clairvoyance"), 1_hours);
    g->u.recalc_sight_limits();
    rebuild();
    REQUIRE(here.get_visibility_variables_cache().u_clairvoyance > 0);
    CHECK(count_wrong_visibility() == 0);
}

/// A level without a hole hides all levels behind it. Checks that one hole beside the avatar
/// shows the level below, that closing it hides that level again, and the same upwards.
TEST_CASE("one_hole_in_a_level_shows_what_is_behind_it", "[map][vision][zlevel]") {
    clear_all_state();
    auto& here = get_map();
    calendar::turn = calendar::turn_zero + 12_hours;
    const auto t_floor = ter_id("t_floor");
    std::ranges::for_each(std::views::iota(0, 4), [&](const int z) { fill_level(z, t_floor); });
    g->place_player(tripoint_bub_ms(60, 60, 1));

    // The floor of the hole's own level is what blocks the view.
    const auto down = tripoint_bub_ms(61, 60, 1);
    const auto up = tripoint_bub_ms(59, 60, 2);
    rebuild();
    CHECK(visibility_at(down + tripoint_below) == lit_level::BLANK);
    CHECK(visibility_at(up) == lit_level::BLANK);

    here.ter_set(down, ter_id("t_open_air"));
    here.ter_set(up, ter_id("t_open_air"));
    rebuild();
    CHECK(visibility_at(down + tripoint_below) != lit_level::BLANK);
    CHECK(visibility_at(up) != lit_level::BLANK);
    // The next levels are still behind a complete floor.
    CHECK(visibility_at(up + tripoint_above) == lit_level::BLANK);

    here.ter_set(down, t_floor);
    here.ter_set(up, t_floor);
    rebuild();
    CHECK(visibility_at(down + tripoint_below) == lit_level::BLANK);
    CHECK(visibility_at(up) == lit_level::BLANK);
}

/// Checks that daylight falls through the only opening in the complete floor above, two tiles wide,
/// and goes on below the roof beside it.
TEST_CASE("an_opening_in_a_roof_lights_the_level_below", "[map][light][zlevel]") {
    clear_all_state();
    auto& here = get_map();
    calendar::turn = calendar::turn_zero + 12_hours;
    fill_level(0, ter_id("t_floor"));
    fill_level(1, ter_id("t_floor"));
    g->place_player(tripoint_bub_ms(60, 60, 0));
    const auto below_opening = tripoint_bub_ms(65, 60, 0);
    const auto below_roof = tripoint_bub_ms(61, 60, 0);

    rebuild();
    CHECK_FALSE(is_lit(below_opening));
    CHECK_FALSE(is_lit(below_roof));

    for (const auto& p : {below_opening, below_opening + point_east}) {
        here.ter_set(p + tripoint_above, ter_id("t_open_air"));
    }
    rebuild();
    CHECK(is_lit(below_opening));
    CHECK(is_lit(below_roof));
    if (cata_compute::uses_cpu_compute()) {
        // The edge of the opening sends its daylight on: one tile further is still almost as
        // bright.
        CHECK(light_at(below_opening + point(-2, 0)) > 0.9f * light_at(below_opening));
    }
}

/// Submaps without fields are skipped when the map collects light. Checks that the first fire on
/// such a submap gives light, and that the light goes with the fire.
TEST_CASE("first_field_of_a_submap_gives_light", "[map][light][field]") {
    clear_all_state();
    auto& here = get_map();
    calendar::turn = calendar::turn_zero;
    g->place_player(tripoint_bub_ms(60, 60, 0));
    const auto fire = tripoint_bub_ms(65, 60, 0);
    const auto field_count = [&] { return here.get_submap_at(fire)->field_count; };
    REQUIRE(field_count() == 0);
    rebuild();
    const auto dark = light_at(fire);

    here.add_field(fire, field_type_id("fd_fire"), 3);
    REQUIRE(field_count() == 1);
    rebuild();
    CHECK(light_at(fire) > dark + 1.0f);

    here.remove_field(fire, field_type_id("fd_fire"));
    rebuild();
    CHECK(light_at(fire) == Approx(dark));
}

/// Checks which submaps a visit reaches in two dimensions: all resident ones while nothing asked
/// for a load, and only the requested ones when a request exists, also one of the other dimension.
TEST_CASE("simulated_submaps_of_each_dimension_are_visited_once", "[map][dimension]") {
    clear_all_state();
    const auto inside = tripoint_abs_sm(400, 400, 0);
    const auto outside = tripoint_abs_sm(420, 400, 0);
    auto& other = MAPBUFFER_REGISTRY.get(other_dimension);
    const auto cleanup = on_out_of_scope([] {
        MAPBUFFER_REGISTRY.unload_dimension(other_dimension);
    });
    for (const auto& pos : {inside, outside}) {
        auto sm = std::make_unique<submap>(pos, other_dimension);
        REQUIRE(other.add_submap(pos, sm));
    }
    REQUIRE(submap_loader.active_dimensions().empty());
    CHECK(visited_submaps(other) == std::vector{inside, outside});
    CHECK(visited_submaps(MAPBUFFER).size() == MAPBUFFER.loaded_submap_count());

    const auto handle = submap_loader.request_load(
        load_request_source::reality_bubble, other_dimension, inside.xy(),
        inside.xy() + point_rel_sm(1, 1));
    submap_loader.update();
    const auto release = on_out_of_scope([&] {
        submap_loader.release_load(handle);
        submap_loader.update();
    });
    const auto visited = visited_submaps(other);
    CHECK(std::ranges::contains(visited, inside));
    CHECK_FALSE(std::ranges::contains(visited, outside));
    CHECK(visited_submaps(MAPBUFFER).empty());
}

/// Checks that clearing the traps of the map removes each trap once, also one that was set twice or
/// turned with its submap, and leaves the trap that belongs to a terrain.
TEST_CASE("clearing_traps_leaves_only_those_of_the_terrain", "[map][trap]") {
    clear_all_state();
    auto& here = get_map();
    const auto bubblewrap = trap_id("tr_bubblewrap");
    const auto first = tripoint_bub_ms(60, 60, 0);
    const auto second = tripoint_bub_ms(75, 62, 0);
    const auto pit = tripoint_bub_ms(63, 63, 0);
    here.ter_set(pit, ter_id("t_pit"));
    here.trap_set(first, bubblewrap);
    here.trap_set(first, tr_null);
    here.trap_set(first, bubblewrap);
    here.trap_set(first + point_east, bubblewrap);
    here.trap_set(second, bubblewrap);
    here.get_submap_at(second)->rotate(1);

    here.clear_traps();

    for (const auto& p : here.points_on_zlevel(0)) {
        const auto local = project_remain<coords::sm>(p).remainder;
        if (here.get_submap_at(p)->get_trap(local) != tr_null) { FAIL_CHECK(p); }
    }
    CHECK(here.tr_at(pit).id == trap_str_id("tr_pit"));
}
