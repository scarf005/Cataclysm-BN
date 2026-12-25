#include "map_helpers.h"

#include "../src/map/map.h"
#include "../src/map/mapdata.h"
#include "../src/map/submap.h"
#include "../src/overmap/overmapbuffer.h"
#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "distribution_grid.h"
#include "engine_client/protocol_engine.h"
#include "game.h"
#include "game/map_constants.h"
#include "map/field.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map_iterator.h"
#include "npc.h"
#include "type_id.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <iterator>
#include <memory>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <vector>

// Remove all vehicles from the map
void clear_vehicles() {
    std::vector<vehicle*> vehicles;
    vehicles.reserve(g->m.get_vehicles().size());

    for (wrapped_vehicle& veh : g->m.get_vehicles()) { vehicles.push_back(veh.v); }

    for (vehicle* veh : vehicles) { g->m.destroy_vehicle(veh); }
}

void wipe_map_terrain() { wipe_map_terrain(cache_build::now); }

void wipe_map_terrain(const cache_build build) {
    auto& here = get_map();
    const int mapsize = here.getmapsize() * SEEX;
    for (int z = -2; z <= OVERMAP_HEIGHT; ++z) {
        const ter_id terrain = z == 0 ? t_grass : z < 0 ? t_rock : t_open_air;
        // The headless protocol engine sets only the tiles that differ: set() is costly and marks
        // the caches of their level dirty, and a level left as it was keeps caches that match it.
        for (int x = 0; x < mapsize; x += protocol_engine() ? SEEX : 1) {
            for (int y = 0; y < mapsize; y += protocol_engine() ? SEEY : 1) {
                if (!protocol_engine()) {
                    g->m.set(tripoint_bub_ms{x, y, z}, terrain, f_null);
                    continue;
                }
                const auto* const sm = g->m.get_submap_at(tripoint_bub_ms{x, y, z});
                for (const auto p : submap_tiles()) {
                    if (sm != nullptr && sm->get_ter(p) == terrain && sm->get_furn(p) == f_null) {
                        continue;
                    }
                    g->m.set(tripoint_bub_ms{x + p.x(), y + p.y(), z}, terrain, f_null);
                }
            }
        }
    }
    clear_vehicles();
    g->m.invalidate_map_cache(0);
    if (build == cache_build::now) { g->m.build_map_cache(0, true); }
}

void clear_creatures() {
    // Remove any interfering monsters.
    g->clear_zombies();
}

void clear_npcs() {
    // Reload to ensure that all active NPCs are in the overmapbuffer.
    g->reload_npcs();
    for (npc& n : g->all_npcs()) { n.die(nullptr); }
    g->cleanup_dead();
}

void clear_fields(const int zlevel) {
    auto& here = get_map();
    const int mapsize = here.getmapsize();
    for (int x = 0; x < mapsize; ++x) {
        for (int y = 0; y < mapsize; ++y) {
            const tripoint_bub_sm grid_pos(x, y, zlevel);
            submap* const sm = here.get_mapbuffer().lookup_submap_in_memory(
                map_local_to_abs(here, grid_pos));
            if (sm == nullptr || sm->field_count == 0) { continue; }

            const auto clear_field_at = [&](const point_sm_ms& local) {
                const tripoint_bub_ms p = project_combine(grid_pos, local);
                field& field_at_pos = sm->get_field(local);
                if (field_at_pos.field_count() == 0) { return; }

                std::vector<field_type_id> fields;
                std::ranges::transform(
                    field_at_pos, std::back_inserter(fields),
                    [](const std::pair<const field_type_id, field_entry>& pr) {
                        return pr.second.get_field_type();
                    });

                std::ranges::for_each(fields, [&](const field_type_id& f) {
                    here.remove_field(p, f);
                });
            };

            const auto field_positions = sm->field_cache;
            std::ranges::for_each(field_positions, clear_field_at);
            if (sm->field_count != 0) {
                std::ranges::for_each(submap_tiles(), clear_field_at);
                sm->field_count = 0;
            }
            sm->field_cache.clear();
        }
    }
}

/// Removes fields outside the loaded map. A fire left there by map generation stops waits from
/// fast-forwarding.
static auto clear_simulated_fields() -> void {
    MAPBUFFER_REGISTRY.for_each([](const dimension_id&, mapbuffer& mb) {
        mb.for_each_simulated_submap([&](const tripoint_abs_sm& sm_pos, submap& sm) {
            for (const auto local : std::vector<point_sm_ms>(sm.field_cache)) {
                const auto types =
                    sm.get_field(local) | std::views::keys | std::ranges::to<std::vector>();
                for (const auto& type : types) {
                    mb.remove_field(project_combine(sm_pos, local), type);
                }
            }
        });
    });
}

void clear_items(const int zlevel) {
    const int mapsize = g->m.getmapsize() * SEEX;
    // The headless protocol engine clears only the squares that have items or light.
    for (int x = 0; x < mapsize; x += protocol_engine() ? SEEX : 1) {
        for (int y = 0; y < mapsize; y += protocol_engine() ? SEEY : 1) {
            if (!protocol_engine()) {
                g->m.i_clear(tripoint_bub_ms{x, y, zlevel});
                continue;
            }
            const auto* const sm = g->m.get_submap_at(tripoint_bub_ms{x, y, zlevel});
            for (const auto p : submap_tiles()) {
                // i_clear() on an empty unlit square would only refresh its submap's indexes.
                if (sm != nullptr && sm->get_items(p).empty() && sm->get_lum(p) == 0) { continue; }
                g->m.i_clear(tripoint_bub_ms{x + p.x(), y + p.y(), zlevel});
            }
        }
    }
}

void clear_overmap() {
    MAPBUFFER.clear();
    ACTIVE_OVERMAP_BUFFER.clear();
}

namespace {
/// A case can leave submaps in memory without the ground level of their column, when it generated
/// or loaded one other level only. The game takes such a column for not loaded and gives it no
/// turn. Looks only when the number of submaps changed, for it asks for every one of them.
auto drop_columns_without_ground() -> void {
    static auto complete = std::size_t{0};
    if (MAPBUFFER.loaded_submap_count() == complete) { return; }
    auto lacking = std::set<tripoint_abs_omt>{};
    MAPBUFFER.for_each_submap([&](const auto& entry) {
        const auto& pos = entry.first;
        if (MAPBUFFER.lookup_submap_in_memory(tripoint_abs_sm(pos.xy(), 0)) == nullptr) {
            lacking.insert(project_to<coords::omt>(pos));
        }
    });
    for (const auto& omt : lacking) { MAPBUFFER.unload_omt(omt, false); }
    complete = MAPBUFFER.loaded_submap_count();
}
} // namespace

void clear_map() { clear_map(cache_build::now); }

void clear_map(const cache_build build) {
    // Fields can spread between z-levels and affect later tests' lighting.
    for (auto z = -OVERMAP_DEPTH; z <= OVERMAP_HEIGHT; ++z) { clear_fields(z); }
    clear_simulated_fields();
    wipe_map_terrain(build);
    clear_npcs();
    clear_creatures();
    g->m.clear_traps();
    // Limit the slower item cleanup to the levels used by most tests.
    for (int z = -2; z <= 0; ++z) { clear_items(z); }
    // Tests that call map::load move the bubble but not its load region. Outside the region, items
    // are not processed and retained submaps of the bubble can be evicted. Cover the whole map,
    // which a case can have made larger. Move the region before the grid reset, so that
    // grids built by its load events do not stay cached.
    if (g->m.has_active_load_region()) {
        const auto begin = g->m.get_abs_sub();
        const auto size = g->m.getmapsize();
        g->m.update_active_load_region(begin, begin + point_rel_sm(size, size));
    }
    drop_columns_without_ground();
    // A resident submap outside the bubble keeps its active items' processing turns, which a
    // test that sets the clock back would replay differently.
    if (protocol_engine()) {
        auto& buffer = g->m.get_mapbuffer();
        const auto active = buffer.get_submaps_with_active_items() | std::ranges::to<std::vector>();
        for (const auto& sm : active) {
            for (const auto p : submap_tiles()) { buffer.clear_items(project_combine(sm, p)); }
        }
    }
    // Reset the distribution grid tracker so that stale grids from a previous
    // test's Catch2 WHEN section do not bleed into the next run.  The tracker
    // is a global singleton; grid_at() rebuilds on demand, so clearing here is safe.
    get_distribution_grid_tracker().clear();
}

auto make_open_air_uniform() -> void {
    auto& here = get_map();
    for (const auto z : std::views::iota(1, OVERMAP_HEIGHT + 1)) {
        // `clear_map` leaves the items up here, and a uniform submap has none.
        clear_items(z);
        for (const auto y : std::views::iota(0, here.getmapsize())) {
            for (const auto x : std::views::iota(0, here.getmapsize())) {
                auto* const sm = here.get_submap_at(tripoint_bub_ms(x * SEEX, y * SEEY, z));
                if (sm == nullptr) { continue; }
                sm->set_all_ter(t_open_air);
                sm->is_uniform = true;
            }
        }
    }
}

void put_player_underground() {
    // Make sure the player doesn't block the path of the monster being tested.
    g->u.setpos(map_local_to_abs(
        get_map(), tripoint_bub_ms(g_half_mapsize_x + SEEX - 1, g_half_mapsize_y + SEEY - 1, -2)));
}

auto move_player_out_of_the_way() -> void {
    auto& here = get_map();
    g->u.setpos(map_local_to_abs(
        here,
        tripoint_bub_ms(
            g_half_mapsize_x + SEEX - 1, g_half_mapsize_y + SEEY - 1, g->u.abs_pos().z())));
}

auto spawn_test_monster(const std::string& monster_type, const tripoint_bub_ms& start) -> monster& {
    REQUIRE(get_map().inbounds(start));
    monster* const added = g->place_critter_at(mtype_id(monster_type), start);
    REQUIRE(added);
    return *added;
}

// Build a map of size g_mapsize_x x g_mapsize_y around tripoint_bub_ms::zero() with a given
// terrain, and no furniture, traps, or items.
void build_test_map(const ter_id& terrain) {
    for (const tripoint_bub_ms& p : g->m.points_in_rectangle(
             tripoint_bub_ms::zero(),
             tripoint_bub_ms(g_mapsize * SEEX - 1, g_mapsize * SEEY - 1, 0))) {
        g->m.furn_set(p, furn_id("f_null"));
        g->m.ter_set(p, terrain);
        g->m.trap_set(p, trap_id("tr_null"));
        g->m.i_clear(p);
    }

    g->m.invalidate_map_cache(0);
    g->m.build_map_cache(0, true);
}

void build_water_test_map(const ter_id& surface, const ter_id& mid, const ter_id& bottom) {
    constexpr int z_surface = 0;
    constexpr int z_bottom = -2;

    map& here = get_map();
    for (const tripoint_bub_ms& p : here.points_in_rectangle(
             tripoint_bub_ms::zero(),
             tripoint_bub_ms(g_mapsize * SEEX - 1, g_mapsize * SEEY - 1, z_bottom))) {

        if (p.z() == z_surface) {
            here.ter_set(p, surface);
        } else if (p.z() < z_surface && p.z() > z_bottom) {
            here.ter_set(p, mid);
        } else if (p.z() == z_bottom) {
            here.ter_set(p, bottom);
        }
    }

    for (const int z : {z_bottom, -1, z_surface}) {
        here.invalidate_map_cache(z);
        here.build_map_cache(z, true);
    }
}

void set_time(const time_point& time) {
    calendar::turn = time;
    g->reset_light_level();
    const auto z = g->u.bub_pos().z();
    g->m.invalidate_map_cache(z);
    g->m.build_map_cache(z);
    g->m.update_visibility_cache(z);
}

auto keep_map_size() -> on_out_of_scope {
    const auto size = get_map().getmapsize();
    const auto origin = get_map().get_abs_sub();
    return on_out_of_scope([=]() {
        auto& here = get_map();
        if (here.getmapsize() == size) { return; }
        here.resize(size);
        here.load(origin, false);
    });
}
