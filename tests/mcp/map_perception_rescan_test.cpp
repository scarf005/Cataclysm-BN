#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "engine_client/game_session.h"
#include "engine_client/map_perception.h"
#include "explosion.h"
#include "game.h"
#include "game/map_constants.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/submap.h"
#include "map_helpers.h"
#include "options_helpers.h"
#include "preload_config.h"
#include "state_helpers.h"
#include "trap.h"
#include "weather/weather.h"

#include <ranges>

namespace {

/// The avatar on open grass at noon with its surroundings acquired once.
auto acquire_on_open_ground() -> map_perception::acquisition_counts {
    clear_all_state();
    get_avatar().clear_map_memory();
    clear_map();
    calendar::turn = calendar::turn_zero + time_duration::from_hours(12);
    get_weather().weather_id = weather_type_id("clear");
    g->reset_light_level();
    game_session::set_running(true);
    get_avatar().setpos(tripoint_bub_ms(g_half_mapsize_x, g_half_mapsize_y, 0));
    get_map().invalidate_map_cache(0);
    return map_perception::acquire();
}

} // namespace

TEST_CASE(
    "a step rescans only the columns whose visibility changed", "[map_perception][rescan][mcp]") {
    const auto first = acquire_on_open_ground();
    REQUIRE(first.full_rescans == 1);
    REQUIRE(first.candidates > 0);
    get_avatar().setpos(get_avatar().bub_pos() + tripoint(1, 0, 0));
    calendar::turn += 1_turns;
    const auto stepped = map_perception::acquire();
    CHECK(stepped.full_rescans == 1);
    CHECK(stepped.candidates < first.candidates / 2);
}

TEST_CASE(
    "a restricted rescan leaves the same map memory as a complete one",
    "[map_perception][rescan][mcp]") {
    acquire_on_open_ground();
    for (const auto step : std::views::iota(0, 4)) {
        get_avatar().setpos(
            get_avatar().bub_pos() + tripoint(step % 2 == 0 ? 1 : 0, step % 2 == 0 ? 0 : 1, 0));
        calendar::turn += 1_turns;
        map_perception::acquire();
    }
    // A fresh acquisition rescans every column; it finds nothing the restricted ones missed.
    map_perception::reset();
    CHECK(map_perception::acquire().memory_writes == 0);
}

/// Open air is a trap, the ledge, on every square above the ground. The avatar cannot learn
/// anything from the levels above, so a turn that changes nothing must not go through those
/// squares: they made each turn of the headless engine take 90 ms. The counter of looked-at traps
/// shows the work.
TEST_CASE(
    "a turn without changes does not go through the open air above",
    "[map_perception][traps][mcp]") {
    const auto first = [] {
        acquire_on_open_ground();
        make_open_air_uniform();
        map_perception::reset();
        return map_perception::acquire();
    }();
    REQUIRE(get_map().tr_at(get_avatar().bub_pos() + tripoint_above).id == trap_str_id("tr_ledge"));
    CHECK(first.traps_checked == 0);
    const auto repeated = map_perception::acquire();
    CHECK(repeated.traps_checked == 0);
    CHECK(repeated.candidates == 0);
}

/// From a height the ledges of the open air below are in view. They are always visible, so a step
/// must look again only at the columns whose sight changed, and must remember what a complete scan
/// would.
TEST_CASE("a step above open air rescans few columns", "[map_perception][traps][mcp]") {
    acquire_on_open_ground();
    make_open_air_uniform();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto roof = you.bub_pos() + tripoint(0, 0, 3);
    for (const auto x : std::views::iota(-2, 3)) {
        for (const auto y : std::views::iota(-2, 3)) {
            here.ter_set(roof + tripoint(x, y, 0), ter_id("t_strong_roof"));
        }
    }
    you.setpos(roof);
    here.invalidate_map_cache(roof.z());
    const auto first = map_perception::acquire();
    REQUIRE(first.full_rescans == 1);
    REQUIRE(first.traps_checked > 0);
    for (const auto step : std::views::iota(0, 3)) {
        you.setpos(roof + tripoint(step % 2 == 0 ? 1 : 0, 0, 0));
        calendar::turn += 1_turns;
        CHECK(map_perception::acquire().candidates < first.candidates / 2);
    }
    map_perception::reset();
    CHECK(map_perception::acquire().memory_writes == 0);
}

/// A trap that appears, changes or goes without the map telling the perception is found by
/// comparing the traps of each submap, on the avatar's level and on one it looks down to.
TEST_CASE("a changed trap is remembered without moving", "[map_perception][traps][mcp]") {
    acquire_on_open_ground();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto at = you.bub_pos() + tripoint(4, 2, 0);
    const auto remembered = [&] { return you.get_memorized_tile(map_local_to_abs(here, at)).tile; };
    if (GENERATE(false, true)) {
        const auto above = you.bub_pos() + tripoint_above;
        make_open_air_uniform();
        here.ter_set(above, ter_id("t_strong_roof"));
        you.setpos(above);
        here.invalidate_map_cache(above.z());
        map_perception::acquire();
        REQUIRE(map_perception::visible_at(here, at));
    }
    REQUIRE(remembered().empty());
    // Written past the map, which would report it.
    auto local = point_sm_ms{};
    auto* const sm = here.get_submap_at(at, local);
    REQUIRE(sm != nullptr);
    const auto set = [&](const trap_id& trap) {
        sm->set_trap(local, trap);
        return map_perception::acquire();
    };
    const auto funnel = trap_id("tr_funnel");
    const auto cot = trap_id("tr_cot");
    REQUIRE(funnel->get_visibility() < 0);
    REQUIRE(cot->get_visibility() < 0);
    CHECK(set(funnel).full_rescans == 0);
    CHECK(remembered() == "tr_funnel");
    set(cot);
    CHECK(remembered() == "tr_cot");
    set(tr_null);
    CHECK(remembered().empty());
}

/// A hidden trap is remembered only once the avatar knows of it, also when the avatar steps in the
/// same turn and the rescan is a restricted one.
TEST_CASE("a hidden trap is remembered once it is known", "[map_perception][traps][mcp]") {
    acquire_on_open_ground();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto at = you.bub_pos() + tripoint(5, 3, 0);
    const auto remembered = [&] { return you.get_memorized_tile(map_local_to_abs(here, at)).tile; };
    const auto trap = trap_id("tr_beartrap_buried");
    REQUIRE(trap->get_visibility() >= 0);
    here.trap_set(at, trap);
    map_perception::acquire();
    CHECK(remembered().empty());
    you.add_known_trap(at, trap.obj());
    you.setpos(you.bub_pos() + tripoint(1, 0, 0));
    calendar::turn += 1_turns;
    REQUIRE(map_perception::acquire().full_rescans == 1);
    CHECK(remembered() == "tr_beartrap_buried");
}

/// Fields are compared square by square. One that appears or goes without a visibility change must
/// still change the remembered symbol.
TEST_CASE("a changed field is remembered without moving", "[map_perception][fields][mcp]") {
    acquire_on_open_ground();
    auto& here = get_map();
    const auto at = get_avatar().bub_pos() + tripoint(3, 1, 0);
    const auto symbol = [&] {
        return get_avatar().get_memorized_symbol(map_local_to_abs(here, at));
    };
    const auto bare = symbol();
    const auto fire = field_type_id("fd_fire");
    REQUIRE(here.add_field(at, fire, 1));
    map_perception::acquire();
    CHECK(symbol() != bare);
    here.remove_field(at, fire);
    map_perception::acquire();
    CHECK(symbol() == bare);
}

TEST_CASE(
    "a terrain change outside the changed columns is still remembered",
    "[map_perception][rescan][mcp]") {
    acquire_on_open_ground();
    auto& here = get_map();
    const auto wall = get_avatar().bub_pos() + tripoint(5, 3, 0);
    here.ter_set(wall, ter_id("t_wall"));
    map_perception::acquire();
    CHECK(get_avatar().get_terrain_tile(map_local_to_abs(here, wall)).tile == "t_wall");
}

TEST_CASE(
    "a turn remembers what its cache rebuild shows though the avatar does not act",
    "[map_perception][rescan][mcp]") {
    const auto no_autosave = override_option("AUTOSAVE", "false");
    const auto normal_bubble_size =
        override_option("REALITY_BUBBLE_SIZE", std::to_string(g_reality_bubble_size));
    const auto no_mobile_bubble = override_option("ACTIVITY_MOBILE_BUBBLE_SIZE", "0");
    const auto no_idle_bubble = override_option("ACTIVITY_IDLE_BUBBLE_SIZE", "0");
    acquire_on_open_ground();
    auto& here = get_map();
    const auto wall = get_avatar().bub_pos() + tripoint(5, 3, 0);
    here.ter_set(wall, ter_id("t_wall"));
    g->new_game = false;
    get_avatar().set_moves(0);
    CHECK_FALSE(g->do_turn());
    CHECK(get_avatar().get_terrain_tile(map_local_to_abs(here, wall)).tile == "t_wall");
}

TEST_CASE(
    "a turn leaves what changed after its own cache rebuild for the next one",
    "[map_perception][rescan][explosion][mcp]") {
    const auto no_autosave = override_option("AUTOSAVE", "false");
    const auto normal_bubble_size =
        override_option("REALITY_BUBBLE_SIZE", std::to_string(g_reality_bubble_size));
    const auto no_mobile_bubble = override_option("ACTIVITY_MOBILE_BUBBLE_SIZE", "0");
    const auto no_idle_bubble = override_option("ACTIVITY_IDLE_BUBBLE_SIZE", "0");
    const auto no_animation = override_option("ANIMATION_DELAY", "0");
    const auto old_explosions = override_option("OLD_EXPLOSIONS", "false");
    acquire_on_open_ground();
    auto& here = get_map();
    const auto curtains = get_avatar().bub_pos() + tripoint(8, 0, 0);
    here.ter_set(curtains, ter_id("t_curtains"));
    // The turn rebuilds the caches before monsters move; its queued blasts go off after that.
    explosion_handler::
        explosion(curtains + tripoint(1, 0, 0), {.damage = 40, .radius = 2.0f}, nullptr);
    g->new_game = false;
    get_avatar().set_moves(0);
    CHECK_FALSE(g->do_turn());
    REQUIRE(here.ter(curtains) != ter_id("t_curtains"));
    // Gameplay reads the caches as that rebuild made them until the next turn rebuilds them;
    // acquiring knowledge at the end of the turn must not rebuild them early.
    const auto& cache = here.access_cache(0);
    const auto sm = project_to<coords::sm>(curtains);
    CHECK(cache.transparency_cache_dirty[static_cast<size_t>(cache.bidx(sm.x(), sm.y()))]);
}

/// A canvas floor also is the roof of its square, so it hides the square from above. The avatar
/// stands still on a roof beside open air while the canvas is laid and taken away below: no light
/// or position changes, only the floor, and the level below must be looked at again. The GPU looks
/// at every level anyway, so this computes on the CPU.
TEST_CASE("a canvas floor laid below is seen without moving", "[map_perception][zlevel][mcp]") {
    const auto device = preload_config::get_compute_accel();
    const auto restore = on_out_of_scope([device]() { preload_config::set_compute_accel(device); });
    preload_config::set_compute_accel(preload_config::compute_accel::cpu);
    acquire_on_open_ground();
    make_open_air_uniform();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto roof = you.bub_pos() + tripoint_above;
    here.ter_set(roof, ter_id("t_strong_roof"));
    you.setpos(roof);
    here.invalidate_map_cache(roof.z());
    const auto below = roof + tripoint(1, 0, -1);
    const auto seen = [&] {
        map_perception::acquire();
        return map_perception::visible_at(here, below);
    };
    REQUIRE(seen());
    here.furn_set(below, furn_id("test_f_canvas_floor"));
    CHECK_FALSE(seen());
    here.furn_set(below, furn_id("f_null"));
    CHECK(seen());
}
