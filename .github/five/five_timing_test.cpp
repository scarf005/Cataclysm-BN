#include "../src/map/map.h"
#include "activity_skip_wait_helpers.h"
#include "avatar.h"
#include "cached_options.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "compute/compute_backend.h"
#include "game.h"
#include "game_constants.h"
#include "item.h"
#include "map_helpers.h"
#include "monster.h"
#include "options.h"
#include "state_helpers.h"

#include <chrono>
#include <cstdio>
#include <string_view>

namespace {
using bench_clock = std::chrono::steady_clock;

auto report(const char* label, const auto& sample) -> void {
    const auto start = bench_clock::now();
    const auto count = sample();
    const auto ms = std::chrono::duration<double, std::milli>(bench_clock::now() - start).count();
    REQUIRE(count > 0);
    std::printf("FIVE %s %.6f %d\n", label, ms / count, count);
}
} // namespace

/// Exercise production CPU walking and visibility updates. Check the absolute player position
/// and count real shifts so a blocked walk cannot look faster. No input, drawing or AI is timed.
TEST_CASE("five CPU timings", "[.][five-timing]") {
    REQUIRE(cata_compute::uses_cpu_compute());
    const auto restore = restore_on_out_of_scope(colored_lighting);
    colored_lighting = false;
    g->resize_reality_bubble_to(6);
    auto& here = get_map();
    REQUIRE(here.getmapsize() == 15);
    const auto refresh = [&] {
        here.build_map_cache(0);
        here.update_visibility_cache(0);
    };

    setup_wait_scene(wait_scene::town);
    refresh();
    report("steady", [&] {
        for (auto i = 0; i < 500; ++i) { here.build_map_cache(0); }
        return 500;
    });
    const auto origin = g->u.bub_pos() + tripoint_rel_ms(4, 1, 0);
    auto& light = spawn_test_monster("mon_test_glowing", origin);
    refresh();
    report("moving_light", [&] {
        for (auto i = 0; i < 80; ++i) {
            light.setpos(origin + tripoint_rel_ms((i + 1) % 2, 0, 0));
            here.build_map_cache(0);
        }
        return 80;
    });
    REQUIRE(light.bub_pos() == origin);
    const auto incremental = here.access_cache(0).lm;
    here.invalidate_lightmap_caches();
    here.build_map_cache(0);
    REQUIRE(incremental == here.access_cache(0).lm);

    setup_wait_scene(wait_scene::field);
    for (auto x = 1; x < here.getmapsize() - 1; ++x) {
        for (auto y = 1; y < here.getmapsize() - 1; ++y) {
            here.add_item(tripoint_bub_ms(x * SEEX, y * SEEY, 0), item::spawn("test_lamp"));
        }
    }
    refresh();
    report("sparse_lamps", [&] {
        for (auto i = 0; i < 500; ++i) { here.build_map_cache(0); }
        return 500;
    });

    for (const auto* label : {"inside", "straight", "border"}) {
        setup_wait_scene(wait_scene::field);
        const auto border = std::string_view(label) == "border";
        const auto straight = std::string_view(label) == "straight";
        if (border) {
            g->place_player(tripoint_bub_ms(g_half_mapsize_x + SEEX - 1, g_half_mapsize_y + 6, 0));
        }
        refresh();
        const auto start = g->u.abs_pos();
        const auto count = straight ? 60 : border ? 30 : 100;
        auto shifts = 0;
        report(label, [&] {
            for (auto i = 0; i < count; ++i) {
                const auto before = here.get_abs_sub();
                const auto east = straight || i % 2 == 0;
                const auto step = east ? tripoint_rel_ms::east() : tripoint_rel_ms::west();
                g->u.set_moves(100);
                if (!g->walk_move(g->u.bub_pos() + step, false)) { return 0; }
                shifts += before != here.get_abs_sub();
                refresh();
            }
            return count;
        });
        CHECK(shifts == (straight ? count / SEEX : border ? count : 0));
        REQUIRE(g->u.abs_pos() == start + tripoint_rel_ms(straight ? count : 0, 0, 0));
    }
    setup_wait_scene(wait_scene::field);
    const auto start = here.get_abs_sub();
    report("shift", [&] {
        for (auto i = 0; i < 40; ++i) { here.shift(point_rel_sm(i % 2 == 0 ? 1 : -1, 0)); }
        return 40;
    });
    REQUIRE(here.get_abs_sub() == start);
}
