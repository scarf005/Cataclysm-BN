#include "state_helpers.h"

#include "../src/map/map.h"
#include "../src/map/submap.h"
#include "../src/map/submap_load_manager.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_arena.h"
#include "debug.h"
#include "fork_cases.h"
#include "game.h"
#include "game/map_constants.h"
#include "game/world_type.h"
#include "map/mapbuffer.h"
#include "map/unread_land.h"
#include "map_helpers.h"
#include "name.h"
#include "player_helpers.h"
#include "sounds.h"
#include "timed_event.h"
#include "weather/weather.h"

#include <cstdlib>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

/// Logs an error, which fails the case, if the builds that a reset leaves out would have given
/// other caches.
auto check_reset_against_full_build() -> void {
    auto& here = get_map();
    const auto levels = [&here] {
        auto copies = std::vector<level_cache>{};
        for (auto z = -OVERMAP_DEPTH; z <= OVERMAP_HEIGHT; ++z) {
            copies.push_back(here.access_cache(z));
        }
        return copies;
    };
    const auto left_out = levels();
    wipe_map_terrain(cache_build::now);
    for (auto z = -OVERMAP_DEPTH; z <= OVERMAP_HEIGHT; ++z) { here.invalidate_map_cache(z); }
    const auto viewed = get_avatar().bub_pos().z();
    here.build_map_cache(viewed);
    here.update_visibility_cache(viewed);
    const auto full = levels();
    // Not a Catch assertion: the run also resets after its last case, where Catch has gone.
    for (auto i = size_t{0}; i < full.size(); ++i) {
        const auto& was = left_out[i];
        const auto& now = full[i];
        const auto differs = [&](const bool same, const char* const name) {
            if (!same) { debugmsg("reset differs: %s at level %d", name, int(i) - OVERMAP_DEPTH); }
        };
        differs(was.floor_cache == now.floor_cache, "floor");
        differs(was.outside_cache == now.outside_cache, "outside");
        differs(was.sheltered_cache == now.sheltered_cache, "sheltered");
        differs(was.vehicle_floor_cache == now.vehicle_floor_cache, "vehicle floor");
        differs(was.transparency_cache == now.transparency_cache, "transparency");
        differs(was.seen_cache == now.seen_cache, "seen");
        differs(was.lm == now.lm, "light");
    }
}

auto full_test_state() -> enum_bitset<test_state> {
    return state::avatar | state::creature | state::npc | state::vehicle | state::map | state::time
         | state::name | state::arena | state::weather;
}

auto state_is_clear = false;

} // namespace

auto set_state_is_clear(const bool is_clear) -> void { state_is_clear = is_clear; }

auto clear_states(const enum_bitset<test_state>& states) -> void {
    if (std::exchange(state_is_clear, false) && states == full_test_state()) { return; }
    // A test that could not read a square must not keep the next one from saving.
    unread_land::new_game();
    auto normalized_states = states;

    disable_mapgen = true;

    if (normalized_states.test(state::npc)) { normalized_states.set(state::avatar); }

    // A case that stopped in another dimension would leave every later one there. Travel changes
    // the weather, so it comes before that is reset.
    if (normalized_states.test(state::map) && !g->get_current_dimension_id().is_empty()) {
        if (!g->travel_to_dimension(
                dimension_id(), world_type_id(), std::nullopt, player_reality_bubble_origin())) {
            throw std::runtime_error("clear_states could not travel back to the first dimension");
        }
    }

    if (normalized_states.test(state::weather)) {
        auto& weather = get_weather();
        weather.weather_id = weather_type_id("clear");
        weather.weather_override = weather_type_id::NULL_ID();
        weather.clear_all_omt_weather_overrides();
        weather.nextweather = calendar::before_time_starts;
        weather.last_weather_position = tripoint_abs_ms::zero();
        weather.temperature = 0_c;
        weather.water_temperature = 0_c;
        weather.lightning_active = false;
        weather.winddirection = 0;
        weather.windspeed = units::from_kmh(0);
        weather.wind_direction_override = std::nullopt;
        weather.windspeed_override = std::nullopt;
        weather.clear_temp_cache();
    }

    if (normalized_states.test(state::avatar)) {
        clear_avatar();
        // A wait the case left running keeps its popup over every later screen.
        g->handle_wait_activity_redraw();
    }

    if (normalized_states.test(state::map)) {
        // The next turn would end a travel, and until then no corpse rises.
        g->swapping_dimensions = false;
        // Tests load their map directly and hold no load requests; dimension travel leaves the
        // bubble ones behind, which makes is_simulated() reject every submap outside them.
        submap_loader.drain_lazy_loads();
        g->release_active_load_regions();
        submap_loader.flush_prev_desired();
        // The reset of the time below rebuilds everything.
        clear_map(normalized_states.test(state::time) ? cache_build::later : cache_build::now);
        sounds::reset_sounds();
        if (normalized_states.test(state::avatar)) {
            g->u.setpos(tripoint_bub_ms(g_half_mapsize * SEEX, g_half_mapsize * SEEY, 0));
        }
    } else {
        if (normalized_states.test(state::npc)) { clear_npcs(); }
        if (normalized_states.test(state::creature)) { clear_creatures(); }
        if (normalized_states.test(state::vehicle)) { clear_vehicles(); }
    }

    // A queued event can light the whole world or wake something in a later case, and it stays
    // queued for ever once the clock is set back.
    if (normalized_states.test(state::time)) { g->timed_events = timed_event_manager{}; }

    if (normalized_states.test(state::time) && normalized_states.test(state::map)) {
        // Every cache of every level is rebuilt. A case can leave one that no longer matches its
        // squares and that nothing marks, as after a game was loaded, and then no light reaches the
        // ground.
        calendar::turn = calendar::turn_zero;
        g->reset_light_level();
        g->u.view_offset = tripoint_rel_ms::zero();
        g->u.recalc_sight_limits();
        const auto z = g->u.bub_pos().z();
        for (auto level = -OVERMAP_DEPTH; level <= OVERMAP_HEIGHT; ++level) {
            g->m.invalidate_map_cache(level);
        }
        g->m.build_map_cache(z);
        g->m.update_visibility_cache(z);
    } else if (normalized_states.test(state::time)) {
        set_time(calendar::turn_zero);
    }
    if (normalized_states.test(state::time)) {
        // An earlier case can have run its submaps at a later time. A wait would skip their fields
        // until the clock is there again.
        get_map().get_mapbuffer().for_each_simulated_submap([](const tripoint_abs_sm&, submap& sm) {
            sm.last_touched = calendar::turn;
        });
    }
    if (normalized_states.test(state::time) && normalized_states.test(state::map)
        && std::getenv("CATA_TEST_CHECK_RESET") != nullptr) {
        check_reset_against_full_build();
    }
    if (normalized_states.test(state::name)) { Name::clear(); }
    if (normalized_states.test(state::arena)) { cleanup_arenas(); }
}

auto clear_all_state() -> void { clear_states(full_test_state()); }
